/* SocketCAN helpers: open an interface (can0 from slcand, vcan0, ...), send and receive classic frames. */
#ifndef ZCAN_CAN_H
#define ZCAN_CAN_H

#include <stdint.h>
#include <linux/can.h>

/* Open a raw CAN socket bound to ifname. Returns fd or -1 (message printed). */
int can_open(const char *ifname);

/* Accept only these 11-bit IDs (exact match); n = 0 accepts everything. */
int can_filter(int fd, const uint32_t *ids, int n);

int can_send(int fd, uint32_t id, const uint8_t *data, int len);

/* Wait up to timeout_ms (< 0: forever) for a frame. Returns 1 got one, 0 timeout, -1 error. */
int can_recv(int fd, struct can_frame *f, int timeout_ms);

/* Monotonic milliseconds. */
int64_t now_ms(void);

#endif
