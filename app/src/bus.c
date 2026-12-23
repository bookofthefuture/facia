#include "bus.h"
#include "can.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

int bus_open(struct bus *b, const char *iface)
{
	b->iface = iface;
	b->fd = can_open(iface);
	if (b->fd < 0)
		return -1;
	fcntl(b->fd, F_SETFL, fcntl(b->fd, F_GETFL) | O_NONBLOCK);
	can_filter(b->fd, NULL, 0);
	return 0;
}

int bus_load_dbc(struct bus *b, const char *path)
{
	int n = dbc_load(&b->dbc, path);

	for (int i = 0; i < b->nframes; i++)
		b->frames[i].msg = dbc_find(&b->dbc, b->frames[i].can_id);
	return n;
}

struct bus_frame *bus_frame_by_id(struct bus *b, uint32_t can_id)
{
	for (int i = 0; i < b->nframes; i++)
		if (b->frames[i].can_id == can_id)
			return &b->frames[i];
	return NULL;
}

static void cells(struct bus *b, const struct can_frame *f, int64_t now)
{
	uint32_t id = f->can_id & CAN_SFF_MASK;
	int m = id & 0xf, kind = id & 0xf0;

	if (id >= 0x180 && id <= 0x18f) {
		for (int i = 0; i < 4 && i < f->can_dlc; i++)
			b->cell_temp[m][i] = f->data[i] - 40;
	} else if (kind >= 0x20 && kind <= 0x70 && f->can_dlc >= 6) {
		int first = (kind - 0x20) / 0x10 * 3;
		for (int i = 0; i < 3 && first + i < 16; i++)
			b->cell_mv[m][first + i] = f->data[2 * i] | (f->data[2 * i + 1] & 0x3f) << 8;
	} else {
		return;
	}
	b->cell_seen[m] = 1;
	b->cell_last_ms = now;
}

void bus_poll(struct bus *b)
{
	struct can_frame f;
	int64_t now = now_ms();
	int got = 0;

	if (b->fd < 0)
		return;
	while (read(b->fd, &f, sizeof(f)) == sizeof(f)) {
		uint32_t key = f.can_id & (CAN_EFF_FLAG | CAN_EFF_MASK);
		struct bus_frame *bf;

		if (!(f.can_id & CAN_EFF_FLAG))
			key &= CAN_SFF_MASK;
		bf = bus_frame_by_id(b, key);
		if (!bf && b->nframes < BUS_MAX_IDS) {
			bf = &b->frames[b->nframes++];
			memset(bf, 0, sizeof(*bf));
			bf->can_id = key;
			bf->first_ms = now;
			bf->msg = dbc_find(&b->dbc, key);
		}
		if (bf) {
			if (bf->count) {
				float dt = (now - bf->last_ms) / 1000.0f;
				if (dt > 0.0005f)
					bf->hz = bf->hz ? bf->hz * 0.8f + 0.2f / dt : 1.0f / dt;
			}
			if (bf->dlc != f.can_dlc || memcmp(bf->data, f.data, f.can_dlc))
				bf->changed = 1;
			memcpy(bf->data, f.data, 8);
			bf->dlc = f.can_dlc;
			bf->count++;
			bf->last_ms = now;
		}
		if (!(f.can_id & CAN_EFF_FLAG) && (key & 0x700) == 0x100 && key <= 0x18f)
			cells(b, &f, now);
		b->total++;
		got++;
	}
	if (got)
		b->last_rx_ms = now;
	{	/* frames per second over ~1 s windows */
		static int64_t win_start;
		static uint32_t win_count;
		win_count += got;
		if (now - win_start >= 1000) {
			b->fps = win_start ? win_count * 1000.0f / (now - win_start) : 0;
			win_start = now;
			win_count = 0;
		}
	}
}

static int find_signal(struct bus *b, const char *name, struct bus_frame **out_f, const struct dbc_sig **out_s)
{
	const char *dot = strchr(name, '.');

	for (int i = 0; i < b->nframes; i++) {
		struct bus_frame *bf = &b->frames[i];
		struct dbc_msg *m = bf->msg;
		if (!m)
			continue;
		if (dot && (strncasecmp(m->name, name, dot - name) || m->name[dot - name]))
			continue;
		for (int k = 0; k < m->nsigs; k++)
			if (!strcasecmp(m->sigs[k].name, dot ? dot + 1 : name)) {
				*out_f = bf;
				*out_s = &m->sigs[k];
				return 1;
			}
	}
	return 0;
}

int bus_signal(struct bus *b, const char *name, double *v, int max_age_ms)
{
	struct bus_frame *bf;
	const struct dbc_sig *s;

	if (!find_signal(b, name, &bf, &s))
		return 0;
	if (max_age_ms > 0 && now_ms() - bf->last_ms > max_age_ms)
		return 0;
	if (s->start + (s->little_endian ? s->len : 1) > bf->dlc * 8)
		return 0;
	*v = dbc_value(s, bf->data);
	return 1;
}

const char *bus_signal_label(struct bus *b, const char *name)
{
	struct bus_frame *bf;
	const struct dbc_sig *s;

	if (!find_signal(b, name, &bf, &s))
		return NULL;
	return dbc_label(s, dbc_raw(s, bf->data));
}
