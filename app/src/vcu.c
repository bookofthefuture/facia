#include "vcu.h"
#include "can.h"
#include "oiclient.h"
#include "sdo.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

static struct vcu *progress_vcu;

static void on_progress(size_t bytes)
{
	struct vcu *v = progress_vcu;

	pthread_mutex_lock(&v->lock);
	v->dl_bytes = bytes;
	snprintf(v->status, sizeof(v->status), "downloading parameter list: %zu kB", bytes / 1024);
	pthread_mutex_unlock(&v->lock);
}

static void set_status(struct vcu *v, enum vcu_state st, const char *fmt, ...)
	__attribute__((format(printf, 3, 4)));
static void set_status(struct vcu *v, enum vcu_state st, const char *fmt, ...)
{
	va_list ap;

	pthread_mutex_lock(&v->lock);
	if ((int)st >= 0)
		v->state = st;
	va_start(ap, fmt);
	vsnprintf(v->status, sizeof(v->status), fmt, ap);
	va_end(ap);
	pthread_mutex_unlock(&v->lock);
}

static void do_load(struct vcu *v, int force)
{
	struct oi_db db;
	char err[160];
	int downloaded;
	double *live;
	int64_t *live_ms;

	set_status(v, VCU_LOADING, "connecting to node %d on %s", v->node, v->iface);
	progress_vcu = v;
	if (oi_load_db(v->fd, v->node, force, &db, NULL, on_progress, &downloaded, err, sizeof(err))) {
		set_status(v, VCU_ERROR, "%s", err);
		return;
	}
	live = calloc(db.n, sizeof(*live));
	live_ms = calloc(db.n, sizeof(*live_ms));
	for (int i = 0; i < db.n; i++)
		live[i] = db.p[i].value;	/* values as of the download (or the cache) until polled */
	pthread_mutex_lock(&v->lock);
	oi_db_free(&v->db);
	free(v->live);
	free(v->live_ms);
	v->db = db;
	v->live = live;
	v->live_ms = live_ms;
	v->generation++;
	v->state = VCU_READY;
	snprintf(v->status, sizeof(v->status), "%d entries%s", db.n, downloaded ? " (downloaded)" : " (cached)");
	pthread_mutex_unlock(&v->lock);
}

static int index_of_id(struct vcu *v, int id)
{
	for (int i = 0; i < v->db.n; i++)
		if (v->db.p[i].id == id)
			return i;
	return -1;
}

static void do_poll(struct vcu *v)
{
	int ids[64], n;

	pthread_mutex_lock(&v->lock);
	n = v->npoll;
	memcpy(ids, v->poll_ids, n * sizeof(int));
	pthread_mutex_unlock(&v->lock);
	for (int k = 0; k < n; k++) {
		double val;
		uint32_t ab;
		int r = oi_get(v->fd, v->node, ids[k], &val, &ab);
		pthread_mutex_lock(&v->lock);
		if (r == SDO_OK) {
			int i = index_of_id(v, ids[k]);
			if (i >= 0) {
				v->live[i] = val;
				v->live_ms[i] = now_ms();
			}
		} else if (r == SDO_TIMEOUT) {
			snprintf(v->status, sizeof(v->status), "no reply from node %d", v->node);
			pthread_mutex_unlock(&v->lock);
			return;
		}
		pthread_mutex_unlock(&v->lock);
	}
}

static void *worker(void *arg)
{
	struct vcu *v = arg;
	uint32_t id = 0x580;

	v->fd = can_open(v->iface);
	if (v->fd < 0) {
		set_status(v, VCU_ERROR, "cannot open %s", v->iface);
		return NULL;
	}
	id += v->node;
	can_filter(v->fd, &id, 1);
	for (;;) {
		int load, force, save, nw;
		struct timespec until;

		pthread_mutex_lock(&v->lock);
		clock_gettime(CLOCK_REALTIME, &until);
		until.tv_sec += 1;
		if (!v->want_load && !v->want_save && !v->nwrites)
			pthread_cond_timedwait(&v->wake, &v->lock, &until);
		load = v->want_load;
		force = v->want_force;
		save = v->want_save;
		nw = v->nwrites;
		v->want_load = v->want_save = 0;
		pthread_mutex_unlock(&v->lock);

		if (load) {
			do_load(v, force);
			continue;
		}
		for (int k = 0; k < nw; k++) {
			int wid;
			double val, back;
			uint32_t ab = 0;
			int r;
			pthread_mutex_lock(&v->lock);
			wid = v->writes[0].id;
			val = v->writes[0].value;
			memmove(v->writes, v->writes + 1, --v->nwrites * sizeof(v->writes[0]));
			pthread_mutex_unlock(&v->lock);
			r = oi_set(v->fd, v->node, wid, val, &ab);
			if (r == SDO_OK && oi_get(v->fd, v->node, wid, &back, &ab) == SDO_OK) {
				pthread_mutex_lock(&v->lock);
				int i = index_of_id(v, wid);
				if (i >= 0) {
					v->live[i] = back;
					v->live_ms[i] = now_ms();
					snprintf(v->status, sizeof(v->status), "%s set to %g (not saved)", v->db.p[i].name, back);
				}
				v->writes_done++;
				pthread_mutex_unlock(&v->lock);
			} else {
				set_status(v, -1, "write failed: %s",
					   r == SDO_ABORTED ? sdo_abort_str(ab) : r == SDO_TIMEOUT ? "no reply" : "protocol error");
				pthread_mutex_lock(&v->lock);
				v->writes_done++;
				pthread_mutex_unlock(&v->lock);
			}
		}
		if (save) {
			uint32_t ab = 0;
			int r = sdo_write(v->fd, v->node, SDO_IDX_COMMANDS, 0, 0, &ab, 2000);
			set_status(v, -1, r == SDO_OK ? "saved to flash" : "save failed");
		}
		if (v->state == VCU_READY)
			do_poll(v);
		else if (v->state == VCU_ERROR) {	/* retry every few seconds: the VCU may power up later */
			static int64_t last;
			if (now_ms() - last > 5000) {
				last = now_ms();
				do_load(v, 0);
			}
		}
	}
	return NULL;
}

void vcu_start(struct vcu *v, const char *iface, int node)
{
	memset(v, 0, sizeof(*v));
	v->iface = iface;
	v->node = node;
	v->fd = -1;
	v->want_load = 1;
	snprintf(v->status, sizeof(v->status), "starting");
	pthread_mutex_init(&v->lock, NULL);
	pthread_cond_init(&v->wake, NULL);
	pthread_create(&v->thread, NULL, worker, v);
}

void vcu_lock(struct vcu *v)
{
	pthread_mutex_lock(&v->lock);
}

void vcu_unlock(struct vcu *v)
{
	pthread_mutex_unlock(&v->lock);
}

void vcu_request_load(struct vcu *v, int force)
{
	pthread_mutex_lock(&v->lock);
	v->want_load = 1;
	v->want_force = force;
	pthread_cond_signal(&v->wake);
	pthread_mutex_unlock(&v->lock);
}

void vcu_request_save(struct vcu *v)
{
	pthread_mutex_lock(&v->lock);
	v->want_save = 1;
	pthread_cond_signal(&v->wake);
	pthread_mutex_unlock(&v->lock);
}

void vcu_request_write(struct vcu *v, int id, double value)
{
	pthread_mutex_lock(&v->lock);
	if (v->nwrites < 16) {
		v->writes[v->nwrites].id = id;
		v->writes[v->nwrites++].value = value;
	}
	pthread_cond_signal(&v->wake);
	pthread_mutex_unlock(&v->lock);
}

void vcu_set_poll(struct vcu *v, const int *ids, int n)
{
	pthread_mutex_lock(&v->lock);
	if (n > 64)
		n = 64;
	memcpy(v->poll_ids, ids, n * sizeof(int));
	v->npoll = n;
	pthread_mutex_unlock(&v->lock);
}

int vcu_index(struct vcu *v, const char *name)
{
	for (int i = 0; i < v->db.n; i++)
		if (!strcasecmp(v->db.p[i].name, name))
			return i;
	return -1;
}
