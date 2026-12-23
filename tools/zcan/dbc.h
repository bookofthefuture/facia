/* Minimal DBC reader and decoder: BO_ (messages), SG_ (signals, Intel or Motorola, signed or not, factor/offset,
 * unit) and VAL_ (value labels). Multiplexed signals are read but decoded as plain signals. */
#ifndef ZCAN_DBC_H
#define ZCAN_DBC_H

#include <stdint.h>

struct dbc_val {
	int64_t value;
	char *label;
};

struct dbc_sig {
	char *name, *unit;
	int start, len;
	int little_endian;	/* @1 Intel, @0 Motorola */
	int is_signed;
	double factor, offset;
	struct dbc_val *vals;
	int nvals;
};

struct dbc_msg {
	uint32_t id;		/* CAN ID; bit 31 set in the file means extended, stored with CAN_EFF_FLAG */
	char *name;
	int dlc;
	struct dbc_sig *sigs;
	int nsigs;
	const char *source;	/* file it came from */
};

struct dbc {
	struct dbc_msg *msgs;
	int n;
};

/* Add the messages of one file. Returns number of messages read or -1. */
int dbc_load(struct dbc *db, const char *path);
void dbc_free(struct dbc *db);
struct dbc_msg *dbc_find(struct dbc *db, uint32_t can_id);	/* can_id as in struct can_frame */
/* Raw (unscaled) value, sign-extended when signed. */
int64_t dbc_raw(const struct dbc_sig *s, const uint8_t *data);
double dbc_value(const struct dbc_sig *s, const uint8_t *data);
const char *dbc_label(const struct dbc_sig *s, int64_t raw);

#endif
