/* The g-meter: the on-board accelerometer (published by facia-cam) turned into the car's axes. */
#ifndef APP_ACCEL_H
#define APP_ACCEL_H

enum { ACC_NONE, ACC_LEVEL, ACC_READY };	/* no readings; "up" known, forward not yet; both */

/* Read new readings (call about 20 times a second). */
void accel_poll(void);
/* Readings are arriving. */
int accel_poll_ok(void);
/* Each GPS report: T receiver time (s), MPH, COURSE degrees (HAVE_COURSE 0 if not moving). */
void accel_gps(double t, double mph, double course, int have_course);
/* Acceleration of the car in g: LON + forward, LAT + to the right. Returns ACC_*. With ACC_LEVEL
 * only the total horizontal g is meaningful (LON = it, LAT = 0). */
int accel_get(float *lon, float *lat);
/* Biggest total horizontal g since the last reset. */
float accel_peak(void);
void accel_peak_reset(void);
/* Forget the learnt orientation (the unit was moved). */
void accel_forget(void);
/* How far learning forward has got, 0-100. */
int accel_learning(void);

/* For tests: feed one reading (board axes, g) directly, as if read at 20 Hz. */
void accel_feed(float x, float y, float z);

#endif
