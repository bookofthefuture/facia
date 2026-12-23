/*
 * camtest: grab NV12 frames from a sunxi-vin capture node, show them on /dev/fb0 and save one.
 *   camtest [-d /dev/video0] [-n frames] [-w 1280] [-h 720] [-o /mnt/sd/frame.nv12] [-r]
 * -r: capture raw 10-bit Bayer (BGGR, 16 bits per pixel), bypassing the ISP; preview by 2x2 demosaic.
 * -g N: preview gain (raw preview: out = (in - black) * N / 4), -b N: raw black level.
 * -a: auto exposure (sensor reg 0x01/0x02 over /dev/i2c-1 @0x40, 10 ms steps against 50 Hz flicker).
 *     In NV12 (ISP) mode it steers by mean luma; in raw mode by mean green, and also does
 *     auto white balance and auto preview gain (raw mode only). -s: print frame statistics.
 */
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <linux/videodev2.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <linux/i2c-dev.h>

#define NBUF 4
static int xioctl(int fd, unsigned long req, void *arg)
{
	int r;
	do r = ioctl(fd, req, arg); while (r < 0 && errno == EINTR);
	return r;
}
#define CHECK(x) do { if ((x) < 0) { perror(#x); return 1; } } while (0)

static inline uint8_t clip(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }

/* Sensor access for auto exposure: the p1 sensor sits on i2c-1 at 0x40 (owned by the driver: force). */
static int i2c_fd = -1;
static int sensor_wr(int reg, int val)
{
	uint8_t b[2] = { reg, val };
	return write(i2c_fd, b, 2) == 2 ? 0 : -1;
}
static void set_exposure(int lines)
{
	sensor_wr(0x01, lines & 0xff);
	sensor_wr(0x02, (lines >> 8) & 0xff);
}
/* Gain reg 0x00 (measured): gain = 2^(v >> 4) * (16 + (v & 15)) / 16. g16 = gain * 16, 16..512. */
static int gain_reg(int g16)
{
	int e = 0;

	while (g16 >= 32 && e < 5) { g16 >>= 1; e++; }
	if (g16 > 31) g16 = 31;
	return e << 4 | (g16 - 16);
}

/* Exposure state. Line time = hts / pclk = 1600 / 36 MHz = 44.4 us; 10 ms = 225 lines; max = vts - 4. */
static const int line10ms = 225, exp_max = 746;
static int exposure = 225, again = 16;	/* lines; analogue gain Q4 */

/*
 * One AE step: meas is the measured level, target the wanted level, satpct the % of saturated samples.
 * power 1 for linear (raw) data, 2 for gamma-encoded ISP output. Exposure first, in 10 ms steps, then gain.
 */
static void ae_step(int meas, int target, int satpct, int power)
{
	long total = (long)exposure * again, want;

	if (meas < 1)
		meas = 1;
	if (power == 2 && meas * 100 > target * 92 && meas * 100 < target * 108 && satpct <= 5)
		return;	/* dead band against hunting through the ISP's gamma */
	want = total * target / meas;
	if (power == 2)
		want = want * target / meas;
	if (satpct > 5) want = total * 2 / 3;
	if (want > total * 2) want = total * 2;
	if (want < total / 2) want = total / 2;
	int e = want / 16, g = 16;
	int emax = exp_max / line10ms * line10ms;
	if (e > emax) { e = emax; g = want / e; }
	else if (e >= line10ms) { e = e / line10ms * line10ms; g = want / e; }
	if (e < 4) e = 4;
	if (g < 16) g = 16;
	if (g > 512) g = 512;
	if (e != exposure) { exposure = e; set_exposure(exposure); }
	if (g != again) { again = g; sensor_wr(0x00, gain_reg(again)); }
}

int main(int argc, char **argv)
{
	const char *dev = "/dev/video0", *out = "/mnt/sd/frame.nv12";
	int frames = 150, w = 1280, h = 720, c, i, raw = 0, gain = 4, black = 0, ae = 0, stats = 0;

	while ((c = getopt(argc, argv, "d:n:w:h:o:rg:b:as")) != -1) {
		if (c == 'r') raw = 1;
		else if (c == 'g') gain = atoi(optarg);
		else if (c == 'b') black = atoi(optarg);
		else if (c == 'a') ae = 1;
		else if (c == 's') stats = 1;
		if (c == 'd') dev = optarg;
		else if (c == 'n') frames = atoi(optarg);
		else if (c == 'w') w = atoi(optarg);
		else if (c == 'h') h = atoi(optarg);
		else if (c == 'o') out = optarg;
	}

	setvbuf(stdout, NULL, _IOLBF, 0);
	int fd = open(dev, O_RDWR);
	CHECK(fd);
	struct v4l2_capability cap = {0};
	CHECK(xioctl(fd, VIDIOC_QUERYCAP, &cap));
	printf("%s: driver %s card %s caps 0x%x\n", dev, cap.driver, cap.card, cap.capabilities);

	int input = 0;
	CHECK(xioctl(fd, VIDIOC_S_INPUT, &input));

	struct v4l2_format fmt = {0};
	fmt.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
	fmt.fmt.pix_mp.width = w;
	fmt.fmt.pix_mp.height = h;
	fmt.fmt.pix_mp.pixelformat = raw ? V4L2_PIX_FMT_SBGGR10 : V4L2_PIX_FMT_NV12;
	fmt.fmt.pix_mp.field = V4L2_FIELD_NONE;
	CHECK(xioctl(fd, VIDIOC_S_FMT, &fmt));
	w = fmt.fmt.pix_mp.width; h = fmt.fmt.pix_mp.height;
	printf("format %dx%d planes %d fourcc %.4s stride %u size %u\n", w, h, fmt.fmt.pix_mp.num_planes,
	       (char *)&fmt.fmt.pix_mp.pixelformat, fmt.fmt.pix_mp.plane_fmt[0].bytesperline,
	       fmt.fmt.pix_mp.plane_fmt[0].sizeimage);
	int stride = fmt.fmt.pix_mp.plane_fmt[0].bytesperline;
	if (stride <= 0)	/* sunxi-vin leaves bytesperline at 0 for raw formats */
		stride = raw ? w * 2 : w;

	struct v4l2_requestbuffers req = {0};
	req.count = NBUF; req.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE; req.memory = V4L2_MEMORY_MMAP;
	CHECK(xioctl(fd, VIDIOC_REQBUFS, &req));

	void *mem[NBUF]; size_t len[NBUF];
	for (i = 0; i < (int)req.count; i++) {
		struct v4l2_plane pl[VIDEO_MAX_PLANES] = {{0}};
		struct v4l2_buffer b = {0};
		b.type = req.type; b.memory = V4L2_MEMORY_MMAP; b.index = i;
		b.m.planes = pl; b.length = VIDEO_MAX_PLANES;
		CHECK(xioctl(fd, VIDIOC_QUERYBUF, &b));
		len[i] = pl[0].length;
		mem[i] = mmap(NULL, len[i], PROT_READ | PROT_WRITE, MAP_SHARED, fd, pl[0].m.mem_offset);
		if (mem[i] == MAP_FAILED) { perror("mmap"); return 1; }
		CHECK(xioctl(fd, VIDIOC_QBUF, &b));
	}

	int fb = open("/dev/fb0", O_RDWR);
	struct fb_var_screeninfo vi; struct fb_fix_screeninfo fi;
	uint8_t *fbm = NULL;
	if (fb >= 0 && !ioctl(fb, FBIOGET_VSCREENINFO, &vi) && !ioctl(fb, FBIOGET_FSCREENINFO, &fi))
		fbm = mmap(NULL, fi.line_length * vi.yres, PROT_READ | PROT_WRITE, MAP_SHARED, fb, 0);

	enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
	CHECK(xioctl(fd, VIDIOC_STREAMON, &type));

	int wb_r = 256, wb_b = 256, pgain = gain * 64;	/* Q8 */
	if (ae) {
		i2c_fd = open("/dev/i2c-1", O_RDWR);
		if (i2c_fd < 0 || ioctl(i2c_fd, I2C_SLAVE_FORCE, 0x40) < 0) { perror("i2c-1"); ae = 0; }
		else { set_exposure(exposure); sensor_wr(0x00, 0); }
	}

	for (int n = 0; n < frames; n++) {
		struct v4l2_plane pl[VIDEO_MAX_PLANES] = {{0}};
		struct v4l2_buffer b = {0};
		b.type = type; b.memory = V4L2_MEMORY_MMAP; b.m.planes = pl; b.length = VIDEO_MAX_PLANES;
		CHECK(xioctl(fd, VIDIOC_DQBUF, &b));
		const uint8_t *y = mem[b.index], *uv = y + w * h;
		if (n == 0 || n % 30 == 0)
			printf("frame %d bytes %u seq %u\n", n, pl[0].bytesused, b.sequence);
		if (raw && (ae || stats)) {	/* sample every 8th 2x2 cell */
			const uint8_t *base = mem[b.index];
			long sb = 0, sg = 0, sr = 0, cnt = 0, sat = 0;
			for (int yy = 0; yy < h; yy += 16) {
				const uint16_t *r0 = (const uint16_t *)(base + yy * stride);
				const uint16_t *r1 = (const uint16_t *)(base + (yy + 1) * stride);
				for (int xx = 0; xx < w; xx += 16) {
					sb += r0[xx]; sg += r0[xx + 1]; sr += r1[xx + 1]; cnt++;
					if (r0[xx + 1] > 1000) sat++;
				}
			}
			int mb = sb / cnt - black, mg = sg / cnt - black, mr = sr / cnt - black;
			if (mb < 1)
				mb = 1;
			if (mg < 1)
				mg = 1;
			if (mr < 1)
				mr = 1;
			if (ae && n % 3 == 0)	/* target green mean ~ 180 of 1023 (about 18% grey) */
				ae_step(mg, 180, sat * 100 / cnt, 1);
			if (ae) {	/* grey-world white balance, smoothed; preview gain to put green at ~110/255 */
				wb_r = (wb_r * 7 + (256 * mg / mr)) / 8;
				wb_b = (wb_b * 7 + (256 * mg / mb)) / 8;
				int pg = 110 * 256 / mg * 4;	/* out = (in-black) * pg / 1024 */
				if (pg > 64 * 256) pg = 64 * 256;
				pgain = (pgain * 7 + pg) / 8;
			}
			if (stats && n % 15 == 0)
				printf("frame %d mean B %d G %d R %d sat %ld%% exp %d gain %d/16 wb r %d b %d pgain %d\n",
				       n, mb, mg, mr, sat * 100 / cnt, exposure, again, wb_r, wb_b, pgain);
		}
		if (!raw && (ae || stats)) {	/* NV12 from the ISP: statistics over a 16-pixel grid */
			/* chroma: mean |U-128|+|V-128| (colourfulness); sharp: mean |Y(x+1)-Y(x)|;
			 * motion: mean |Y - Y of the previous frame| at the same points (scrolling or smearing in a
			 * still scene shows up here). */
			static uint8_t prev[(1920 / 16 + 1) * (1080 / 16 + 1)];
			static int have_prev;
			long sy = 0, cnt = 0, sat = 0, su = 0, sv = 0, chroma = 0, sharp = 0, motion = 0;
			int k = 0;
			for (int yy = 0; yy < h; yy += 16)
				for (int xx = 0; xx < w; xx += 16, k++) {
					int v = y[yy * w + xx], u = uv[(yy / 2) * w + xx], vv = uv[(yy / 2) * w + xx + 1];
					sy += v; cnt++;
					if (v > 250) sat++;
					su += u; sv += vv;
					chroma += abs(u - 128) + abs(vv - 128);
					sharp += abs(y[yy * w + xx + 1] - v);
					if (k < (int)sizeof(prev)) {
						if (have_prev) motion += abs(v - prev[k]);
						prev[k] = v;
					}
				}
			have_prev = 1;
			if (ae && n % 6 == 0)	/* target mean luma ~ 110 of 255; the ISP shows a change ~4 frames later */
				ae_step(sy / cnt, 110, sat * 100 / cnt, 2);
			if (stats && n % 15 == 0)
				printf("frame %d mean Y %ld U %ld V %ld sat %ld%% exp %d gain %d/16 chroma %.1f sharp %.1f motion %.1f\n",
				       n, sy / cnt, su / cnt, sv / cnt, sat * 100 / cnt, exposure, again,
				       (double)chroma / cnt, (double)sharp / cnt, (double)motion / cnt);
		}
		if (fbm && raw) {	/* BGGR 16-bit: each 2x2 cell -> one RGB pixel, values >> 2 */
			int ow = vi.xres, oh = ow * h / w, oy = (vi.yres - oh) / 2;
			const uint8_t *base = mem[b.index];
			for (int dy = 0; dy < oh; dy++) {
				int sy = (dy * h / oh) & ~1;
				const uint16_t *r0 = (const uint16_t *)(base + sy * stride);
				const uint16_t *r1 = (const uint16_t *)(base + (sy + 1) * stride);
				uint32_t *row = (uint32_t *)(fbm + (dy + oy) * fi.line_length);
				for (int dx = 0; dx < ow; dx++) {
					int sx = (dx * w / ow) & ~1;
					int bl, g, r;
					if (ae) {
						g = ((r0[sx + 1] + r1[sx]) / 2 - black) * pgain >> 10;
						bl = ((r0[sx] - black) * wb_b >> 8) * pgain >> 10;
						r = ((r1[sx + 1] - black) * wb_r >> 8) * pgain >> 10;
					} else {
						bl = (r0[sx] - black) * gain / 4;
						g = ((r0[sx + 1] + r1[sx]) / 2 - black) * gain / 4;
						r = (r1[sx + 1] - black) * gain / 4;
					}
					row[dx] = 0xff000000 | clip(r) << 16 | clip(g) << 8 | clip(bl);
				}
			}
		} else if (fbm) {	/* scale to the 1024x600 screen (nearest), letterboxed 1024x576 */
			int ow = vi.xres, oh = ow * h / w, oy = (vi.yres - oh) / 2;
			for (int dy = 0; dy < oh; dy++) {
				int sy = dy * h / oh;
				uint32_t *row = (uint32_t *)(fbm + (dy + oy) * fi.line_length);
				for (int dx = 0; dx < ow; dx++) {
					int sx = dx * w / ow;
					int Y = y[sy * w + sx] - 16, U = uv[(sy / 2) * w + (sx & ~1)] - 128,
					    V = uv[(sy / 2) * w + (sx & ~1) + 1] - 128;
					int r = (298 * Y + 409 * V + 128) >> 8, g = (298 * Y - 100 * U - 208 * V + 128) >> 8,
					    bl = (298 * Y + 516 * U + 128) >> 8;
					row[dx] = 0xff000000 | clip(r) << 16 | clip(g) << 8 | clip(bl);
				}
			}
		}
		if (n == frames - 1) {
			FILE *f = fopen(out, "wb");
			if (f) { fwrite(y, 1, raw ? pl[0].bytesused : w * h * 3 / 2, f); fclose(f); printf("saved %s\n", out); }
		}
		CHECK(xioctl(fd, VIDIOC_QBUF, &b));
	}
	xioctl(fd, VIDIOC_STREAMOFF, &type);
	return 0;
}
