/* Music: the library on a USB drive, played by facia-music (in the userland, at /facia) through facia-aa's
 * mixer, so it carries on under Android Auto and is paused by it. This screen is a client of
 * facia-music's control socket (see tools/music/facia-music.c for the commands).
 *
 * Left: what's playing (art, title, position, controls). Right: the library, by album or artist. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

#include "music.h"
#include "theme.h"

#define ART 240		/* now-playing art, square */

static const char *sock_path(void)
{
	const char *p = getenv("FACIA_MUSIC_SOCK");
	return p ? p : "/facia/tmp/facia-music.sock";
}

/* facia-music's paths are inside the userland chroot */
static const char *root(void)
{
	const char *r = getenv("FACIA_ROOT");
	return r ? r : "/facia";
}

/* ---------- client ---------- */

static FILE *conn;

static void conn_close(void)
{
	if (conn)
		fclose(conn);
	conn = NULL;
}

static int conn_open(void)
{
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	struct timeval tv = { 1, 0 };
	int fd;

	if (conn)
		return 0;
	fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (fd < 0)
		return -1;
	strncpy(a.sun_path, sock_path(), sizeof a.sun_path - 1);
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
	setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
	if (connect(fd, (struct sockaddr *)&a, sizeof a) < 0) {
		close(fd);
		return -1;
	}
	conn = fdopen(fd, "r+");
	return conn ? 0 : -1;
}

/* Send a command; each data line goes to LINE_CB. Returns 0 on OK, -1 on error or no service. */
typedef void (*line_cb)(char **f, int n, void *user);

static int request(const char *cmd, line_cb cb, void *user)
{
	char line[1024];

	for (int attempt = 0; attempt < 2; attempt++) {
		if (conn_open() < 0)
			return -1;
		if (fprintf(conn, "%s\n", cmd) < 0 || fflush(conn) != 0) {
			conn_close();
			continue;	/* facia-music restarted: one more go on a new connection */
		}
		while (fgets(line, sizeof line, conn)) {
			char *f[16];
			int n = 0;
			line[strcspn(line, "\n")] = 0;
			if (!strcmp(line, "OK"))
				return 0;
			if (!strncmp(line, "ERR", 3))
				return -1;
			/* split on tabs */
			for (char *s = line; s && n < 16;) {
				f[n++] = s;
				s = strchr(s, '\t');
				if (s)
					*s++ = 0;
			}
			if (cb)
				cb(f, n, user);
		}
		conn_close();
		return -1;
	}
	return -1;
}

/* ---------- state ---------- */

struct status {
	int ok;			/* facia-music answered */
	char state[8];
	int pos, dur, idx, count, art, gen, tracks;
	char title[256], artist[256], album[256], note[128];
};

static struct status st;

static void status_line(char **f, int n, void *user)
{
	struct status *s = user;
	if (n < 13 || strcmp(f[0], "S"))
		return;
	snprintf(s->state, sizeof s->state, "%s", f[1]);
	s->pos = atoi(f[2]);
	s->dur = atoi(f[3]);
	s->idx = atoi(f[4]);
	s->count = atoi(f[5]);
	snprintf(s->title, sizeof s->title, "%s", f[6]);
	snprintf(s->artist, sizeof s->artist, "%s", f[7]);
	snprintf(s->album, sizeof s->album, "%s", f[8]);
	s->art = atoi(f[9]);
	s->gen = atoi(f[10]);
	s->tracks = atoi(f[11]);
	snprintf(s->note, sizeof s->note, "%s", f[12]);
	s->ok = 1;
}

static void status_poll(void)
{
	struct status s = { 0 };
	if (request("status", status_line, &s) < 0)
		s.ok = 0;
	st = s;
}

/* ---------- widgets ---------- */

static lv_obj_t *scr;			/* the screen this lives on */
static lv_obj_t *art_img, *art_icon, *title_l, *sub_l, *pos_l, *dur_l, *slider, *play_b, *play_l, *note_l;
static lv_obj_t *list, *hdr_l, *back_b, *tab_albums, *tab_artists, *empty_l;
static lv_obj_t *az_b, *az_panel, *az_keys[27];
static lv_obj_t *jump_row[27];	/* the first row for each letter: [0] digits and the rest, [1..26] A-Z */
static lv_image_dsc_t art_dsc;
static int art_shown = -1;
static int lib_gen = -1;

enum { V_ALBUMS, V_ARTISTS, V_TRACKS };
static int view = V_ALBUMS, view_album = -1;
static char view_artist[256];	/* albums filtered by artist ("" = all) */
static char view_title[512];

static void fmt_time(char *b, size_t n, int ms)
{
	int s = ms / 1000;
	if (s >= 3600)
		snprintf(b, n, "%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60);
	else
		snprintf(b, n, "%d:%02d", s / 60, s % 60);
}

static void art_line(char **f, int n, void *user)
{
	if (n >= 2 && !strcmp(f[0], "P"))
		snprintf(user, 512, "%s%s", root(), f[1]);
}

/* Show album art ID at SIZE in IMG (ICON instead when there's none). DSC keeps the pixels. */
static void art_fetch(int id, int size, lv_image_dsc_t *dsc, lv_obj_t *img, lv_obj_t *icon)
{
	char cmd[64], path[512] = "";
	FILE *f;
	uint8_t *data;
	size_t want = (size_t)size * size * 4;

	snprintf(cmd, sizeof cmd, "art %d %d", id, size);
	if (id > 0)
		request(cmd, art_line, path);
	if (!path[0] || !(f = fopen(path, "rb"))) {
		lv_obj_add_flag(img, LV_OBJ_FLAG_HIDDEN);
		lv_obj_remove_flag(icon, LV_OBJ_FLAG_HIDDEN);
		return;
	}
	data = malloc(want);
	if (data && fread(data, 1, want, f) == want) {
		void *old = (void *)dsc->data;
		dsc->header.magic = LV_IMAGE_HEADER_MAGIC;
		dsc->header.cf = LV_COLOR_FORMAT_ARGB8888;
		dsc->header.w = size;
		dsc->header.h = size;
		dsc->header.stride = size * 4;
		dsc->data_size = want;
		dsc->data = data;
		lv_image_set_src(img, dsc);
		lv_obj_invalidate(img);
		free(old);
		lv_obj_remove_flag(img, LV_OBJ_FLAG_HIDDEN);
		lv_obj_add_flag(icon, LV_OBJ_FLAG_HIDDEN);
	} else {
		free(data);
		lv_obj_add_flag(img, LV_OBJ_FLAG_HIDDEN);
		lv_obj_remove_flag(icon, LV_OBJ_FLAG_HIDDEN);
	}
	fclose(f);
}

static void art_load(int id)
{
	art_shown = id;
	art_fetch(id, ART, &art_dsc, art_img, art_icon);
}

static void now_update(void)
{
	char a[32], b[32];
	int playing = !strcmp(st.state, "play");

	if (!st.ok) {
		lv_label_set_text(title_l, "Music isn't available");
		lv_label_set_text(sub_l, "The player service isn't running.");
		lv_label_set_text(note_l, "");
		lv_obj_add_flag(slider, LV_OBJ_FLAG_HIDDEN);
		lv_label_set_text(pos_l, "");
		lv_label_set_text(dur_l, "");
		return;
	}
	if (!st.count) {
		lv_label_set_text(title_l, "Nothing playing");
		lv_label_set_text(sub_l, st.tracks ? "Choose an album, or shuffle everything." : "");
		lv_obj_add_flag(slider, LV_OBJ_FLAG_HIDDEN);
		lv_label_set_text(pos_l, "");
		lv_label_set_text(dur_l, "");
	} else {
		char sub[600];
		lv_label_set_text(title_l, st.title);
		snprintf(sub, sizeof sub, "%s\n%s", st.artist, st.album);
		lv_label_set_text(sub_l, sub);
		lv_obj_remove_flag(slider, LV_OBJ_FLAG_HIDDEN);
		if (!lv_obj_has_state(slider, LV_STATE_PRESSED)) {
			lv_slider_set_range(slider, 0, st.dur > 0 ? st.dur / 1000 : 1);
			lv_slider_set_value(slider, st.pos / 1000, LV_ANIM_OFF);
		}
		fmt_time(a, sizeof a, st.pos);
		fmt_time(b, sizeof b, st.dur);
		lv_label_set_text(pos_l, a);
		lv_label_set_text(dur_l, b);
	}
	lv_label_set_text(play_l, playing ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY);
	if (st.note[0])
		lv_label_set_text(note_l, st.note);
	else if (st.count)
		lv_label_set_text_fmt(note_l, "Track %d of %d", st.idx + 1, st.count);
	else
		lv_label_set_text(note_l, "");
	if (st.art != art_shown)
		art_load(st.count ? st.art : 0);
}

/* ---------- library list ---------- */

static void list_show(void);

/* Rows share styles: a big library means thousands of rows, and local styles cost memory each. */
static lv_style_t row_st, row_pr, main_st, sub_st;

static void row_styles(void)
{
	lv_style_init(&row_st);
	lv_style_set_width(&row_st, LV_PCT(100));
	lv_style_set_height(&row_st, LV_SIZE_CONTENT);
	lv_style_set_bg_color(&row_st, C_TILE);
	lv_style_set_bg_opa(&row_st, LV_OPA_COVER);
	lv_style_set_border_width(&row_st, 0);
	lv_style_set_radius(&row_st, 10);
	lv_style_set_pad_hor(&row_st, 16);
	lv_style_set_pad_ver(&row_st, 10);
	lv_style_set_pad_row(&row_st, 2);
	lv_style_set_layout(&row_st, LV_LAYOUT_FLEX);
	lv_style_set_flex_flow(&row_st, LV_FLEX_FLOW_COLUMN);
	lv_style_init(&row_pr);
	lv_style_set_bg_color(&row_pr, C_TILE2);
	lv_style_init(&main_st);
	lv_style_set_text_font(&main_st, &lv_font_montserrat_20);
	lv_style_set_text_color(&main_st, C_TEXT);
	lv_style_set_width(&main_st, LV_PCT(100));
	lv_style_init(&sub_st);
	lv_style_set_text_font(&sub_st, &lv_font_montserrat_16);
	lv_style_set_text_color(&sub_st, C_DIM);
	lv_style_set_width(&sub_st, LV_PCT(100));
}

static lv_obj_t *row(const char *main, const char *sub, lv_event_cb_t cb, intptr_t user)
{
	lv_obj_t *r = lv_obj_create(list), *l;

	lv_obj_remove_style_all(r);
	lv_obj_add_style(r, &row_st, 0);
	lv_obj_add_style(r, &row_pr, LV_STATE_PRESSED);
	lv_obj_remove_flag(r, LV_OBJ_FLAG_SCROLLABLE);
	lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLL_ON_FOCUS);
	lv_obj_add_event_cb(r, cb, LV_EVENT_CLICKED, (void *)user);
	l = lv_label_create(r);
	lv_obj_add_style(l, &main_st, 0);
	lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
	lv_label_set_text(l, main);
	if (sub) {
		l = lv_label_create(r);
		lv_obj_add_style(l, &sub_st, 0);
		lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
		lv_label_set_text(l, sub);
	}
	return r;
}

static void album_clicked(lv_event_t *e)
{
	lv_obj_t *r = lv_event_get_current_target(e);
	view = V_TRACKS;
	view_album = (int)(intptr_t)lv_event_get_user_data(e);
	snprintf(view_title, sizeof view_title, "%s", lv_label_get_text(lv_obj_get_child(r, 0)));
	list_show();
}

static void artist_clicked(lv_event_t *e)
{
	lv_obj_t *r = lv_event_get_current_target(e);
	view = V_ALBUMS;
	snprintf(view_artist, sizeof view_artist, "%s", lv_label_get_text(lv_obj_get_child(r, 0)));
	list_show();
}

static void track_clicked(lv_event_t *e)
{
	char cmd[64];
	snprintf(cmd, sizeof cmd, "play %d %d", view_album, (int)(intptr_t)lv_event_get_user_data(e));
	request(cmd, NULL, NULL);
	status_poll();
	now_update();
}

/* The index letter for an artist, as facia-music sorts them (ignoring a leading "The "). */
static int letter_of(const char *artist)
{
	if (!strncasecmp(artist, "the ", 4))
		artist += 4;
	if (*artist >= 'a' && *artist <= 'z')
		return *artist - 'a' + 1;
	if (*artist >= 'A' && *artist <= 'Z')
		return *artist - 'A' + 1;
	return 0;
}

static void jump_note(lv_obj_t *r, const char *artist)
{
	int k = letter_of(artist);
	if (!jump_row[k])
		jump_row[k] = r;
}

static void album_line(char **f, int n, void *user)
{
	char sub[300];
	if (n >= 6 && !strcmp(f[0], "A")) {
		int tracks = atoi(f[4]);
		snprintf(sub, sizeof sub, "%s  -  %d track%s", f[3], tracks, tracks == 1 ? "" : "s");
		jump_note(row(f[2], sub, album_clicked, atoi(f[1])), f[3]);
		(*(int *)user)++;
	} else if (n >= 2 && !strcmp(f[0], "G")) {
		lib_gen = atoi(f[1]);
	}
}

static void artist_line(char **f, int n, void *user)
{
	char sub[64];
	if (n >= 3 && !strcmp(f[0], "R")) {
		int albums = atoi(f[2]);
		snprintf(sub, sizeof sub, "%d album%s", albums, albums == 1 ? "" : "s");
		jump_note(row(f[1], sub, artist_clicked, 0), f[1]);
		(*(int *)user)++;
	} else if (n >= 2 && !strcmp(f[0], "G")) {
		lib_gen = atoi(f[1]);
	}
}

static void track_line(char **f, int n, void *user)
{
	char text[300], t[32];
	if (n >= 5 && !strcmp(f[0], "T")) {
		int k = atoi(f[1]);
		fmt_time(t, sizeof t, atoi(f[4]));
		snprintf(text, sizeof text, "%d.  %s", k + 1, f[2]);
		row(text, t, track_clicked, k);
		(*(int *)user)++;
	}
}

static void play_album_clicked(lv_event_t *e)
{
	char cmd[32];
	snprintf(cmd, sizeof cmd, "play %d 0", view_album);
	request(cmd, NULL, NULL);
	status_poll();
	now_update();
}

static void list_show(void)
{
	char cmd[300];
	int n = 0, ok;

	lv_obj_clean(list);
	memset(jump_row, 0, sizeof jump_row);
	lv_obj_scroll_to_y(list, 0, LV_ANIM_OFF);
	lv_obj_set_state(tab_albums, LV_STATE_CHECKED, view != V_ARTISTS);
	lv_obj_set_state(tab_artists, LV_STATE_CHECKED, view == V_ARTISTS);
	if (view == V_TRACKS) {
		lv_obj_t *b;
		lv_label_set_text(hdr_l, view_title);
		lv_obj_remove_flag(back_b, LV_OBJ_FLAG_HIDDEN);
		b = button(list, LV_SYMBOL_PLAY "  Play album", play_album_clicked, NULL);
		(void)b;
		snprintf(cmd, sizeof cmd, "tracks %d", view_album);
		ok = request(cmd, track_line, &n) == 0;
	} else if (view == V_ARTISTS) {
		lv_label_set_text(hdr_l, "");
		lv_obj_add_flag(back_b, LV_OBJ_FLAG_HIDDEN);
		ok = request("artists", artist_line, &n) == 0;
	} else {
		lv_label_set_text(hdr_l, view_artist);
		if (view_artist[0]) {
			lv_obj_remove_flag(back_b, LV_OBJ_FLAG_HIDDEN);
			snprintf(cmd, sizeof cmd, "albums %s", view_artist);
		} else {
			lv_obj_add_flag(back_b, LV_OBJ_FLAG_HIDDEN);
			snprintf(cmd, sizeof cmd, "albums");
		}
		ok = request(cmd, album_line, &n) == 0;
	}
	if (!ok)
		lv_label_set_text(empty_l, "The music player isn't running.");
	else if (!n && view != V_TRACKS)
		lv_label_set_text(empty_l, "No music found.\n\nPlug in a USB drive with music on it: FLAC, MP3, AAC, "
					   "Ogg and WAV all play. A big library takes a minute or two to appear.");
	else
		lv_label_set_text(empty_l, "");
	/* A-Z: the whole albums list, or artists, once it's long enough to need it */
	if (n >= 15 && (view == V_ARTISTS || (view == V_ALBUMS && !view_artist[0])))
		lv_obj_remove_flag(az_b, LV_OBJ_FLAG_HIDDEN);
	else
		lv_obj_add_flag(az_b, LV_OBJ_FLAG_HIDDEN);
	if (n || view == V_TRACKS)
		lv_obj_add_flag(empty_l, LV_OBJ_FLAG_HIDDEN);
	else
		lv_obj_remove_flag(empty_l, LV_OBJ_FLAG_HIDDEN);
}

static void back_clicked(lv_event_t *e)
{
	if (view == V_TRACKS && view_artist[0])
		view = V_ALBUMS;	/* back to that artist's albums */
	else if (view == V_TRACKS)
		view = V_ALBUMS;
	else if (view == V_ALBUMS && view_artist[0]) {
		view_artist[0] = 0;
		view = V_ARTISTS;
	}
	list_show();
}

static void tab_clicked(lv_event_t *e)
{
	view = lv_event_get_user_data(e) ? V_ARTISTS : V_ALBUMS;
	view_artist[0] = 0;
	list_show();
}

/* ---------- controls ---------- */

static void cmd_clicked(lv_event_t *e)
{
	request(lv_event_get_user_data(e), NULL, NULL);
	status_poll();
	now_update();
}

static void seek_released(lv_event_t *e)
{
	char cmd[32];
	snprintf(cmd, sizeof cmd, "seek %d", (int)lv_slider_get_value(slider));
	request(cmd, NULL, NULL);
	status_poll();
	now_update();
}

static lv_obj_t *round_button(lv_obj_t *parent, const char *sym, int size, const char *cmd, int accent)
{
	lv_obj_t *b = lv_button_create(parent), *l;

	lv_obj_set_size(b, size, size);
	lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
	lv_obj_set_style_bg_color(b, accent ? C_ACCENT : C_TILE2, 0);
	lv_obj_set_style_shadow_width(b, 0, 0);
	l = label(b, size > 70 ? &lv_font_montserrat_40 : &lv_font_montserrat_28, lv_color_white(), sym);
	lv_obj_center(l);
	lv_obj_add_event_cb(b, cmd_clicked, LV_EVENT_CLICKED, (void *)cmd);
	return b;
}

static lv_obj_t *tab_button(lv_obj_t *parent, const char *text, int artists)
{
	lv_obj_t *b = lv_button_create(parent), *l;

	lv_obj_add_flag(b, LV_OBJ_FLAG_CHECKABLE);
	lv_obj_set_style_bg_color(b, C_TILE, 0);
	lv_obj_set_style_bg_color(b, C_ACCENT, LV_STATE_CHECKED);
	lv_obj_set_style_shadow_width(b, 0, 0);
	lv_obj_set_style_pad_hor(b, 18, 0);
	lv_obj_set_style_pad_ver(b, 10, 0);
	l = label(b, &lv_font_montserrat_20, lv_color_white(), text);
	lv_obj_center(l);
	lv_obj_add_event_cb(b, tab_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)artists);
	return b;
}

static void strip_update(void);
static int strip_shown(void);

static void tick(lv_timer_t *t)
{
	static int n;
	int active = lv_screen_active() == scr;
	int strip_on = strip_shown();

	/* twice a second while shown (here or in the strip); every 2 s otherwise (the home card) */
	if (!active && !strip_on && n++ % 4)
		return;
	status_poll();
	if (strip_on)
		strip_update();
	if (!active)
		return;
	now_update();
	if (st.ok && st.gen != lib_gen && view != V_TRACKS)
		list_show();
}

/* ---------- A-Z jump ---------- */

static void az_close(lv_event_t *e)
{
	(void)e;
	lv_obj_add_flag(az_panel, LV_OBJ_FLAG_HIDDEN);
}

static void az_key_clicked(lv_event_t *e)
{
	lv_obj_t *r = jump_row[(intptr_t)lv_event_get_user_data(e)];
	lv_obj_add_flag(az_panel, LV_OBJ_FLAG_HIDDEN);
	if (!r)
		return;
	lv_obj_update_layout(list);
	lv_obj_scroll_to_y(list, lv_obj_get_y(r) - lv_obj_get_style_pad_top(list, 0), LV_ANIM_OFF);
}

static void az_open(lv_event_t *e)
{
	(void)e;
	for (int k = 0; k < 27; k++) {
		if (jump_row[k]) {
			lv_obj_remove_state(az_keys[k], LV_STATE_DISABLED);
		} else {
			lv_obj_add_state(az_keys[k], LV_STATE_DISABLED);
		}
	}
	lv_obj_remove_flag(az_panel, LV_OBJ_FLAG_HIDDEN);
	lv_obj_move_foreground(az_panel);
}

/* Full-screen grid of big letters: easier in a moving car than a thin strip of small ones. */
static void az_create(void)
{
	static const int cols = 7, w = 120, h = 108, gap = 12;
	lv_obj_t *grid;

	az_panel = lv_obj_create(scr);
	plain(az_panel);
	lv_obj_set_pos(az_panel, 0, BAR_H);
	lv_obj_set_size(az_panel, 1024, 600 - BAR_H);
	lv_obj_set_style_bg_color(az_panel, lv_color_black(), 0);
	lv_obj_set_style_bg_opa(az_panel, LV_OPA_90, 0);
	lv_obj_remove_flag(az_panel, LV_OBJ_FLAG_SCROLLABLE);
	lv_obj_add_flag(az_panel, LV_OBJ_FLAG_CLICKABLE);
	lv_obj_add_event_cb(az_panel, az_close, LV_EVENT_CLICKED, NULL);	/* a tap off the letters closes it */
	grid = lv_obj_create(az_panel);
	plain(grid);
	lv_obj_set_size(grid, cols * w + (cols - 1) * gap, 4 * h + 3 * gap);
	lv_obj_center(grid);
	lv_obj_remove_flag(grid, LV_OBJ_FLAG_SCROLLABLE);
	for (int k = 0; k < 27; k++) {
		char t[4];
		lv_obj_t *b = lv_button_create(grid), *l;
		int pos = k;
		lv_obj_set_size(b, w, h);
		lv_obj_set_pos(b, (pos % cols) * (w + gap), (pos / cols) * (h + gap));
		lv_obj_set_style_bg_color(b, C_TILE2, 0);
		lv_obj_set_style_bg_color(b, C_ACCENT, LV_STATE_PRESSED);
		lv_obj_set_style_bg_opa(b, LV_OPA_30, LV_STATE_DISABLED);
		lv_obj_set_style_shadow_width(b, 0, 0);
		lv_obj_set_style_radius(b, 14, 0);
		if (k == 0)
			snprintf(t, sizeof t, "#");
		else
			snprintf(t, sizeof t, "%c", 'A' + k - 1);
		l = label(b, &lv_font_montserrat_48, C_TEXT, t);
		lv_obj_set_style_text_color(l, C_DIM, LV_STATE_DISABLED);
		lv_obj_set_style_text_opa(l, LV_OPA_40, LV_STATE_DISABLED);
		lv_obj_center(l);
		lv_obj_add_event_cb(b, az_key_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)k);
		az_keys[k] = b;
	}
	lv_obj_add_flag(az_panel, LV_OBJ_FLAG_HIDDEN);
}

void music_create(lv_obj_t *s, lv_obj_t *c)
{
	lv_obj_t *left, *right, *ctl, *top, *b;

	scr = s;
	row_styles();
	/* left: now playing */
	left = lv_obj_create(c);
	plain(left);
	lv_obj_set_pos(left, 24, 16);
	lv_obj_set_size(left, 380, 600 - BAR_H - 32);
	lv_obj_remove_flag(left, LV_OBJ_FLAG_SCROLLABLE);

	b = lv_obj_create(left);	/* art frame */
	lv_obj_set_size(b, ART, ART);
	lv_obj_align(b, LV_ALIGN_TOP_MID, 0, 0);
	lv_obj_set_style_bg_color(b, C_TILE, 0);
	lv_obj_set_style_border_width(b, 0, 0);
	lv_obj_set_style_radius(b, 14, 0);
	lv_obj_set_style_pad_all(b, 0, 0);
	lv_obj_set_style_clip_corner(b, true, 0);
	lv_obj_remove_flag(b, LV_OBJ_FLAG_SCROLLABLE);
	art_icon = label(b, &lv_font_montserrat_48, C_DIM, LV_SYMBOL_AUDIO);
	lv_obj_center(art_icon);
	art_img = lv_image_create(b);
	lv_obj_center(art_img);
	lv_obj_add_flag(art_img, LV_OBJ_FLAG_HIDDEN);

	title_l = label(left, &lv_font_montserrat_28, C_TEXT, "");
	lv_label_set_long_mode(title_l, LV_LABEL_LONG_DOT);
	lv_obj_set_width(title_l, 380);
	lv_obj_set_style_text_align(title_l, LV_TEXT_ALIGN_CENTER, 0);
	lv_obj_align(title_l, LV_ALIGN_TOP_MID, 0, ART + 14);
	sub_l = label(left, &lv_font_montserrat_20, C_DIM, "");
	lv_label_set_long_mode(sub_l, LV_LABEL_LONG_DOT);
	lv_obj_set_size(sub_l, 380, 52);
	lv_obj_set_style_text_align(sub_l, LV_TEXT_ALIGN_CENTER, 0);
	lv_obj_align(sub_l, LV_ALIGN_TOP_MID, 0, ART + 52);

	slider = lv_slider_create(left);
	lv_obj_set_width(slider, 340);
	lv_obj_align(slider, LV_ALIGN_TOP_MID, 0, ART + 122);
	lv_obj_set_style_bg_color(slider, C_TILE2, LV_PART_MAIN);
	lv_obj_set_style_bg_color(slider, C_ACCENT, LV_PART_INDICATOR);
	lv_obj_set_style_bg_color(slider, C_TEXT, LV_PART_KNOB);
	lv_obj_add_event_cb(slider, seek_released, LV_EVENT_RELEASED, NULL);
	pos_l = label(left, &lv_font_montserrat_16, C_DIM, "");
	lv_obj_align(pos_l, LV_ALIGN_TOP_LEFT, 20, ART + 138);
	dur_l = label(left, &lv_font_montserrat_16, C_DIM, "");
	lv_obj_align(dur_l, LV_ALIGN_TOP_RIGHT, -20, ART + 138);

	ctl = lv_obj_create(left);
	plain(ctl);
	lv_obj_set_size(ctl, 380, 96);
	lv_obj_align(ctl, LV_ALIGN_TOP_MID, 0, ART + 160);
	lv_obj_set_flex_flow(ctl, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(ctl, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_style_pad_column(ctl, 28, 0);
	lv_obj_remove_flag(ctl, LV_OBJ_FLAG_SCROLLABLE);
	round_button(ctl, LV_SYMBOL_PREV, 64, "prev", 0);
	play_b = round_button(ctl, LV_SYMBOL_PLAY, 88, "toggle", 1);
	play_l = lv_obj_get_child(play_b, 0);
	round_button(ctl, LV_SYMBOL_NEXT, 64, "next", 0);
	note_l = label(left, &lv_font_montserrat_16, C_DIM, "");
	lv_obj_set_width(note_l, 380);
	lv_obj_set_style_text_align(note_l, LV_TEXT_ALIGN_CENTER, 0);
	lv_obj_align(note_l, LV_ALIGN_BOTTOM_MID, 0, 0);

	/* right: library */
	right = lv_obj_create(c);
	plain(right);
	lv_obj_set_pos(right, 430, 16);
	lv_obj_set_size(right, 1024 - 430 - 24, 600 - BAR_H - 32);
	lv_obj_remove_flag(right, LV_OBJ_FLAG_SCROLLABLE);
	top = lv_obj_create(right);
	plain(top);
	lv_obj_set_size(top, LV_PCT(100), 52);
	lv_obj_set_flex_flow(top, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(top, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_style_pad_column(top, 10, 0);
	lv_obj_remove_flag(top, LV_OBJ_FLAG_SCROLLABLE);
	back_b = lv_button_create(top);
	lv_obj_set_style_bg_color(back_b, C_TILE2, 0);
	lv_obj_set_style_shadow_width(back_b, 0, 0);
	lv_obj_set_style_pad_all(back_b, 10, 0);
	lv_obj_center(label(back_b, &lv_font_montserrat_20, lv_color_white(), LV_SYMBOL_LEFT));
	lv_obj_add_event_cb(back_b, back_clicked, LV_EVENT_CLICKED, NULL);
	tab_albums = tab_button(top, "Albums", 0);
	tab_artists = tab_button(top, "Artists", 1);
	b = button(top, LV_SYMBOL_SHUFFLE "  Shuffle all", cmd_clicked, (void *)"shuffle");
	lv_obj_set_style_bg_color(b, C_TILE2, 0);
	lv_obj_set_style_shadow_width(b, 0, 0);
	lv_obj_set_style_pad_ver(b, 10, 0);
	az_b = button(top, "A-Z", az_open, NULL);
	lv_obj_set_style_bg_color(az_b, C_TILE2, 0);
	lv_obj_set_style_shadow_width(az_b, 0, 0);
	lv_obj_set_style_pad_ver(az_b, 10, 0);
	lv_obj_add_flag(az_b, LV_OBJ_FLAG_HIDDEN);
	hdr_l = label(right, &lv_font_montserrat_20, C_DIM, "");
	lv_label_set_long_mode(hdr_l, LV_LABEL_LONG_DOT);
	lv_obj_set_width(hdr_l, LV_PCT(100));
	lv_obj_set_pos(hdr_l, 0, 60);

	list = lv_obj_create(right);
	plain(list);
	lv_obj_set_pos(list, 0, 92);
	lv_obj_set_size(list, LV_PCT(100), 600 - BAR_H - 32 - 92);
	lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_style_pad_row(list, 8, 0);
	lv_obj_set_scroll_dir(list, LV_DIR_VER);
	empty_l = label(right, &lv_font_montserrat_20, C_DIM, "");
	lv_label_set_long_mode(empty_l, LV_LABEL_LONG_WRAP);
	lv_obj_set_width(empty_l, LV_PCT(90));
	lv_obj_set_pos(empty_l, 0, 110);

	az_create();
	lv_timer_create(tick, 500, NULL);
	status_poll();
}

/* ---------- the strip under Android Auto ---------- */

#define STRIP_ART 56

static struct {
	lv_obj_t *box, *prog, *art, *icon, *title, *sub, *ctl, *play_l, *info;
	lv_image_dsc_t dsc;
	int art_shown;
} strip = { .art_shown = -1 };

static void strip_update(void)
{
	int have = st.ok && st.count;

	if (!strip.box || lv_obj_has_flag(strip.box, LV_OBJ_FLAG_HIDDEN))
		return;
	if (have) {
		lv_label_set_text(strip.title, st.title);
		lv_label_set_text_fmt(strip.sub, "%s", st.note[0] ? st.note : st.artist);
		lv_label_set_text(strip.play_l, !strcmp(st.state, "play") ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY);
		lv_bar_set_range(strip.prog, 0, st.dur > 0 ? st.dur / 1000 : 1);
		lv_bar_set_value(strip.prog, st.pos / 1000, LV_ANIM_OFF);
		lv_obj_remove_flag(strip.ctl, LV_OBJ_FLAG_HIDDEN);
		lv_obj_remove_flag(strip.prog, LV_OBJ_FLAG_HIDDEN);
	} else {
		lv_label_set_text(strip.title, st.ok && st.tracks ? "Music" : "");
		lv_label_set_text(strip.sub, st.ok && st.tracks ? "Nothing playing" : "");
		lv_obj_add_flag(strip.ctl, LV_OBJ_FLAG_HIDDEN);
		lv_obj_add_flag(strip.prog, LV_OBJ_FLAG_HIDDEN);
	}
	if ((have ? st.art : 0) != strip.art_shown) {
		strip.art_shown = have ? st.art : 0;
		art_fetch(strip.art_shown, STRIP_ART, &strip.dsc, strip.art, strip.icon);
	}
}

static lv_obj_t *strip_button(lv_obj_t *parent, const char *sym, const char *cmd, int accent)
{
	lv_obj_t *b = round_button(parent, sym, 52, cmd, accent);
	return b;
}

lv_obj_t *music_strip_create(lv_obj_t *parent, int h)
{
	lv_obj_t *b, *txt;

	strip.box = lv_obj_create(parent);
	lv_obj_remove_style_all(strip.box);
	lv_obj_set_size(strip.box, 1024, h);
	lv_obj_align(strip.box, LV_ALIGN_BOTTOM_LEFT, 0, 0);
	lv_obj_set_style_bg_color(strip.box, C_BG, 0);
	lv_obj_set_style_bg_opa(strip.box, LV_OPA_COVER, 0);
	lv_obj_remove_flag(strip.box, LV_OBJ_FLAG_SCROLLABLE);

	strip.prog = lv_bar_create(strip.box);
	lv_obj_set_size(strip.prog, 1024, 3);
	lv_obj_set_pos(strip.prog, 0, 0);
	lv_obj_set_style_radius(strip.prog, 0, LV_PART_MAIN);
	lv_obj_set_style_radius(strip.prog, 0, LV_PART_INDICATOR);
	lv_obj_set_style_bg_color(strip.prog, C_TILE2, LV_PART_MAIN);
	lv_obj_set_style_bg_color(strip.prog, C_ACCENT, LV_PART_INDICATOR);

	b = lv_obj_create(strip.box);	/* art */
	lv_obj_remove_style_all(b);
	lv_obj_set_size(b, STRIP_ART, STRIP_ART);
	lv_obj_align(b, LV_ALIGN_LEFT_MID, 12, 2);
	lv_obj_set_style_bg_color(b, C_TILE, 0);
	lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
	lv_obj_set_style_radius(b, 8, 0);
	lv_obj_set_style_clip_corner(b, true, 0);
	strip.icon = label(b, &lv_font_montserrat_28, C_DIM, LV_SYMBOL_AUDIO);
	lv_obj_center(strip.icon);
	strip.art = lv_image_create(b);
	lv_obj_center(strip.art);
	lv_obj_add_flag(strip.art, LV_OBJ_FLAG_HIDDEN);

	txt = lv_obj_create(strip.box);
	plain(txt);
	lv_obj_set_size(txt, 420, h - 8);
	lv_obj_align(txt, LV_ALIGN_LEFT_MID, 12 + STRIP_ART + 14, 2);
	lv_obj_set_flex_flow(txt, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_flex_align(txt, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
	lv_obj_remove_flag(txt, LV_OBJ_FLAG_SCROLLABLE);
	lv_obj_add_flag(txt, LV_OBJ_FLAG_CLICKABLE);
	strip.title = label(txt, &lv_font_montserrat_20, C_TEXT, "");
	lv_label_set_long_mode(strip.title, LV_LABEL_LONG_DOT);
	lv_obj_set_width(strip.title, LV_PCT(100));
	strip.sub = label(txt, &lv_font_montserrat_16, C_DIM, "");
	lv_label_set_long_mode(strip.sub, LV_LABEL_LONG_DOT);
	lv_obj_set_width(strip.sub, LV_PCT(100));

	strip.ctl = lv_obj_create(strip.box);
	plain(strip.ctl);
	lv_obj_set_size(strip.ctl, 200, h - 8);
	lv_obj_align(strip.ctl, LV_ALIGN_LEFT_MID, 520, 2);
	lv_obj_set_flex_flow(strip.ctl, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(strip.ctl, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_style_pad_column(strip.ctl, 14, 0);
	lv_obj_remove_flag(strip.ctl, LV_OBJ_FLAG_SCROLLABLE);
	strip_button(strip.ctl, LV_SYMBOL_PREV, "prev", 0);
	b = strip_button(strip.ctl, LV_SYMBOL_PLAY, "toggle", 1);
	strip.play_l = lv_obj_get_child(b, 0);
	strip_button(strip.ctl, LV_SYMBOL_NEXT, "next", 0);

	strip.info = label(strip.box, &lv_font_montserrat_20, C_TEXT, "");
	lv_obj_set_style_text_align(strip.info, LV_TEXT_ALIGN_RIGHT, 0);
	lv_obj_align(strip.info, LV_ALIGN_RIGHT_MID, -16, 2);
	return strip.box;
}

static int strip_shown(void)
{
	return strip.box && lv_screen_active() == lv_obj_get_screen(strip.box);
}

void music_strip_info(const char *text)
{
	if (strip.info && strcmp(lv_label_get_text(strip.info), text))
		lv_label_set_text(strip.info, text);
}

void music_shown(void)
{
	status_poll();
	now_update();
	list_show();
}

int music_now_playing(char *buf, size_t n)
{
	if (!st.ok || !st.count || strcmp(st.state, "play"))
		return 0;
	snprintf(buf, n, "%s", st.title);
	return 1;
}
