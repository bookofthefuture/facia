/*
 * zcan: CAN tools for the gt-display (ZombieVerter / openinverter parameters, bus dump with DBC decoding).
 *
 *   zcan [-i IFACE] [-n NODE] COMMAND [ARGS]
 *
 *   dump [-d FILE.dbc]... [-c] [-r] [ID...]   print frames, decoded with the DBC files; -c also decodes BMW PHEV cell
 *                                             module frames (0x100-0x18F); -r raw only; IDs (hex) filter
 *   scan                                      find openinverter nodes (SDO 0x5000.3 on nodes 1-127)
 *   info                                      serial number, parameter DB checksum, number of entries
 *   list [-a] [-v] [CATEGORY]                 parameters with live values (-v: live values instead; -a: both)
 *   get NAME...                               read by name (names and IDs come from the device's own database)
 *   set NAME VALUE                            write (VALUE may be an enum label such as Run); not saved until `save`
 *   save                                      save parameters to the device's flash
 *   watch [-t MS] NAME...                     poll values
 *   errors                                    the device's error log
 *   json                                      print the device's parameter database (JSON)
 *   send ID#HEXDATA                           send one frame, e.g. 3A1#0100 (cansend syntax; 8 hex digits = extended)
 *   refresh                                   download the database again even if cached
 *
 * Defaults: IFACE = $ZCAN_IF or can0, NODE = $ZCAN_NODE or 3 (ZombieVerter). The parameter database is cached in
 * $ZCAN_CACHE (default ~/.cache/zcan) by node and checksum, so a firmware with a different parameter set is
 * downloaded again automatically. See docs/can/README.md.
 */
#include "can.h"
#include "dbc.h"
#include "oiclient.h"
#include "paramdb.h"
#include "sdo.h"

#include <getopt.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

static const char *iface;
static int node = 3;
static int fd = -1;
static volatile sig_atomic_t stop;

static void on_sigint(int s)
{
	(void)s;
	stop = 1;
}

static void usage(void)
{
	fprintf(stderr,
		"usage: zcan [-i IFACE] [-n NODE] COMMAND [ARGS]\n"
		"  dump [-d FILE.dbc]... [-c] [-r] [ID...]\n"
		"  scan | info | json | refresh | save | errors\n"
		"  list [-a] [-v] [CATEGORY]\n"
		"  get NAME... | set NAME VALUE | watch [-t MS] NAME...\n"
		"  send ID#HEXDATA\n"
		"IFACE default $ZCAN_IF or can0; NODE default $ZCAN_NODE or 3 (ZombieVerter)\n");
	exit(2);
}

static int open_bus(void)
{
	if (fd < 0)
		fd = can_open(iface);
	if (fd < 0)
		exit(1);
	return fd;
}

static void sdo_only(void)
{
	uint32_t id = 0x580 + node;

	can_filter(open_bus(), &id, 1);
}

static void sdo_fail(const char *what, int r, uint32_t abort_code)
{
	if (r == SDO_TIMEOUT)
		fprintf(stderr, "%s: no reply from node %d on %s\n", what, node, iface);
	else if (r == SDO_ABORTED)
		fprintf(stderr, "%s: %s (0x%08x)\n", what, sdo_abort_str(abort_code), abort_code);
	else
		fprintf(stderr, "%s: protocol error\n", what);
}

/* ---------- parameter database ---------- */

static void progress(size_t n)
{
	if (isatty(2) && n % 700 < 7)
		fprintf(stderr, "\rdownloading parameter database: %zu bytes", n);
}

static int load_db(struct oi_db *db, int force, char **json_out)
{
	char err[160];
	int downloaded;
	int64_t t0 = now_ms();

	sdo_only();
	if (oi_load_db(fd, node, force, db, json_out, progress, &downloaded, err, sizeof(err))) {
		fprintf(stderr, "%s%s on %s\n", isatty(2) ? "\r" : "", err, iface);
		return -1;
	}
	if (downloaded && isatty(2))
		fprintf(stderr, "\rdownloaded parameter database in %.1f s\n", (now_ms() - t0) / 1000.0);
	return 0;
}

static struct oi_param *need(struct oi_db *db, const char *name)
{
	struct oi_param *p = oi_db_find(db, name);

	if (!p) {
		fprintf(stderr, "%s: no such parameter or value on node %d\n", name, node);
		exit(1);
	}
	return p;
}

static void print_value(const struct oi_param *p, double v)
{
	char buf[256];
	const char *lab = p->nenums ? oi_enum_label(p, (int)lround(v), buf, sizeof(buf)) : NULL;

	if (lab)
		printf("%s (%g)", lab, v);
	else
		printf("%g%s%s", v, p->unit[0] ? " " : "", p->nenums ? "" : p->unit);
}

static int read_live(const struct oi_param *p, double *v)
{
	uint32_t ab = 0;
	int r = oi_get(fd, node, p->id, v, &ab);

	if (r)
		sdo_fail(p->name, r, ab);
	return r;
}

static int cmd_list(int argc, char **argv)
{
	struct oi_db db;
	int want_vals = 0, want_params = 1, opt;
	const char *cat;

	optind = 1;
	while ((opt = getopt(argc, argv, "av")) != -1)
		if (opt == 'a')
			want_vals = 1;
		else if (opt == 'v') {
			want_vals = 1;
			want_params = 0;
		} else
			usage();
	cat = optind < argc ? argv[optind] : NULL;
	if (load_db(&db, 0, NULL))
		return 1;
	for (int pass = 0; pass < 2; pass++) {
		const char *last = NULL;
		if ((pass == 0 && !want_params) || (pass == 1 && !want_vals))
			continue;
		for (int i = 0; i < db.n && !stop; i++) {
			struct oi_param *p = &db.p[i];
			const char *c = p->category ? p->category : "Values";
			double v;
			if (p->isparam != (pass == 0) || (cat && strcasecmp(cat, c)))
				continue;
			if (!last || strcmp(last, c))
				printf("%s[%s]\n", last ? "\n" : "", c);
			last = c;
			printf("  %-16s ", p->name);
			if (read_live(p, &v) == 0)
				print_value(p, v);
			else
				printf("?");
			if (p->isparam)
				printf("   [%g..%g, default %g]", p->min, p->max, p->def);
			printf("   id %d\n", p->id);
		}
	}
	oi_db_free(&db);
	return 0;
}

static int cmd_get(int argc, char **argv)
{
	struct oi_db db;
	int rc = 0;

	if (argc < 2)
		usage();
	if (load_db(&db, 0, NULL))
		return 1;
	for (int i = 1; i < argc; i++) {
		struct oi_param *p = need(&db, argv[i]);
		double v;
		if (read_live(p, &v)) {
			rc = 1;
			continue;
		}
		printf("%s = ", p->name);
		print_value(p, v);
		printf("\n");
	}
	oi_db_free(&db);
	return rc;
}

static int cmd_set(int argc, char **argv)
{
	struct oi_db db;
	struct oi_param *p;
	double v, back;
	uint32_t ab = 0;
	int r;

	if (argc != 3)
		usage();
	if (load_db(&db, 0, NULL))
		return 1;
	p = need(&db, argv[1]);
	if (!p->isparam)
		fprintf(stderr, "note: %s is a live value, not a parameter; the device may overwrite it\n", p->name);
	if (oi_parse_value(p, argv[2], &v)) {
		fprintf(stderr, "%s: '%s' is not a number%s\n", p->name, argv[2], p->nenums ? " or one of its options" : "");
		if (p->nenums)
			fprintf(stderr, "options: %s\n", p->unit);
		return 1;
	}
	if (p->isparam && (v < p->min || v > p->max)) {
		fprintf(stderr, "%s: %g is outside %g..%g\n", p->name, v, p->min, p->max);
		return 1;
	}
	if ((r = oi_set(fd, node, p->id, v, &ab))) {
		sdo_fail(p->name, r, ab);
		return 1;
	}
	if (read_live(p, &back) == 0) {
		printf("%s = ", p->name);
		print_value(p, back);
		printf("%s\n", p->isparam ? "   (not saved: run `zcan save` to keep it)" : "");
		if (fabs(back - v) > 1e-6)
			printf("note: %g is not exactly representable (steps of 1/32); the device holds %g\n", v, back);
	}
	oi_db_free(&db);
	return 0;
}

static int cmd_save(void)
{
	uint32_t ab = 0;
	int r;

	sdo_only();
	if ((r = sdo_write(fd, node, SDO_IDX_COMMANDS, 0, 0, &ab, 2000))) {
		sdo_fail("save", r, ab);
		return 1;
	}
	printf("saved parameters to flash on node %d\n", node);
	return 0;
}

static int cmd_watch(int argc, char **argv)
{
	struct oi_db db;
	struct oi_param *ps[32];
	int n = 0, period = 500, opt;

	optind = 1;
	while ((opt = getopt(argc, argv, "t:")) != -1)
		if (opt == 't')
			period = atoi(optarg);
		else
			usage();
	if (optind >= argc)
		usage();
	if (load_db(&db, 0, NULL))
		return 1;
	for (int i = optind; i < argc && n < 32; i++)
		ps[n++] = need(&db, argv[i]);
	while (!stop) {
		int64_t t = now_ms();
		for (int i = 0; i < n; i++) {
			double v;
			printf("%s%s=", i ? "  " : "", ps[i]->name);
			if (read_live(ps[i], &v) == 0)
				print_value(ps[i], v);
			else
				printf("?");
		}
		printf("\n");
		fflush(stdout);
		while (!stop && now_ms() - t < period)
			usleep(10000);
	}
	oi_db_free(&db);
	return 0;
}

static int cmd_info(void)
{
	struct oi_db db;
	uint32_t w[4], ab = 0;
	int nparams = 0;

	sdo_only();
	for (int i = 0; i < 4; i++) {
		int r = sdo_read(fd, node, SDO_IDX_SERIAL, i, &w[i], &ab, 500);
		if (r) {
			sdo_fail("read serial", r, ab);
			return 1;
		}
	}
	printf("node %d on %s\nserial   %08x:%08x:%08x\nchecksum %08x (parameter set)\n", node, iface, w[0], w[1], w[2], w[3]);
	if (load_db(&db, 0, NULL))
		return 1;
	for (int i = 0; i < db.n; i++)
		nparams += db.p[i].isparam;
	printf("database %d parameters, %d values (cached in %s)\n", nparams, db.n - nparams, oi_cache_dir());
	{
		struct oi_param *v = oi_db_find(&db, "version");
		double ver;
		if (v && read_live(v, &ver) == 0)
			printf("version  %g\n", ver);
	}
	oi_db_free(&db);
	return 0;
}

static int cmd_scan(void)
{
	int found = 0;

	open_bus();
	can_filter(fd, NULL, 0);
	for (int n = 1; n < 128 && !stop; n++) {
		uint32_t v, ab;
		uint32_t id = 0x580 + n;
		can_filter(fd, &id, 1);
		if (sdo_read(fd, n, SDO_IDX_SERIAL, 3, &v, &ab, 40) == SDO_OK) {
			printf("node %3d: openinverter device, parameter checksum %08x%s\n", n, v, n == 3 ? " (ZombieVerter default)" : "");
			found++;
		}
	}
	if (!found)
		printf("no openinverter nodes answered on %s\n", iface);
	return found ? 0 : 1;
}

static int cmd_errors(void)
{
	struct oi_db db;
	struct oi_param *lasterr;
	int any = 0;

	if (load_db(&db, 0, NULL))
		return 1;
	lasterr = oi_db_find(&db, "lasterr");
	for (int i = 0; i < 16; i++) {
		uint32_t num, t, ab = 0;
		char buf[256];
		const char *lab;
		if (sdo_read(fd, node, SDO_IDX_ERROR_NUM, i, &num, &ab, 500) || num == 0)
			break;
		sdo_read(fd, node, SDO_IDX_ERROR_TIME, i, &t, &ab, 500);
		lab = lasterr ? oi_enum_label(lasterr, num, buf, sizeof(buf)) : NULL;
		printf("%2d: t=%u  %s (%u)\n", i, t, lab ? lab : "error", num);
		any = 1;
	}
	if (!any)
		printf("error log empty\n");
	oi_db_free(&db);
	return 0;
}

static int cmd_json(int force)
{
	struct oi_db db;
	char *json;

	if (load_db(&db, force, &json))
		return 1;
	if (!force)
		fputs(json, stdout);
	else
		printf("node %d: %d entries cached in %s\n", node, db.n, oi_cache_dir());
	free(json);
	oi_db_free(&db);
	return 0;
}

static int cmd_send(int argc, char **argv)
{
	char *hash, *p;
	uint8_t d[8];
	int n = 0;
	uint32_t id;

	if (argc != 2 || !(hash = strchr(argv[1], '#')))
		usage();
	id = strtoul(argv[1], NULL, 16);
	if (hash - argv[1] == 8)
		id |= CAN_EFF_FLAG;
	for (p = hash + 1; p[0] && p[1] && n < 8; p += 2) {
		char h[3] = { p[0], p[1], 0 };
		if (*p == '.')
			p--;	/* allow 11.22.33 */
		else
			d[n++] = strtoul(h, NULL, 16);
	}
	if (*p) {
		fprintf(stderr, "send: bad data '%s'\n", hash + 1);
		return 1;
	}
	open_bus();
	return can_send(fd, id, d, n) ? 1 : 0;
}

/* ---------- bus dump ---------- */

static void decode_cells(const struct can_frame *f)
{
	uint32_t id = f->can_id & CAN_SFF_MASK;
	int module = (id & 0xf) + 1, kind = id & 0xf0;

	if (id >= 0x180 && id <= 0x18f) {
		printf("  CSC module %d temperatures:", module);
		for (int i = 0; i < 4 && i < f->can_dlc; i++)
			printf(" %d", f->data[i] - 40);
		printf(" degC\n");
	} else if (kind == 0x00) {
		printf("  CSC module %d status: error 0x%08x balancing 0x%04x\n", module,
		       f->data[0] | f->data[1] << 8 | f->data[2] << 16 | (uint32_t)f->data[3] << 24,
		       f->data[4] | f->data[5] << 8);
	} else if (kind >= 0x20 && kind <= 0x70) {
		int first = (kind - 0x20) / 0x10 * 3 + 1;
		printf("  CSC module %d cells %d-%d:", module, first, first + 2);
		for (int i = 0; i < 3; i++)
			printf(" %d", f->data[2 * i] | (f->data[2 * i + 1] & 0x3f) << 8);
		printf(" mV\n");
	}
}

static int cmd_dump(int argc, char **argv)
{
	struct dbc db = { 0 };
	uint32_t ids[64];
	int nids = 0, raw = 0, cells = 0, opt;
	struct can_frame f;
	int64_t t0 = now_ms();

	optind = 1;
	while ((opt = getopt(argc, argv, "d:rc")) != -1)
		if (opt == 'd') {
			if (dbc_load(&db, optarg) < 0)
				return 1;
		} else if (opt == 'r')
			raw = 1;
		else if (opt == 'c')
			cells = 1;
		else
			usage();
	for (int i = optind; i < argc && nids < 64; i++) {	/* > 0x7FF or 8 digits: extended (29-bit) */
		ids[nids] = strtoul(argv[i], NULL, 16);
		if (ids[nids] > CAN_SFF_MASK || strlen(argv[i]) == 8)
			ids[nids] |= CAN_EFF_FLAG;
		nids++;
	}
	open_bus();
	can_filter(fd, ids, nids);
	setvbuf(stdout, NULL, _IOLBF, 0);
	while (!stop) {
		struct dbc_msg *m;
		uint32_t id;
		int r = can_recv(fd, &f, 200);
		if (r < 0)
			return 1;
		if (r == 0)
			continue;
		id = f.can_id & (f.can_id & CAN_EFF_FLAG ? CAN_EFF_MASK : CAN_SFF_MASK);
		printf("%8.3f  %*X  [%d] ", (now_ms() - t0) / 1000.0, f.can_id & CAN_EFF_FLAG ? 8 : 3, id, f.can_dlc);
		for (int i = 0; i < f.can_dlc; i++)
			printf(" %02X", f.data[i]);
		m = raw ? NULL : dbc_find(&db, f.can_id);
		printf("%*s%s\n", 3 * (8 - f.can_dlc) + 2, "", m ? m->name : "");
		if (m)
			for (int i = 0; i < m->nsigs; i++) {
				const struct dbc_sig *s = &m->sigs[i];
				int64_t rv;
				const char *lab;
				if (s->start + (s->little_endian ? s->len : 1) > f.can_dlc * 8)
					continue;
				rv = dbc_raw(s, f.data);
				lab = dbc_label(s, rv);
				printf("    %-24s %g%s%s%s%s%s\n", s->name, dbc_value(s, f.data),
				       s->unit && *s->unit ? " " : "", s->unit ? s->unit : "",
				       lab ? " (" : "", lab ? lab : "", lab ? ")" : "");
			}
		else if (cells && !raw && id >= 0x100 && id <= 0x18f && !(f.can_id & CAN_EFF_FLAG))
			decode_cells(&f);
	}
	dbc_free(&db);
	return 0;
}

int main(int argc, char **argv)
{
	const char *cmd;
	int opt;

	iface = getenv("ZCAN_IF") && *getenv("ZCAN_IF") ? getenv("ZCAN_IF") : "can0";
	if (getenv("ZCAN_NODE"))
		node = atoi(getenv("ZCAN_NODE"));
	while ((opt = getopt(argc, argv, "+i:n:h")) != -1)
		if (opt == 'i')
			iface = optarg;
		else if (opt == 'n')
			node = atoi(optarg);
		else
			usage();
	if (optind >= argc || node < 1 || node > 127)
		usage();
	signal(SIGINT, on_sigint);
	signal(SIGTERM, on_sigint);
	cmd = argv[optind];
	argc -= optind;
	argv += optind;
	if (!strcmp(cmd, "dump"))
		return cmd_dump(argc, argv);
	if (!strcmp(cmd, "scan"))
		return cmd_scan();
	if (!strcmp(cmd, "info"))
		return cmd_info();
	if (!strcmp(cmd, "list"))
		return cmd_list(argc, argv);
	if (!strcmp(cmd, "get"))
		return cmd_get(argc, argv);
	if (!strcmp(cmd, "set"))
		return cmd_set(argc, argv);
	if (!strcmp(cmd, "save"))
		return cmd_save();
	if (!strcmp(cmd, "watch"))
		return cmd_watch(argc, argv);
	if (!strcmp(cmd, "errors"))
		return cmd_errors();
	if (!strcmp(cmd, "json"))
		return cmd_json(0);
	if (!strcmp(cmd, "send"))
		return cmd_send(argc, argv);
	if (!strcmp(cmd, "refresh"))
		return cmd_json(1);
	usage();
	return 2;
}
