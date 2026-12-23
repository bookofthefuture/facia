/*
 * The g-meter. facia-cam owns the accelerometer (tools/cam/facia-cam.c) and writes /tmp/facia-acc.state
 * 20 times a second: "SEQ X Y Z", g along the board's own axes, averaged over 50 ms.
 *
 * The board can sit in the car at any angle, so the car's axes are learnt, and saved on the card
 * (/mnt/sd/acc-cal) so it's done once:
 *   up       whenever the car stands still (GPS speed under 0.5 mph for 3 s, readings steady), the
 *            average reading is "up" (an accelerometer at rest reads 1 g upwards). Its length also
 *            corrects the chip's scale. Without a GPS fix, 10 s of steady readings do, the first
 *            time only.
 *   forward  learnt from the GPS: while the speed changes in a straight line, the horizontal
 *            reading points along the car (forwards when speeding up, backwards when braking).
 *            Each second's average horizontal reading, weighted by the GPS acceleration over that
 *            second, is summed; the sum points forwards. Turning seconds are left out.
 * Acceleration is shown as the car's: forward up the meter, braking down, a right-hand bend to
 * the right.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "accel.h"

typedef struct { float x, y, z; } vec;

static vec v_add(vec a, vec b) { return (vec){ a.x + b.x, a.y + b.y, a.z + b.z }; }
static vec v_sub(vec a, vec b) { return (vec){ a.x - b.x, a.y - b.y, a.z - b.z }; }
static vec v_mul(vec a, float k) { return (vec){ a.x * k, a.y * k, a.z * k }; }
static float v_dot(vec a, vec b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static float v_len(vec a) { return sqrtf(v_dot(a, a)); }
static vec v_cross(vec a, vec b) { return (vec){ a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }
static vec v_unit(vec a) { float l = v_len(a); return l > 1e-6f ? v_mul(a, 1 / l) : a; }

#define LEARN_DONE 0.3f	/* sum of (GPS g)^2 seconds for forward to count as learnt: about
				 * 4 s of firm acceleration or braking (0.3 g), more if gentler */

static struct {
	int have;		/* readings arriving */
	unsigned long seq;
	vec raw, smooth;	/* latest; lightly smoothed (for the meter) */
	/* calibration */
	int have_up, have_fwd;
	vec up;			/* unit */
	float scale;		/* 1 / |reading at rest| */
	vec fwd_sum;		/* learning: sum of horizontal readings x GPS acceleration */
	float fwd_w;
	vec fwd;		/* unit, horizontal */
	/* standing still */
	vec still_sum;
	int still_n;
	vec blk_sum, blk_prev;	/* one-second blocks, for steadiness */
	int blk_n, have_blk;
	int gps_still;		/* reports in a row under 0.5 mph */
	int gps_recent;		/* a GPS report in the last few seconds */
	int quiet_n;		/* readings in a row that are steady (no-GPS fallback) */
	/* between GPS reports: horizontal readings, summed */
	vec iv_sum;
	int iv_n;
	double t_prev, v_prev, c_prev;
	int have_prev, have_c_prev;
	float peak;
	int dirty;		/* 1 save soon, 2 save now */
	time_t saved;
} a = { .scale = 1 };

static const char *cal_path(void)
{
	const char *p = getenv("FACIA_ACC_CAL");
	return p ? p : "/mnt/sd/acc-cal";
}

static void cal_save(void)
{
	char tmp[300];
	FILE *f;
	snprintf(tmp, sizeof(tmp), "%s.new", cal_path());
	f = fopen(tmp, "w");
	if (!f)
		return;
	fprintf(f, "up %.5f %.5f %.5f %.5f\n", a.up.x, a.up.y, a.up.z, a.scale);
	if (a.have_fwd)
		fprintf(f, "fwd %.5f %.5f %.5f\n", a.fwd.x, a.fwd.y, a.fwd.z);
	fprintf(f, "learn %.5f %.5f %.5f %.5f\n", a.fwd_sum.x, a.fwd_sum.y, a.fwd_sum.z, a.fwd_w);
	fclose(f);
	rename(tmp, cal_path());
	a.dirty = 0;
}

static void cal_load(void)
{
	static int done;
	char l[160];
	FILE *f;
	if (done)
		return;
	done = 1;
	f = fopen(cal_path(), "r");
	if (!f)
		return;
	while (fgets(l, sizeof(l), f)) {
		vec v;
		float k;
		if (sscanf(l, "up %f %f %f %f", &v.x, &v.y, &v.z, &k) == 4 && k > 0.5f && k < 2) {
			a.up = v_unit(v);
			a.scale = k;
			a.have_up = 1;
		} else if (sscanf(l, "fwd %f %f %f", &v.x, &v.y, &v.z) == 3) {
			a.fwd = v_unit(v);
			a.have_fwd = 1;
		} else if (sscanf(l, "learn %f %f %f %f", &v.x, &v.y, &v.z, &k) == 4) {
			a.fwd_sum = v;
			a.fwd_w = k;
		}
	}
	fclose(f);
}

/* The car's horizontal acceleration in board axes (g), from a reading. */
static vec horizontal(vec r)
{
	vec lin = v_sub(v_mul(r, a.scale), a.up);
	return v_sub(lin, v_mul(a.up, v_dot(lin, a.up)));
}

static void set_up(vec mean)
{
	vec u = v_unit(mean);
	float k = 1 / v_len(mean);
	/* save only real changes: more than about 1 degree, or 1% of scale */
	if (!a.have_up || v_dot(u, a.up) < 0.99985f || fabsf(k - a.scale) > 0.01f) {
		if (a.have_up && v_dot(u, a.up) < 0.94f) {
			/* tilted by more than 20 degrees: the unit has been moved; learn forward again */
			a.have_fwd = 0;
			a.fwd_sum = (vec){ 0, 0, 0 };
			a.fwd_w = 0;
		}
		a.up = u;
		a.scale = k;
		a.have_up = 1;
		a.dirty = 2;
		/* keep forward horizontal under the new "up" */
		if (a.have_fwd)
			a.fwd = v_unit(v_sub(a.fwd, v_mul(a.up, v_dot(a.fwd, a.up))));
	}
}

static void still_reset(void)
{
	a.still_n = 0;
	a.still_sum = (vec){ 0, 0, 0 };
}

static void reading(vec r)
{
	a.raw = r;
	a.smooth = a.have ? v_add(v_mul(a.smooth, 0.8f), v_mul(r, 0.2f)) : r;	/* ~0.25 s */
	a.have = 1;

	/*
	 * Steadiness, for "standing still": compared one second at a time (the vertical axis reads
	 * +-0.05 g of noise even averaged over 50 ms), each second's average within 0.03 g of the last.
	 */
	a.still_sum = v_add(a.still_sum, r);
	a.still_n++;
	a.blk_sum = v_add(a.blk_sum, r);
	if (++a.blk_n == 20) {
		vec m = v_mul(a.blk_sum, 1.0f / 20), d = v_sub(m, a.blk_prev);
		int steady = a.have_blk && fabsf(d.x) < 0.03f && fabsf(d.y) < 0.03f && fabsf(d.z) < 0.03f;
		a.blk_prev = m;
		a.have_blk = 1;
		a.blk_sum = (vec){ 0, 0, 0 };
		a.blk_n = 0;
		if (steady) {
			a.quiet_n += 20;
		} else {
			still_reset();
			a.quiet_n = 0;
		}
	}
	/* no GPS: 10 s of steady readings give "up", the first time only */
	if (!a.gps_recent && !a.have_up && a.quiet_n >= 200 && a.still_n >= 200) {
		set_up(v_mul(a.still_sum, 1.0f / a.still_n));
		still_reset();
	}

	if (a.have_up) {
		vec h = horizontal(r);
		a.iv_sum = v_add(a.iv_sum, h);
		a.iv_n++;
		float g = v_len(horizontal(a.smooth));
		if (g > a.peak && a.have_fwd)
			a.peak = g;
	}
}

void accel_feed(float x, float y, float z)
{
	cal_load();
	reading((vec){ x, y, z });
}

void accel_poll(void)
{
	static char path[256];
	unsigned long seq;
	float x, y, z;
	FILE *f;
	cal_load();
	if (!path[0]) {
		const char *r = getenv("FACIA_ROOT");
		snprintf(path, sizeof(path), "%s/tmp/facia-acc.state", r ? r : "/facia");
	}
	f = fopen(path, "r");
	if (!f) {
		a.have = 0;
		return;
	}
	if (fscanf(f, "%lu %f %f %f", &seq, &x, &y, &z) == 4 && seq != a.seq) {
		a.seq = seq;
		reading((vec){ x, y, z });
	}
	fclose(f);
	/* to the card: at once when "up" or forward is first found or moves, otherwise (learning
	 * progress) at most every 30 s */
	if (a.dirty == 2 || (a.dirty && time(NULL) - a.saved >= 30)) {
		cal_save();
		a.saved = time(NULL);
	}
}

void accel_gps(double t, double mph, double course, int have_course)
{
	int straight;
	a.gps_recent = 1;

	/* standing still: 3 reports under 0.5 mph with steady readings -> "up" */
	if (mph < 0.5) {
		if (++a.gps_still >= 3 && a.still_n >= 40)
			set_up(v_mul(a.still_sum, 1.0f / a.still_n));
	} else {
		a.gps_still = 0;
	}
	if (a.gps_still == 1)
		still_reset();	/* the window starts at the first still report */

	/* forward, from a change of speed in a straight line */
	straight = a.have_prev && have_course && a.have_c_prev &&
		   fabs(fmod(course - a.c_prev + 540, 360) - 180) / (t - a.t_prev) < 3;
	if (a.have_up && a.have_prev && a.iv_n >= 10 && t > a.t_prev && t - a.t_prev <= 1.5 && mph > 3 &&
	    a.v_prev > 3 && straight) {
		float ag = (float)((mph - a.v_prev) * 0.44704 / (t - a.t_prev) / 9.80665);
		if (fabsf(ag) > 0.05f) {
			vec h = v_mul(a.iv_sum, 1.0f / a.iv_n);
			a.fwd_sum = v_add(a.fwd_sum, v_mul(h, ag));
			a.fwd_w += ag * ag;
			if (a.fwd_w >= LEARN_DONE) {
				vec f = v_sub(a.fwd_sum, v_mul(a.up, v_dot(a.fwd_sum, a.up)));
				if (v_len(f) > 1e-4f) {
					f = v_unit(f);
					if (!a.have_fwd || v_dot(f, a.fwd) < 0.9994f)	/* 2 degrees */
						a.dirty = 2;
					a.fwd = f;
					a.have_fwd = 1;
				}
			} else {
				if (!a.dirty)
					a.dirty = 1;	/* keep what's been learnt across restarts */
			}
		}
	}
	a.iv_sum = (vec){ 0, 0, 0 };
	a.iv_n = 0;
	a.t_prev = t;
	a.v_prev = mph;
	a.c_prev = course;
	a.have_c_prev = have_course;
	a.have_prev = 1;
}

int accel_poll_ok(void)
{
	return a.have;
}

int accel_get(float *lon, float *lat)
{
	*lon = *lat = 0;
	if (!a.have)
		return ACC_NONE;
	if (!a.have_up) {
		return ACC_NONE;
	}
	vec h = horizontal(a.smooth);
	if (!a.have_fwd) {
		*lon = v_len(h);
		return ACC_LEVEL;
	}
	vec right = v_cross(a.fwd, a.up);
	*lon = v_dot(h, a.fwd);
	*lat = v_dot(h, right);
	return ACC_READY;
}

float accel_peak(void)
{
	return a.peak;
}

void accel_peak_reset(void)
{
	a.peak = 0;
}

void accel_forget(void)
{
	a.have_up = a.have_fwd = 0;
	a.fwd_sum = (vec){ 0, 0, 0 };
	a.fwd_w = 0;
	a.scale = 1;
	a.peak = 0;
	remove(cal_path());
}

int accel_learning(void)
{
	int p = (int)(a.fwd_w / LEARN_DONE * 100);
	return a.have_fwd ? 100 : p > 99 ? 99 : p;
}
