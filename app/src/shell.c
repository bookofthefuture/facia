/* The consumer side: boot splash, status bar, home screen of cards, and the apps behind them.
 * The technical screens (Workshop) live in ui.c. */
#include <unistd.h>
#include "app.h"
#include "can.h"
#include "theme.h"
#if FACIA_MUSIC
#include "music.h"
#endif
#include "brand.h"
#include "gps.h"
#include "accel.h"

#include <dirent.h>
#include <sys/stat.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

static int cam_recording(void);

/* ---------- car profile ---------- */

struct profile {
	char name[64];		/* the car's name: "GT", "Spyder" ("" for none) */
	int range_miles;	/* full-charge range, for the estimate on the Car card */
	double zero60_target;	/* seconds */
};
static struct profile car = { "", 200, 6.0 };

static void profile_load(const char *override)
{
	static const char *paths[] = { "/mnt/sd/car.conf", "/etc/facia/car.conf", "car.conf" };
	char line[128];

	for (unsigned i = 0; i < sizeof(paths) / sizeof(paths[0]); i++) {
		FILE *f = fopen(paths[i], "r");
		if (!f)
			continue;
		while (fgets(line, sizeof(line), f)) {
			char k[32], v[64];
			if (line[0] == '#' || sscanf(line, " %31[^= ] = %63[^\n]", k, v) != 2)
				continue;
			if (!strcasecmp(k, "name"))
				snprintf(car.name, sizeof(car.name), "%s", v);
			else if (!strcasecmp(k, "range_miles"))
				car.range_miles = atoi(v);
			else if (!strcasecmp(k, "zero60_target"))
				car.zero60_target = atof(v);
		}
		fclose(f);
		break;
	}
	if (override)
		snprintf(car.name, sizeof(car.name), "%s", override);
}

/* NAME in capitals (wordmarks), in a rotating static buffer */
static const char *upper(const char *name)
{
	static char buf[2][64];
	static int k;
	char *b = buf[k++ & 1];
	snprintf(b, sizeof buf[0], "%s", name);
	for (char *p = b; *p; p++)
		if (*p >= 'a' && *p <= 'z')
			*p -= 32;
	return b;
}

/* ---------- screens and navigation ---------- */

static lv_obj_t *scr_home, *scr_workshop, *scr_perf, *scr_soon, *scr_aa, *scr_before_aa;
#if FACIA_MUSIC
static lv_obj_t *scr_music;
#endif
static lv_obj_t *bar, *bar_back, *bar_brand, *bar_title, *bar_clock;
static lv_obj_t *ind_rec, *ind_gps, *ind_phone, *ind_can;
static struct gps_now gps;	/* from facia-gps, polled by tick */

static lv_obj_t *screen_new(void)
{
	lv_obj_t *s = lv_obj_create(NULL);

	lv_obj_set_style_bg_color(s, C_BG, 0);
	lv_obj_set_style_text_color(s, C_TEXT, 0);
	lv_obj_remove_flag(s, LV_OBJ_FLAG_SCROLLABLE);
	return s;
}

/* The content area of a screen: everything below the status bar. */
static lv_obj_t *content(lv_obj_t *scr)
{
	lv_obj_t *c = lv_obj_create(scr);

	plain(c);
	lv_obj_set_pos(c, 0, BAR_H);
	lv_obj_set_size(c, LV_PCT(100), 600 - BAR_H);
	lv_obj_remove_flag(c, LV_OBJ_FLAG_SCROLLABLE);
	return c;
}

static void go(lv_obj_t *scr, const char *title)
{
	int home = scr == scr_home;

	if (lv_screen_active() != scr)
		lv_screen_load_anim(scr, LV_SCR_LOAD_ANIM_FADE_IN, 180, 0, false);
	if (home) {
		lv_obj_add_flag(bar_back, LV_OBJ_FLAG_HIDDEN);
		lv_obj_remove_flag(bar_brand, LV_OBJ_FLAG_HIDDEN);
	} else {
		lv_obj_remove_flag(bar_back, LV_OBJ_FLAG_HIDDEN);
		lv_obj_add_flag(bar_brand, LV_OBJ_FLAG_HIDDEN);
	}
	lv_label_set_text(bar_title, home ? "" : title);
}

static void back_clicked(lv_event_t *e)
{
	go(scr_home, "");
}

/* ---------- status bar (on the top layer, over every screen) ---------- */

static lv_obj_t *indicator(lv_obj_t *parent, const char *text)
{
	lv_obj_t *l = label(parent, &lv_font_montserrat_16, lv_color_hex(0x484f58), text);
	return l;
}

static void bar_create(void)
{
	lv_obj_t *right, *b;

	bar = lv_obj_create(lv_layer_top());
	plain(bar);
	lv_obj_set_size(bar, LV_PCT(100), BAR_H);
	lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
	lv_obj_set_style_bg_color(bar, C_BG, 0);
	lv_obj_set_style_pad_hor(bar, 16, 0);
	lv_obj_remove_flag(bar, LV_OBJ_FLAG_SCROLLABLE);

	bar_brand = lv_obj_create(bar);	/* logo, brand and car name, on the home screen */
	plain(bar_brand);
	lv_obj_set_size(bar_brand, LV_SIZE_CONTENT, LV_PCT(100));
	lv_obj_set_flex_flow(bar_brand, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(bar_brand, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_style_pad_column(bar_brand, 10, 0);
	lv_obj_remove_flag(bar_brand, LV_OBJ_FLAG_CLICKABLE);
	brand_logo(bar_brand, 30);
	b = label(bar_brand, &lv_font_montserrat_20, C_TEXT, "");
	lv_label_set_text_fmt(b, "%s%s%s", upper(brand.name), brand.name[0] && car.name[0] ? "  " : "", car.name);
	lv_obj_set_style_text_letter_space(b, 2, 0);

	bar_back = lv_button_create(bar);	/* "< Home" elsewhere */
	plain(bar_back);
	lv_obj_set_size(bar_back, 240, BAR_H);
	lv_obj_set_style_shadow_width(bar_back, 0, 0);
	lv_obj_set_style_outline_width(bar_back, 0, LV_STATE_FOCUS_KEY);
	lv_obj_set_style_outline_width(bar_back, 0, LV_STATE_FOCUSED);
	lv_obj_add_event_cb(bar_back, back_clicked, LV_EVENT_CLICKED, NULL);
	bar_title = label(bar_back, &lv_font_montserrat_20, C_TEXT, "");
	lv_obj_align(bar_title, LV_ALIGN_LEFT_MID, 28, 0);
	b = label(bar_back, &lv_font_montserrat_28, C_ACCENT, LV_SYMBOL_LEFT);
	lv_obj_align(b, LV_ALIGN_LEFT_MID, 0, 0);
	lv_obj_add_flag(bar_back, LV_OBJ_FLAG_HIDDEN);

	bar_clock = label(bar, &lv_font_montserrat_20, C_TEXT, "");
	lv_obj_align(bar_clock, LV_ALIGN_CENTER, 0, 0);

	right = lv_obj_create(bar);
	plain(right);
	lv_obj_set_size(right, LV_SIZE_CONTENT, LV_PCT(100));
	lv_obj_align(right, LV_ALIGN_RIGHT_MID, 0, 0);
	lv_obj_set_flex_flow(right, LV_FLEX_FLOW_ROW);
	/* START, not END: with END a content-sized row is only as wide as its last child, and the
	 * others land outside it and are clipped (the row itself sits at the right edge anyway) */
	lv_obj_set_flex_align(right, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_style_pad_column(right, 18, 0);
	lv_obj_remove_flag(right, LV_OBJ_FLAG_CLICKABLE);
	ind_rec = indicator(right, LV_SYMBOL_STOP " REC");
	ind_gps = indicator(right, LV_SYMBOL_GPS);
	ind_phone = indicator(right, LV_SYMBOL_WIFI);
	ind_can = indicator(right, "CAN");
}

static void bar_update(void)
{
	time_t t = time(NULL);
	struct tm tm;
	int64_t age = now_ms() - app.bus.last_rx_ms;

	localtime_r(&t, &tm);
	if (tm.tm_year + 1900 >= 2024)	/* the clock is only shown once it has been set */
		lv_label_set_text_fmt(bar_clock, "%02d:%02d", tm.tm_hour, tm.tm_min);
	else
		lv_label_set_text(bar_clock, "");
	lv_obj_set_style_text_color(ind_can, app.bus.fd < 0 ? C_BAD : (app.bus.last_rx_ms && age < STALE_MS) ? C_OK : C_WARN,
				    0);
	lv_obj_set_style_text_color(ind_rec, cam_recording() ? C_BAD : C_DIM, 0);
	/* GPS: grey none, amber looking for satellites, green fixed */
	lv_obj_set_style_text_color(ind_gps, !gps.present ? C_DIM : gps.fix ? C_OK : C_WARN, 0);
}

/* ---------- home ---------- */

static struct {
	lv_obj_t *soc, *soc_bar, *range, *power, *mode;
	lv_obj_t *aa_sub, *cam_sub;
	lv_obj_t *music_sub;
	lv_obj_t *cam_icon, *cam_img;	/* the Dashcam card's icon, and the live thumbnail that replaces it */
} home;

static lv_obj_t *card(lv_obj_t *parent, int col, int row, int cols, const char *icon, const char *title, lv_event_cb_t cb,
		      void *user)
{
	const int pad = 16, w = (1024 - pad * 5) / 4, h = (600 - BAR_H - pad * 3) / 2;
	lv_obj_t *c = lv_obj_create(parent), *l;

	lv_obj_set_pos(c, pad + col * (w + pad), pad + row * (h + pad));
	lv_obj_set_size(c, w * cols + pad * (cols - 1), h);
	lv_obj_set_style_bg_color(c, C_TILE, 0);
	lv_obj_set_style_bg_color(c, C_TILE2, LV_STATE_PRESSED);
	lv_obj_set_style_border_width(c, 0, 0);
	lv_obj_set_style_radius(c, 18, 0);
	lv_obj_set_style_pad_all(c, 20, 0);
	lv_obj_remove_flag(c, LV_OBJ_FLAG_SCROLLABLE);
	if (cb)
		lv_obj_add_event_cb(c, cb, LV_EVENT_CLICKED, user);
	if (icon) {
		l = label(c, &lv_font_montserrat_40, C_ACCENT, icon);
		lv_obj_align(l, LV_ALIGN_TOP_LEFT, 0, 0);
		lv_obj_remove_flag(l, LV_OBJ_FLAG_CLICKABLE);
	}
	l = label(c, &lv_font_montserrat_28, C_TEXT, title);
	lv_obj_align(l, LV_ALIGN_BOTTOM_LEFT, 0, -30);
	return c;
}

static lv_obj_t *card_sub(lv_obj_t *c, const char *text)
{
	lv_obj_t *l = label(c, &lv_font_montserrat_20, C_DIM, text);

	lv_obj_align(l, LV_ALIGN_BOTTOM_LEFT, 0, 0);
	return l;
}

static void toast(const char *text)
{
	lv_obj_t *mb = lv_msgbox_create(NULL);

	lv_msgbox_add_text(mb, text);
	lv_msgbox_add_close_button(mb);
	lv_obj_set_width(mb, 560);
}

static void open_workshop(lv_event_t *e)
{
	go(scr_workshop, "Workshop");
}

static void open_perf(lv_event_t *e)
{
	go(scr_perf, "Performance");
}

#if FACIA_MUSIC
static void open_music(lv_event_t *e)
{
	music_shown();
	go(scr_music, "Music");
}
#endif

static __attribute__((unused)) void open_soon(lv_event_t *e)
{
	lv_obj_t *c = lv_obj_get_child(scr_soon, 0), *l = lv_obj_get_child(c, 0);

	lv_label_set_text_fmt(l, "%s is coming.\n\nIt is planned but not built yet.",
			      (const char *)lv_event_get_user_data(e));
	go(scr_soon, lv_event_get_user_data(e));
}

/* ---------- Android Auto (facia-aa, in the userland chroot at /facia) ---------- */

#define AA_STATE "/facia/tmp/facia-aa.state"	/* "connected <time>" or "idle <time>" */

static int aa_connected(void)
{
	char st[16] = "";
	FILE *f = fopen(AA_STATE, "r");

	if (!f)
		return 0;
	if (fscanf(f, "%15s", st) != 1)
		st[0] = 0;
	fclose(f);
	return !strcmp(st, "connected");
}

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

/* SIGUSR1 to facia-aa: show the phone's picture again (SIGUSR2 would hide it). */
static int aa_signal(int sig)
{
	return proc_signal("facia-aa", sig);
}

/* ---------- dashcam (facia-cam) ---------- */

static int cam_recording(void)
{
	char st[16] = "";
	FILE *f = fopen("/facia/tmp/facia-cam.state", "r");

	if (!f)
		return 0;
	if (fscanf(f, "%15s", st) != 1)
		st[0] = 0;
	fclose(f);
	return !strcmp(st, "recording") && proc_signal("facia-cam", 0) > 0;
}

static void cam_keep(lv_event_t *e)
{
	lv_obj_t *mb = lv_event_get_user_data(e);

	lv_msgbox_close(mb);
	if (proc_signal("facia-cam", SIGUSR1) > 0)
		toast("Kept: the last minute or two of footage won't be recorded over.");
	else
		toast("The dashcam isn't running.");
}

static void open_cam(lv_event_t *e)
{
	lv_obj_t *mb;

	if (!cam_recording()) {
		toast("The dashcam isn't recording.\n\nIt records to the SD card in one-minute files, "
		      "overwriting the oldest.");
		return;
	}
	mb = lv_msgbox_create(NULL);
	lv_msgbox_add_title(mb, "Dashcam");
	lv_msgbox_add_text(mb, "Recording to the SD card. The oldest footage is recorded over as it fills.");
	lv_obj_add_event_cb(lv_msgbox_add_footer_button(mb, "Keep this footage"), cam_keep, LV_EVENT_CLICKED, mb);
	lv_msgbox_add_close_button(mb);
	lv_obj_set_width(mb, 560);
}

/* While the phone's picture covers the screen, its touches are facia-aa's: stop ours. */
/* With the strip on (/mnt/sd/aa-strip; facia-aa --strip), Android Auto's picture leaves the bottom
 * AA_STRIP_H rows to us: while it's shown we show scr_aa, blank but for the strip, and keep
 * taking touches (facia-aa ignores those on the strip). */
#define AA_STRIP_FLAG "/mnt/sd/aa-strip"
#define AA_STRIP_H 72
static int aa_strip_demo;	/* --screen aastrip: stay on the strip screen (screenshots) */

static void aa_touch_gate(lv_timer_t *t)
{
	static int last = -1;
	char st[16] = "";
	FILE *f = fopen("/facia/tmp/facia-aa.video", "r");
	int shown, strip, state;

	if (aa_strip_demo)
		return;

	if (f) {
		if (fscanf(f, "%15s", st) != 1)
			st[0] = 0;
		fclose(f);
	}
	shown = !strcmp(st, "shown") && aa_signal(0) > 0;	/* signal 0: is facia-aa alive? */
	strip = access(AA_STRIP_FLAG, F_OK) == 0;
	state = shown ? (strip ? 2 : 1) : 0;
	if (state == last)
		return;
	if (state == 2) {
		if (lv_screen_active() != scr_aa) {
			scr_before_aa = lv_screen_active();
			lv_screen_load(scr_aa);
		}
		lv_obj_add_flag(bar, LV_OBJ_FLAG_HIDDEN);
	} else if (lv_screen_active() == scr_aa) {
		lv_screen_load(scr_before_aa ? scr_before_aa : scr_home);
		lv_obj_remove_flag(bar, LV_OBJ_FLAG_HIDDEN);
	}
	last = state;
	for (lv_indev_t *in = lv_indev_get_next(NULL); in; in = lv_indev_get_next(in))
		lv_indev_enable(in, state != 1);
}

/* the strip's right-hand side: charge, range, time */
static void aa_strip_info(void)
{
	char b[96], t[16];
	double soc;
	time_t now = time(NULL);

	strftime(t, sizeof t, "%H:%M", localtime(&now));
	if (bus_signal(&app.bus, "BMS_SOC.SOC", &soc, STALE_MS))
		snprintf(b, sizeof b, "%.0f%%   ~%.0f mi      %s", soc, soc / 100.0 * car.range_miles, t);
	else
		snprintf(b, sizeof b, "%s", t);
#if FACIA_MUSIC
	music_strip_info(b);
#else
	(void)b;
#endif
}

static void open_aa(lv_event_t *e)
{
	if (aa_connected() && aa_signal(SIGUSR1))
		return;
	char t[300];
	snprintf(t, sizeof t, "Waiting for your phone.\n\nWith Bluetooth and Wi-Fi on, a paired phone connects by itself "
		 "in a few seconds. To add a phone, pair it with \"%s\" in its Bluetooth settings.", brand.bt_name);
	toast(t);
}

static void home_create(void)
{
	lv_obj_t *c = content(scr_home), *k, *row;

	/* Android Auto: the main event, two columns wide */
	k = card(c, 0, 0, 2, LV_SYMBOL_GPS, "Android Auto", open_aa, NULL);
	home.aa_sub = card_sub(k, "Connect your phone over Wi-Fi");

	/* Car: charge, estimated range, power */
	k = card(c, 2, 0, 2, NULL, "", open_workshop, NULL);
	lv_obj_clean(k);
	row = lv_obj_create(k);
	plain(row);
	lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
	lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
	lv_obj_set_style_pad_column(row, 10, 0);
	lv_obj_remove_flag(row, LV_OBJ_FLAG_CLICKABLE);
	home.soc = label(row, &lv_font_montserrat_48, C_TEXT, "--");
	label(row, &lv_font_montserrat_28, C_DIM, "%");
	home.range = label(row, &lv_font_montserrat_28, C_TEXT, "");
	lv_obj_set_style_pad_left(home.range, 24, 0);
	home.soc_bar = lv_bar_create(k);
	lv_obj_set_size(home.soc_bar, LV_PCT(100), 16);
	lv_obj_align(home.soc_bar, LV_ALIGN_TOP_LEFT, 0, 70);
	lv_bar_set_range(home.soc_bar, 0, 100);
	lv_obj_set_style_bg_color(home.soc_bar, lv_color_hex(0x30363d), 0);
	lv_obj_set_style_bg_color(home.soc_bar, C_OK, LV_PART_INDICATOR);
	lv_obj_remove_flag(home.soc_bar, LV_OBJ_FLAG_CLICKABLE);
	home.power = label(k, &lv_font_montserrat_28, C_TEXT, "");
	lv_obj_align(home.power, LV_ALIGN_BOTTOM_LEFT, 0, -30);
	home.mode = card_sub(k, "");

	k = card(c, 0, 1, 1, LV_SYMBOL_VIDEO, "Dashcam", open_cam, NULL);
	home.cam_sub = card_sub(k, "Not recording");
	home.cam_icon = lv_obj_get_child(k, 0);
	home.cam_img = lv_image_create(k);
	lv_obj_align(home.cam_img, LV_ALIGN_TOP_LEFT, 0, 0);
	lv_obj_set_style_radius(home.cam_img, 8, 0);
	lv_obj_set_style_clip_corner(home.cam_img, true, 0);
	lv_obj_remove_flag(home.cam_img, LV_OBJ_FLAG_CLICKABLE);
	lv_obj_add_flag(home.cam_img, LV_OBJ_FLAG_HIDDEN);
	k = card(c, 1, 1, 1, LV_SYMBOL_CHARGE, "Performance", open_perf, NULL);
	card_sub(k, "G-force, 0-60");
#if FACIA_MUSIC
	k = card(c, 2, 1, 1, LV_SYMBOL_AUDIO, "Music", open_music, NULL);
	home.music_sub = card_sub(k, "USB library");
	lv_label_set_long_mode(home.music_sub, LV_LABEL_LONG_DOT);
	lv_obj_set_width(home.music_sub, LV_PCT(100));
	k = card(c, 3, 1, 1, LV_SYMBOL_SETTINGS, "Workshop", open_workshop, NULL);
#else
	k = card(c, 2, 1, 2, LV_SYMBOL_SETTINGS, "Workshop", open_workshop, NULL);
#endif
	card_sub(k, "Car systems");
}

static void home_update(void)
{
	double soc, kw;
	int aa = aa_connected();

	lv_label_set_text(home.aa_sub, aa ? "Phone connected  " LV_SYMBOL_RIGHT : "Waiting for your phone");
	lv_label_set_text(home.cam_sub, cam_recording() ? "Recording" : "Not recording");
#if FACIA_MUSIC
	{
		char np[256];
		if (music_now_playing(np, sizeof np))
			lv_label_set_text_fmt(home.music_sub, LV_SYMBOL_PLAY " %s", np);
		else
			lv_label_set_text(home.music_sub, "USB library");
	}
#endif
	lv_obj_set_style_text_color(ind_phone, aa ? C_OK : C_DIM, 0);
	const char *mode = bus_signal_label(&app.bus, "VCU_State.OpMode");
	double m;

	if (bus_signal(&app.bus, "BMS_SOC.SOC", &soc, STALE_MS)) {
		lv_label_set_text_fmt(home.soc, "%.0f", soc);
		lv_label_set_text_fmt(home.range, "~%.0f miles", soc / 100.0 * car.range_miles);
		lv_bar_set_value(home.soc_bar, (int)soc, LV_ANIM_OFF);
		lv_obj_set_style_bg_color(home.soc_bar, soc < 15 ? C_BAD : soc < 30 ? C_WARN : C_OK, LV_PART_INDICATOR);
	} else {
		lv_label_set_text(home.soc, "--");
		lv_label_set_text(home.range, "");
		lv_bar_set_value(home.soc_bar, 0, LV_ANIM_OFF);
	}
	if (bus_signal(&app.bus, "ISA_Power.Power", &kw, STALE_MS))
		if (fabs(kw) < 0.5)
			lv_label_set_text(home.power, "Idle");
		else
			lv_label_set_text_fmt(home.power, "%s%.1f kW", kw < 0 ? "Regen " : "", fabs(kw));
	else
		lv_label_set_text(home.power, "");
	if (bus_signal(&app.bus, "VCU_State.OpMode", &m, STALE_MS) && mode)
		lv_label_set_text_fmt(home.mode, "%s  " LV_SYMBOL_RIGHT, mode);
	else
		lv_label_set_text(home.mode, app.bus.fd < 0 ? "No CAN adapter" : "Waiting for the car");
}

/* ---------- performance ---------- */

static struct {
	lv_obj_t *meter, *dot, *g_now, *g_peak, *g_note, *speed, *t060, *t060_sub, *t3070, *tqm, *t3070_sub, *tqm_sub, *note;
} perf;

static void perf_time(lv_obj_t *l, lv_obj_t *sub, int which)
{
	const struct run_result *r = runs_result(which);
	if (r->last > 0)
		lv_label_set_text_fmt(l, "%.1f s", r->last);
	else
		lv_label_set_text(l, "--");
	if (!sub)
		return;
	if (r->best > 0 && which == RUN_QUARTER)
		lv_label_set_text_fmt(sub, "best %.1f s   at %.0f mph", r->best, r->trap_mph);
	else if (r->best > 0)
		lv_label_set_text_fmt(sub, "best %.1f s", r->best);
	else
		lv_label_set_text(sub, "");
}

#define METER_D 440

/* The g-meter, 20 times a second while the screen is shown. */
static void meter_update(void)
{
	float lon, lat;
	int st = accel_get(&lon, &lat);
	if (st == ACC_READY) {
		float k = METER_D / 2.0f, x = lat * k, y = -lon * k, r = sqrtf(x * x + y * y), lim = METER_D / 2.0f + 10;
		if (r > lim) {	/* past the edge (over 1 g): pin it to the edge */
			x *= lim / r;
			y *= lim / r;
		}
		lv_obj_align(perf.dot, LV_ALIGN_CENTER, (int32_t)x, (int32_t)y);
		lv_obj_remove_flag(perf.dot, LV_OBJ_FLAG_HIDDEN);
		lv_label_set_text_fmt(perf.g_now, "%.2f / %.2f", sqrtf(lon * lon + lat * lat), accel_peak());
		lv_label_set_text(perf.g_note, "tap the meter to reset the peak");
	} else if (st == ACC_LEVEL) {
		lv_obj_add_flag(perf.dot, LV_OBJ_FLAG_HIDDEN);
		lv_label_set_text_fmt(perf.g_now, "%.2f", lon);
		lv_label_set_text_fmt(perf.g_note, "learning which way is forward: %d%% (pull away and brake firmly a few times)",
				      accel_learning());
	} else {
		lv_obj_add_flag(perf.dot, LV_OBJ_FLAG_HIDDEN);
		lv_label_set_text(perf.g_now, "--");
		lv_label_set_text(perf.g_note, accel_poll_ok() ? "finding level: waiting for the car to stand still"
							       : "no accelerometer readings (the dashcam reads it)");
	}
}

static void meter_clicked(lv_event_t *e)
{
	(void)e;
	accel_peak_reset();
}

/* Sensors, 20 times a second: the accelerometer, and the GPS report as soon as it lands. */
static void sensors_tick(lv_timer_t *t)
{
	(void)t;
	accel_poll();
	if (gps_poll(&gps) && gps.fix)
		accel_gps(gps.t, gps.kmh / 1.609344, gps.course, gps.have_course);
	if (lv_screen_active() == scr_perf)
		meter_update();
}

static void perf_update(void)
{
	if (gps.present && gps.fix)
		lv_label_set_text_fmt(perf.speed, "%.0f mph", gps.kmh / 1.609344);
	else
		lv_label_set_text(perf.speed, "--");
	perf_time(perf.t060, perf.t060_sub, RUN_060);
	perf_time(perf.t3070, perf.t3070_sub, RUN_3070);
	perf_time(perf.tqm, perf.tqm_sub, RUN_QUARTER);
	if (!gps.present)
		lv_label_set_text(perf.note, "No GPS receiver");
	else if (!gps.fix)
		lv_label_set_text_fmt(perf.note, "GPS: looking for satellites (%d in view)", gps.view);
	else if (runs_active())
		lv_label_set_text(perf.note, "Timing...");
	else
		lv_label_set_text_fmt(perf.note, "GPS: %d satellites. Times run from a standstill (30-70 rolling)", gps.used);
	lv_obj_set_style_text_color(perf.note, gps.present && gps.fix ? C_DIM : C_WARN, 0);
}

static void perf_create(void)
{
	lv_obj_t *c = content(scr_perf), *ring, *right, *l;
	const int D = METER_D;

	perf.meter = lv_obj_create(c);	/* g-meter: rings at 0.5 g and 1.0 g */
	plain(perf.meter);
	lv_obj_set_size(perf.meter, D, D);
	lv_obj_align(perf.meter, LV_ALIGN_LEFT_MID, 40, 0);
	for (int i = 2; i >= 1; i--) {
		ring = lv_obj_create(perf.meter);
		lv_obj_set_size(ring, D * i / 2, D * i / 2);
		lv_obj_center(ring);
		lv_obj_set_style_radius(ring, LV_RADIUS_CIRCLE, 0);
		lv_obj_set_style_bg_color(ring, i == 2 ? C_TILE : C_TILE2, 0);
		lv_obj_set_style_border_color(ring, lv_color_hex(0x30363d), 0);
		lv_obj_set_style_border_width(ring, 2, 0);
		lv_obj_remove_flag(ring, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
		l = label(perf.meter, &lv_font_montserrat_16, C_DIM, i == 2 ? "1.0 g" : "0.5 g");
		lv_obj_align(l, LV_ALIGN_CENTER, 0, -D * i / 4 + 14);
	}
	perf.dot = lv_obj_create(perf.meter);
	lv_obj_set_size(perf.dot, 28, 28);
	lv_obj_set_style_radius(perf.dot, LV_RADIUS_CIRCLE, 0);
	lv_obj_set_style_bg_color(perf.dot, brand.mark, 0);
	lv_obj_set_style_border_color(perf.dot, lv_color_white(), 0);
	lv_obj_set_style_border_width(perf.dot, 3, 0);
	lv_obj_remove_flag(perf.dot, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
	lv_obj_center(perf.dot);
	lv_obj_add_flag(perf.dot, LV_OBJ_FLAG_HIDDEN);
	lv_obj_add_flag(perf.meter, LV_OBJ_FLAG_CLICKABLE);
	lv_obj_add_event_cb(perf.meter, meter_clicked, LV_EVENT_CLICKED, NULL);
	lv_obj_remove_flag(perf.meter, LV_OBJ_FLAG_SCROLLABLE);
	/* the axes: accelerating up, braking down, a right-hand bend to the right */
	l = label(c, &lv_font_montserrat_16, C_DIM, "accelerating");
	lv_obj_align_to(l, perf.meter, LV_ALIGN_OUT_TOP_MID, 0, -6);
	l = label(c, &lv_font_montserrat_16, C_DIM, "braking");
	lv_obj_align_to(l, perf.meter, LV_ALIGN_OUT_BOTTOM_MID, 0, 6);

	right = lv_obj_create(c);
	plain(right);
	lv_obj_set_size(right, 440, 480);
	lv_obj_align(right, LV_ALIGN_RIGHT_MID, -40, 0);
	lv_obj_set_flex_flow(right, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_style_pad_row(right, 6, 0);
	{
		lv_obj_t *row = lv_obj_create(right), *col;
		plain(row);
		lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
		lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
		lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
		lv_obj_set_style_pad_column(row, 30, 0);
		col = lv_obj_create(row);
		plain(col);
		lv_obj_set_size(col, 200, LV_SIZE_CONTENT);
		lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
		label(col, &lv_font_montserrat_20, C_DIM, "Speed (GPS)");
		perf.speed = label(col, &lv_font_montserrat_48, C_TEXT, "--");
		col = lv_obj_create(row);
		plain(col);
		lv_obj_set_size(col, 210, LV_SIZE_CONTENT);
		lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
		lv_obj_set_style_pad_row(col, 4, 0);
		label(col, &lv_font_montserrat_20, C_DIM, "G now / peak");
		perf.g_now = label(col, &lv_font_montserrat_28, C_TEXT, "--");
		perf.g_peak = perf.g_now;
	}
	perf.g_note = label(right, &lv_font_montserrat_16, C_DIM, "");
	lv_label_set_long_mode(perf.g_note, LV_LABEL_LONG_WRAP);
	lv_obj_set_width(perf.g_note, LV_PCT(100));
	label(right, &lv_font_montserrat_20, C_DIM, "0-60 mph");
	perf.t060 = label(right, &lv_font_montserrat_48, C_TEXT, "--");
	perf.t060_sub = label(right, &lv_font_montserrat_16, C_DIM, "");
	l = label(right, &lv_font_montserrat_16, C_DIM, "");
	lv_label_set_text_fmt(l, "target %.0f s", car.zero60_target);
	{
		lv_obj_t *row = lv_obj_create(right), *col;
		plain(row);
		lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
		lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
		lv_obj_set_style_pad_column(row, 30, 0);
		for (int i = 0; i < 2; i++) {
			col = lv_obj_create(row);
			plain(col);
			lv_obj_set_size(col, 200, LV_SIZE_CONTENT);
			lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
			lv_obj_set_style_pad_row(col, 4, 0);
			label(col, &lv_font_montserrat_20, C_DIM, i ? "Quarter mile" : "30-70 mph");
			*(i ? &perf.tqm : &perf.t3070) = label(col, &lv_font_montserrat_28, C_TEXT, "--");
			*(i ? &perf.tqm_sub : &perf.t3070_sub) = label(col, &lv_font_montserrat_16, C_DIM, "");
		}
	}
	perf.note = label(right, &lv_font_montserrat_16, C_WARN, "");
	lv_label_set_long_mode(perf.note, LV_LABEL_LONG_WRAP);
	lv_obj_set_width(perf.note, LV_PCT(100));
}

/* ---------- splash ---------- */

static void opa_anim(void *o, int32_t v)
{
	lv_obj_set_style_opa(o, v, 0);
}


static void splash_done(lv_timer_t *t)
{
	lv_obj_remove_flag(bar, LV_OBJ_FLAG_HIDDEN);
	go(scr_home, "");
}

static lv_obj_t *splash_create(void)
{
	lv_obj_t *s = screen_new(), *logo, *l;
	lv_anim_t a;

	lv_obj_set_style_bg_color(s, lv_color_black(), 0);
	/* the brand pack's logo, wordmark and the car's name; without a logo, the words alone, centred */
	logo = brand_logo(s, 230);
	if (logo)
		lv_obj_align(logo, LV_ALIGN_CENTER, 0, -60);
	l = label(s, &lv_font_montserrat_48, lv_color_white(), upper(brand.name[0] ? brand.name : car.name));
	lv_obj_set_style_text_letter_space(l, 10, 0);
	lv_obj_align(l, LV_ALIGN_CENTER, 0, logo ? 110 : -20);
	l = label(s, &lv_font_montserrat_20, C_DIM, brand.name[0] ? car.name : "");
	lv_obj_set_style_text_letter_space(l, 6, 0);
	lv_obj_align(l, LV_ALIGN_CENTER, 0, logo ? 160 : 40);
	lv_anim_init(&a);	/* fade the whole splash in */
	lv_anim_set_var(&a, s);
	lv_anim_set_values(&a, LV_OPA_TRANSP, LV_OPA_COVER);
	lv_anim_set_duration(&a, 600);
	lv_anim_set_exec_cb(&a, opa_anim);
	lv_anim_start(&a);
	return s;
}


/* ---------- dashcam thumbnail ---------- */

/* facia-cam writes a small RGB565 picture 5 times a second (tools/cam/facia-cam.c, write_thumb). */
#define THUMB_W 196
#define THUMB_H 110
#define THUMB_FILE "/facia/tmp/facia-cam.thumb"

static void thumb_update(lv_timer_t *t)
{
	static uint16_t px[THUMB_W * THUMB_H];
	static lv_image_dsc_t dsc;
	static time_t last_mtime;
	static long last_nsec;
	struct stat st;
	int live = 0;

	(void)t;
	if (lv_screen_active() != scr_home || !home.cam_img)
		return;
	if (cam_recording() && stat(THUMB_FILE, &st) == 0 && st.st_size == (off_t)sizeof(px) &&
	    time(NULL) - st.st_mtime <= 2) {
		live = 1;
		if (st.st_mtime != last_mtime || st.st_mtim.tv_nsec != last_nsec) {
			FILE *f = fopen(THUMB_FILE, "r");
			if (f) {
				if (fread(px, sizeof(px), 1, f) == 1) {
					last_mtime = st.st_mtime;
					last_nsec = st.st_mtim.tv_nsec;
					if (!dsc.data) {
						dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
						dsc.header.cf = LV_COLOR_FORMAT_RGB565;
						dsc.header.w = THUMB_W;
						dsc.header.h = THUMB_H;
						dsc.header.stride = THUMB_W * 2;
						dsc.data_size = sizeof(px);
						dsc.data = (const uint8_t *)px;
						lv_image_set_src(home.cam_img, &dsc);
					}
					lv_obj_invalidate(home.cam_img);
				}
				fclose(f);
			}
		}
	}
	if (live == lv_obj_has_flag(home.cam_img, LV_OBJ_FLAG_HIDDEN)) {	/* changed */
		if (live) {
			lv_obj_remove_flag(home.cam_img, LV_OBJ_FLAG_HIDDEN);
			lv_obj_add_flag(home.cam_icon, LV_OBJ_FLAG_HIDDEN);
		} else {
			lv_obj_add_flag(home.cam_img, LV_OBJ_FLAG_HIDDEN);
			lv_obj_remove_flag(home.cam_icon, LV_OBJ_FLAG_HIDDEN);
		}
	}
}

/* ---------- refresh and start ---------- */

static void tick(lv_timer_t *t)
{
	if (lv_screen_active() == scr_perf)
		perf_update();
	if (lv_screen_active() == scr_aa)
		aa_strip_info();
	bar_update();
	if (lv_screen_active() == scr_home)
		home_update();
}

void ui_create(const char *start, int tab, const char *car_name)
{
	lv_obj_t *c;

	brand_load();
	profile_load(car_name);
	scr_home = screen_new();
	scr_perf = screen_new();
	scr_soon = screen_new();
	scr_workshop = screen_new();
#if FACIA_MUSIC
	scr_music = screen_new();
#endif
	scr_aa = screen_new();
	lv_obj_set_style_bg_color(scr_aa, lv_color_black(), 0);
#if FACIA_MUSIC
	music_strip_create(scr_aa, AA_STRIP_H);
#endif
	bar_create();
	home_create();
	perf_create();
	c = content(scr_soon);
	lv_obj_set_style_pad_all(c, 60, 0);
	label(c, &lv_font_montserrat_28, C_DIM, "");
	workshop_create(content(scr_workshop), tab);
#if FACIA_MUSIC
	music_create(scr_music, content(scr_music));
#endif
	lv_timer_create(tick, 500, NULL);
	lv_timer_create(sensors_tick, 50, NULL);	/* whatever is shown: learning and run timing need every report */
	lv_timer_create(thumb_update, 200, NULL);
	lv_timer_create(aa_touch_gate, 100, NULL);
	tick(NULL);

	if (!start || !strcmp(start, "splash")) {
		lv_obj_add_flag(bar, LV_OBJ_FLAG_HIDDEN);
		lv_screen_load(splash_create());
		lv_timer_set_repeat_count(lv_timer_create(splash_done, 2200, NULL), 1);
	} else if (!strcmp(start, "workshop")) {
		lv_screen_load(scr_workshop);
		go(scr_workshop, "Workshop");
	} else if (!strcmp(start, "aastrip")) {	/* screenshots: the strip as it shows under Android Auto */
		aa_strip_demo = 1;
		lv_screen_load(scr_aa);
		lv_obj_add_flag(bar, LV_OBJ_FLAG_HIDDEN);
		aa_strip_info();
#if FACIA_MUSIC
	} else if (!strcmp(start, "music")) {
		lv_screen_load(scr_music);
		go(scr_music, "Music");
		music_shown();
#endif
	} else if (!strcmp(start, "perf")) {
		lv_screen_load(scr_perf);
		go(scr_perf, "Performance");
	} else {
		lv_screen_load(scr_home);
		go(scr_home, "");
	}
}
