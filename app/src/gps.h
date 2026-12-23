/* GPS for facia-dash: reads facia-gps's state file (tools/gps/facia-gps.c) and times performance runs. */
#ifndef APP_GPS_H
#define APP_GPS_H

struct gps_now {
	int present;		/* facia-gps is running and has a receiver */
	int fix;		/* 0 none, 2 2D, 3 3D */
	int used, view;		/* satellites used in the fix, in view */
	double t;		/* UTC of the fix (receiver time) */
	double lat, lon, kmh;
	double course;		/* degrees true; have_course 0 when standing */
	int have_course;
	unsigned long seq;
};

/* Read the state file again if it changed. Returns 1 if there was a new report (each report is
 * passed to the run timer as well). Call a few times a second. */
int gps_poll(struct gps_now *g);

/* ---------- run timing (GPS speed) ---------- */

enum { RUN_060, RUN_3070, RUN_QUARTER, RUN_N };

struct run_result {
	double last, best;	/* seconds; 0 = none yet */
	double trap_mph;	/* quarter mile: speed at the line */
};

/* Feed one speed report: T in seconds (receiver time), MPH. */
void runs_sample(double t, double mph);
/* Forget everything (a gap in the reports, or a test). */
void runs_reset(void);
const struct run_result *runs_result(int which);
/* 1 while a 0-60 / quarter-mile run is under way (from a standstill). */
int runs_active(void);

#endif
