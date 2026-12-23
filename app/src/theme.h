/* Look and shared helpers for all screens. */
#ifndef APP_THEME_H
#define APP_THEME_H

#include "lvgl.h"
#include "brand.h"

#define STALE_MS 2000

#define C_BG lv_color_hex(0x0b0e13)
#define C_TILE lv_color_hex(0x161b22)
#define C_TILE2 lv_color_hex(0x1f2630)
#define C_TEXT lv_color_hex(0xe6edf3)
#define C_DIM lv_color_hex(0x7d8590)
#define C_ACCENT (brand.accent)	/* from the brand pack (brand.c) */
#define C_OK lv_color_hex(0x3fb950)
#define C_WARN lv_color_hex(0xd29922)
#define C_BAD lv_color_hex(0xf85149)

#define BAR_H 48	/* status bar height; screens start below it */

const char *nice_unit(const char *u);
lv_obj_t *label(lv_obj_t *parent, const lv_font_t *font, lv_color_t color, const char *text);
lv_obj_t *button(lv_obj_t *parent, const char *text, lv_event_cb_t cb, void *user);
void plain(lv_obj_t *o);

void workshop_create(lv_obj_t *parent, int start_tab);

#endif
