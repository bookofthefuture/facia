/* Music screen: a client of facia-music (tools/music/facia-music.c). */
#ifndef APP_MUSIC_H
#define APP_MUSIC_H

#include <stddef.h>
#include "lvgl.h"

/* Build the screen into content area C of screen S. */
void music_create(lv_obj_t *s, lv_obj_t *c);
/* The screen is about to be shown: refresh. */
void music_shown(void);
/* The playing track's title, for the home card; 0 when nothing is playing. */
int music_now_playing(char *buf, size_t n);

/* The strip under Android Auto's picture: now playing and controls, with TEXT (car status) at the
 * right. Created on PARENT (the screen shown while Android Auto is), H pixels tall. */
lv_obj_t *music_strip_create(lv_obj_t *parent, int h);
void music_strip_info(const char *text);

#endif
