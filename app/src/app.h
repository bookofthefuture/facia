#ifndef APP_APP_H
#define APP_APP_H

#include "bus.h"
#include "vcu.h"

struct app {
	struct bus bus;
	struct vcu vcu;
};

extern struct app app;

/* start: "splash" (default), "home", "workshop" or "perf"; tab: the Workshop tab; car_name overrides car.conf */
void ui_create(const char *start, int tab, const char *car_name);

#endif
