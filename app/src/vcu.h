/* ZombieVerter (openinverter node) access in a worker thread: SDO calls block for up to a second and the
 * database download takes seconds, so the UI never calls SDO itself. The UI reads vcu state under vcu_lock(). */
#ifndef APP_VCU_H
#define APP_VCU_H

#include <pthread.h>
#include <stdint.h>
#include "paramdb.h"

enum vcu_state { VCU_IDLE, VCU_LOADING, VCU_READY, VCU_ERROR };

struct vcu {
	/* owned by the worker, read by the UI under the lock */
	enum vcu_state state;
	char status[160];	/* human-readable: "downloading 12 kB", "no reply from node 3", "saved" */
	struct oi_db db;	/* valid when state == VCU_READY; entries never move while READY */
	double *live;		/* db.n values, refreshed for entries in the poll set */
	int64_t *live_ms;	/* when each was last read (0 never) */
	uint32_t generation;	/* bumped when db changes (UI rebuilds its lists) */
	uint32_t writes_done;	/* bumped per completed write (UI refreshes) */
	int node;
	const char *iface;
	/* private */
	pthread_t thread;
	pthread_mutex_t lock;
	pthread_cond_t wake;
	int fd;
	int want_load, want_force, want_save;
	int poll_ids[64], npoll;	/* unique IDs to refresh about once a second */
	struct { int id; double value; } writes[16];
	int nwrites;
	size_t dl_bytes;
};

void vcu_start(struct vcu *v, const char *iface, int node);
void vcu_lock(struct vcu *v);
void vcu_unlock(struct vcu *v);
void vcu_request_load(struct vcu *v, int force);
void vcu_request_save(struct vcu *v);
void vcu_request_write(struct vcu *v, int id, double value);
/* Replace the poll set (e.g. the parameters on screen). */
void vcu_set_poll(struct vcu *v, const int *ids, int n);
/* Index of a db entry by name, or -1. Call under the lock. */
int vcu_index(struct vcu *v, const char *name);

#endif
