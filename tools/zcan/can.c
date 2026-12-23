#include "can.h"

#include <errno.h>
#include <net/if.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include <linux/can/raw.h>

int can_open(const char *ifname)
{
	struct sockaddr_can addr;
	struct ifreq ifr;
	int fd = socket(PF_CAN, SOCK_RAW, CAN_RAW);

	if (fd < 0) {
		perror("socket(PF_CAN)");
		return -1;
	}
	memset(&ifr, 0, sizeof(ifr));
	snprintf(ifr.ifr_name, sizeof(ifr.ifr_name), "%s", ifname);
	if (ioctl(fd, SIOCGIFINDEX, &ifr) < 0) {
		fprintf(stderr, "%s: %s\n", ifname, strerror(errno));
		close(fd);
		return -1;
	}
	memset(&addr, 0, sizeof(addr));
	addr.can_family = AF_CAN;
	addr.can_ifindex = ifr.ifr_ifindex;
	if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
		fprintf(stderr, "bind %s: %s\n", ifname, strerror(errno));
		close(fd);
		return -1;
	}
	return fd;
}

int can_filter(int fd, const uint32_t *ids, int n)
{
	struct can_filter flt[64];

	if (n > 64)
		n = 64;
	if (n == 0) {	/* an empty filter list would receive nothing: accept everything instead */
		flt[0].can_id = 0;
		flt[0].can_mask = 0;
		return setsockopt(fd, SOL_CAN_RAW, CAN_RAW_FILTER, flt, sizeof(flt[0]));
	}
	for (int i = 0; i < n; i++) {
		flt[i].can_id = ids[i];
		flt[i].can_mask = CAN_SFF_MASK | CAN_EFF_FLAG | CAN_RTR_FLAG;
	}
	return setsockopt(fd, SOL_CAN_RAW, CAN_RAW_FILTER, flt, n * sizeof(flt[0]));
}

int can_send(int fd, uint32_t id, const uint8_t *data, int len)
{
	struct can_frame f;

	memset(&f, 0, sizeof(f));
	f.can_id = id > CAN_SFF_MASK ? (id | CAN_EFF_FLAG) : id;
	f.can_dlc = len;
	memcpy(f.data, data, len);
	if (write(fd, &f, sizeof(f)) != sizeof(f)) {
		perror("can write");
		return -1;
	}
	return 0;
}

int can_recv(int fd, struct can_frame *f, int timeout_ms)
{
	struct pollfd p = { .fd = fd, .events = POLLIN };
	int r = poll(&p, 1, timeout_ms);

	if (r <= 0)
		return r < 0 && errno != EINTR ? -1 : 0;
	if (read(fd, f, sizeof(*f)) != sizeof(*f))
		return -1;
	return 1;
}

int64_t now_ms(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}
