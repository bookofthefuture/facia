/* Bus monitor: every frame on the interface, per-ID statistics, and DBC-decoded signals looked up by name.
 * Runs in the UI thread: bus_poll() drains the socket without blocking. */
#ifndef APP_BUS_H
#define APP_BUS_H

#include <stdint.h>
#include "dbc.h"

#define BUS_MAX_IDS 256

struct bus_frame {
	uint32_t can_id;	/* as in struct can_frame (EFF flag kept) */
	uint8_t data[8];
	uint8_t dlc;
	uint32_t count;
	int64_t first_ms, last_ms;
	float hz;		/* smoothed frame rate */
	struct dbc_msg *msg;	/* NULL if not in the DBC */
	uint8_t changed;	/* data changed since the UI last looked (UI clears) */
};

struct bus {
	int fd;
	const char *iface;
	struct dbc dbc;
	struct bus_frame frames[BUS_MAX_IDS];
	int nframes;
	uint32_t total;
	int64_t last_rx_ms;
	float fps;		/* total frames per second, smoothed */
	/* BMW PHEV cell modules (0x100-0x18F): up to 16 modules x 16 cells, mV; temps degC */
	uint16_t cell_mv[16][16];
	int8_t cell_temp[16][4];
	uint8_t cell_seen[16];
	int64_t cell_last_ms;
};

int bus_open(struct bus *b, const char *iface);	/* returns 0, or -1 (the UI still runs, showing "no bus") */
int bus_load_dbc(struct bus *b, const char *path);
void bus_poll(struct bus *b);
/* Signal "Message.Signal" (or just "Signal" if unique). Returns 1 and *v if seen within max_age_ms, else 0. */
int bus_signal(struct bus *b, const char *name, double *v, int max_age_ms);
/* Label for a signal's current value (VAL_), or NULL. */
const char *bus_signal_label(struct bus *b, const char *name);
struct bus_frame *bus_frame_by_id(struct bus *b, uint32_t can_id);

#endif
