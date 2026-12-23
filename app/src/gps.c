/*
 * GPS for facia-dash. facia-gps (tools/gps/facia-gps.c, in the userland) owns the receiver and rewrites
 * /tmp/facia-gps.state at each fix report; facia-dash runs outside the chroot, so it reads it under
 * FACIA_ROOT (default /facia).
 *
 * Run timing: 0-60 mph and the quarter mile from a standstill, 30-70 mph rolling. Reports come
 * once a second (the receiver's rate), so each crossing time is interpolated between the two
 * reports either side of it: good to a couple of tenths for a steady pull. A run is dropped if
 * the speed falls back by more than 2 mph, or the reports stop for more than 2.5 s.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "gps.h"

#define MPH_START 1.0		/* moving off */
#define QUARTER_M 402.336
#define DROP_MPH 2.0
#define GAP_S 2.5

static const char *state_path(void)
{
	static char p[256];
	if (!p[0]) {
		const char *r = getenv("FACIA_ROOT");
		snprintf(p, sizeof(p), "%s/tmp/facia-gps.state", r ? r : "/facia");
	}
	return p;
}

int gps_poll(struct gps_now *g)
{
	static struct timespec last_m;
	struct stat st;
	char l[128];
	FILE *f;
	unsigned long seq_before = g->seq;

	if (stat(state_path(), &st) < 0) {
		memset(g, 0, sizeof(*g));
		return 0;
	}
	/* facia-gps rewrites the file every second while it has a receiver: an old file means it's gone */
	if (time(NULL) - st.st_mtime > 5) {
		g->present = 0;
		g->fix = 0;
		return 0;
	}
	if (st.st_mtim.tv_sec == last_m.tv_sec && st.st_mtim.tv_nsec == last_m.tv_nsec)
		return 0;
	last_m = st.st_mtim;
	f = fopen(state_path(), "r");
	if (!f)
		return 0;
	memset(g, 0, sizeof(*g));
	while (fgets(l, sizeof(l), f)) {
		char *v = strchr(l, '=');
		if (!v)
			continue;
		*v++ = 0;
		v[strcspn(v, "\n")] = 0;
		if (!strcmp(l, "port"))
			g->present = v[0] != 0;
		else if (!strcmp(l, "fix"))
			g->fix = atoi(v);
		else if (!strcmp(l, "seq"))
			g->seq = strtoul(v, NULL, 10);
		else if (!strcmp(l, "t"))
			g->t = atof(v);
		else if (!strcmp(l, "lat"))
			g->lat = atof(v);
		else if (!strcmp(l, "lon"))
			g->lon = atof(v);
		else if (!strcmp(l, "kmh"))
			g->kmh = atof(v);
		else if (!strcmp(l, "course")) {
			g->have_course = v[0] != 0;
			g->course = atof(v);
		} else if (!strcmp(l, "used"))
			g->used = atoi(v);
		else if (!strcmp(l, "view"))
			g->view = atoi(v);
	}
	fclose(f);
	if (g->seq == seq_before)
		return 0;
	if (g->fix)
		runs_sample(g->t, g->kmh / 1.609344);
	else
		runs_reset();
	return 1;
}

/* ---------- run timing ---------- */

static struct run_result res[RUN_N];

static struct {
	int have;
	double t, v;		/* the previous report */
	/* from a standstill: 0-60 and the quarter mile */
	int standing, pending, going;
	double t_stand;		/* the last report at a standstill */
	double t0, dist;	/* start time, metres since */
	int done060, doneq;
	double peak;
	/* rolling 30-70 */
	int rolling;
	double t30, peak_r;
} r;

static void record(int which, double secs, double trap)
{
	res[which].last = secs;
	res[which].trap_mph = trap;
	if (res[which].best == 0 || secs < res[which].best)
		res[which].best = secs;
}

/* time at which speed crossed X between (t1,v1) and (t2,v2) */
static double cross(double t1, double v1, double t2, double v2, double x)
{
	return v2 == v1 ? t2 : t1 + (t2 - t1) * (x - v1) / (v2 - v1);
}

void runs_reset(void)
{
	memset(&r, 0, sizeof(r));
}

void runs_sample(double t, double v)
{
	if (r.have && (t <= r.t || t - r.t > GAP_S))	/* a gap (or time went backwards) */
		runs_reset();
	if (!r.have) {
		r.have = 1;
		r.t = t;
		r.v = v;
		r.standing = v < MPH_START;
		r.t_stand = t;
		return;
	}
	double tp = r.t, vp = r.v;

	/* --- from a standstill --- */
	if (v < MPH_START) {
		r.standing = 1;
		r.going = r.pending = 0;
		r.t_stand = t;
	} else if (r.standing && vp < MPH_START) {
		/* moving off: when exactly is settled at the next report (see below) */
		r.standing = 0;
		r.pending = 1;
		r.going = 0;
	} else if (r.pending) {
		/*
		 * The car moved off somewhere after the last standing report. Work back from the first
		 * two moving reports (exact for a steady pull) to where the speed was MPH_START, but no
		 * earlier than that last standing report.
		 */
		r.pending = 0;
		if (v > vp) {
			r.t0 = tp - (vp - MPH_START) * (t - tp) / (v - vp);
			if (r.t0 < r.t_stand)
				r.t0 = r.t_stand;
			if (r.t0 > tp)
				r.t0 = tp;
			r.dist = (MPH_START + vp) / 2 * 0.44704 * (tp - r.t0);
			r.done060 = r.doneq = 0;
			r.peak = v;
			r.going = 1;
			if (vp >= 60) {	/* past 60 already by the first moving report: can't time it */
				r.done060 = 1;
			}
		}
	}
	if (r.going) {
		if (v > r.peak)
			r.peak = v;
		if (v < r.peak - DROP_MPH) {
			r.going = 0;	/* backed off: what isn't timed yet won't be */
		} else {
			double seg = (vp + v) / 2 * 0.44704 * (t - tp);	/* metres, trapezium */
			if (!r.done060 && v >= 60 && vp < 60) {
				record(RUN_060, cross(tp, vp, t, v, 60) - r.t0, 0);
				r.done060 = 1;
			}
			if (!r.doneq && r.dist + seg >= QUARTER_M) {
				double f = seg > 0 ? (QUARTER_M - r.dist) / seg : 1;
				double tq = tp + (t - tp) * f;
				record(RUN_QUARTER, tq - r.t0, vp + (v - vp) * f);
				r.doneq = 1;
			}
			r.dist += seg;
			if (r.done060 && r.doneq)
				r.going = 0;
		}
	}

	/* --- rolling 30-70 --- */
	if (r.rolling) {
		if (v > r.peak_r)
			r.peak_r = v;
		if (v < 30 || v < r.peak_r - DROP_MPH)
			r.rolling = 0;
		else if (v >= 70 && r.v < 70) {
			record(RUN_3070, cross(r.t, r.v, t, v, 70) - r.t30, 0);
			r.rolling = 0;
		}
	}
	if (!r.rolling && r.v < 30 && v >= 30) {
		r.rolling = 1;
		r.t30 = cross(r.t, r.v, t, v, 30);
		r.peak_r = v;
		if (v >= 70) {	/* 30 to 70 inside one second: only if it really happened */
			record(RUN_3070, cross(r.t, r.v, t, v, 70) - r.t30, 0);
			r.rolling = 0;
		}
	}

	r.t = t;
	r.v = v;
}

const struct run_result *runs_result(int which)
{
	return &res[which];
}

int runs_active(void)
{
	return r.going || r.pending;
}
