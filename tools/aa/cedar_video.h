/* H.264 access units -> Cedar hardware decoder -> display engine video layer. */
#ifndef CEDAR_VIDEO_H
#define CEDAR_VIDEO_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct cedar_video;

/* Opens the decoder and the display. Returns NULL (after logging) on failure. */
struct cedar_video *cedar_video_open(void);

/* Queue one access unit (Annex-B, with start codes) and run the decoder on it.
 * Returns 0, or -1 on a fatal decoder error. */
int cedar_video_decode(struct cedar_video *cv, const void *au, size_t len, int64_t pts_us);

/* Put the newest decoded picture on screen, releasing older ones. Returns how many new
 * pictures were shown (0 or 1). */
int cedar_video_show_latest(struct cedar_video *cv);

/* Where the video appears on screen (default: the whole screen) and whether it's visible. */
void cedar_video_set_window(struct cedar_video *cv, int x, int y, int w, int h);
void cedar_video_set_visible(struct cedar_video *cv, int visible);

/* Show only this part of each decoded picture (e.g. without Android Auto's margins).
 * w or h of 0 restores the decoder's own crop. */
void cedar_video_set_crop(struct cedar_video *cv, int x, int y, int w, int h);

/* Start over for a new stream: hide the picture, give back every decoded picture and
 * flush the decoder. The next access unit should begin with SPS/PPS and an IDR. */
void cedar_video_reset(struct cedar_video *cv);

void cedar_video_close(struct cedar_video *cv);

#ifdef __cplusplus
}
#endif
#endif
