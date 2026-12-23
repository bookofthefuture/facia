/*
 * cedar-play: decode an H.264 Annex-B elementary stream on the Allwinner Cedar video engine
 * and show it on a hardware display layer (scaled to the screen), with no CPU copies:
 * the decoder's dma-buf goes straight to the display engine.
 *
 * Test bed for the Android Auto video path, where each phone message is one access unit.
 *
 *   cedar-play FILE.h264 [fps]     (fps 0 = as fast as possible; default 30)
 */
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "cedar_video.h"

static volatile int stop;
static void on_signal(int s) { (void)s; stop = 1; }

static double now(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}

/* Next start code (00 00 01) at or after p; returns end if none. */
static const uint8_t *next_start(const uint8_t *p, const uint8_t *end)
{
	for (; p + 3 <= end; p++)
		if (p[0] == 0 && p[1] == 0 && p[2] == 1)
			return p;
	return end;
}

int main(int argc, char **argv)
{
	if (argc < 2) {
		fprintf(stderr, "usage: %s FILE.h264 [fps]\n", argv[0]);
		return 2;
	}
	double fps = argc > 2 ? atof(argv[2]) : 30;

	int fd = open(argv[1], O_RDONLY);
	struct stat st;
	if (fd < 0 || fstat(fd, &st) < 0) {
		perror(argv[1]);
		return 1;
	}
	const uint8_t *data = mmap(NULL, st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
	if (data == MAP_FAILED) {
		perror("mmap");
		return 1;
	}
	const uint8_t *end = data + st.st_size;

	signal(SIGINT, on_signal);
	signal(SIGTERM, on_signal);

	struct cedar_video *cv = cedar_video_open();
	if (!cv)
		return 1;

	/* Access units: gather NALs until a slice (type 1 or 5) has been added, then send the
	 * lot as one frame, as Android Auto does. Assumes one slice per picture. */
	const uint8_t *p = next_start(data, end);
	int frames = 0, shown = 0;
	double t0 = now(), next_due = t0;
	while (p < end && !stop) {
		const uint8_t *au = p;
		for (;;) {
			int type = p[3] & 0x1f;
			p = next_start(p + 3, end);
			/* include a leading zero of a 4-byte start code in the next NAL */
			if (p < end && p > au && p[-1] == 0)
				p--;
			if (type == 1 || type == 5 || p >= end)
				break;
		}
		if (cedar_video_decode(cv, au, p - au, frames * 33333LL) < 0)
			break;
		frames++;
		while (p < end && !(p[0] == 0 && p[1] == 0 && p[2] == 1))
			p++;

		shown += cedar_video_show_latest(cv);
		if (fps > 0) {
			next_due += 1.0 / fps;
			double wait = next_due - now();
			if (wait > 0)
				usleep((useconds_t)(wait * 1e6));
		}
		if (frames % 150 == 0)
			fprintf(stderr, "cedar-play: %d frames decoded, %d shown, %.1f fps\n",
				frames, shown, frames / (now() - t0));
	}
	double dt = now() - t0;
	fprintf(stderr, "cedar-play: done: %d frames decoded, %d shown in %.2f s (%.1f fps)\n",
		frames, shown, dt, frames / dt);
	cedar_video_close(cv);
	return 0;
}
