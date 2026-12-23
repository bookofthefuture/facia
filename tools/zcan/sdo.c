#include "sdo.h"
#include "can.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define REQ_BASE 0x600
#define REP_BASE 0x580

#define CMD_READ        0x40	/* initiate upload */
#define CMD_WRITE4      0x23	/* expedited download, 4 bytes */
#define CMD_SEGMENT     0x60	/* upload segment request; bit 4 = toggle */
#define CMD_ABORT       0x80
#define TOGGLE          0x10

static void put_frame(uint8_t *d, uint8_t cmd, uint16_t index, uint8_t sub, uint32_t data)
{
	d[0] = cmd;
	d[1] = index & 0xff;
	d[2] = index >> 8;
	d[3] = sub;
	d[4] = data & 0xff;
	d[5] = (data >> 8) & 0xff;
	d[6] = (data >> 16) & 0xff;
	d[7] = data >> 24;
}

static uint32_t get_u32(const uint8_t *d)
{
	return d[0] | (d[1] << 8) | (d[2] << 16) | ((uint32_t)d[3] << 24);
}

/* Wait for a reply from node; for initiate replies also require a matching index/sub. */
static int wait_reply(int fd, int node, int match, uint16_t index, uint8_t sub, struct can_frame *f, int timeout_ms)
{
	int64_t end = now_ms() + timeout_ms;

	for (;;) {
		int left = (int)(end - now_ms());
		if (left <= 0 || can_recv(fd, f, left) <= 0)
			return SDO_TIMEOUT;
		if ((f->can_id & CAN_SFF_MASK) != (uint32_t)(REP_BASE + node) || f->can_dlc < 8)
			continue;
		if (match && (f->data[0] & 0xe0) != (CMD_SEGMENT & 0xe0) &&
		    (f->data[1] != (index & 0xff) || f->data[2] != (index >> 8) || f->data[3] != sub))
			continue;	/* stray reply to an earlier request */
		return SDO_OK;
	}
}

static int transfer(int fd, int node, uint8_t cmd, uint16_t index, uint8_t sub, uint32_t data,
		    struct can_frame *f, uint32_t *abort_code, int timeout_ms)
{
	uint8_t d[8];
	int r;

	put_frame(d, cmd, index, sub, data);
	if (can_send(fd, REQ_BASE + node, d, 8) < 0)
		return SDO_PROTO;
	r = wait_reply(fd, node, 1, index, sub, f, timeout_ms);
	if (r)
		return r;
	if (f->data[0] == CMD_ABORT) {
		if (abort_code)
			*abort_code = get_u32(f->data + 4);
		return SDO_ABORTED;
	}
	return SDO_OK;
}

int sdo_read(int fd, int node, uint16_t index, uint8_t sub, uint32_t *value, uint32_t *abort_code, int timeout_ms)
{
	struct can_frame f;
	int r = transfer(fd, node, CMD_READ, index, sub, 0, &f, abort_code, timeout_ms);

	if (r)
		return r;
	if ((f.data[0] & 0xe0) != 0x40)	/* upload response */
		return SDO_PROTO;
	*value = get_u32(f.data + 4);
	return SDO_OK;
}

int sdo_write(int fd, int node, uint16_t index, uint8_t sub, uint32_t value, uint32_t *abort_code, int timeout_ms)
{
	struct can_frame f;
	int r = transfer(fd, node, CMD_WRITE4, index, sub, value, &f, abort_code, timeout_ms);

	if (r)
		return r;
	return f.data[0] == 0x60 ? SDO_OK : SDO_PROTO;
}

int sdo_upload(int fd, int node, uint16_t index, uint8_t sub, char **out, size_t *len, int timeout_ms,
	       void (*progress)(size_t bytes))
{
	struct can_frame f;
	size_t cap = 16384, n = 0;
	char *buf;
	uint8_t toggle = 0;
	int r = transfer(fd, node, CMD_READ, index, sub, 0, &f, NULL, timeout_ms);

	if (r)
		return r;
	if ((f.data[0] & 0xe0) != 0x40)
		return SDO_PROTO;
	if (f.data[0] & 0x02) {	/* expedited: data in the reply itself */
		int cnt = (f.data[0] & 0x01) ? 4 - ((f.data[0] >> 2) & 3) : 4;
		buf = malloc(cnt + 1);
		memcpy(buf, f.data + 4, cnt);
		buf[cnt] = 0;
		*out = buf;
		*len = cnt;
		return SDO_OK;
	}
	buf = malloc(cap);
	for (;;) {
		uint8_t d[8] = { CMD_SEGMENT | toggle };
		int cnt;

		if (can_send(fd, REQ_BASE + node, d, 8) < 0 ||
		    (r = wait_reply(fd, node, 0, 0, 0, &f, timeout_ms)) != SDO_OK) {
			free(buf);
			return r ? r : SDO_PROTO;
		}
		if (f.data[0] == CMD_ABORT) {
			free(buf);
			return SDO_ABORTED;
		}
		if ((f.data[0] & 0xe0) != 0 || (f.data[0] & TOGGLE) != toggle) {
			free(buf);
			return SDO_PROTO;
		}
		cnt = 7 - ((f.data[0] >> 1) & 7);
		if (n + cnt + 1 > cap)
			buf = realloc(buf, cap *= 2);
		memcpy(buf + n, f.data + 1, cnt);
		n += cnt;
		if (progress)
			progress(n);
		if (f.data[0] & 0x01)	/* last segment */
			break;
		toggle ^= TOGGLE;
	}
	buf[n] = 0;
	*out = buf;
	*len = n;
	return SDO_OK;
}

const char *sdo_abort_str(uint32_t code)
{
	switch (code) {
	case 0x06020000: return "no such object (unknown parameter ID?)";
	case 0x06090030: return "value out of range";
	case 0x08000000: return "general error";
	default: return "abort";
	}
}

int oi_get(int fd, int node, int id, double *value, uint32_t *abort_code)
{
	uint32_t raw;
	int r = sdo_read(fd, node, SDO_IDX_PARAM_UID + (id >> 8), id & 0xff, &raw, abort_code, 500);

	if (r == SDO_OK)
		*value = (int32_t)raw / 32.0;
	return r;
}

int oi_set(int fd, int node, int id, double value, uint32_t *abort_code)
{
	int32_t raw = (int32_t)lround(value * 32.0);

	return sdo_write(fd, node, SDO_IDX_PARAM_UID + (id >> 8), id & 0xff, (uint32_t)raw, abort_code, 500);
}
