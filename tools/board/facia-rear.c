/*
 * facia-rear: the reversing camera. Watches CAN for the car's "in reverse" signal and, while it's set,
 * shows the camera (TP9950 decoder, /dev/video8) full screen on a display-engine layer above
 * everything else (Android Auto's video and facia-dash), taking the touch screen so taps don't reach
 * what's underneath. Capture runs only while the picture is shown.
 *
 *   facia-rear [-f car.conf] [-v]
 *
 * Settings, from the first of /mnt/sd/car.conf, /etc/facia/car.conf that exists (key = value):
 *   rear_can_id     CAN ID of the frame carrying the signal (hex 0x... or decimal; > 0x7ff = extended).
 *                   Not set: no CAN trigger (SIGUSR1 still shows the camera).
 *   rear_start_bit  first bit of the signal, little-endian (Intel) numbering as in OpenInverter's CAN map
 *                   (byte N bit 0 = bit 8N). Default 0.
 *   rear_bits       signal length in bits (1-32). Default 8.
 *   rear_value      value that means reverse. Negative values are compared as signed. Default -1
 *                   (ZombieVerter's "dir": -1 Reverse, 0 Neutral, 1 Drive, 2 Park).
 *   rear_iface      CAN interface. Default $ZCAN_IF, else can0.
 *   rear_hold_ms    keep the picture this long after leaving reverse. Default 1500.
 *   rear_timeout_ms the frame not seen for this long counts as not in reverse. Default 1000.
 *   rear_device     capture device. Default /dev/video8. rear_width/rear_height default 1920x1080 (the
 *                   display engine scales it to the screen; vin's own scaler loses every frame).
 *   rear_layer      display layer as CHANNEL.LAYER. Default 0.0 (the video channel's layer, shared with
 *                   facia-aa as below).
 *
 * SIGUSR1 shows the camera regardless of CAN (for testing); SIGUSR2 goes back to following CAN.
 * Status for facia-dash and facia-up: /tmp/facia-rear.state, "shown" or "hidden".
 *
 * Layer sharing with facia-aa: only layer 0 of the video channel shows (a second layer on it stays blank),
 * and facia-aa uses that one. While the camera is up, /facia/tmp/facia-rear.on exists (/tmp/facia-rear.on inside
 * facia-aa's chroot) and facia-aa leaves the layer alone; afterwards a SIGUSR1 puts Android Auto's picture
 * back if it was showing.
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/can.h>
#include <linux/can/raw.h>
#include <linux/input.h>
#include <linux/videodev2.h>
#include <net/if.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "sunxi_disp.h"

/* ION (kernel 4.9 staging API): the capture buffers come from the contiguous "cma" heap, exported as
 * dma-bufs that both the camera (V4L2_MEMORY_DMABUF) and the display engine take. The camera driver
 * can't export its own buffers (vb2-dma-contig's EXPBUF fails on this kernel). */
struct ion_allocation_data { size_t len, align; unsigned int heap_id_mask, flags; int handle; };
struct ion_fd_data { int handle, fd; };
struct ion_handle_data { int handle; };
#define ION_IOC_ALLOC _IOWR('I', 0, struct ion_allocation_data)
#define ION_IOC_FREE _IOWR('I', 1, struct ion_handle_data)
#define ION_IOC_SHARE _IOWR('I', 4, struct ion_fd_data)
#define ION_IOC_SYNC _IOWR('I', 7, struct ion_fd_data)
#define ION_HEAP_DMA_MASK (1u << 4)

#define NBUF 4

static struct {
	long can_id;		/* -1: no CAN trigger */
	int start_bit, bits;
	long value;
	char iface[IFNAMSIZ];
	int hold_ms, timeout_ms;
	char device[96];
	int width, height;
	int channel, layer;
} cfg = { -1, 0, 8, -1, "can0", 1500, 1000, "/dev/video8", 1920, 1080, 0, 0 };

static int verbose;
static volatile sig_atomic_t forced, force_changed, quit;

static void logmsg(const char *fmt, ...)
{
	va_list ap;
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	fprintf(stderr, "[%5ld.%03ld] facia-rear: ", (long)t.tv_sec, t.tv_nsec / 1000000);
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
}

static int64_t now_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static void on_signal(int sig)
{
	if (sig == SIGUSR1 || sig == SIGUSR2) {
		forced = sig == SIGUSR1;
		force_changed = 1;
	} else {
		quit = 1;
	}
}

/* ---------- settings ---------- */

static void load_config(const char *path)
{
	static const char *paths[] = { "/mnt/sd/car.conf", "/etc/facia/car.conf" };
	char line[160];
	FILE *f = NULL;

	if (getenv("ZCAN_IF"))
		snprintf(cfg.iface, sizeof(cfg.iface), "%s", getenv("ZCAN_IF"));
	if (path)
		f = fopen(path, "r");
	for (unsigned i = 0; !path && !f && i < sizeof(paths) / sizeof(paths[0]); i++)
		f = fopen(paths[i], "r");
	if (!f)
		return;
	while (fgets(line, sizeof(line), f)) {
		char k[32], v[96];
		if (line[0] == '#' || sscanf(line, " %31[^= ] = %95[^\n#]", k, v) != 2)
			continue;
		v[strcspn(v, " \t\r")] = 0;
		if (!strcasecmp(k, "rear_can_id"))
			cfg.can_id = strtol(v, NULL, 0);
		else if (!strcasecmp(k, "rear_start_bit"))
			cfg.start_bit = atoi(v);
		else if (!strcasecmp(k, "rear_bits"))
			cfg.bits = atoi(v);
		else if (!strcasecmp(k, "rear_value"))
			cfg.value = strtol(v, NULL, 0);
		else if (!strcasecmp(k, "rear_iface"))
			snprintf(cfg.iface, sizeof(cfg.iface), "%.15s", v);
		else if (!strcasecmp(k, "rear_hold_ms"))
			cfg.hold_ms = atoi(v);
		else if (!strcasecmp(k, "rear_timeout_ms"))
			cfg.timeout_ms = atoi(v);
		else if (!strcasecmp(k, "rear_device"))
			snprintf(cfg.device, sizeof(cfg.device), "%s", v);
		else if (!strcasecmp(k, "rear_width"))
			cfg.width = atoi(v);
		else if (!strcasecmp(k, "rear_height"))
			cfg.height = atoi(v);
		else if (!strcasecmp(k, "rear_layer"))
			sscanf(v, "%d.%d", &cfg.channel, &cfg.layer);
	}
	fclose(f);
	if (cfg.bits < 1 || cfg.bits > 32 || cfg.start_bit < 0 || cfg.start_bit + cfg.bits > 64) {
		logmsg("bad rear_start_bit/rear_bits (%d/%d): CAN trigger off", cfg.start_bit, cfg.bits);
		cfg.can_id = -1;
	}
}

/* Little-endian bit field, as OpenInverter's CAN map packs it. */
static long extract(const uint8_t *d, int dlc)
{
	uint64_t raw = 0;
	for (int i = 0; i < 8; i++)
		raw |= (uint64_t)(i < dlc ? d[i] : 0) << (8 * i);
	raw >>= cfg.start_bit;
	if (cfg.bits < 64)
		raw &= (1ULL << cfg.bits) - 1;
	if (cfg.value < 0 && (raw >> (cfg.bits - 1)) & 1)	/* signed: sign-extend */
		return (long)(raw | ~((1ULL << cfg.bits) - 1));
	return (long)raw;
}

/* ---------- CAN ---------- */

static int can_open(void)
{
	struct sockaddr_can a = { .can_family = AF_CAN };
	struct can_filter flt;
	int s = socket(PF_CAN, SOCK_RAW | SOCK_NONBLOCK | SOCK_CLOEXEC, CAN_RAW);

	if (s < 0)
		return -1;
	a.can_ifindex = if_nametoindex(cfg.iface);
	if (!a.can_ifindex || bind(s, (struct sockaddr *)&a, sizeof(a)) < 0) {
		close(s);
		return -1;
	}
	if (cfg.can_id > 0x7ff) {
		flt.can_id = (cfg.can_id & CAN_EFF_MASK) | CAN_EFF_FLAG;
		flt.can_mask = CAN_EFF_MASK | CAN_EFF_FLAG | CAN_RTR_FLAG;
	} else {
		flt.can_id = cfg.can_id;
		flt.can_mask = CAN_SFF_MASK | CAN_EFF_FLAG | CAN_RTR_FLAG;
	}
	setsockopt(s, SOL_CAN_RAW, CAN_RAW_FILTER, &flt, sizeof(flt));
	return s;
}

/* ---------- touch: grab it while the camera is shown ---------- */

static int touch_open(void)
{
	DIR *d = opendir("/dev/input");
	struct dirent *e;
	int found = -1;

	if (!d)
		return -1;
	while (found < 0 && (e = readdir(d))) {
		char p[300], name[64] = "";
		int fd;
		if (strncmp(e->d_name, "event", 5))
			continue;
		snprintf(p, sizeof(p), "/dev/input/%s", e->d_name);
		if ((fd = open(p, O_RDONLY | O_NONBLOCK | O_CLOEXEC)) < 0)
			continue;
		ioctl(fd, EVIOCGNAME(sizeof(name)), name);
		if (strcasestr(name, "goodix") || strcasestr(name, "gt9"))
			found = fd;
		else
			close(fd);
	}
	closedir(d);
	return found;
}

/* ---------- display layer ---------- */

static int disp = -1;

static void layer_set(int enable, int dmafd, int w, int h, int plane_h)
{
	struct disp_layer_config2 c;
	unsigned long args[4] = { 0, (unsigned long)&c, 1, 0 };

	memset(&c, 0, sizeof(c));
	c.channel = cfg.channel;
	c.layer_id = cfg.layer;
	c.enable = enable;
	if (enable) {
		struct disp_fb_info2 *fb = &c.info.fb;
		c.info.mode = LAYER_MODE_BUFFER;
		c.info.zorder = 18;	/* above the UI (16) and Android Auto (17) */
		c.info.alpha_mode = 1;
		c.info.alpha_value = 0xff;
		c.info.screen_win.width = 1024;
		c.info.screen_win.height = 600;
		fb->fd = dmafd;
		fb->format = DISP_FORMAT_YUV420_SP_UVUV;	/* NV12 */
		fb->size[0].width = w;
		fb->size[0].height = plane_h;
		fb->size[1].width = w / 2;
		fb->size[1].height = plane_h / 2;
		fb->color_space = DISP_BT601;
		fb->crop.width = (long long)w << 32;
		fb->crop.height = (long long)h << 32;
		fb->scan = DISP_SCAN_PROGRESSIVE;
	}
	if (ioctl(disp, DISP_LAYER_SET_CONFIG2, args) < 0)
		logmsg("DISP_LAYER_SET_CONFIG2 (%d.%d): %s", cfg.channel, cfg.layer, strerror(errno));
}

/* ---------- capture ----------
 * The camera's own buffers (MMAP), scaled to the screen size by the capture hardware, each frame
 * copied into one of two display buffers from ION. Zero-copy doesn't work on this kernel: the
 * camera can't export its buffers (EXPBUF fails), and imported ones bypass its IOMMU. */

#define NDISP 3

struct cam {
	int fd, w, h, n, plane_h;
	void *mem[NBUF];
	size_t len[NBUF];
	int dfd[NDISP];		/* display buffers: dma-buf fds and their mappings */
	uint8_t *dmem[NDISP];
	size_t dsize;
	int next;
	int frames;
};

static int ion = -1;

static int xioctl(int fd, unsigned long req, void *arg)
{
	int r;
	do
		r = ioctl(fd, req, arg);
	while (r < 0 && errno == EINTR);
	return r;
}

static int ion_buffer(size_t size, uint8_t **map)
{
	struct ion_allocation_data a = { .len = size, .align = 4096, .heap_id_mask = ION_HEAP_DMA_MASK };
	struct ion_fd_data sh = { 0 };
	struct ion_handle_data fr;

	if (ion < 0 && (ion = open("/dev/ion", O_RDWR | O_CLOEXEC)) < 0)
		return -1;
	if (ioctl(ion, ION_IOC_ALLOC, &a) < 0)
		return -1;
	sh.handle = a.handle;
	if (ioctl(ion, ION_IOC_SHARE, &sh) < 0)
		sh.fd = -1;
	fr.handle = a.handle;
	ioctl(ion, ION_IOC_FREE, &fr);	/* the dma-buf fd keeps the memory */
	if (sh.fd < 0)
		return -1;
	*map = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, sh.fd, 0);
	if (*map == MAP_FAILED) {
		close(sh.fd);
		return -1;
	}
	return sh.fd;
}

static int cam_queue(struct cam *c, int idx)
{
	struct v4l2_plane pl[VIDEO_MAX_PLANES] = { { 0 } };
	struct v4l2_buffer b = { 0 };

	b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
	b.memory = V4L2_MEMORY_MMAP;
	b.index = idx;
	b.m.planes = pl;
	b.length = VIDEO_MAX_PLANES;
	return xioctl(c->fd, VIDIOC_QBUF, &b);
}

static void cam_stop(struct cam *c)
{
	enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
	struct v4l2_requestbuffers req = { 0 };

	if (c->fd < 0)
		return;
	xioctl(c->fd, VIDIOC_STREAMOFF, &type);
	for (int i = 0; i < c->n; i++)
		if (c->mem[i])
			munmap(c->mem[i], c->len[i]);
	for (int i = 0; i < NDISP; i++)
		if (c->dfd[i] >= 0) {
			munmap(c->dmem[i], c->dsize);
			close(c->dfd[i]);
		}
	req.type = type;
	req.memory = V4L2_MEMORY_MMAP;
	xioctl(c->fd, VIDIOC_REQBUFS, &req);
	close(c->fd);
	c->fd = -1;
}

static int cam_start(struct cam *c)
{
	struct v4l2_format fmt = { 0 };
	struct v4l2_requestbuffers req = { 0 };
	enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
	int input = 0;
	const char *step = "S_INPUT";

	memset(c, 0, sizeof(*c));
	for (int i = 0; i < NDISP; i++)
		c->dfd[i] = -1;
	c->fd = open(cfg.device, O_RDWR | O_NONBLOCK | O_CLOEXEC);
	if (c->fd < 0) {
		logmsg("%s: %s", cfg.device, strerror(errno));
		return -1;
	}
	if (xioctl(c->fd, VIDIOC_S_INPUT, &input) < 0)
		goto fail;
	step = "S_FMT";
	fmt.type = type;
	fmt.fmt.pix_mp.width = cfg.width;
	fmt.fmt.pix_mp.height = cfg.height;
	fmt.fmt.pix_mp.pixelformat = V4L2_PIX_FMT_NV12;
	fmt.fmt.pix_mp.field = V4L2_FIELD_NONE;
	if (xioctl(c->fd, VIDIOC_S_FMT, &fmt) < 0)
		goto fail;
	c->w = fmt.fmt.pix_mp.width;
	c->h = fmt.fmt.pix_mp.height;
	/* sunxi-vin lays NV12 out with the height rounded up to 16 lines (chroma starts there) */
	c->plane_h = (c->h + 15) & ~15;
	step = "REQBUFS";
	req.count = NBUF;
	req.type = type;
	req.memory = V4L2_MEMORY_MMAP;
	if (xioctl(c->fd, VIDIOC_REQBUFS, &req) < 0)
		goto fail;
	c->n = req.count < NBUF ? req.count : NBUF;
	for (int i = 0; i < c->n; i++) {
		struct v4l2_plane pl[VIDEO_MAX_PLANES] = { { 0 } };
		struct v4l2_buffer b = { 0 };
		b.type = type;
		b.memory = V4L2_MEMORY_MMAP;
		b.index = i;
		b.m.planes = pl;
		b.length = VIDEO_MAX_PLANES;
		step = "QUERYBUF";
		if (xioctl(c->fd, VIDIOC_QUERYBUF, &b) < 0)
			goto fail;
		c->len[i] = pl[0].length;
		c->mem[i] = mmap(NULL, c->len[i], PROT_READ | PROT_WRITE, MAP_SHARED, c->fd, pl[0].m.mem_offset);
		step = "mmap";
		if (c->mem[i] == MAP_FAILED) {
			c->mem[i] = NULL;
			goto fail;
		}
		step = "QBUF";
		if (cam_queue(c, i) < 0)
			goto fail;
	}
	c->dsize = ((size_t)c->w * c->plane_h * 3 / 2 + 4095) & ~(size_t)4095;
	step = "ION";
	for (int i = 0; i < NDISP; i++)
		if ((c->dfd[i] = ion_buffer(c->dsize, &c->dmem[i])) < 0)
			goto fail;
	step = "STREAMON";
	if (xioctl(c->fd, VIDIOC_STREAMON, &type) < 0)
		goto fail;
	logmsg("capturing %dx%d from %s", c->w, c->h, cfg.device);
	return 0;
fail:
	logmsg("capture setup (%s): %s", step, strerror(errno));
	cam_stop(c);
	return -1;
}

/* Copy the newest frame into the next display buffer (round robin over three, so the one on screen
 * and the one latched for the next vsync are never written) and show it. */
static void cam_frame(struct cam *c)
{
	struct v4l2_plane pl[VIDEO_MAX_PLANES] = { { 0 } };
	struct v4l2_buffer b = { 0 };
	size_t n;

	b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
	b.memory = V4L2_MEMORY_MMAP;
	b.m.planes = pl;
	b.length = VIDEO_MAX_PLANES;
	if (xioctl(c->fd, VIDIOC_DQBUF, &b) < 0)
		return;
	n = (size_t)c->w * c->plane_h * 3 / 2;
	if (n > c->len[b.index])
		n = c->len[b.index];
	memcpy(c->dmem[c->next], c->mem[b.index], n);
	{	/* write the copy out of the CPU cache before the display reads it */
		struct ion_fd_data sy = { .fd = c->dfd[c->next] };
		ioctl(ion, ION_IOC_SYNC, &sy);
	}
	if (c->frames == 50 && getenv("FACIA_REAR_DUMP")) {
		FILE *f = fopen(getenv("FACIA_REAR_DUMP"), "w");
		if (f) {
			fwrite(c->dmem[c->next], 1, n, f);
			fclose(f);
		}
	}
	cam_queue(c, b.index);
	layer_set(1, c->dfd[c->next], c->w, c->h, c->plane_h);
	c->next = (c->next + 1) % NDISP;
	if (c->frames++ == 0)
		logmsg("first frame on screen");
}

#define AA_FLAG "/facia/tmp/facia-rear.on"
#define AA_VIDEO "/facia/tmp/facia-aa.video"

/* Signal every process called NAME; returns how many. */
static int proc_signal(const char *name, int sig)
{
	DIR *d = opendir("/proc");
	struct dirent *e;
	int n = 0;

	if (!d)
		return 0;
	while ((e = readdir(d))) {
		char path[300], comm[32] = "";
		FILE *f;
		if (e->d_name[0] < '1' || e->d_name[0] > '9')
			continue;
		snprintf(path, sizeof(path), "/proc/%s/comm", e->d_name);
		if (!(f = fopen(path, "r")))
			continue;
		if (fgets(comm, sizeof(comm), f)) {
			comm[strcspn(comm, "\n")] = 0;
			if (!strcmp(comm, name) && kill(atoi(e->d_name), sig) == 0)
				n++;
		}
		fclose(f);
	}
	closedir(d);
	return n;
}

static void aa_hold(int hold)
{
	if (hold) {
		FILE *f = fopen(AA_FLAG, "w");
		if (f)
			fclose(f);
		usleep(50000);	/* let a frame facia-aa is putting up land before ours */
	} else {
		char st[16] = "";
		FILE *f;
		unlink(AA_FLAG);
		if ((f = fopen(AA_VIDEO, "r"))) {
			if (fscanf(f, "%15s", st) != 1)
				st[0] = 0;
			fclose(f);
		}
		if (!strcmp(st, "shown") && proc_signal("facia-aa", SIGUSR1) > 0)
			logmsg("Android Auto back");
	}
}

static void write_state(const char *s)
{
	FILE *f = fopen("/tmp/facia-rear.state.new", "w");
	if (!f)
		return;
	fprintf(f, "%s\n", s);
	fclose(f);
	rename("/tmp/facia-rear.state.new", "/tmp/facia-rear.state");
}

int main(int argc, char **argv)
{
	const char *conf = NULL;
	int c, can = -1, touch = -1, shown = 0, in_reverse = 0;
	int64_t last_seen = 0, reverse_until = 0, next_can_try = 0;
	struct cam cam = { .fd = -1 };
	struct sigaction sa = { .sa_handler = on_signal };

	while ((c = getopt(argc, argv, "f:v")) != -1) {
		if (c == 'f')
			conf = optarg;
		else if (c == 'v')
			verbose = 1;
		else {
			fprintf(stderr, "usage: facia-rear [-f car.conf] [-v]\n");
			return 2;
		}
	}
	setvbuf(stderr, NULL, _IOLBF, 0);
	load_config(conf);
	sigaction(SIGUSR1, &sa, NULL);
	sigaction(SIGUSR2, &sa, NULL);
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);
	if ((disp = open("/dev/disp", O_RDWR | O_CLOEXEC)) < 0) {
		logmsg("/dev/disp: %s", strerror(errno));
		return 1;
	}
	unlink(AA_FLAG);
	write_state("hidden");
	if (cfg.can_id >= 0)
		logmsg("reverse = %s id 0x%lx bits %d..%d == %ld (hold %d ms)", cfg.iface, cfg.can_id,
		       cfg.start_bit, cfg.start_bit + cfg.bits - 1, cfg.value, cfg.hold_ms);
	else
		logmsg("no rear_can_id in car.conf: camera only on SIGUSR1");

	while (!quit) {
		struct pollfd p[2];
		int np = 0, want;
		int64_t t = now_ms();

		if (cfg.can_id >= 0 && can < 0 && t >= next_can_try) {
			if ((can = can_open()) >= 0)
				logmsg("listening on %s", cfg.iface);
			else
				next_can_try = t + 2000;
		}
		if (can >= 0)
			p[np++] = (struct pollfd){ .fd = can, .events = POLLIN };
		if (cam.fd >= 0)
			p[np++] = (struct pollfd){ .fd = cam.fd, .events = POLLIN };
		if (poll(p, np, cam.fd >= 0 ? 10 : 100) < 0 && errno != EINTR)
			break;
		t = now_ms();

		for (int i = 0; i < np; i++) {
			if (!(p[i].revents & (POLLIN | POLLERR | POLLHUP)))
				continue;
			if (p[i].fd == can) {
				struct can_frame fr;
				if (p[i].revents & (POLLERR | POLLHUP)) {
					logmsg("%s went away", cfg.iface);
					close(can);
					can = -1;
					continue;
				}
				while (read(can, &fr, sizeof(fr)) == sizeof(fr)) {
					long v = extract(fr.data, fr.can_dlc);
					int r = v == cfg.value;
					last_seen = t;
					if (r)
						reverse_until = t + cfg.hold_ms;
					if (r != in_reverse || verbose)
						logmsg("signal %ld: %s", v, r ? "reverse" : "not reverse");
					in_reverse = r;
				}
			}
		}
		if (cam.fd >= 0)	/* sunxi-vin's poll doesn't report frames reliably: just try */
			cam_frame(&cam);
		if (in_reverse && t - last_seen > cfg.timeout_ms) {
			logmsg("no frame for %d ms: not reverse", cfg.timeout_ms);
			in_reverse = 0;
		}
		if (force_changed) {
			force_changed = 0;
			logmsg(forced ? "SIGUSR1: showing the camera" : "SIGUSR2: following CAN");
		}

		want = forced || in_reverse || t < reverse_until;
		if (want && !shown) {
			aa_hold(1);
			if (cam_start(&cam) == 0) {
				if ((touch = touch_open()) >= 0 && ioctl(touch, EVIOCGRAB, 1) < 0) {
					close(touch);
					touch = -1;
				}
				shown = 1;
				write_state("shown");
			} else {
				aa_hold(0);
				usleep(500000);	/* camera not there yet: try again shortly */
			}
		} else if (!want && shown) {
			layer_set(0, -1, 0, 0, 0);
			usleep(40000);	/* let the display let go of the buffers (a vsync or two) */
			cam_stop(&cam);
			aa_hold(0);
			if (touch >= 0) {
				ioctl(touch, EVIOCGRAB, 0);
				close(touch);
				touch = -1;
			}
			shown = 0;
			write_state("hidden");
			logmsg("hidden");
		}
	}
	if (shown) {
		layer_set(0, -1, 0, 0, 0);
		usleep(40000);
		cam_stop(&cam);
		aa_hold(0);
	}
	write_state("hidden");
	return 0;
}
