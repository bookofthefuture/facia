/* Branding: a brand pack on the card (/mnt/sd/brand), or Facia's plain default. */
#ifndef APP_BRAND_H
#define APP_BRAND_H

#include "lvgl.h"

struct brand {
	char name[48];		/* wordmark: splash and top bar (shown in capitals); "" for none */
	char bt_name[48];	/* what phones see in Bluetooth */
	lv_color_t accent;	/* buttons, highlights */
	lv_color_t mark;	/* a second colour: the g-meter's dot */
	int has_logo;
};

extern struct brand brand;

/* Read the brand pack (FACIA_BRAND_DIR, default /mnt/sd/brand). Call once, before building screens. */
void brand_load(void);
/* The pack's logo.png, H pixels tall, or NULL if there isn't one. */
lv_obj_t *brand_logo(lv_obj_t *parent, int h);

#endif
