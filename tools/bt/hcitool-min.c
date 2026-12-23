/*
 * hcitool-min: minimal Bluetooth bring-up checks over the kernel's raw HCI socket, with no
 * BlueZ libraries (none on the board yet).
 *
 *   hcitool-min up                 bring hci0 up, print address and controller version
 *   hcitool-min scan [SECONDS]     inquiry (extended results), print address, RSSI, name
 *   hcitool-min discoverable NAME  set the local name and enable inquiry + page scan
 */
#include <errno.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define AF_BLUETOOTH_ 31
#define BTPROTO_HCI 1
#define SOL_HCI 0
#define HCI_FILTER 2
#define HCI_CHANNEL_RAW 0
#define HCIDEVUP _IOW('H', 201, int)

#define HCI_COMMAND_PKT 0x01
#define HCI_EVENT_PKT 0x04
#define EVT_INQUIRY_COMPLETE 0x01
#define EVT_INQUIRY_RESULT 0x02
#define EVT_CMD_COMPLETE 0x0e
#define EVT_CMD_STATUS 0x0f
#define EVT_INQUIRY_RESULT_RSSI 0x22
#define EVT_EXT_INQUIRY_RESULT 0x2f

#define OP(ogf, ocf) ((uint16_t)(((ogf) << 10) | (ocf)))

struct sockaddr_hci {
	unsigned short hci_family;
	unsigned short hci_dev;
	unsigned short hci_channel;
};

struct hci_filter {
	uint32_t type_mask;
	uint32_t event_mask[2];
	uint16_t opcode;
};

static int dev_id = 0;

static int open_hci(void)
{
	int s = socket(AF_BLUETOOTH_, SOCK_RAW | SOCK_CLOEXEC, BTPROTO_HCI);
	if (s < 0) {
		perror("socket(AF_BLUETOOTH)");
		exit(1);
	}
	struct sockaddr_hci a = { AF_BLUETOOTH_, (unsigned short)dev_id, HCI_CHANNEL_RAW };
	if (bind(s, (struct sockaddr *)&a, sizeof(a)) < 0) {
		perror("bind hci0");
		exit(1);
	}
	struct hci_filter f = { 1u << HCI_EVENT_PKT, { 0xffffffff, 0xffffffff }, 0 };
	if (setsockopt(s, SOL_HCI, HCI_FILTER, &f, sizeof(f)) < 0) {
		perror("HCI_FILTER");
		exit(1);
	}
	return s;
}

static long now_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* Read one event into buf (starting at the event code). Returns its length, 0 on timeout. */
static int read_event(int s, uint8_t *buf, int max, int timeout_ms)
{
	struct pollfd p = { s, POLLIN, 0 };
	if (poll(&p, 1, timeout_ms) <= 0)
		return 0;
	uint8_t raw[260];
	int n = read(s, raw, sizeof(raw));
	if (n < 3 || raw[0] != HCI_EVENT_PKT)
		return 0;
	n -= 1;
	if (n > max)
		n = max;
	memcpy(buf, raw + 1, n);
	return n;
}

/* Send a command, wait for its Command Complete; copy return parameters (after status). */
static int cmd(int s, uint16_t op, const void *param, int plen, uint8_t *ret, int retmax)
{
	uint8_t pkt[260] = { HCI_COMMAND_PKT, op & 0xff, op >> 8, (uint8_t)plen };
	memcpy(pkt + 4, param, plen);
	if (write(s, pkt, 4 + plen) != 4 + plen) {
		perror("write command");
		return -1;
	}
	long end = now_ms() + 3000;
	uint8_t ev[258];
	while (now_ms() < end) {
		int n = read_event(s, ev, sizeof(ev), 500);
		if (n <= 0)
			continue;
		if (ev[0] == EVT_CMD_COMPLETE && n >= 6 && (ev[3] | ev[4] << 8) == op) {
			int status = ev[5];
			int rn = n - 6;
			if (ret && rn > 0)
				memcpy(ret, ev + 6, rn < retmax ? rn : retmax);
			return status;
		}
		if (ev[0] == EVT_CMD_STATUS && n >= 6 && (ev[4] | ev[5] << 8) == op)
			return ev[2];
	}
	fprintf(stderr, "command 0x%04x: no reply\n", op);
	return -1;
}

static void print_addr(const uint8_t *b)
{
	printf("%02X:%02X:%02X:%02X:%02X:%02X", b[5], b[4], b[3], b[2], b[1], b[0]);
}

static void dev_up(void)
{
	int s = socket(AF_BLUETOOTH_, SOCK_RAW | SOCK_CLOEXEC, BTPROTO_HCI);
	if (s < 0) {
		perror("socket(AF_BLUETOOTH)");
		exit(1);
	}
	if (ioctl(s, HCIDEVUP, dev_id) < 0 && errno != EALREADY) {
		perror("HCIDEVUP hci0");
		exit(1);
	}
	close(s);
}

static int do_up(void)
{
	dev_up();
	int s = open_hci();
	uint8_t r[64];
	if (cmd(s, OP(0x04, 0x09), NULL, 0, r, sizeof(r)) == 0) {
		printf("address ");
		print_addr(r);
		printf("\n");
	}
	if (cmd(s, OP(0x04, 0x01), NULL, 0, r, sizeof(r)) == 0)
		printf("HCI version %u rev 0x%04x, LMP version %u subversion 0x%04x, manufacturer %u\n",
		       r[0], r[1] | r[2] << 8, r[3], r[6] | r[7] << 8, r[4] | r[5] << 8);
	close(s);
	return 0;
}

static const char *eir_name(const uint8_t *eir, int len, char *out, int outlen)
{
	for (int i = 0; i + 1 < len && eir[i];) {
		int l = eir[i], t = eir[i + 1];
		if (i + 1 + l > len)
			break;
		if (t == 0x08 || t == 0x09) {
			int n = l - 1 < outlen - 1 ? l - 1 : outlen - 1;
			memcpy(out, eir + i + 2, n);
			out[n] = 0;
			return out;
		}
		i += l + 1;
	}
	return "";
}

static int do_scan(int secs)
{
	dev_up();
	int s = open_hci();
	uint8_t mode = 2; /* extended inquiry results: RSSI + EIR (names) */
	cmd(s, OP(0x03, 0x45), &mode, 1, NULL, 0);
	int units = (secs * 100 + 127) / 128;
	if (units < 1)
		units = 1;
	if (units > 0x30)
		units = 0x30;
	uint8_t inq[5] = { 0x33, 0x8b, 0x9e, (uint8_t)units, 0 };
	int st = cmd(s, OP(0x01, 0x01), inq, 5, NULL, 0);
	if (st) {
		fprintf(stderr, "inquiry failed, status 0x%02x\n", st);
		return 1;
	}
	printf("scanning %d s...\n", units * 128 / 100);
	long end = now_ms() + units * 1280 + 3000;
	uint8_t ev[258];
	int found = 0;
	while (now_ms() < end) {
		int n = read_event(s, ev, sizeof(ev), 500);
		if (n <= 0)
			continue;
		if (ev[0] == EVT_INQUIRY_COMPLETE)
			break;
		/* bdaddr 6, page-scan repetition 1, reserved 1, class 3, clock offset 2, RSSI 1, EIR */
		if (ev[0] == EVT_EXT_INQUIRY_RESULT && n >= 3 + 14) {
			char name[64];
			print_addr(ev + 3);
			printf("  class %02x%02x%02x  rssi %d  %s\n", ev[3 + 10], ev[3 + 9], ev[3 + 8],
			       (int8_t)ev[3 + 13], eir_name(ev + 3 + 14, n - 3 - 14, name, sizeof(name)));
			found++;
		} else if ((ev[0] == EVT_INQUIRY_RESULT || ev[0] == EVT_INQUIRY_RESULT_RSSI) && n >= 3 + 6) {
			int count = ev[2];
			int rec = 14; /* both formats: 14-byte records */
			for (int i = 0; i < count && 3 + (i + 1) * rec <= n; i++) {
				print_addr(ev + 3 + i * rec);
				printf("\n");
				found++;
			}
		}
	}
	printf("%d found\n", found);
	close(s);
	return 0;
}

static int do_discoverable(const char *name)
{
	dev_up();
	int s = open_hci();
	uint8_t n[248] = { 0 };
	strncpy((char *)n, name, sizeof(n) - 1);
	int st = cmd(s, OP(0x03, 0x13), n, sizeof(n), NULL, 0);
	uint8_t scan = 0x03; /* inquiry scan + page scan */
	int st2 = cmd(s, OP(0x03, 0x1a), &scan, 1, NULL, 0);
	printf("name \"%s\" (status %d), discoverable (status %d)\n", name, st, st2);
	close(s);
	return st || st2;
}

int main(int argc, char **argv)
{
	if (getenv("HCI_DEV"))
		dev_id = atoi(getenv("HCI_DEV"));
	if (argc >= 2 && !strcmp(argv[1], "up"))
		return do_up();
	if (argc >= 2 && !strcmp(argv[1], "scan"))
		return do_scan(argc >= 3 ? atoi(argv[2]) : 8);
	if (argc >= 3 && !strcmp(argv[1], "discoverable"))
		return do_discoverable(argv[2]);
	fprintf(stderr, "usage: hcitool-min up | scan [SECONDS] | discoverable NAME\n");
	return 1;
}
