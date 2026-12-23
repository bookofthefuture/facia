/*
 * facia-cam: the dashcam recorder. Road camera (sunxi-vin, NV12 through the ISP) -> Cedar hardware
 * H.264 encoder -> MPEG-TS segments in a loop folder on the SD card (or SSD).
 *
 *   facia-cam [-d /dev/video0] [-w 1280] [-h 720] [-f 30] [-b 6000] [-o /mnt/sd/dashcam]
 *          [-s 60] [-k 1024] [-g /tmp/facia-gps.state] [-n]
 *
 *   -b kbit/s   bitrate (default 6000)
 *   -s seconds  segment length (default 60)
 *   -k MB       keep at least this much free space, deleting the oldest loop segments (default 1024)
 *   -g FILE     facia-gps's state file (default /tmp/facia-gps.state): while facia-gps has a receiver, each
 *               segment gets NAME.csv beside it, a row per fix (time, position, speed, course).
 *               facia-gps sets the clock. A /dev/... path (the old way, reading the port here) is
 *               ignored: facia-gps owns the port.
 *   -n          no auto exposure (the sensor keeps the driver's setting)
 *   -t G        accelerometer event threshold in g away from gravity (default 1.5; 0 = off)
 *
 * Folders: OUT/loop/ (oldest deleted first), OUT/locked/ (kept). Segments are named
 * NNNNNN-YYYYMMDD-HHMMSS.ts, NNNNNN counting up across restarts, so they sort in order even
 * before the clock has been set. MPEG-TS because a file cut off by a crash or power loss still
 * plays up to the cut.
 *
 * Accelerometer (SC7A20 or DA221 on i2c-0 at 0x19, read directly): 100 Hz, logged beside each
 * segment at 10 Hz as NAME.acc.csv (the largest jolt in each 100 ms), and a jolt over the threshold
 * is an event.
 *
 * Event lock: SIGUSR1 or a jolt moves the previous segment to locked/ at
 * once, and the current one when it closes (the next one too, if the event came in the last 15 s),
 * so the minute or two before an event is kept.
 *
 * Status for facia-dash: /tmp/facia-cam.state, "recording NAME" or "stopped REASON".
 * Thumbnail for facia-dash's Dashcam card: /tmp/facia-cam.thumb, 5 times a second, raw RGB565 (little-endian)
 * of THUMB_W x THUMB_H, written to a new file and renamed over the old one.
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/i2c-dev.h>
#include <linux/videodev2.h>
#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/time.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#include <cedarc/memoryAdapter.h>
#include <cedarc/sc_interface.h>
#include <cedarc/vencoder.h>

#define NBUF 6		/* V4L2 capture buffers: 200 ms at 30 fps of slack for a slow card */
#define NIN 4		/* encoder input buffers */

static int acc_fd = -1;	/* the accelerometer's i2c device, if there is one */

static void say(const char *fmt, ...)
{
	char ts[16];
	time_t t = time(NULL);
	struct tm tm;
	va_list ap;

	localtime_r(&t, &tm);
	strftime(ts, sizeof(ts), "%H:%M:%S", &tm);
	fprintf(stderr, "%s facia-cam: ", ts);
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
}

static int xioctl(int fd, unsigned long req, void *arg)
{
	int r;
	do
		r = ioctl(fd, req, arg);
	while (r < 0 && errno == EINTR);
	return r;
}

static int64_t mono_us(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

static void set_state(const char *fmt, ...)
{
	va_list ap;
	FILE *f = fopen("/tmp/facia-cam.state.new", "w");

	if (!f)
		return;
	va_start(ap, fmt);
	vfprintf(f, fmt, ap);
	va_end(ap);
	fputc('\n', f);
	fclose(f);
	rename("/tmp/facia-cam.state.new", "/tmp/facia-cam.state");
}

/* ---------- auto exposure (from tools/board/camtest.c, ISP mode) ---------- */

/* The p1 sensor on i2c-1 at 0x40 (the driver owns it: I2C_SLAVE_FORCE). Exposure in lines
 * (reg 0x01/0x02), 10 ms = 225 lines against 50 Hz flicker; gain reg 0x00. */
static int i2c_fd = -1;
static const int line10ms = 225, exp_max = 746;
static int exposure = 225, again = 16, last_luma = -1;

static void sensor_wr(int reg, int val)
{
	uint8_t b[2] = { reg, val };
	if (write(i2c_fd, b, 2) != 2) {
		/* a failed write only costs one AE step */
	}
}

static void set_exposure(int lines)
{
	sensor_wr(0x01, lines & 0xff);
	sensor_wr(0x02, (lines >> 8) & 0xff);
}

static int gain_reg(int g16)
{
	int e = 0;
	while (g16 >= 32 && e < 5) {
		g16 >>= 1;
		e++;
	}
	if (g16 > 31)
		g16 = 31;
	return e << 4 | (g16 - 16);
}

/* meas: mean luma; target: wanted luma; satpct: % of clipped samples. Through the ISP's gamma
 * the response is roughly squared, hence the double correction and the dead band. */
static void ae_step(int meas, int target, int satpct)
{
	long total = (long)exposure * again, want;

	if (meas < 1)
		meas = 1;
	if (meas * 100 > target * 92 && meas * 100 < target * 108 && satpct <= 5)
		return;
	want = total * target / meas;
	want = want * target / meas;
	if (satpct > 5)
		want = total * 2 / 3;
	if (want > total * 2)
		want = total * 2;
	if (want < total / 2)
		want = total / 2;
	int e = want / 16, g = 16;
	int emax = exp_max / line10ms * line10ms;
	if (e > emax) {
		e = emax;
		g = want / e;
	} else if (e >= line10ms) {
		e = e / line10ms * line10ms;
		g = want / e;
	}
	if (e < 4)
		e = 4;
	if (g < 16)
		g = 16;
	if (g > 512)
		g = 512;
	if (e != exposure) {
		exposure = e;
		set_exposure(exposure);
	}
	if (g != again) {
		again = g;
		sensor_wr(0x00, gain_reg(again));
	}
}

#include "ts.h"

/* ---------- segments ---------- */

static struct {
	char out[256], loop[300], locked[300];
	int seconds;
	long long keep_free;	/* bytes */
} cfg = { "/mnt/sd/dashcam", "", "", 60, 1024LL << 20 };

struct seg {
	struct ts ts;
	FILE *gps, *acc;
	char name[64];	/* without extension */
	int seq;
	int64_t start_us;
};

static int next_seq(void)
{
	const char *dirs[2] = { cfg.loop, cfg.locked };
	int max = 0;
	for (int i = 0; i < 2; i++) {
		DIR *d = opendir(dirs[i]);
		struct dirent *e;
		if (!d)
			continue;
		while ((e = readdir(d)))
			if (e->d_name[0] >= '0' && e->d_name[0] <= '9' && atoi(e->d_name) > max)
				max = atoi(e->d_name);
		closedir(d);
	}
	return max + 1;
}

static int name_cmp(const void *a, const void *b)
{
	return strcmp(*(char *const *)a, *(char *const *)b);
}

/* Delete the oldest loop segments until there is room for another. */
static void make_room(void)
{
	for (;;) {
		struct statvfs sv;
		if (statvfs(cfg.loop, &sv) < 0)
			return;
		long long avail = (long long)sv.f_bavail * sv.f_frsize;
		if (avail >= cfg.keep_free)
			return;
		DIR *d = opendir(cfg.loop);
		if (!d)
			return;
		char *names[4096];
		int n = 0;
		struct dirent *e;
		while ((e = readdir(d)) && n < 4096)
			if (e->d_name[0] >= '0' && e->d_name[0] <= '9')
				names[n++] = strdup(e->d_name);
		closedir(d);
		if (n == 0) {
			say("disk full and no loop segments to delete (locked/ is full?)");
			return;
		}
		qsort(names, n, sizeof(names[0]), name_cmp);
		/* the oldest segment: its .ts and .csv share the prefix up to the dot */
		char base[64];
		snprintf(base, sizeof(base), "%.*s", (int)strcspn(names[0], "."), names[0]);
		for (int i = 0; i < n; i++) {
			if (!strncmp(names[i], base, strlen(base))) {
				char path[512];
				snprintf(path, sizeof(path), "%s/%s", cfg.loop, names[i]);
				unlink(path);
			}
			free(names[i]);
		}
		say("deleted %s (low space)", base);
	}
}

/* Move a loop segment (all its files) to locked/. */
static void lock_segment(const char *base)
{
	const char *ext[] = { ".ts", ".csv", ".acc.csv" };
	int moved = 0;
	for (int i = 0; i < 3; i++) {
		char from[512], to[512];
		snprintf(from, sizeof(from), "%s/%s%s", cfg.loop, base, ext[i]);
		snprintf(to, sizeof(to), "%s/%s%s", cfg.locked, base, ext[i]);
		if (rename(from, to) == 0)
			moved++;
	}
	if (moved)
		say("locked %s", base);
}

static int seg_open(struct seg *s, int seq, int with_gps)
{
	time_t t = time(NULL);
	struct tm tm;
	char path[512];

	make_room();
	localtime_r(&t, &tm);
	snprintf(s->name, sizeof(s->name), "%06d-%04d%02d%02d-%02d%02d%02d", seq, tm.tm_year + 1900, tm.tm_mon + 1,
		 tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec);
	snprintf(path, sizeof(path), "%s/%s.ts", cfg.loop, s->name);
	memset(&s->ts, 0, sizeof(s->ts));
	s->ts.f = fopen(path, "w");
	if (!s->ts.f) {
		say("%s: %s", path, strerror(errno));
		return -1;
	}
	setvbuf(s->ts.f, NULL, _IOFBF, 256 * 1024);
	s->gps = NULL;
	if (with_gps) {
		snprintf(path, sizeof(path), "%s/%s.csv", cfg.loop, s->name);
		s->gps = fopen(path, "w");
		if (s->gps)
			fprintf(s->gps, "t_s,utc,lat,lon,speed_kmh,course\n");
	}
	s->acc = NULL;
	if (acc_fd >= 0) {
		snprintf(path, sizeof(path), "%s/%s.acc.csv", cfg.loop, s->name);
		s->acc = fopen(path, "w");
		if (s->acc)
			fprintf(s->acc, "t_s,x_g,y_g,z_g,jolt_g\n");
	}
	s->seq = seq;
	s->start_us = mono_us();
	set_state("recording %s", s->name);
	return 0;
}

static void seg_close(struct seg *s)
{
	if (s->ts.f) {
		fflush(s->ts.f);
		fdatasync(fileno(s->ts.f));
		fclose(s->ts.f);
		s->ts.f = NULL;
	}
	if (s->gps) {
		fclose(s->gps);
		s->gps = NULL;
	}
	if (s->acc) {
		fclose(s->acc);
		s->acc = NULL;
	}
}

/* Flush to the card every few seconds, so a power cut loses little. Separate thread: an SD
 * card's sync can take a while and capture must not wait for it. */
static pthread_mutex_t sync_m = PTHREAD_MUTEX_INITIALIZER;
static int sync_fd = -1;

static void *sync_thread(void *arg)
{
	(void)arg;
	for (;;) {
		sleep(3);
		pthread_mutex_lock(&sync_m);
		int fd = sync_fd >= 0 ? dup(sync_fd) : -1;
		pthread_mutex_unlock(&sync_m);
		if (fd >= 0) {
			fdatasync(fd);
			close(fd);
		}
	}
	return NULL;
}

/* ---------- GPS (from facia-gps) ---------- */

/*
 * facia-gps owns the receiver (tools/gps/facia-gps.c) and sets the clock; it rewrites its state file at
 * each fix report, about once a second. Each new report with a fix becomes a row in the segment's
 * .csv. The file is read 4 times a second.
 */
static const char *gps_state = "/tmp/facia-gps.state";
static unsigned long gps_seq;
static int64_t gps_next_us;

struct gps_rep {
	int fix;
	unsigned long seq;
	double t, lat, lon, kmh;
	char port[64], course[16];
};

static int gps_read(struct gps_rep *r)
{
	char l[128];
	FILE *f = fopen(gps_state, "r");
	memset(r, 0, sizeof(*r));
	if (!f)
		return -1;
	while (fgets(l, sizeof(l), f)) {
		char *v = strchr(l, '=');
		if (!v)
			continue;
		*v++ = 0;
		v[strcspn(v, "\n")] = 0;
		if (!strcmp(l, "port"))
			snprintf(r->port, sizeof(r->port), "%s", v);
		else if (!strcmp(l, "fix"))
			r->fix = atoi(v);
		else if (!strcmp(l, "seq"))
			r->seq = strtoul(v, NULL, 10);
		else if (!strcmp(l, "t"))
			r->t = atof(v);
		else if (!strcmp(l, "lat"))
			r->lat = atof(v);
		else if (!strcmp(l, "lon"))
			r->lon = atof(v);
		else if (!strcmp(l, "kmh"))
			r->kmh = atof(v);
		else if (!strcmp(l, "course"))
			snprintf(r->course, sizeof(r->course), "%s", v);
	}
	fclose(f);
	return 0;
}

/* Is there a receiver? (A segment gets a .csv only then.) */
static int gps_present(void)
{
	struct gps_rep r;
	return gps_read(&r) == 0 && r.port[0];
}

static void gps_poll(struct seg *s)
{
	struct gps_rep r;
	int64_t now = mono_us();
	if (now < gps_next_us)
		return;
	gps_next_us = now + 250000;
	if (gps_read(&r) < 0 || r.seq == gps_seq)
		return;
	gps_seq = r.seq;
	if (!r.fix || !s->gps)
		return;
	char utc[32];
	time_t tt = (time_t)r.t;
	struct tm tm;
	gmtime_r(&tt, &tm);
	strftime(utc, sizeof(utc), "%Y-%m-%dT%H:%M:%SZ", &tm);
	fprintf(s->gps, "%.2f,%s,%.7f,%.7f,%.1f,%s\n", (now - s->start_us) / 1e6, utc, r.lat, r.lon, r.kmh,
		r.course);
}

/* ---------- accelerometer ---------- */

static int acc_kind;	/* 1 SC7A20 (LIS3DH-like), 2 DA221 */
static double acc_thresh = 1.5;		/* g */
static pthread_mutex_t acc_m = PTHREAD_MUTEX_INITIALIZER;
static float acc_win[3], acc_win_dev;	/* the biggest jolt since the last drain */
static int acc_have;
static volatile int acc_event;

static int acc_rd(int reg, uint8_t *buf, int n)
{
	uint8_t r = reg;
	if (write(acc_fd, &r, 1) != 1)
		return -1;
	return read(acc_fd, buf, n) == n ? 0 : -1;
}

static void acc_wr(int reg, int val)
{
	uint8_t b[2] = { reg, val };
	if (write(acc_fd, b, 2) != 2) {
		/* checked by the ID read */
	}
}

/* The device tree says 0x19, but the F900CAN test board's part is a MiraMEMS DA2xx at 0x27
 * (its SA0 pin high); 0x26 is the same part with SA0 low. */
static int acc_open(void)
{
	static const int addrs[] = { 0x19, 0x18, 0x27, 0x26 };
	uint8_t id;
	acc_fd = open("/dev/i2c-0", O_RDWR);
	if (acc_fd < 0)
		goto none;
	for (unsigned i = 0; i < sizeof(addrs) / sizeof(addrs[0]); i++) {
		if (ioctl(acc_fd, I2C_SLAVE_FORCE, addrs[i]) < 0)
			continue;
		if (acc_rd(0x0f, &id, 1) == 0 && id == 0x11) {	/* SC7A20 WHO_AM_I */
			acc_kind = 1;
			acc_wr(0x20, 0x57);	/* CTRL_REG1: 100 Hz, X/Y/Z on */
			acc_wr(0x23, 0x28);	/* CTRL_REG4: +-8 g, high resolution */
			say("accelerometer: SC7A20 at 0x%02x", addrs[i]);
			return 0;
		}
		if (acc_rd(0x01, &id, 1) == 0 && id == 0x13) {	/* MiraMEMS DA2xx chip id */
			acc_kind = 2;
			acc_wr(0x0f, 0x02);	/* +-8 g, 14 bit */
			acc_wr(0x10, 0x08);	/* 125 Hz, X/Y/Z on */
			acc_wr(0x11, 0x00);	/* normal mode (power on) */
			say("accelerometer: DA2xx at 0x%02x", addrs[i]);
			return 0;
		}
	}
none:
	say("no accelerometer on i2c-0: events only from facia-up lock");
	if (acc_fd >= 0)
		close(acc_fd);
	acc_fd = -1;
	return -1;
}

/* x, y, z in g. Both parts give left-justified 16-bit values, little-endian, at +-8 g. */
static int acc_read(float *g)
{
	uint8_t b[6];
	if (acc_kind == 1 ? acc_rd(0x28 | 0x80, b, 6) : acc_rd(0x02, b, 6))
		return -1;
	for (int i = 0; i < 3; i++)
		g[i] = (int16_t)(b[2 * i] | b[2 * i + 1] << 8) * 8.0f / 32768.0f;
	return 0;
}

/*
 * For facia-dash's g-meter: /tmp/facia-acc.state, one line "SEQ X Y Z" (g, the board's own axes), the
 * average of the last 50 ms of readings, rewritten 20 times a second. facia-dash works out which way
 * the board faces in the car.
 */
static void acc_publish(const float *g)
{
	static float sum[3];
	static int n;
	static unsigned long seq;
	static int64_t next;
	int64_t now = mono_us();
	for (int i = 0; i < 3; i++)
		sum[i] += g[i];
	n++;
	if (now < next)
		return;
	next = now + 50000;
	FILE *f = fopen("/tmp/facia-acc.state.new", "w");
	if (f) {
		fprintf(f, "%lu %.4f %.4f %.4f\n", ++seq, sum[0] / n, sum[1] / n, sum[2] / n);
		fclose(f);
		rename("/tmp/facia-acc.state.new", "/tmp/facia-acc.state");
	}
	sum[0] = sum[1] = sum[2] = 0;
	n = 0;
}

static void *acc_thread(void *arg)
{
	float base[3] = { 0 }, g[3];
	int n = 0;
	(void)arg;
	for (;;) {
		usleep(10000);
		if (acc_read(g) < 0)
			continue;
		if (n++ == 0)
			memcpy(base, g, sizeof(base));
		/* gravity (and slow tilt) tracked by a ~2 s low-pass; a jolt is the difference */
		float dx = g[0] - base[0], dy = g[1] - base[1], dz = g[2] - base[2];
		float dev = sqrtf(dx * dx + dy * dy + dz * dz);
		for (int i = 0; i < 3; i++)
			base[i] += (g[i] - base[i]) * 0.005f;
		pthread_mutex_lock(&acc_m);
		if (!acc_have || dev > acc_win_dev) {
			memcpy(acc_win, g, sizeof(acc_win));
			acc_win_dev = dev;
			acc_have = 1;
		}
		pthread_mutex_unlock(&acc_m);
		if (acc_thresh > 0 && n > 200 && dev > acc_thresh)	/* settled for 2 s first */
			acc_event = 1;
		acc_publish(g);
	}
	return NULL;
}

/* ---------- encoder ---------- */

static pthread_mutex_t in_m = PTHREAD_MUTEX_INITIALIZER;
static VencInputBuffer in_bufs[NIN];
static int in_free[NIN], n_free;

static int input_done(VideoEncoder *enc, void *app, VencCbInputBufferDoneInfo *info)
{
	(void)enc, (void)app;
	pthread_mutex_lock(&in_m);
	for (int i = 0; i < NIN; i++)
		if (in_bufs[i].pAddrVirY == info->pInputBuffer->pAddrVirY) {
			in_free[n_free++] = i;
			break;
		}
	pthread_mutex_unlock(&in_m);
	return 0;
}

static int event_handler(VideoEncoder *enc, void *app, VencEventType ev, unsigned int d1, unsigned int d2, void *data)
{
	(void)enc, (void)app, (void)ev, (void)d1, (void)d2, (void)data;
	return 0;
}

/* ---------- main ---------- */

static volatile sig_atomic_t quit, lock_req;
static void on_quit(int s) { (void)s; quit = 1; }
static void on_lock(int s) { (void)s; lock_req = 1; }

/* ---------- thumbnail ---------- */

#define THUMB_W 196
#define THUMB_H 110
#define THUMB_FILE "/tmp/facia-cam.thumb"

/* Nearest-neighbour downscale of an NV12 frame to RGB565 (BT.601, studio range), for the card. */
static void write_thumb(const uint8_t *y, const uint8_t *uv, int w, int h, int stride)
{
	static uint16_t px[THUMB_W * THUMB_H];
	FILE *f;

	for (int ty = 0; ty < THUMB_H; ty++) {
		int sy = ty * h / THUMB_H;
		const uint8_t *yr = y + sy * stride, *cr = uv + (sy / 2) * stride;
		for (int tx = 0; tx < THUMB_W; tx++) {
			int sx = tx * w / THUMB_W;
			int Y = (yr[sx] - 16) * 298, U = cr[sx & ~1] - 128, V = cr[sx | 1] - 128;
			int r = (Y + 409 * V + 128) >> 8, g = (Y - 100 * U - 208 * V + 128) >> 8, b = (Y + 516 * U + 128) >> 8;
			r = r < 0 ? 0 : r > 255 ? 255 : r;
			g = g < 0 ? 0 : g > 255 ? 255 : g;
			b = b < 0 ? 0 : b > 255 ? 255 : b;
			px[ty * THUMB_W + tx] = (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
		}
	}
	if (!(f = fopen(THUMB_FILE ".new", "w")))
		return;
	fwrite(px, sizeof(px), 1, f);
	fclose(f);
	rename(THUMB_FILE ".new", THUMB_FILE);
}

static int mkdirs(const char *p)
{
	char tmp[300];
	snprintf(tmp, sizeof(tmp), "%s", p);
	for (char *s = tmp + 1; *s; s++)
		if (*s == '/') {
			*s = 0;
			mkdir(tmp, 0755);
			*s = '/';
		}
	return mkdir(tmp, 0755) == 0 || errno == EEXIST ? 0 : -1;
}

int main(int argc, char **argv)
{
	const char *dev = "/dev/video0", *gps_arg = NULL;
	int w = 1280, h = 720, fps = 30, kbps = 6000, ae = 1, c;

	while ((c = getopt(argc, argv, "d:w:h:f:b:o:s:k:g:nt:")) != -1) {
		switch (c) {
		case 'd': dev = optarg; break;
		case 'w': w = atoi(optarg); break;
		case 'h': h = atoi(optarg); break;
		case 'f': fps = atoi(optarg); break;
		case 'b': kbps = atoi(optarg); break;
		case 'o': snprintf(cfg.out, sizeof(cfg.out), "%s", optarg); break;
		case 's': cfg.seconds = atoi(optarg); break;
		case 'k': cfg.keep_free = atoll(optarg) << 20; break;
		case 'g': gps_arg = optarg; break;
		case 'n': ae = 0; break;
		case 't': acc_thresh = atof(optarg); break;
		default:
			fprintf(stderr, "usage: facia-cam [-d DEV] [-w W] [-h H] [-f FPS] [-b KBPS] [-o DIR] [-s SEC] [-k MB] [-g FILE] [-n] [-t G]\n");
			return 2;
		}
	}
	setvbuf(stderr, NULL, _IOLBF, 0);
	snprintf(cfg.loop, sizeof(cfg.loop), "%s/loop", cfg.out);
	snprintf(cfg.locked, sizeof(cfg.locked), "%s/locked", cfg.out);
	if (mkdirs(cfg.loop) < 0 || mkdirs(cfg.locked) < 0) {
		say("can't create %s: %s", cfg.out, strerror(errno));
		set_state("stopped no storage");
		return 1;
	}
	signal(SIGTERM, on_quit);
	signal(SIGINT, on_quit);
	signal(SIGUSR1, on_lock);
	signal(SIGPIPE, SIG_IGN);

	/* camera */
	int fd = open(dev, O_RDWR);
	if (fd < 0) {
		say("%s: %s", dev, strerror(errno));
		set_state("stopped no camera");
		return 1;
	}
	int input = 0;
	xioctl(fd, VIDIOC_S_INPUT, &input);
	struct v4l2_format fmt = { 0 };
	fmt.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
	fmt.fmt.pix_mp.width = w;
	fmt.fmt.pix_mp.height = h;
	fmt.fmt.pix_mp.pixelformat = V4L2_PIX_FMT_NV12;
	fmt.fmt.pix_mp.field = V4L2_FIELD_NONE;
	if (xioctl(fd, VIDIOC_S_FMT, &fmt) < 0) {
		say("VIDIOC_S_FMT: %s", strerror(errno));
		set_state("stopped camera format");
		return 1;
	}
	w = fmt.fmt.pix_mp.width;
	h = fmt.fmt.pix_mp.height;
	int stride = fmt.fmt.pix_mp.plane_fmt[0].bytesperline ? (int)fmt.fmt.pix_mp.plane_fmt[0].bytesperline : w;
	struct v4l2_requestbuffers req = { 0 };
	req.count = NBUF;
	req.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
	req.memory = V4L2_MEMORY_MMAP;
	if (xioctl(fd, VIDIOC_REQBUFS, &req) < 0) {
		say("VIDIOC_REQBUFS: %s", strerror(errno));
		return 1;
	}
	void *mem[NBUF];
	for (unsigned i = 0; i < req.count; i++) {
		struct v4l2_plane pl[VIDEO_MAX_PLANES] = { { 0 } };
		struct v4l2_buffer b = { 0 };
		b.type = req.type;
		b.memory = V4L2_MEMORY_MMAP;
		b.index = i;
		b.m.planes = pl;
		b.length = VIDEO_MAX_PLANES;
		if (xioctl(fd, VIDIOC_QUERYBUF, &b) < 0)
			return 1;
		mem[i] = mmap(NULL, pl[0].length, PROT_READ | PROT_WRITE, MAP_SHARED, fd, pl[0].m.mem_offset);
		if (mem[i] == MAP_FAILED)
			return 1;
		xioctl(fd, VIDIOC_QBUF, &b);
	}

	/* encoder */
	VencBaseConfig base;
	memset(&base, 0, sizeof(base));
	base.memops = MemAdapterGetOpsS();
	if (!base.memops || CdcMemOpen(base.memops) < 0) {
		say("no ION memory adapter");
		return 1;
	}
	int aw = (w + 15) & ~15, ah = (h + 15) & ~15;
	base.nInputWidth = w;
	base.nInputHeight = h;
	base.nStride = aw;
	base.nDstWidth = w;
	base.nDstHeight = h;
	base.eInputFormat = VENC_PIXEL_YUV420SP;	/* NV12 */
	VideoEncoder *enc = VencCreate(VENC_CODEC_H264);
	if (!enc) {
		say("VencCreate failed");
		return 1;
	}
	VencH264Param hp;
	memset(&hp, 0, sizeof(hp));
	hp.bEntropyCodingCABAC = 1;
	hp.nBitrate = kbps * 1000;
	hp.nFramerate = fps;
	hp.nSrcFramerate = fps;
	hp.nCodingMode = VENC_FRAME_CODING;
	hp.nMaxKeyInterval = fps;	/* a keyframe a second: segments cut close to the minute */
	hp.sProfileLevel.nProfile = VENC_H264ProfileMain;
	hp.sProfileLevel.nLevel = VENC_H264Level41;
	hp.sQPRange.nMinqp = 10;
	hp.sQPRange.nMaxqp = 45;
	hp.sQPRange.nMinPqp = 10;
	hp.sQPRange.nMaxPqp = 45;
	hp.sQPRange.nQpInit = 30;
	hp.sRcParam.eRcMode = AW_CBR;
	VencSetParameter(enc, VENC_IndexParamH264Param, &hp);
	if (VencInit(enc, &base) != 0) {
		say("VencInit failed");
		return 1;
	}
	VencHeaderData spspps = { 0 };
	VencGetParameter(enc, VENC_IndexParamH264SPSPPS, &spspps);
	uint8_t *hdr = malloc(spspps.nLength);
	int hdr_len = spspps.nLength;
	if (hdr && hdr_len)
		memcpy(hdr, spspps.pBuffer, hdr_len);
	VencAllocateBufferParam bp = { 1, aw * ah, aw * ah / 2 };
	for (int i = 0; i < NIN; i++) {
		memset(&in_bufs[i], 0, sizeof(in_bufs[i]));
		if (VencAllocateInputBuf(enc, &bp, &in_bufs[i]) != 0) {
			say("VencAllocateInputBuf failed");
			return 1;
		}
		in_free[n_free++] = i;
	}
	VencCbType cb = { 0 };
	cb.EventHandler = event_handler;
	cb.InputBufferDone = input_done;
	VencSetCallbacks(enc, &cb, NULL);
	VencStart(enc);

	if (ae) {
		i2c_fd = open("/dev/i2c-1", O_RDWR);
		if (i2c_fd < 0 || ioctl(i2c_fd, I2C_SLAVE_FORCE, 0x40) < 0) {
			say("no sensor on i2c-1: auto exposure off");
			ae = 0;
		} else {
			set_exposure(exposure);
			sensor_wr(0x00, 0);
		}
	}
	if (gps_arg && strncmp(gps_arg, "/dev/", 5))
		gps_state = gps_arg;
	else if (gps_arg)
		say("-g %s: ignored, facia-gps reads the GPS now (it publishes %s)", gps_arg, gps_state);
	pthread_t st;
	pthread_create(&st, NULL, sync_thread, NULL);
	if (acc_open() == 0) {
		pthread_t at;
		pthread_create(&at, NULL, acc_thread, NULL);
	}

	enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
	if (xioctl(fd, VIDIOC_STREAMON, &type) < 0) {
		say("VIDIOC_STREAMON: %s", strerror(errno));
		return 1;
	}
	say("recording %dx%d at %d fps, %d kbit/s, %d s segments, to %s", w, h, fps, kbps, cfg.seconds, cfg.out);

	struct seg seg = { 0 };
	int seq = next_seq(), lock_cur = 0, lock_next = 0;
	char prev_name[64] = "";
	int64_t t0 = -1, last_event_us = -100000000;
	unsigned long frames = 0, dropped = 0;
	if (seg_open(&seg, seq, gps_present()) < 0) {
		set_state("stopped can't write");
		return 1;
	}
	pthread_mutex_lock(&sync_m);
	sync_fd = fileno(seg.ts.f);
	pthread_mutex_unlock(&sync_m);

	while (!quit) {
		struct v4l2_plane pl[VIDEO_MAX_PLANES] = { { 0 } };
		struct v4l2_buffer b = { 0 };
		b.type = type;
		b.memory = V4L2_MEMORY_MMAP;
		b.m.planes = pl;
		b.length = VIDEO_MAX_PLANES;
		if (xioctl(fd, VIDIOC_DQBUF, &b) < 0) {
			say("VIDIOC_DQBUF: %s", strerror(errno));
			break;
		}
		int64_t now = mono_us();
		if (t0 < 0)
			t0 = now;
		const uint8_t *y = mem[b.index], *uv = y + stride * h;

		if (ae && frames % 6 == 0) {	/* mean luma on a 16-pixel grid; the ISP lags ~4 frames */
			long sy = 0, cnt = 0, sat = 0;
			for (int yy = 0; yy < h; yy += 16)
				for (int xx = 0; xx < w; xx += 16) {
					int v = y[yy * stride + xx];
					sy += v;
					cnt++;
					if (v > 250)
						sat++;
				}
			last_luma = sy / cnt;
			ae_step(last_luma, 110, sat * 100 / cnt);
		}

		if (frames % (fps / 5 ? fps / 5 : 1) == 0)
			write_thumb(y, uv, w, h, stride);

		/* into an encoder input buffer (the encoder wants 16-aligned planes) */
		int idx = -1;
		pthread_mutex_lock(&in_m);
		if (n_free)
			idx = in_free[--n_free];
		pthread_mutex_unlock(&in_m);
		if (idx >= 0) {
			VencInputBuffer *in = &in_bufs[idx];
			for (int r = 0; r < h; r++)
				memcpy(in->pAddrVirY + r * aw, y + r * stride, w);
			for (int r = 0; r < h / 2; r++)
				memcpy(in->pAddrVirC + r * aw, uv + r * stride, w);
			in->nPts = now - t0;
			in->bNeedFlushCache = 1;
			if (VencQueueInputBuf(enc, in) != 0) {
				pthread_mutex_lock(&in_m);
				in_free[n_free++] = idx;
				pthread_mutex_unlock(&in_m);
			}
		} else {
			dropped++;	/* the encoder is behind: skip this frame */
		}
		xioctl(fd, VIDIOC_QBUF, &b);
		frames++;

		/* accelerometer: a 10 Hz log line, and a jolt is an event like facia-up lock */
		if (acc_fd >= 0 && frames % (fps / 10 ? fps / 10 : 1) == 0) {
			float g[3], dev = 0;
			int have;
			pthread_mutex_lock(&acc_m);
			have = acc_have;
			memcpy(g, acc_win, sizeof(g));
			dev = acc_win_dev;
			acc_have = 0;
			pthread_mutex_unlock(&acc_m);
			if (have && seg.acc)
				fprintf(seg.acc, "%.2f,%.3f,%.3f,%.3f,%.3f\n", (now - seg.start_us) / 1e6, g[0], g[1], g[2], dev);
		}
		if (acc_event) {
			acc_event = 0;
			if (now - last_event_us > 10000000) {	/* one event per jolt */
				say("jolt over %.1f g", acc_thresh);
				lock_req = 1;
			}
			last_event_us = now;
		}

		/* event lock */
		if (lock_req) {
			lock_req = 0;
			if (prev_name[0])
				lock_segment(prev_name);
			lock_cur = 1;
			if (now - seg.start_us > (int64_t)(cfg.seconds - 15) * 1000000)
				lock_next = 1;
			say("event: keeping %s%s%s", prev_name[0] ? "the previous, " : "", "this",
			     lock_next ? " and the next segment" : " segment");
		}

		/* encoded frames out */
		VencOutputBuffer ob;
		while (VencDequeueOutputBuf(enc, &ob) == 0) {
			int key = (ob.nFlag & VENC_BUFFERFLAG_KEYFRAME) != 0;
			if (key && mono_us() - seg.start_us >= (int64_t)cfg.seconds * 1000000) {
				/* next segment, starting at this keyframe */
				char closed[64];
				snprintf(closed, sizeof(closed), "%s", seg.name);
				pthread_mutex_lock(&sync_m);
				sync_fd = -1;
				pthread_mutex_unlock(&sync_m);
				seg_close(&seg);
				if (lock_cur)
					lock_segment(closed);
				lock_cur = lock_next;
				lock_next = 0;
				snprintf(prev_name, sizeof(prev_name), "%s", lock_cur ? "" : closed);
				if (seg_open(&seg, ++seq, gps_present()) < 0) {
					VencQueueOutputBuf(enc, &ob);
					quit = 1;
					set_state("stopped can't write");
					break;
				}
				pthread_mutex_lock(&sync_m);
				sync_fd = fileno(seg.ts.f);
				pthread_mutex_unlock(&sync_m);
			}
			const uint8_t *part[3];
			int plen[3], np = 0;
			if (key && hdr_len) {	/* SPS/PPS before every keyframe: each segment plays alone */
				part[np] = hdr;
				plen[np++] = hdr_len;
			}
			part[np] = ob.pData0;
			plen[np++] = ob.nSize0;
			if (ob.nSize1) {
				part[np] = ob.pData1;
				plen[np++] = ob.nSize1;
			}
			ts_frame(&seg.ts, key, ob.nPts * 9 / 100 + 90000, part, plen, np);
			VencQueueOutputBuf(enc, &ob);
		}
		gps_poll(&seg);
		if (frames % (fps * 60) == 0)
			say("%lu frames, %lu dropped, exposure %d gain %d/16, mean luma %d", frames, dropped,
			    exposure, again, last_luma);
	}

	xioctl(fd, VIDIOC_STREAMOFF, &type);
	pthread_mutex_lock(&sync_m);
	sync_fd = -1;
	pthread_mutex_unlock(&sync_m);
	seg_close(&seg);
	if (lock_cur)
		lock_segment(seg.name);
	VencDestroy(enc);
	CdcMemClose(base.memops);
	set_state("stopped");
	say("stopped after %lu frames; exposure %d gain %d/16, mean luma %d", frames, exposure, again, last_luma);
	return 0;
}
