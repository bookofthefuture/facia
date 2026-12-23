/* Screens: Drive (headline numbers), Battery (cells), VCU (ZombieVerter parameters, editable), Bus (every frame).
 * Values come from the bus (DBC signals) and the VCU worker; a value older than STALE_MS shows as "--". */
#include "app.h"
#include "can.h"

#include "lvgl.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "theme.h"

static lv_obj_t *tabview;

/* ---------- helpers ---------- */

const char *nice_unit(const char *u)
{
	if (!u)
		return "";
	if (!strcmp(u, "degC"))
		return "°C";
	return u;
}

lv_obj_t *label(lv_obj_t *parent, const lv_font_t *font, lv_color_t color, const char *text)
{
	lv_obj_t *l = lv_label_create(parent);

	lv_obj_set_style_text_font(l, font, 0);
	lv_obj_set_style_text_color(l, color, 0);
	lv_label_set_text(l, text);
	return l;
}

lv_obj_t *button(lv_obj_t *parent, const char *text, lv_event_cb_t cb, void *user)
{
	lv_obj_t *b = lv_button_create(parent), *l;

	lv_obj_set_style_bg_color(b, C_ACCENT, 0);
	lv_obj_set_style_pad_hor(b, 18, 0);
	lv_obj_set_style_pad_ver(b, 12, 0);
	l = label(b, &lv_font_montserrat_20, lv_color_white(), text);
	lv_obj_center(l);
	if (cb)
		lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, user);
	return b;
}

void plain(lv_obj_t *o)
{
	lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, 0);
	lv_obj_set_style_border_width(o, 0, 0);
	lv_obj_set_style_pad_all(o, 0, 0);
	lv_obj_set_style_radius(o, 0, 0);
}

/* ---------- Drive ---------- */

struct tile {
	const char *title, *signal, *unit;	/* unit overrides the DBC's */
	const char *fmt;
	lv_obj_t *value, *unit_l, *bar;
};

static struct tile tiles[] = {
	{ "State of charge", "BMS_SOC.SOC", "%", "%.0f" },
	{ "Power", "ISA_Power.Power", "kW", "%.1f" },
	{ "Pack voltage", "BMS_Battery.PackVoltage", "V", "%.1f" },
	{ "Current", "ISA_Current.Current", "A", "%.1f" },
	{ "Mode", "VCU_State.OpMode", "", NULL },	/* label from VAL_ */
	{ "Cell min / max", NULL, "mV", NULL },
	{ "Battery temp", "BMS_Battery.AvgTemperature", "°C", "%.1f" },
	{ "Heater out", "Heater_Status.OutletTemp", "°C", "%.0f" },
};
#define NTILES (int)(sizeof(tiles) / sizeof(tiles[0]))

static void drive_create(lv_obj_t *tab)
{
	lv_obj_set_flex_flow(tab, LV_FLEX_FLOW_ROW_WRAP);
	lv_obj_set_style_pad_all(tab, 12, 0);
	lv_obj_set_style_pad_gap(tab, 12, 0);
	for (int i = 0; i < NTILES; i++) {
		struct tile *t = &tiles[i];
		lv_obj_t *box = lv_obj_create(tab), *row;
		lv_obj_set_size(box, (1024 - 12 * 5) / 4, 218);
		lv_obj_set_style_bg_color(box, C_TILE, 0);
		lv_obj_set_style_border_width(box, 0, 0);
		lv_obj_set_style_radius(box, 12, 0);
		lv_obj_set_style_pad_all(box, 16, 0);
		lv_obj_remove_flag(box, LV_OBJ_FLAG_SCROLLABLE);
		lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
		lv_obj_set_flex_align(box, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
		label(box, &lv_font_montserrat_20, C_DIM, t->title);
		row = lv_obj_create(box);
		plain(row);
		lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
		lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
		lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
		lv_obj_set_style_pad_column(row, 8, 0);
		t->value = label(row, t->fmt || i == 5 ? &lv_font_montserrat_48 : &lv_font_montserrat_40, C_TEXT, "--");
		t->unit_l = label(row, &lv_font_montserrat_20, C_DIM, t->unit);
		if (i == 0) {	/* SOC bar */
			t->bar = lv_bar_create(box);
			lv_obj_set_size(t->bar, LV_PCT(100), 14);
			lv_bar_set_range(t->bar, 0, 100);
			lv_obj_set_style_bg_color(t->bar, lv_color_hex(0x30363d), 0);
			lv_obj_set_style_bg_color(t->bar, C_OK, LV_PART_INDICATOR);
		}
		if (i == 5)
			lv_obj_set_style_text_font(t->value, &lv_font_montserrat_28, 0);
	}
}

static void drive_update(void)
{
	char buf[48];

	for (int i = 0; i < NTILES; i++) {
		struct tile *t = &tiles[i];
		double v, v2;
		if (i == 5) {	/* min / max cell, and the gap */
			if (bus_signal(&app.bus, "MinCellVoltage", &v, STALE_MS) &&
			    bus_signal(&app.bus, "MaxCellVoltage", &v2, STALE_MS)) {
				snprintf(buf, sizeof(buf), "%.0f / %.0f\ngap %.0f", v, v2, v2 - v);
				lv_label_set_text(t->value, buf);
			} else {
				lv_label_set_text(t->value, "--");
			}
			continue;
		}
		if (!bus_signal(&app.bus, t->signal, &v, STALE_MS)) {
			lv_label_set_text(t->value, "--");
			lv_obj_set_style_text_color(t->value, C_DIM, 0);
			continue;
		}
		lv_obj_set_style_text_color(t->value, C_TEXT, 0);
		if (t->fmt) {
			snprintf(buf, sizeof(buf), t->fmt, v);
			lv_label_set_text(t->value, buf);
		} else {
			const char *l = bus_signal_label(&app.bus, t->signal);
			if (l)
				lv_label_set_text(t->value, l);
			else
				lv_label_set_text_fmt(t->value, "%d", (int)v);
		}
		if (t->bar) {
			lv_bar_set_value(t->bar, (int)v, LV_ANIM_OFF);
			lv_obj_set_style_bg_color(t->bar, v < 15 ? C_BAD : v < 30 ? C_WARN : C_OK, LV_PART_INDICATOR);
		}
		if (i == 1)	/* regen green */
			lv_obj_set_style_text_color(t->value, v < -0.5 ? C_OK : C_TEXT, 0);
	}
}

/* ---------- Battery ---------- */

static lv_obj_t *cell_summary, *cell_grid, *cell_l[16][16], *temp_l[16];
static int cell_rows_built = -1;

static void battery_create(lv_obj_t *tab)
{
	lv_obj_set_flex_flow(tab, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_style_pad_all(tab, 12, 0);
	lv_obj_set_style_pad_row(tab, 10, 0);
	cell_summary = label(tab, &lv_font_montserrat_28, C_TEXT, "No cell module frames (0x100-0x18F) yet");
	cell_grid = lv_obj_create(tab);
	plain(cell_grid);
	lv_obj_set_size(cell_grid, LV_PCT(100), LV_SIZE_CONTENT);
	lv_obj_set_flex_flow(cell_grid, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_style_pad_row(cell_grid, 6, 0);
}

static int ncells_of(int m)
{
	int n = 0;

	for (int c = 0; c < 16; c++)
		if (app.bus.cell_mv[m][c])
			n = c + 1;
	return n;
}

static void battery_build_rows(void)
{
	lv_obj_clean(cell_grid);
	memset(cell_l, 0, sizeof(cell_l));
	memset(temp_l, 0, sizeof(temp_l));
	for (int m = 0; m < 16; m++) {
		lv_obj_t *row;
		if (!app.bus.cell_seen[m])
			continue;
		row = lv_obj_create(cell_grid);
		plain(row);
		lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
		lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
		lv_obj_set_style_pad_column(row, 4, 0);
		lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
		lv_obj_set_width(label(row, &lv_font_montserrat_20, C_DIM, ""), 0);
		lv_label_set_text_fmt(label(row, &lv_font_montserrat_20, C_DIM, ""), "M%-2d", m + 1);
		for (int c = 0; c < 16; c++) {
			lv_obj_t *l = label(row, &lv_font_montserrat_16, C_TEXT, "");
			lv_obj_set_size(l, 50, 30);
			lv_obj_set_style_bg_opa(l, LV_OPA_COVER, 0);
			lv_obj_set_style_bg_color(l, C_TILE, 0);
			lv_obj_set_style_radius(l, 4, 0);
			lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
			lv_obj_set_style_pad_top(l, 6, 0);
			cell_l[m][c] = l;
		}
		temp_l[m] = label(row, &lv_font_montserrat_16, C_DIM, "");
	}
	cell_rows_built = 0;
	for (int m = 0; m < 16; m++)
		cell_rows_built += app.bus.cell_seen[m];
}

static void battery_update(void)
{
	int seen = 0, n = 0, vmin = 99999, vmax = 0;
	long sum = 0;

	for (int m = 0; m < 16; m++)
		seen += app.bus.cell_seen[m];
	if (!seen)
		return;
	if (seen != cell_rows_built)
		battery_build_rows();
	for (int m = 0; m < 16; m++)
		for (int c = 0, nc = ncells_of(m); c < nc; c++) {
			int v = app.bus.cell_mv[m][c];
			sum += v;
			n++;
			if (v < vmin)
				vmin = v;
			if (v > vmax)
				vmax = v;
		}
	if (!n)
		return;
	{
		int avg = sum / n;
		int stale = now_ms() - app.bus.cell_last_ms > STALE_MS;
		lv_label_set_text_fmt(cell_summary, "%d cells   min %d   max %d   gap %d mV   avg %d mV%s", n, vmin, vmax,
				      vmax - vmin, avg, stale ? "   (stale)" : "");
		for (int m = 0; m < 16; m++) {
			int nc = ncells_of(m);
			if (!cell_l[m][0])
				continue;
			for (int c = 0; c < 16; c++) {
				lv_obj_t *l = cell_l[m][c];
				if (c >= nc) {
					lv_obj_add_flag(l, LV_OBJ_FLAG_HIDDEN);
					continue;
				}
				int v = app.bus.cell_mv[m][c], d = v - avg;
				lv_obj_remove_flag(l, LV_OBJ_FLAG_HIDDEN);
				lv_label_set_text_fmt(l, "%d", v);
				/* blue = low, red = high; vivid at 20 mV from the average */
				int k = abs(d) * 255 / 20;
				if (k > 255)
					k = 255;
				lv_obj_set_style_bg_color(l, lv_color_mix(d < 0 ? lv_color_hex(0x1f6feb) : C_BAD, C_TILE, k), 0);
				if (v == vmin || v == vmax)
					lv_obj_set_style_text_color(l, lv_color_white(), 0);
				else
					lv_obj_set_style_text_color(l, C_TEXT, 0);
			}
			lv_label_set_text_fmt(temp_l[m], " %d %d °C", app.bus.cell_temp[m][0], app.bus.cell_temp[m][1]);
		}
	}
}

/* ---------- VCU (ZombieVerter parameters) ---------- */

static lv_obj_t *vcu_cats, *vcu_table, *vcu_msg, *vcu_save_btn;
static uint32_t vcu_gen_seen = (uint32_t)-1;
static char vcu_cat[48] = "";	/* "" = live values */
static int vcu_rows[200], vcu_nrows;	/* db indexes shown in the table */
static int edit_index = -1;
static lv_obj_t *edit_win, *edit_ta, *edit_dd;

static int64_t vcu_error_until;	/* an input error stays up for a few seconds */

static void vcu_error(const char *fmt, ...)
{
	char buf[160];
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	lv_label_set_text(vcu_msg, buf);
	lv_obj_set_style_text_color(vcu_msg, C_BAD, 0);
	vcu_error_until = now_ms() + 4000;
}

static int is_live_cat(void)
{
	return !strcmp(vcu_cat, "Values");
}

static void fmt_value(const struct oi_param *p, double v, char *buf, int len)
{
	char tmp[96];
	const char *lab = p->nenums ? oi_enum_label(p, (int)lround(v), tmp, sizeof(tmp)) : NULL;

	if (lab)
		snprintf(buf, len, "%s", lab);
	else if (fabs(v - lround(v)) < 1e-6)
		snprintf(buf, len, "%ld %s", lround(v), p->nenums ? "" : nice_unit(p->unit));
	else
		snprintf(buf, len, "%.2f %s", v, p->nenums ? "" : nice_unit(p->unit));
}

static void vcu_fill_table(void)
{
	int poll[64], np = 0;

	vcu_nrows = 0;
	vcu_lock(&app.vcu);
	for (int i = 0; i < app.vcu.db.n && vcu_nrows < 200; i++) {
		struct oi_param *p = &app.vcu.db.p[i];
		if (is_live_cat() ? p->isparam : (!p->isparam || !p->category || strcmp(p->category, vcu_cat)))
			continue;
		vcu_rows[vcu_nrows++] = i;
		if (np < 64)
			poll[np++] = p->id;
	}
	lv_table_set_row_count(vcu_table, vcu_nrows);
	for (int r = 0; r < vcu_nrows; r++) {
		struct oi_param *p = &app.vcu.db.p[vcu_rows[r]];
		char buf[128];
		fmt_value(p, app.vcu.live[vcu_rows[r]], buf, sizeof(buf));
		lv_table_set_cell_value(vcu_table, r, 0, p->name);
		lv_table_set_cell_value(vcu_table, r, 1, buf);
	}
	vcu_unlock(&app.vcu);
	vcu_set_poll(&app.vcu, poll, np);
}

static void cat_clicked(lv_event_t *e)
{
	lv_obj_t *b = lv_event_get_target_obj(e);

	snprintf(vcu_cat, sizeof(vcu_cat), "%s", lv_list_get_button_text(vcu_cats, b));
	for (uint32_t i = 0; i < lv_obj_get_child_count(vcu_cats); i++)
		lv_obj_set_style_bg_color(lv_obj_get_child(vcu_cats, i), lv_obj_get_child(vcu_cats, i) == b ? C_ACCENT : C_TILE, 0);
	lv_obj_scroll_to_y(vcu_table, 0, LV_ANIM_OFF);
	vcu_fill_table();
}

static void vcu_build_cats(void)
{
	char seen[40][48];
	int ns = 0;
	lv_obj_t *first = NULL;

	lv_obj_clean(vcu_cats);
	vcu_lock(&app.vcu);
	for (int i = -1; i < app.vcu.db.n; i++) {
		const char *c = i < 0 ? "Values" : app.vcu.db.p[i].category;
		int dup = 0;
		if (!c || (i >= 0 && !app.vcu.db.p[i].isparam))
			continue;
		for (int k = 0; k < ns; k++)
			dup |= !strcmp(seen[k], c);
		if (dup || ns >= 40)
			continue;
		snprintf(seen[ns++], 48, "%s", c);
		lv_obj_t *b = lv_list_add_button(vcu_cats, NULL, c);
		lv_obj_set_style_bg_color(b, C_TILE, 0);
		lv_obj_set_style_text_color(b, C_TEXT, 0);
		lv_obj_set_style_text_font(b, &lv_font_montserrat_20, 0);
		lv_obj_add_event_cb(b, cat_clicked, LV_EVENT_CLICKED, NULL);
		lv_label_set_long_mode(lv_obj_get_child(b, -1), LV_LABEL_LONG_DOT);
		if (!first || !strcmp(c, vcu_cat))
			first = b;
	}
	vcu_unlock(&app.vcu);
	if (first)
		lv_obj_send_event(first, LV_EVENT_CLICKED, NULL);
}

static void edit_close(lv_event_t *e)
{
	if (edit_win)
		lv_obj_delete(edit_win);
	edit_win = edit_ta = edit_dd = NULL;
	edit_index = -1;
}

static void edit_apply(lv_event_t *e)
{
	double v;
	int id = -1, ok = 0;

	vcu_lock(&app.vcu);
	if (edit_index >= 0 && edit_index < app.vcu.db.n) {
		struct oi_param *p = &app.vcu.db.p[edit_index];
		id = p->id;
		if (edit_dd) {
			int sel = lv_dropdown_get_selected(edit_dd);
			if (sel >= 0 && sel < p->nenums) {
				v = p->enums[sel].value;
				ok = 1;
			}
		} else if (edit_ta) {
			ok = oi_parse_value(p, lv_textarea_get_text(edit_ta), &v) == 0 && v >= p->min && v <= p->max;
			if (!ok)
				vcu_error("%s: enter %g to %g", p->name, p->min, p->max);
		}
	}
	vcu_unlock(&app.vcu);
	if (ok) {
		vcu_request_write(&app.vcu, id, v);
		lv_label_set_text(vcu_msg, "writing...");
		edit_close(e);
	}
}

static void row_clicked(lv_event_t *e)
{
	uint32_t row, col;
	struct oi_param *p;
	char buf[128], opts[1024] = "";
	lv_obj_t *box, *btns;

	lv_table_get_selected_cell(vcu_table, &row, &col);
	if (row == LV_TABLE_CELL_NONE || (int)row >= vcu_nrows || is_live_cat() || edit_win)
		return;
	vcu_lock(&app.vcu);
	edit_index = vcu_rows[row];
	p = &app.vcu.db.p[edit_index];

	edit_win = lv_obj_create(lv_layer_top());
	lv_obj_set_size(edit_win, LV_PCT(100), LV_PCT(100));
	lv_obj_set_style_bg_color(edit_win, lv_color_black(), 0);
	lv_obj_set_style_bg_opa(edit_win, LV_OPA_70, 0);
	lv_obj_set_style_border_width(edit_win, 0, 0);
	box = lv_obj_create(edit_win);
	lv_obj_set_size(box, 640, LV_SIZE_CONTENT);
	lv_obj_align(box, LV_ALIGN_TOP_MID, 0, 20);
	lv_obj_set_style_bg_color(box, C_TILE, 0);
	lv_obj_set_style_border_width(box, 0, 0);
	lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_style_pad_row(box, 12, 0);
	label(box, &lv_font_montserrat_28, C_TEXT, p->name);
	fmt_value(p, app.vcu.live[edit_index], buf, sizeof(buf));
	lv_label_set_text_fmt(label(box, &lv_font_montserrat_20, C_DIM, ""), "Now %s.  Range %g to %g, default %g", buf, p->min,
			      p->max, p->def);
	if (p->nenums && !p->bitfield) {
		int sel = 0;
		for (int k = 0; k < p->nenums; k++) {
			if (k)
				strncat(opts, "\n", sizeof(opts) - strlen(opts) - 1);
			strncat(opts, p->enums[k].label, sizeof(opts) - strlen(opts) - 1);
			if (p->enums[k].value == (int)lround(app.vcu.live[edit_index]))
				sel = k;
		}
		edit_dd = lv_dropdown_create(box);
		lv_obj_set_width(edit_dd, LV_PCT(100));
		lv_obj_set_style_text_font(edit_dd, &lv_font_montserrat_28, 0);
		lv_dropdown_set_options(edit_dd, opts);
		lv_dropdown_set_selected(edit_dd, sel);
	} else {
		snprintf(buf, sizeof(buf), "%g", app.vcu.live[edit_index]);
		edit_ta = lv_textarea_create(box);
		lv_textarea_set_one_line(edit_ta, true);
		lv_obj_set_width(edit_ta, LV_PCT(100));
		lv_obj_set_style_text_font(edit_ta, &lv_font_montserrat_28, 0);
		lv_textarea_set_text(edit_ta, buf);
		lv_textarea_set_accepted_chars(edit_ta, "0123456789.-");
	}
	vcu_unlock(&app.vcu);
	btns = lv_obj_create(box);
	plain(btns);
	lv_obj_set_size(btns, LV_PCT(100), LV_SIZE_CONTENT);
	lv_obj_set_flex_flow(btns, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(btns, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_style_pad_column(btns, 12, 0);
	lv_obj_set_style_bg_color(button(btns, "Cancel", edit_close, NULL), lv_color_hex(0x30363d), 0);
	button(btns, "Set", edit_apply, NULL);
	if (edit_ta) {
		lv_obj_t *kb = lv_keyboard_create(edit_win);
		lv_keyboard_set_mode(kb, LV_KEYBOARD_MODE_NUMBER);
		lv_keyboard_set_textarea(kb, edit_ta);
		lv_obj_set_size(kb, LV_PCT(100), 260);
		lv_obj_set_style_bg_color(kb, C_BG, 0);
		lv_obj_set_style_bg_color(kb, C_TILE, LV_PART_ITEMS);
		lv_obj_set_style_text_color(kb, C_TEXT, LV_PART_ITEMS);
		lv_obj_set_style_text_font(kb, &lv_font_montserrat_28, LV_PART_ITEMS);
		lv_obj_add_event_cb(kb, edit_apply, LV_EVENT_READY, NULL);
		lv_obj_add_event_cb(kb, edit_close, LV_EVENT_CANCEL, NULL);
	}
}

static void save_confirmed(lv_event_t *e)
{
	lv_obj_t *mb = lv_event_get_user_data(e);

	vcu_request_save(&app.vcu);
	lv_label_set_text(vcu_msg, "saving...");
	lv_msgbox_close(mb);
}

static void save_cancel(lv_event_t *e)
{
	lv_msgbox_close(lv_event_get_user_data(e));
}

static void save_clicked(lv_event_t *e)
{
	lv_obj_t *mb = lv_msgbox_create(NULL), *b;

	lv_msgbox_add_title(mb, "Save to flash?");
	lv_msgbox_add_text(mb, "The ZombieVerter keeps the current parameters after a power cycle.");
	b = lv_msgbox_add_footer_button(mb, "Save");
	lv_obj_add_event_cb(b, save_confirmed, LV_EVENT_CLICKED, mb);
	lv_msgbox_add_close_button(mb);
	b = lv_msgbox_add_footer_button(mb, "Cancel");
	lv_obj_add_event_cb(b, save_cancel, LV_EVENT_CLICKED, mb);
}

static void vcu_create(lv_obj_t *tab)
{
	lv_obj_t *right, *bar;

	lv_obj_set_flex_flow(tab, LV_FLEX_FLOW_ROW);
	lv_obj_set_style_pad_all(tab, 8, 0);
	lv_obj_set_style_pad_column(tab, 8, 0);
	vcu_cats = lv_list_create(tab);
	lv_obj_set_size(vcu_cats, 260, LV_PCT(100));
	lv_obj_set_style_bg_color(vcu_cats, C_BG, 0);
	lv_obj_set_style_border_width(vcu_cats, 0, 0);
	lv_obj_set_style_pad_row(vcu_cats, 4, 0);

	right = lv_obj_create(tab);
	plain(right);
	lv_obj_set_flex_grow(right, 1);
	lv_obj_set_height(right, LV_PCT(100));
	lv_obj_set_flex_flow(right, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_style_pad_row(right, 8, 0);
	bar = lv_obj_create(right);
	plain(bar);
	lv_obj_set_size(bar, LV_PCT(100), LV_SIZE_CONTENT);
	lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	vcu_msg = label(bar, &lv_font_montserrat_20, C_DIM, "Connecting...");
	lv_obj_set_flex_grow(vcu_msg, 1);
	lv_label_set_long_mode(vcu_msg, LV_LABEL_LONG_DOT);
	vcu_save_btn = button(bar, "Save to flash", save_clicked, NULL);

	vcu_table = lv_table_create(right);
	lv_obj_set_width(vcu_table, LV_PCT(100));
	lv_obj_set_flex_grow(vcu_table, 1);
	lv_table_set_column_count(vcu_table, 2);
	lv_table_set_column_width(vcu_table, 0, 380);
	lv_table_set_column_width(vcu_table, 1, 340);
	lv_obj_set_style_bg_color(vcu_table, C_BG, 0);
	lv_obj_set_style_border_width(vcu_table, 0, 0);
	lv_obj_set_style_bg_color(vcu_table, C_TILE, LV_PART_ITEMS);
	lv_obj_set_style_text_color(vcu_table, C_TEXT, LV_PART_ITEMS);
	lv_obj_set_style_border_color(vcu_table, C_BG, LV_PART_ITEMS);
	lv_obj_set_style_pad_ver(vcu_table, 12, LV_PART_ITEMS);
	lv_obj_add_event_cb(vcu_table, row_clicked, LV_EVENT_VALUE_CHANGED, NULL);
}

static void vcu_update(void)
{
	static uint32_t writes_seen;
	enum vcu_state st;
	uint32_t gen, writes;
	char msg[160];

	vcu_lock(&app.vcu);
	st = app.vcu.state;
	gen = app.vcu.generation;
	writes = app.vcu.writes_done;
	snprintf(msg, sizeof(msg), "%s", app.vcu.status);
	vcu_unlock(&app.vcu);
	if (gen != vcu_gen_seen) {
		vcu_gen_seen = gen;
		vcu_build_cats();
	}
	if (writes != writes_seen || st != VCU_LOADING) {
		writes_seen = writes;
		if (now_ms() > vcu_error_until) {
			lv_label_set_text(vcu_msg, msg);
			lv_obj_set_style_text_color(vcu_msg, st == VCU_ERROR ? C_WARN : C_DIM, 0);
		}
	}
	if (st == VCU_READY && !edit_win) {	/* refresh values in place */
		vcu_lock(&app.vcu);
		for (int r = 0; r < vcu_nrows && r < (int)lv_table_get_row_count(vcu_table); r++) {
			char buf[128];
			fmt_value(&app.vcu.db.p[vcu_rows[r]], app.vcu.live[vcu_rows[r]], buf, sizeof(buf));
			if (strcmp(lv_table_get_cell_value(vcu_table, r, 1), buf))
				lv_table_set_cell_value(vcu_table, r, 1, buf);
		}
		vcu_unlock(&app.vcu);
	}
	if (st == VCU_READY)
		lv_obj_remove_state(vcu_save_btn, LV_STATE_DISABLED);
	else
		lv_obj_add_state(vcu_save_btn, LV_STATE_DISABLED);
}

/* ---------- Bus ---------- */

static lv_obj_t *bus_table, *bus_head;

static void bus_create(lv_obj_t *tab)
{
	static const char *hdr[] = { "ID", "Name", "Data", "Hz", "Count" };
	static const int w[] = { 120, 230, 360, 110, 160 };

	lv_obj_set_flex_flow(tab, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_style_pad_all(tab, 8, 0);
	bus_head = label(tab, &lv_font_montserrat_20, C_DIM, "");
	bus_table = lv_table_create(tab);
	lv_obj_set_width(bus_table, LV_PCT(100));
	lv_obj_set_flex_grow(bus_table, 1);
	lv_table_set_column_count(bus_table, 5);
	for (int c = 0; c < 5; c++) {
		lv_table_set_column_width(bus_table, c, w[c]);
		lv_table_set_cell_value(bus_table, 0, c, hdr[c]);
	}
	lv_obj_set_style_bg_color(bus_table, C_BG, 0);
	lv_obj_set_style_border_width(bus_table, 0, 0);
	lv_obj_set_style_bg_color(bus_table, C_TILE, LV_PART_ITEMS);
	lv_obj_set_style_text_color(bus_table, C_TEXT, LV_PART_ITEMS);
	lv_obj_set_style_text_font(bus_table, &lv_font_montserrat_16, LV_PART_ITEMS);
	lv_obj_set_style_border_color(bus_table, C_BG, LV_PART_ITEMS);
	lv_obj_set_style_pad_ver(bus_table, 6, LV_PART_ITEMS);
}

static int cmp_frame(const void *a, const void *b)
{
	const struct bus_frame *x = *(struct bus_frame *const *)a, *y = *(struct bus_frame *const *)b;

	return (x->can_id > y->can_id) - (x->can_id < y->can_id);
}

static void bus_update(void)
{
	struct bus_frame *f[BUS_MAX_IDS];
	int n = app.bus.nframes;
	int64_t now = now_ms();

	if (app.bus.fd < 0) {
		lv_label_set_text_fmt(bus_head, "Cannot open %s. Plug in the UCAN and run can-up.", app.bus.iface);
		return;
	}
	lv_label_set_text_fmt(bus_head, "%s   %d IDs   %.0f frames/s   %u frames", app.bus.iface, n, app.bus.fps,
			      (unsigned)app.bus.total);
	for (int i = 0; i < n; i++)
		f[i] = &app.bus.frames[i];
	qsort(f, n, sizeof(f[0]), cmp_frame);
	lv_table_set_row_count(bus_table, n + 1);
	for (int i = 0; i < n; i++) {
		char id[16], data[32] = "", hz[16], cnt[16];
		int r = i + 1, stale = now - f[i]->last_ms > STALE_MS;
		if (f[i]->can_id & CAN_EFF_FLAG)
			snprintf(id, sizeof(id), "%08X", f[i]->can_id & CAN_EFF_MASK);
		else
			snprintf(id, sizeof(id), "%03X", f[i]->can_id);
		for (int k = 0; k < f[i]->dlc; k++)
			snprintf(data + 3 * k, sizeof(data) - 3 * k, "%02X ", f[i]->data[k]);
		snprintf(hz, sizeof(hz), stale ? "stale" : "%.1f", f[i]->hz);
		snprintf(cnt, sizeof(cnt), "%u", (unsigned)f[i]->count);
		lv_table_set_cell_value(bus_table, r, 0, id);
		lv_table_set_cell_value(bus_table, r, 1, f[i]->msg ? f[i]->msg->name : "");
		lv_table_set_cell_value(bus_table, r, 2, data);
		lv_table_set_cell_value(bus_table, r, 3, hz);
		lv_table_set_cell_value(bus_table, r, 4, cnt);
	}
}

/* ---------- System ---------- */

/* The unit itself: its addresses, temperature, supply, and the switches a user may need. */

#define REMOTE_SHELL_FLAG "/mnt/sd/remote-shell"

static lv_obj_t *sys_info, *sys_shell_sw;

static int read_line(const char *path, char *buf, int n)
{
	FILE *f = fopen(path, "r");
	if (!f)
		return 0;
	if (!fgets(buf, n, f)) {
		fclose(f);
		return 0;
	}
	fclose(f);
	buf[strcspn(buf, "\n")] = 0;
	return 1;
}

static void shell_switched(lv_event_t *e)
{
	int on = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
	/* remote-shell restarts telnetd: run it apart from us */
	if (system(on ? "setsid remote-shell on >/dev/null 2>&1 &" : "setsid remote-shell off >/dev/null 2>&1 &"))
		;
}

static lv_obj_t *sys_row(lv_obj_t *parent, const char *title, const char *sub)
{
	lv_obj_t *row = lv_obj_create(parent), *txt;
	lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
	lv_obj_set_style_bg_color(row, C_TILE, 0);
	lv_obj_set_style_border_width(row, 0, 0);
	lv_obj_set_style_radius(row, 10, 0);
	lv_obj_set_style_pad_all(row, 16, 0);
	lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
	txt = lv_obj_create(row);
	plain(txt);
	lv_obj_set_size(txt, LV_PCT(80), LV_SIZE_CONTENT);
	lv_obj_set_flex_flow(txt, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_style_pad_row(txt, 4, 0);
	lv_obj_remove_flag(txt, LV_OBJ_FLAG_SCROLLABLE);
	label(txt, &lv_font_montserrat_20, C_TEXT, title);
	lv_obj_t *l = label(txt, &lv_font_montserrat_16, C_DIM, sub);
	lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
	lv_obj_set_width(l, LV_PCT(100));
	return row;
}

/* The now-playing strip under Android Auto: facia-up passes --strip to facia-aa when this file exists.
 * facia-aa is restarted to apply it (the phone reconnects with the new picture shape). */
#if FACIA_MUSIC
#define AA_STRIP "/mnt/sd/aa-strip"

static void strip_switched(lv_event_t *e)
{
	if (lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED)) {
		FILE *f = fopen(AA_STRIP, "w");
		if (f)
			fclose(f);
	} else {
		unlink(AA_STRIP);
	}
	sync();
	if (system("setsid facia-up aa >/dev/null 2>&1 &"))
		;
}
#endif

#if FACIA_MUSIC
#define MUSIC_AUTOPLAY "/mnt/sd/minidlna/autoplay"	/* facia-music: resume playing at start-up */

static void autoplay_switched(lv_event_t *e)
{
	if (lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED)) {
		FILE *f;
		mkdir("/mnt/sd/minidlna", 0755);
		if ((f = fopen(MUSIC_AUTOPLAY, "w")))
			fclose(f);
	} else {
		unlink(MUSIC_AUTOPLAY);
	}
	sync();
}

#endif

static void system_create(lv_obj_t *tab)
{
	lv_obj_set_flex_flow(tab, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_style_pad_all(tab, 12, 0);
	lv_obj_set_style_pad_row(tab, 10, 0);
	sys_info = label(tab, &lv_font_montserrat_20, C_TEXT, "");
	lv_obj_set_style_text_line_space(sys_info, 8, 0);
	lv_obj_t *row = sys_row(tab, "Remote shell over Wi-Fi",
				"A root shell (telnet, no password) on the unit's Wi-Fi and home Wi-Fi, for "
				"diagnostics. Leave it off unless you need it.");
	sys_shell_sw = lv_switch_create(row);
	if (access(REMOTE_SHELL_FLAG, F_OK) == 0)
		lv_obj_add_state(sys_shell_sw, LV_STATE_CHECKED);
	lv_obj_add_event_cb(sys_shell_sw, shell_switched, LV_EVENT_VALUE_CHANGED, NULL);
#if FACIA_MUSIC
	lv_obj_t *sw;
	row = sys_row(tab, "Now-playing bar under Android Auto",
		      "A strip along the bottom while Android Auto is on screen: what's playing from the USB "
		      "drive, with controls, and the car's charge. Android Auto reconnects to change it.");
	sw = lv_switch_create(row);
	if (access(AA_STRIP, F_OK) == 0)
		lv_obj_add_state(sw, LV_STATE_CHECKED);
	lv_obj_add_event_cb(sw, strip_switched, LV_EVENT_VALUE_CHANGED, NULL);
	row = sys_row(tab, "Resume music when the car starts",
		      "If music from the USB drive was playing when the car was switched off, carry on "
		      "playing at start-up. Off: it waits, paused, at the same place.");
	sw = lv_switch_create(row);
	if (access(MUSIC_AUTOPLAY, F_OK) == 0)
		lv_obj_add_state(sw, LV_STATE_CHECKED);
	lv_obj_add_event_cb(sw, autoplay_switched, LV_EVENT_VALUE_CHANGED, NULL);
#endif
}

static void system_update(void)
{
	char home[64] = "", ssid[64] = "", vin[64] = "", t[32] = "", up[32] = "";
	char line[128];
	FILE *f;
	long mem = 0;
	double upt = 0;

	if (!read_line("/tmp/home-wifi.ip", home, sizeof(home)))
		snprintf(home, sizeof(home), access("/mnt/sd/home-wifi.conf", F_OK) == 0 ? "connecting" : "not set up");
	if ((f = fopen("/facia/tmp/hostapd.conf", "r"))) {
		while (fgets(line, sizeof(line), f))
			if (!strncmp(line, "ssid=", 5)) {
				line[strcspn(line, "\n")] = 0;
				snprintf(ssid, sizeof(ssid), "%s", line + 5);
			}
		fclose(f);
	}
	if (read_line("/sys/class/thermal/thermal_zone0/temp", t, sizeof(t)))
		snprintf(t, sizeof(t), "%ld °C", atol(t) / 1000);
	if (read_line("/proc/uptime", up, sizeof(up)))
		upt = atof(up);
	if ((f = fopen("/proc/meminfo", "r"))) {
		while (fgets(line, sizeof(line), f))
			if (sscanf(line, "MemAvailable: %ld", &mem) == 1)
				break;
		fclose(f);
	}
	if (!read_line("/tmp/vin.text", vin, sizeof(vin)))	/* see facia-up: vin */
		snprintf(vin, sizeof(vin), "not measured");
	lv_label_set_text_fmt(sys_info,
			      "Unit Wi-Fi:  %s  (192.168.50.1)\n"
			      "Home Wi-Fi:  %s\n"
			      "Supply:  %s\n"
			      "CPU %s   |   up %dh %02dm   |   %ld MB free",
			      ssid[0] ? ssid : "off", home, vin, t[0] ? t : "--", (int)(upt / 3600),
			      (int)upt / 60 % 60, mem / 1024);
	if ((access(REMOTE_SHELL_FLAG, F_OK) == 0) != lv_obj_has_state(sys_shell_sw, LV_STATE_CHECKED))
		lv_obj_set_state(sys_shell_sw, LV_STATE_CHECKED, access(REMOTE_SHELL_FLAG, F_OK) == 0);
}

/* ---------- refresh ---------- */

static lv_obj_t *ws_root;

static void refresh(lv_timer_t *t)
{
	uint32_t tab;

	vcu_update();	/* also keeps the category list in step with the database */
	if (!ws_root || lv_obj_has_flag(ws_root, LV_OBJ_FLAG_HIDDEN) || lv_obj_get_screen(ws_root) != lv_screen_active())
		return;
	tab = lv_tabview_get_tab_active(tabview);
	if (tab == 0)
		drive_update();
	else if (tab == 1)
		battery_update();
	else if (tab == 3)
		bus_update();
	else if (tab == 4)
		system_update();
}

/* The Workshop: today's technical tabs, inside parent (a screen below the status bar). */
void workshop_create(lv_obj_t *parent, int start_tab)
{
	lv_obj_t *bar;

	ws_root = parent;
	tabview = lv_tabview_create(parent);
	lv_obj_set_size(tabview, LV_PCT(100), LV_PCT(100));
	lv_tabview_set_tab_bar_size(tabview, 52);
	lv_obj_set_style_bg_color(tabview, C_BG, 0);
	bar = lv_tabview_get_tab_bar(tabview);
	lv_obj_set_style_bg_color(bar, C_TILE, 0);
	lv_obj_set_style_text_font(bar, &lv_font_montserrat_20, 0);

	drive_create(lv_tabview_add_tab(tabview, "Drive"));
	battery_create(lv_tabview_add_tab(tabview, "Battery"));
	vcu_create(lv_tabview_add_tab(tabview, "VCU"));
	bus_create(lv_tabview_add_tab(tabview, "Bus"));
	system_create(lv_tabview_add_tab(tabview, "System"));
	for (uint32_t i = 0; i < lv_obj_get_child_count(bar); i++) {
		lv_obj_t *b = lv_obj_get_child(bar, i);
		lv_obj_set_style_text_color(b, C_DIM, 0);
		lv_obj_set_style_text_color(b, C_TEXT, LV_STATE_CHECKED);
		lv_obj_set_style_bg_color(b, C_TILE, 0);
	}
	lv_tabview_set_active(tabview, start_tab, LV_ANIM_OFF);
	lv_timer_create(refresh, 250, NULL);
	refresh(NULL);
}
