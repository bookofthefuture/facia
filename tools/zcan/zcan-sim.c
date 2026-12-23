/*
 * zcan-sim: a simulated ZombieVerter and EV bus, for testing zcan and the display app without the car.
 *
 *   zcan-sim [-i IFACE] [-n NODE] [-q] DB.json
 *
 * - Answers openinverter SDO on 0x600+NODE (default 3): serial/checksum (0x5000), the parameter database
 *   (0x5001, segmented, with current values), get/set by unique ID (0x21xx, range-checked), commands (0x5002),
 *   an empty error log (0x5003/0x5004).
 * - Broadcasts every 100 ms what Tom's bus carries: BMS 0x351/0x355/0x356/0x35A/0x372/0x373/0x379, VCU state 0x3A1,
 *   ISA shunt 0x521-0x528, Outlander heater status 0x398, two BMW PHEV cell modules (0x120-0x14x, 0x180-0x181).
 *   -q: SDO only, no broadcasts.
 * Values follow the database: change opmode with `zcan set opmode 1` and 0x3A1 follows.
 * DB.json: tools/zcan/test/zombie-2.42A.json (make_sim_db.py).
 */
#include "can.h"
#include "vendor/cJSON.h"

#include <getopt.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int fd, node = 3;
static cJSON *db;
static volatile sig_atomic_t stop;

static char *seg_buf;		/* JSON being uploaded */
static size_t seg_len, seg_pos;
static int seg_toggle;

static void on_sig(int s)
{
	(void)s;
	stop = 1;
}

static cJSON *by_id(int id)
{
	cJSON *it;

	cJSON_ArrayForEach(it, db) {
		cJSON *i = cJSON_GetObjectItem(it, "id");
		if (cJSON_IsNumber(i) && i->valueint == id)
			return it;
	}
	return NULL;
}

static double val(const char *name)
{
	cJSON *v = cJSON_GetObjectItem(cJSON_GetObjectItem(db, name), "value");

	return cJSON_IsNumber(v) ? v->valuedouble : 0;
}

static void set_val(const char *name, double v)
{
	cJSON *it = cJSON_GetObjectItem(db, name);

	if (it)
		cJSON_SetNumberValue(cJSON_GetObjectItem(it, "value"), v);
}

static uint32_t checksum(void)
{
	uint32_t sum = 0;
	cJSON *it;

	cJSON_ArrayForEach(it, db) {
		cJSON *i = cJSON_GetObjectItem(it, "id");
		if (cJSON_IsNumber(i))
			sum += i->valueint;
	}
	return sum;
}

static void reply(uint8_t cmd, const uint8_t *req, uint32_t data)
{
	uint8_t d[8] = { cmd, req[1], req[2], req[3], data & 0xff, (data >> 8) & 0xff, (data >> 16) & 0xff, data >> 24 };

	can_send(fd, 0x580 + node, d, 8);
}

static void handle_sdo(const uint8_t *d)
{
	uint16_t index = d[1] | d[2] << 8;
	uint8_t sub = d[3], cmd = d[0];
	uint32_t data = d[4] | d[5] << 8 | d[6] << 16 | (uint32_t)d[7] << 24;

	if ((cmd & 0xe0) == 0x60) {	/* upload segment request */
		uint8_t r[8] = { 0 };
		int n = 0;
		if (!seg_buf || (cmd & 0x10) != seg_toggle) {
			uint8_t ab[8] = { 0x80, 0, 0, 0, 0, 0, 0x04, 0x05 };	/* 0x05030000 toggle bit not alternated */
			can_send(fd, 0x580 + node, ab, 8);
			return;
		}
		while (n < 7 && seg_pos < seg_len)
			r[1 + n++] = seg_buf[seg_pos++];
		r[0] = seg_toggle;
		if (seg_pos >= seg_len) {
			r[0] |= 1 | ((7 - n) << 1);
			free(seg_buf);
			seg_buf = NULL;
		}
		seg_toggle ^= 0x10;
		can_send(fd, 0x580 + node, r, 8);
		return;
	}
	if (cmd == 0x40) {	/* read */
		if (index == 0x5000) {
			static const uint32_t serial[3] = { 0x0036004a, 0x33385108, 0x5a1b2c3d };
			if (sub < 3)
				reply(0x43, d, serial[sub]);
			else if (sub == 3)
				reply(0x43, d, checksum());
			else
				reply(0x80, d, 0x06020000);
		} else if (index == 0x5001 && sub == 0) {
			free(seg_buf);
			seg_buf = cJSON_Print(db);
			seg_len = strlen(seg_buf);
			seg_pos = 0;
			seg_toggle = 0;
			reply(0x41, d, 65535);
		} else if ((index & 0xff00) == 0x2100) {
			cJSON *it = by_id((index & 0xff) << 8 | sub);
			if (it)
				reply(0x43, d, (uint32_t)(int32_t)lround(cJSON_GetObjectItem(it, "value")->valuedouble * 32));
			else
				reply(0x80, d, 0x06020000);
		} else if (index == 0x5003 || index == 0x5004) {
			reply(0x43, d, 0);
		} else {
			reply(0x80, d, 0x06020000);
		}
	} else if ((cmd & 0xe0) == 0x20) {	/* write (expedited) */
		if ((index & 0xff00) == 0x2100) {
			cJSON *it = by_id((index & 0xff) << 8 | sub);
			double v = (int32_t)data / 32.0;
			if (!it) {
				reply(0x80, d, 0x06020000);
			} else if (cJSON_IsTrue(cJSON_GetObjectItem(it, "isparam")) &&
				   (v < cJSON_GetObjectItem(it, "minimum")->valuedouble ||
				    v > cJSON_GetObjectItem(it, "maximum")->valuedouble)) {
				reply(0x80, d, 0x06090030);
			} else {
				cJSON_SetNumberValue(cJSON_GetObjectItem(it, "value"), v);
				reply(0x60, d, 0);
				printf("sim: %s = %g\n", it->string, v);
			}
		} else if (index == 0x5002) {
			static const char *names[] = { "save", "load", "reset", "defaults", "start", "stop", "clear CAN maps" };
			printf("sim: command %s\n", sub < 7 ? names[sub] : "?");
			reply(0x60, d, 0);
		} else {
			reply(0x80, d, 0x06020000);
		}
	} else {
		reply(0x80, d, 0x08000000);
	}
	fflush(stdout);
}

static void le16(uint8_t *p, int v)
{
	p[0] = v & 0xff;
	p[1] = (v >> 8) & 0xff;
}

static void isa(uint32_t id, int32_t v)
{
	uint8_t d[8] = { 0, 0, v & 0xff, (v >> 8) & 0xff, (v >> 16) & 0xff, (v >> 24) & 0xff, 0, 0 };

	can_send(fd, id, d, 8);
}

static void broadcast(int tick)
{
	uint8_t d[8];
	double udc = val("udc") + 0.2 * sin(tick / 7.0), idc = val("idc");
	double vmin = val("BMS_Vmin"), vmax = val("BMS_Vmax");
	int opmode = (int)val("opmode"), soc = (int)val("SOC");

	set_val("udc", udc);
	memset(d, 0, 8);	/* 0x351 limits */
	le16(d, 96 * 4.15 * 10);
	le16(d + 2, opmode == 4 ? 320 : 0);
	le16(d + 4, 3000);
	le16(d + 6, 96 * 3.2 * 10);
	can_send(fd, 0x351, d, 8);
	memset(d, 0, 8);	/* 0x355 SOC, SOH, SOC*10, BMS status */
	le16(d, soc);
	le16(d + 2, 97);
	le16(d + 4, soc * 10);
	le16(d + 6, opmode == 4 ? 3 : opmode == 1 ? 2 : 1);
	can_send(fd, 0x355, d, 8);
	memset(d, 0, 8);	/* 0x356 pack V, I, avg T, avg cell mV */
	le16(d, (int)lround(udc * 100));
	le16(d + 2, (int)lround(idc * 10));
	le16(d + 4, (int)lround((val("BMS_Tmin") + val("BMS_Tmax")) / 2 * 10));
	le16(d + 6, (int)lround((vmin + vmax) / 2 * 1000));
	can_send(fd, 0x356, d, 8);
	memset(d, 0, 8);	/* 0x35A no alarms */
	can_send(fd, 0x35A, d, 8);
	memset(d, 0, 8);
	le16(d, 8);	/* 0x372 modules */
	can_send(fd, 0x372, d, 8);
	le16(d, (int)lround(vmin * 1000));	/* 0x373 */
	le16(d + 2, (int)lround(vmax * 1000));
	le16(d + 4, (int)val("BMS_Tmin") + 273);
	le16(d + 6, (int)val("BMS_Tmax") + 273);
	can_send(fd, 0x373, d, 8);
	le16(d, 37);	/* 0x379, DLC 4 as the real BMS sends it */
	le16(d + 2, 8);
	can_send(fd, 0x379, d, 4);
	memset(d, 0, 8);	/* 0x3A1 VCU state */
	d[0] = opmode;
	d[1] = (int)val("chgtyp");
	can_send(fd, 0x3A1, d, 8);
	isa(0x521, (int32_t)lround(idc * 1000));
	isa(0x522, (int32_t)lround(udc * 1000));
	isa(0x525, 215);
	isa(0x526, (int32_t)lround(udc * idc));
	memset(d, 0, 8);	/* 0x398 heater: ready, inlet/outlet temp, HV present when running */
	d[0] = 1;
	d[3] = (int)val("tmpheater") + 40;
	d[4] = (int)val("tmpheater") + 41;
	d[6] = opmode == 1 ? 0x00 : 0x09;
	can_send(fd, 0x398, d, 8);
	if (tick % 5 == 0)	/* two cell modules, every 500 ms */
		for (int m = 0; m < 2; m++) {
			for (int k = 0; k < 2; k++) {	/* cells 1-6 */
				for (int c = 0; c < 3; c++)
					le16(d + 2 * c, (int)lround((vmin + (vmax - vmin) * ((m * 6 + k * 3 + c) % 7) / 6.0) * 1000));
				d[6] = d[7] = 0;
				can_send(fd, 0x120 + k * 0x10 + m, d, 8);
			}
			memset(d, 0, 8);
			d[0] = (int)val("BMS_Tmin") + 40;
			d[1] = (int)val("BMS_Tmax") + 40;
			d[2] = d[3] = (int)val("BMS_Tmin") + 41;
			can_send(fd, 0x180 + m, d, 8);
		}
}

int main(int argc, char **argv)
{
	const char *iface = getenv("ZCAN_IF") ? getenv("ZCAN_IF") : "vcan0";
	int quiet = 0, opt, tick = 0;
	int64_t next;
	FILE *f;
	long n;
	char *text;

	while ((opt = getopt(argc, argv, "i:n:q")) != -1)
		if (opt == 'i')
			iface = optarg;
		else if (opt == 'n')
			node = atoi(optarg);
		else if (opt == 'q')
			quiet = 1;
		else
			goto usage;
	if (optind != argc - 1)
		goto usage;
	if (!(f = fopen(argv[optind], "rb"))) {
		perror(argv[optind]);
		return 1;
	}
	fseek(f, 0, SEEK_END);
	n = ftell(f);
	rewind(f);
	text = malloc(n + 1);
	text[fread(text, 1, n, f)] = 0;
	fclose(f);
	if (!(db = cJSON_Parse(text))) {
		fprintf(stderr, "%s: not valid JSON\n", argv[optind]);
		return 1;
	}
	free(text);
	if ((fd = can_open(iface)) < 0)
		return 1;
	{
		uint32_t id = 0x600 + node;
		can_filter(fd, &id, 1);
	}
	signal(SIGINT, on_sig);
	signal(SIGTERM, on_sig);
	printf("zcan-sim: node %d on %s, %d entries, checksum %08x%s\n", node, iface, cJSON_GetArraySize(db), checksum(),
	       quiet ? ", SDO only" : "");
	fflush(stdout);
	next = now_ms();
	while (!stop) {
		struct can_frame fr;
		int left = (int)(next - now_ms());
		if (left <= 0) {
			if (!quiet)
				broadcast(tick++);
			next += 100;
			continue;
		}
		if (can_recv(fd, &fr, left) == 1 && fr.can_dlc == 8)
			handle_sdo(fr.data);
	}
	cJSON_Delete(db);
	return 0;
usage:
	fprintf(stderr, "usage: zcan-sim [-i IFACE] [-n NODE] [-q] DB.json\n");
	return 2;
}
