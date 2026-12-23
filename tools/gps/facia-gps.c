/*
 * facia-gps: owns the GPS receiver and publishes what it says, for everything else on the unit.
 *
 *   facia-gps [-p TTY] [-b BAUD] [-o /tmp/facia-gps.state]
 *
 * Finds the receiver itself: every few seconds, while it has none, it listens on each USB serial
 * port (/dev/ttyUSB*, /dev/ttyACM*) that no other program has open, at 9600 baud then 4800, 38400
 * and 115200, and takes the first that sends NMEA sentences with good checksums. -p fixes the port
 * (and -b the speed). If the receiver goes away (unplugged), it starts looking again. It only
 * listens: nothing is ever written to a port.
 *
 * Publishes /tmp/facia-gps.state, rewritten (atomically) at each fix report, about once a second,
 * as key=value lines:
 *   port=/dev/ttyUSB0      (empty: no receiver found)
 *   fix=0|2|3              (no fix, 2D, 3D)
 *   seq=N                  (counts reports: a reader can tell a new one from the same one)
 *   t=EPOCH.ms             (UTC time of the fix, from the receiver; 0 without a fix)
 *   lat= lon=              (degrees, + north / east)
 *   alt=m  kmh=  course=   (course in degrees true; empty when not moving)
 *   used=N view=N hdop=    (satellites used in the fix, satellites in view, dilution)
 *   acc=m                  (rough horizontal accuracy: hdop x 5 m)
 * Without a receiver the file holds port= and fix=0, so readers can tell "no GPS" from "no fix".
 *
 * Sets the system clock from the first fix while it is unset (before 2024): the board has no
 * battery-backed clock.
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <stddef.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

static const char *out_path = "/tmp/facia-gps.state";

static void say(const char *fmt, ...)
{
	char ts[16];
	time_t t = time(NULL);
	struct tm tm;
	va_list ap;
	localtime_r(&t, &tm);
	strftime(ts, sizeof(ts), "%H:%M:%S", &tm);
	fprintf(stderr, "%s facia-gps: ", ts);
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
}

/* ---------- NMEA ---------- */

static int nmea_ok(const char *s)
{
	unsigned char sum = 0;
	const char *p;
	if (*s != '$')
		return 0;
	for (p = s + 1; *p && *p != '*'; p++)
		sum ^= (unsigned char)*p;
	if (*p != '*')
		return 0;
	return strtoul(p + 1, NULL, 16) == sum && strlen(p + 1) >= 2;
}

/* Split on commas in place, keeping empty fields; the checksum is cut off first. */
static int fields(char *s, char **f, int max)
{
	int n = 0;
	char *star = strchr(s, '*');
	if (star)
		*star = 0;
	f[n++] = s;
	while (*s && n < max) {
		if (*s == ',') {
			*s = 0;
			f[n++] = s + 1;
		}
		s++;
	}
	return n;
}

static double nmea_deg(const char *v, const char *hemi)
{
	double x = atof(v);
	int deg = (int)(x / 100);
	double d = deg + (x - deg * 100) / 60;
	return (*hemi == 'S' || *hemi == 'W') ? -d : d;
}

static struct gps {
	char port[64];
	int fix;			/* 0, 2, 3 */
	unsigned long seq;
	double t, lat, lon, alt, kmh, course, hdop;
	int have_course, have_alt, used;
	int view_gp, view_other;	/* satellites in view: GPS, and the rest (BeiDou, GLONASS...) */
	int rmc_valid;
} g;

static void publish(void)
{
	char tmp[PATH_MAX];
	FILE *f;
	snprintf(tmp, sizeof(tmp), "%s.new", out_path);
	f = fopen(tmp, "w");
	if (!f)
		return;
	fprintf(f, "port=%s\nfix=%d\nseq=%lu\nt=%.3f\n", g.port, g.fix, g.seq, g.fix ? g.t : 0.0);
	if (g.fix) {
		fprintf(f, "lat=%.7f\nlon=%.7f\n", g.lat, g.lon);
		if (g.have_alt)
			fprintf(f, "alt=%.1f\n", g.alt);
		else
			fprintf(f, "alt=\n");
		fprintf(f, "kmh=%.2f\n", g.kmh);
		if (g.have_course)
			fprintf(f, "course=%.1f\n", g.course);
		else
			fprintf(f, "course=\n");
		fprintf(f, "acc=%.0f\n", g.hdop > 0 ? g.hdop * 5 : 50);
	}
	fprintf(f, "used=%d\nview=%d\nhdop=%.2f\n", g.used, g.view_gp + g.view_other, g.hdop);
	fclose(f);
	rename(tmp, out_path);
}

static void clock_from(double t)
{
	struct timeval tv;
	if (time(NULL) >= 1704067200 || t < 1704067200)	/* clock set already, or a bad date */
		return;
	tv.tv_sec = (time_t)t;
	tv.tv_usec = (suseconds_t)((t - tv.tv_sec) * 1e6);
	if (settimeofday(&tv, NULL) == 0)
		say("clock set from GPS");
	else
		say("couldn't set the clock: %s", strerror(errno));
}

/* hhmmss.ss + ddmmyy -> epoch seconds (UTC) */
static double nmea_time(const char *hms, const char *dmy)
{
	struct tm tm = { 0 };
	if (strlen(hms) < 6 || strlen(dmy) != 6)
		return 0;
	tm.tm_hour = (hms[0] - '0') * 10 + hms[1] - '0';
	tm.tm_min = (hms[2] - '0') * 10 + hms[3] - '0';
	tm.tm_sec = (hms[4] - '0') * 10 + hms[5] - '0';
	tm.tm_mday = (dmy[0] - '0') * 10 + dmy[1] - '0';
	tm.tm_mon = (dmy[2] - '0') * 10 + dmy[3] - '0' - 1;
	tm.tm_year = 100 + (dmy[4] - '0') * 10 + dmy[5] - '0';
	return (double)timegm(&tm) + (hms[6] == '.' ? atof(hms + 6) : 0);
}

/*
 * One sentence. RMC is the report that ends each second's group, so it publishes; GGA gives the
 * fix quality, satellites used and altitude, GSA 2D/3D, GSV satellites in view. Talkers GP, GN
 * (combined), BD/GB, GL, GA are all taken.
 */
static void sentence(char *s)
{
	char *f[24];
	int n;
	const char *type;
	if (strlen(s) < 7 || s[0] != '$')
		return;
	type = s + 3;
	n = fields(s, f, 24);
	if (!strncmp(type, "RMC", 3) && n >= 10) {
		g.rmc_valid = f[2][0] == 'A';
		if (g.rmc_valid) {
			g.lat = nmea_deg(f[3], f[4]);
			g.lon = nmea_deg(f[5], f[6]);
			g.kmh = atof(f[7]) * 1.852;
			g.have_course = f[8][0] != 0;
			g.course = atof(f[8]);
			g.t = nmea_time(f[1], f[9]);
			if (!g.fix)
				g.fix = 2;	/* GGA/GSA may not have said yet */
			clock_from(g.t);
		} else {
			g.fix = 0;
		}
		g.seq++;
		publish();
	} else if (!strncmp(type, "GGA", 3) && n >= 10) {
		int q = atoi(f[6]);
		g.used = atoi(f[7]);
		g.hdop = atof(f[8]);
		g.have_alt = f[9][0] != 0;
		g.alt = atof(f[9]);
		if (q == 0)
			g.fix = 0;
		else if (g.fix == 0)
			g.fix = 2;
	} else if (!strncmp(type, "GSA", 3) && n >= 3) {
		int m = atoi(f[2]);
		if (m >= 2 && g.fix)
			g.fix = m;
	} else if (!strncmp(type, "GSV", 3) && n >= 4) {
		/* sentence 1 of a group carries the total in view for that system */
		if (atoi(f[2]) == 1) {
			if (s[1] == 'G' && s[2] == 'P')
				g.view_gp = atoi(f[3]);
			else
				g.view_other = atoi(f[3]);
		}
	}
}

/* ---------- ports ---------- */

static speed_t bconst(int baud)
{
	switch (baud) {
	case 4800: return B4800;
	case 9600: return B9600;
	case 19200: return B19200;
	case 38400: return B38400;
	case 57600: return B57600;
	case 115200: return B115200;
	}
	return B9600;
}

static int port_open(const char *tty, int baud)
{
	struct termios t;
	int fd = open(tty, O_RDONLY | O_NOCTTY | O_NONBLOCK);
	if (fd < 0)
		return -1;
	if (tcgetattr(fd, &t) == 0) {
		cfmakeraw(&t);
		cfsetispeed(&t, bconst(baud));
		cfsetospeed(&t, bconst(baud));
		t.c_cflag |= CLOCAL | CREAD;
		tcsetattr(fd, TCSANOW, &t);
	}
	tcflush(fd, TCIFLUSH);
	return fd;
}

/* Read lines for up to ms; returns how many good NMEA sentences arrived (and handles them if live). */
static char line[256];
static int line_len;

static int pump(int fd, int ms, int live)
{
	char buf[512];
	int good = 0;
	struct pollfd p = { fd, POLLIN, 0 };
	struct timespec t0, t1;
	clock_gettime(CLOCK_MONOTONIC, &t0);
	for (;;) {
		int left;
		clock_gettime(CLOCK_MONOTONIC, &t1);
		left = ms - (int)((t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000);
		if (left <= 0)
			return good;
		int r = poll(&p, 1, left);
		if (r < 0 && errno == EINTR)
			continue;
		if (r <= 0)
			return good;
		if (p.revents & (POLLERR | POLLHUP | POLLNVAL))
			return -1;
		ssize_t k = read(fd, buf, sizeof(buf));
		if (k < 0 && (errno == EAGAIN || errno == EINTR))
			continue;
		if (k <= 0)
			return -1;	/* unplugged */
		for (ssize_t i = 0; i < k; i++) {
			char c = buf[i];
			if (c == '\r')
				continue;
			if (c == '$')
				line_len = 0;
			if (c != '\n') {
				if (line_len < (int)sizeof(line) - 1)
					line[line_len++] = c;
				continue;
			}
			line[line_len] = 0;
			line_len = 0;
			if (!nmea_ok(line))
				continue;
			good++;
			if (live)
				sentence(line);
		}
		if (!live && good >= 3)
			return good;
	}
}

/* Is any other process holding this device open? (Leave the CAN adapter and the like alone.) */
static int in_use(const char *dev)
{
	struct stat ds, fs;
	DIR *proc, *fdd;
	struct dirent *p, *e;
	char path[PATH_MAX];
	int used = 0;
	pid_t me = getpid();
	if (stat(dev, &ds) < 0)
		return 1;
	proc = opendir("/proc");
	if (!proc)
		return 0;
	while (!used && (p = readdir(proc))) {
		if (p->d_name[0] < '0' || p->d_name[0] > '9' || atoi(p->d_name) == me)
			continue;
		snprintf(path, sizeof(path), "/proc/%s/fd", p->d_name);
		fdd = opendir(path);
		if (!fdd)
			continue;
		while ((e = readdir(fdd))) {
			char fp[PATH_MAX];
			snprintf(fp, sizeof(fp), "%.200s/%.40s", path, e->d_name);
			if (stat(fp, &fs) == 0 && S_ISCHR(fs.st_mode) && fs.st_rdev == ds.st_rdev) {
				used = 1;
				break;
			}
		}
		closedir(fdd);
	}
	closedir(proc);
	return used;
}

static const int bauds[] = { 9600, 4800, 38400, 115200 };

/*
 * Ports found not to be a GPS are remembered, so they aren't opened again every few seconds. The
 * device node's creation time identifies it: an unplugged and replugged device is tried afresh.
 */
static struct seen {
	char name[32];
	struct timespec made;
} rejected[16];

static int was_rejected(const char *name, const struct stat *st)
{
	for (unsigned i = 0; i < sizeof(rejected) / sizeof(rejected[0]); i++)
		if (!strcmp(rejected[i].name, name) && rejected[i].made.tv_sec == st->st_ctim.tv_sec &&
		    rejected[i].made.tv_nsec == st->st_ctim.tv_nsec)
			return 1;
	return 0;
}

static void reject(const char *name, const struct stat *st)
{
	static unsigned next;
	struct seen *r = &rejected[next++ % (sizeof(rejected) / sizeof(rejected[0]))];
	snprintf(r->name, sizeof(r->name), "%.31s", name);
	r->made = st->st_ctim;
	say("%s: not a GPS (no NMEA at any speed); leaving it alone", name);
}

/* Look for a receiver; on success fills g.port and returns the open fd. */
static int find(const char *fixed, int fixed_baud)
{
	DIR *d;
	struct dirent *e;
	char dev[64];
	if (fixed) {
		int fd = port_open(fixed, fixed_baud ? fixed_baud : 9600);
		if (fd < 0)
			return -1;
		if (fixed_baud || pump(fd, 2500, 0) > 0) {
			snprintf(g.port, sizeof(g.port), "%s", fixed);
			return fd;
		}
		close(fd);
		for (unsigned b = 1; b < sizeof(bauds) / sizeof(bauds[0]); b++) {
			fd = port_open(fixed, bauds[b]);
			if (fd >= 0 && pump(fd, 2500, 0) > 0) {
				snprintf(g.port, sizeof(g.port), "%s", fixed);
				say("%s at %d baud", fixed, bauds[b]);
				return fd;
			}
			if (fd >= 0)
				close(fd);
		}
		return -1;
	}
	d = opendir("/dev");
	if (!d)
		return -1;
	while ((e = readdir(d))) {
		if (strncmp(e->d_name, "ttyUSB", 6) && strncmp(e->d_name, "ttyACM", 6))
			continue;
		struct stat st;
		int r = -1;
		snprintf(dev, sizeof(dev), "/dev/%.50s", e->d_name);
		if (stat(dev, &st) < 0 || was_rejected(e->d_name, &st) || in_use(dev))
			continue;
		for (unsigned b = 0; b < sizeof(bauds) / sizeof(bauds[0]); b++) {
			int fd = port_open(dev, bauds[b]);
			if (fd < 0)
				break;
			r = pump(fd, b == 0 ? 2500 : 1500, 0);
			if (r > 0) {
				closedir(d);
				snprintf(g.port, sizeof(g.port), "%s", dev);
				say("receiver on %s at %d baud", dev, bauds[b]);
				return fd;
			}
			close(fd);
			if (r < 0)
				break;
		}
		if (r == 0)
			reject(e->d_name, &st);
	}
	closedir(d);
	return -1;
}

int main(int argc, char **argv)
{
	const char *fixed = NULL;
	int fixed_baud = 0, c, fd;
	time_t last_report = 0;

	while ((c = getopt(argc, argv, "p:b:o:")) != -1) {
		switch (c) {
		case 'p': fixed = optarg; break;
		case 'b': fixed_baud = atoi(optarg); break;
		case 'o': out_path = optarg; break;
		default:
			fprintf(stderr, "usage: facia-gps [-p TTY] [-b BAUD] [-o STATE]\n");
			return 2;
		}
	}
	setvbuf(stderr, NULL, _IOLBF, 0);
	publish();	/* "no receiver" until one is found */
	say("looking for a GPS receiver%s%s", fixed ? " on " : "", fixed ? fixed : "");
	for (;;) {
		fd = find(fixed, fixed_baud);
		if (fd < 0) {
			sleep(5);
			continue;
		}
		memset(&g.fix, 0, sizeof(g) - offsetof(struct gps, fix));
		line_len = 0;
		int had_fix = 0;
		for (;;) {
			if (pump(fd, 3000, 1) < 0) {
				say("%s went away", g.port);
				break;
			}
			if (g.fix && !had_fix)
				say("fix (%dD, %d satellites)", g.fix, g.used);
			else if (!g.fix && had_fix)
				say("lost the fix");
			had_fix = g.fix != 0;
			if (time(NULL) - last_report >= 600) {	/* a line every 10 minutes in the log */
				last_report = time(NULL);
				say("%s: fix %d, %d used, %d in view", g.port, g.fix, g.used, g.view_gp + g.view_other);
			}
		}
		close(fd);
		memset(&g, 0, sizeof(g));
		publish();
	}
}
