/* Facia: the car's dashboard app. LVGL on the framebuffer (board) or headless (PC, for screenshots).
 *
 *   facia-dash [-i IFACE] [-n NODE] [-d FILE.dbc]...           on the board: /dev/fb0 + the touch screen
 *   facia-dash --headless [--shot FILE.ppm] [--at MS] [--tap X,Y@MS]... [--tab N] [-i vcan0]
 *        render without a screen, save a screenshot at MS milliseconds, then exit (for testing on a PC)
 */
#include "app.h"

#include "lvgl.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define DEFAULT_DBC "/usr/share/zcan/ev.dbc"

struct app app;

static uint32_t tick_ms(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* ---------- headless backend ---------- */

#define HL_W 1024
#define HL_H 600
static uint8_t *hl_buf;

static void hl_flush(lv_display_t *d, const lv_area_t *a, uint8_t *px)
{
	lv_display_flush_ready(d);
}

static int save_ppm(const char *path)
{
	FILE *f = fopen(path, "wb");

	if (!f)
		return -1;
	fprintf(f, "P6\n%d %d\n255\n", HL_W, HL_H);
	for (int i = 0; i < HL_W * HL_H; i++) {
		uint8_t rgb[3] = { hl_buf[4 * i + 2], hl_buf[4 * i + 1], hl_buf[4 * i] };
		fwrite(rgb, 3, 1, f);
	}
	return fclose(f);
}

static struct tap { int x, y, at; } taps[32];
static int ntaps;
static uint32_t t_start;

static void hl_read(lv_indev_t *in, lv_indev_data_t *data)
{
	uint32_t t = tick_ms() - t_start;

	data->state = LV_INDEV_STATE_RELEASED;
	for (int i = 0; i < ntaps; i++)
		if (t >= (uint32_t)taps[i].at && t < (uint32_t)taps[i].at + 100) {	/* 100 ms press */
			data->point.x = taps[i].x;
			data->point.y = taps[i].y;
			data->state = LV_INDEV_STATE_PRESSED;
			return;
		}
	if (ntaps) {	/* keep the last point so the release lands where the press was */
		static lv_point_t last;
		for (int i = 0; i < ntaps; i++)
			if (t >= (uint32_t)taps[i].at)
				last = (lv_point_t){ taps[i].x, taps[i].y };
		data->point = last;
	}
}

/* ---------- board backend ---------- */

/* The touch screen's /dev/input/eventN, found by name (Goodix GT911). */
static const char *find_touch(void)
{
	static char path[300];
	DIR *d = opendir("/sys/class/input");
	struct dirent *e;

	while (d && (e = readdir(d))) {
		char p[320], name[128] = "";
		FILE *f;
		if (strncmp(e->d_name, "event", 5))
			continue;
		snprintf(p, sizeof(p), "/sys/class/input/%s/device/name", e->d_name);
		if ((f = fopen(p, "r"))) {
			if (!fgets(name, sizeof(name), f))
				name[0] = 0;
			fclose(f);
		}
		if (strcasestr(name, "goodix") || strcasestr(name, "gt9") || strcasestr(name, "touch")) {
			snprintf(path, sizeof(path), "/dev/input/%s", e->d_name);
			closedir(d);
			return path;
		}
	}
	if (d)
		closedir(d);
	return NULL;
}

static void usage(void)
{
	fprintf(stderr, "usage: facia-dash [-i IFACE] [-n NODE] [-d FILE.dbc]... [--headless [--shot F.ppm] [--at MS] "
			"[--tap X,Y@MS]...] [--screen splash|home|workshop|perf|music] [--tab N] [--car NAME]\n");
	exit(2);
}

int main(int argc, char **argv)
{
	const char *iface = getenv("ZCAN_IF") ? getenv("ZCAN_IF") : "can0";
	const char *dbcs[8], *shot = NULL, *screen = NULL, *car = getenv("GTDASH_CAR");
	int ndbc = 0, node = getenv("ZCAN_NODE") ? atoi(getenv("ZCAN_NODE")) : 3, headless = 0, at = 3000, tab = 0;

	for (int i = 1; i < argc; i++) {
		const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
		if (!strcmp(a, "-i") && v)
			iface = argv[++i];
		else if (!strcmp(a, "-n") && v)
			node = atoi(argv[++i]);
		else if (!strcmp(a, "-d") && v && ndbc < 8)
			dbcs[ndbc++] = argv[++i];
		else if (!strcmp(a, "--headless"))
			headless = 1;
		else if (!strcmp(a, "--shot") && v)
			shot = argv[++i];
		else if (!strcmp(a, "--at") && v)
			at = atoi(argv[++i]);
		else if (!strcmp(a, "--screen") && v)
			screen = argv[++i];
		else if (!strcmp(a, "--car") && v)
			car = argv[++i];
		else if (!strcmp(a, "--tab") && v)
			tab = atoi(argv[++i]);
		else if (!strcmp(a, "--tap") && v && ntaps < 32) {
			if (sscanf(argv[++i], "%d,%d@%d", &taps[ntaps].x, &taps[ntaps].y, &taps[ntaps].at) != 3)
				usage();
			ntaps++;
		} else
			usage();
	}
	if (!ndbc)
		dbcs[ndbc++] = !access(DEFAULT_DBC, R_OK) ? DEFAULT_DBC
			       : !access("docs/can/dbc/ev.dbc", R_OK) ? "docs/can/dbc/ev.dbc" : "../docs/can/dbc/ev.dbc";

	memset(&app.bus, 0, sizeof(app.bus));
	if (bus_open(&app.bus, iface))
		fprintf(stderr, "facia-dash: cannot open %s (no CAN yet; the screens will say so)\n", iface);
	for (int i = 0; i < ndbc; i++)
		if (bus_load_dbc(&app.bus, dbcs[i]) < 0)
			fprintf(stderr, "facia-dash: cannot read %s\n", dbcs[i]);
	vcu_start(&app.vcu, iface, node);

	lv_init();
	lv_tick_set_cb(tick_ms);
	t_start = tick_ms();
	if (headless) {
		lv_display_t *d = lv_display_create(HL_W, HL_H);
		lv_indev_t *in;
		hl_buf = calloc(HL_W * HL_H, 4);
		lv_display_set_color_format(d, LV_COLOR_FORMAT_XRGB8888);
		lv_display_set_buffers(d, hl_buf, NULL, HL_W * HL_H * 4, LV_DISPLAY_RENDER_MODE_DIRECT);
		lv_display_set_flush_cb(d, hl_flush);
		in = lv_indev_create();
		lv_indev_set_type(in, LV_INDEV_TYPE_POINTER);
		lv_indev_set_read_cb(in, hl_read);
	} else {
		lv_display_t *d = lv_linux_fbdev_create();
		const char *touch = find_touch();
		lv_linux_fbdev_set_file(d, getenv("GTDASH_FB") ? getenv("GTDASH_FB") : "/dev/fb0");
		if (touch)
			lv_evdev_create(LV_INDEV_TYPE_POINTER, touch);
		else
			fprintf(stderr, "facia-dash: no touch screen found\n");
	}

	ui_create(screen, tab, car);
	for (;;) {
		uint32_t wait;
		bus_poll(&app.bus);
		wait = lv_timer_handler();
		if (headless && shot && tick_ms() - t_start >= (uint32_t)at) {
			lv_refr_now(NULL);
			if (save_ppm(shot))
				perror(shot);
			return 0;
		}
		usleep((wait > 10 ? 10 : wait) * 1000);	/* poll the bus at least every 10 ms */
	}
}
