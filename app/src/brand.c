/*
 * Branding. Facia is unbranded by default: the splash and top bar show "FACIA" and the car's name.
 * A brand pack on the card replaces that: FACIA_BRAND_DIR, default /mnt/sd/brand, holding
 *
 *   brand.conf    key = value lines:
 *                   name     = Acme         the wordmark (shown in capitals); empty for none
 *                   bluetooth = Acme        what phones see (also read by facia-up)
 *                   accent   = 0070c0       buttons and highlights (hex RGB)
 *                   mark     = ff0000       a second colour (the g-meter's dot)
 *                 facia-up reads more keys from it (the Android Auto identity, the access point's
 *                 name): see docs/branding.md.
 *   logo.png      the logo with transparency, about 256 px tall (it's scaled); optional
 *   bootlogo.jpg  the power-on logo, for bootlogo-write; optional
 *
 * The car's own settings (its name, range, targets) are in /mnt/sd/car.conf.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include "brand.h"
#include "src/libs/lodepng/lodepng.h"

struct brand brand;

static char dir[200];

static lv_color_t hex(const char *v, lv_color_t dflt)
{
	char *end;
	unsigned long x;
	if (*v == '#')
		v++;
	x = strtoul(v, &end, 16);
	return end - v == 6 ? lv_color_hex((uint32_t)x) : dflt;
}

void brand_load(void)
{
	char path[256], line[160];
	const char *d = getenv("FACIA_BRAND_DIR");
	FILE *f;

	snprintf(dir, sizeof dir, "%s", d ? d : "/mnt/sd/brand");
	snprintf(brand.name, sizeof brand.name, "Facia");
	brand.bt_name[0] = 0;
	brand.accent = lv_color_hex(0x2f81f7);
	brand.mark = lv_color_hex(0xf85149);
	snprintf(path, sizeof path, "%s/brand.conf", dir);
	f = fopen(path, "r");
	if (f) {
		while (fgets(line, sizeof line, f)) {
			char k[32], v[96] = "";
			if (line[0] == '#' || sscanf(line, " %31[^= ] = %95[^\n]", k, v) < 1)
				continue;
			if (!strchr(line, '='))
				continue;
			for (char *e = v + strlen(v); e > v && (e[-1] == ' ' || e[-1] == '\r'); )
				*--e = 0;
			if (!strcasecmp(k, "name"))
				snprintf(brand.name, sizeof brand.name, "%s", v);
			else if (!strcasecmp(k, "bluetooth"))
				snprintf(brand.bt_name, sizeof brand.bt_name, "%s", v);
			else if (!strcasecmp(k, "accent"))
				brand.accent = hex(v, brand.accent);
			else if (!strcasecmp(k, "mark"))
				brand.mark = hex(v, brand.mark);
		}
		fclose(f);
	}
	if (!brand.bt_name[0])
		snprintf(brand.bt_name, sizeof brand.bt_name, "%s", brand.name[0] ? brand.name : "Facia");
	snprintf(path, sizeof path, "%s/logo.png", dir);
	brand.has_logo = access(path, R_OK) == 0;
}

/*
 * The logo is decoded once (LVGL's bundled lodepng) and a copy scaled to each size asked for is
 * kept: LVGL's image cache is off here, so a PNG source would be decoded again at every redraw.
 */
static unsigned char *png;	/* RGBA */
static unsigned png_w, png_h;

static int png_load(void)
{
	char path[256];
	unsigned char *in;
	long n;
	FILE *f;
	if (png)
		return 0;
	snprintf(path, sizeof path, "%s/logo.png", dir);
	f = fopen(path, "rb");
	if (!f)
		return -1;
	fseek(f, 0, SEEK_END);
	n = ftell(f);
	fseek(f, 0, SEEK_SET);
	in = malloc(n > 0 ? n : 1);
	if (!in || fread(in, 1, n, f) != (size_t)n) {
		free(in);
		fclose(f);
		return -1;
	}
	fclose(f);
	/* LVGL's copy of lodepng returns an lv_draw_buf_t (RGBA pixels, stride 4 x width), not a bare
	 * pixel buffer */
	unsigned char *out = NULL;
	if (lodepng_decode32(&out, &png_w, &png_h, in, n) || !out || !png_w || !png_h) {
		free(in);
		return -1;
	}
	free(in);
	png = ((lv_draw_buf_t *)out)->data;
	return 0;
}

lv_obj_t *brand_logo(lv_obj_t *parent, int h)
{
	lv_image_dsc_t *d;
	uint8_t *px;
	int w;
	lv_obj_t *img;

	if (!brand.has_logo || h <= 0 || png_load() < 0)
		return NULL;
	w = (int)((long)png_w * h / png_h);
	if (w <= 0)
		w = 1;
	d = lv_malloc_zeroed(sizeof *d);
	px = lv_malloc((size_t)w * h * 4);
	/* box filter: each output pixel averages the source pixels it covers (alpha-weighted colour) */
	for (int y = 0; y < h; y++) {
		unsigned y0 = (unsigned)((long)y * png_h / h), y1 = (unsigned)((long)(y + 1) * png_h / h);
		if (y1 <= y0)
			y1 = y0 + 1;
		for (int x = 0; x < w; x++) {
			unsigned x0 = (unsigned)((long)x * png_w / w), x1 = (unsigned)((long)(x + 1) * png_w / w);
			unsigned long r = 0, g = 0, b = 0, a = 0, n = 0;
			if (x1 <= x0)
				x1 = x0 + 1;
			for (unsigned sy = y0; sy < y1 && sy < png_h; sy++)
				for (unsigned sx = x0; sx < x1 && sx < png_w; sx++) {
					const unsigned char *s = png + 4 * ((size_t)sy * png_w + sx);
					r += s[0] * s[3];
					g += s[1] * s[3];
					b += s[2] * s[3];
					a += s[3];
					n++;
				}
			uint8_t *o = px + 4 * ((size_t)y * w + x);
			o[0] = a ? b / a : 0;	/* LVGL ARGB8888 is B, G, R, A in memory */
			o[1] = a ? g / a : 0;
			o[2] = a ? r / a : 0;
			o[3] = n ? a / n : 0;
		}
	}
	d->header.magic = LV_IMAGE_HEADER_MAGIC;
	d->header.cf = LV_COLOR_FORMAT_ARGB8888;
	d->header.w = w;
	d->header.h = h;
	d->header.stride = w * 4;
	d->data_size = (uint32_t)w * h * 4;
	d->data = px;
	img = lv_image_create(parent);
	lv_image_set_src(img, d);
	return img;
}
