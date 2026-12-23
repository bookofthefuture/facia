/* openinverter parameter database: the JSON a device returns on SDO 0x5001.0, cached by checksum (0x5000.3). */
#ifndef ZCAN_PARAMDB_H
#define ZCAN_PARAMDB_H

#include <stddef.h>
#include <stdint.h>

struct oi_enum {
	int value;
	char *label;
};

struct oi_param {
	char *name;
	char *unit;		/* "V", "°C", or an enum list "0=Off, 1=Run" */
	char *category;		/* NULL for values */
	int id;			/* unique ID: use this for SDO, never the position */
	int isparam;		/* 1 settable parameter, 0 live value */
	double value, min, max, def;
	struct oi_enum *enums;	/* parsed from unit when it looks like "N=label, ..."; NULL otherwise */
	int nenums;
	int bitfield;		/* enum values are powers of two (e.g. CANIOS): value is an OR of them */
};

struct oi_db {
	struct oi_param *p;
	int n;
	char *serial;
};

/* Parse a JSON database. Returns 0 or -1. */
int oi_db_parse(struct oi_db *db, const char *json);
void oi_db_free(struct oi_db *db);
struct oi_param *oi_db_find(struct oi_db *db, const char *name);	/* case-insensitive */
struct oi_param *oi_db_find_id(struct oi_db *db, int id);

/* "Run" for value 1 of an enum parameter, "Cruise|Brake" for a bitfield, or NULL. buf for bitfields. */
const char *oi_enum_label(const struct oi_param *p, int value, char *buf, int buflen);
/* Accept a number or an enum label ("Run", case-insensitive). Returns 0 or -1. */
int oi_parse_value(const struct oi_param *p, const char *s, double *out);

/* Cache directory: $ZCAN_CACHE, else $HOME/.cache/zcan, else /tmp/zcan. Created if missing. */
const char *oi_cache_dir(void);
/* Read/write cache file "<dir>/node<N>-<checksum>.json". read returns malloc'd text or NULL. */
char *oi_cache_read(int node, uint32_t checksum);
int oi_cache_write(int node, uint32_t checksum, const char *json, size_t len);

#endif
