/* openinverter SDO client (libopeninv CanSdo): CANopen-style expedited and segmented SDO on 0x600/0x580 + node.
 * See docs/can/README.md section 1. */
#ifndef ZCAN_SDO_H
#define ZCAN_SDO_H

#include <stddef.h>
#include <stdint.h>

#define SDO_IDX_PARAMS      0x2000	/* by position: avoid */
#define SDO_IDX_PARAM_UID   0x2100	/* + (id >> 8), sub = id & 0xff */
#define SDO_IDX_SERIAL      0x5000	/* sub 0-2 unique ID, sub 3 parameter DB checksum */
#define SDO_IDX_STRINGS     0x5001	/* sub 0: parameter DB as JSON (segmented) */
#define SDO_IDX_COMMANDS    0x5002	/* sub 0 save, 1 load, 2 reset, 3 defaults, 4 start, 5 stop, 6 clear CAN maps */
#define SDO_IDX_ERROR_NUM   0x5003
#define SDO_IDX_ERROR_TIME  0x5004

#define SDO_OK        0
#define SDO_TIMEOUT  -1
#define SDO_ABORTED  -2	/* *abort_code set */
#define SDO_PROTO    -3	/* unexpected reply */

/* Reads/writes one 32-bit object. abort_code may be NULL. timeout_ms per request. */
int sdo_read(int fd, int node, uint16_t index, uint8_t sub, uint32_t *value, uint32_t *abort_code, int timeout_ms);
int sdo_write(int fd, int node, uint16_t index, uint8_t sub, uint32_t value, uint32_t *abort_code, int timeout_ms);

/* Segmented upload into a malloc'd, NUL-terminated buffer (*out, *len). progress() is called per segment if set. */
int sdo_upload(int fd, int node, uint16_t index, uint8_t sub, char **out, size_t *len, int timeout_ms,
	       void (*progress)(size_t bytes));

const char *sdo_abort_str(uint32_t code);

/* Parameter access by openinverter unique ID. Values are s32 fixed point, 5 fractional bits. */
int oi_get(int fd, int node, int id, double *value, uint32_t *abort_code);
int oi_set(int fd, int node, int id, double value, uint32_t *abort_code);

#endif
