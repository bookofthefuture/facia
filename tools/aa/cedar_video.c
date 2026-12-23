/*
 * H.264 access units -> Cedar hardware decoder (mpp_libcedarc) -> sunxi display engine.
 *
 * Decoded pictures are NV21 in ION dma-bufs. Each is handed to the display engine as a
 * video layer (channel 0, which has a scaler), by fd, so scaling and colour conversion
 * happen in hardware and the CPU never touches a pixel. A picture stays with the display
 * until two newer ones have been shown (the engine latches a new layer at vsync).
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <cedarc/memoryAdapter.h>
#include <cedarc/sc_interface.h>
#include <cedarc/vdecoder.h>

#include "cedar_video.h"
#include "sunxi_disp.h"

/* From our patch to the ION allocator (libMemAdapter): the dma-buf fd behind a buffer. */
extern int ion_alloc_get_dmabuf_fd(void *pbuf, unsigned int *offset);

#define HELD 3	/* pictures kept by the display: on screen, latched, newest */

struct cedar_video {
	struct ScMemOpsS *memops;
	VideoDecoder *dec;
	int disp;
	int screen_w, screen_h;
	int win_x, win_y, win_w, win_h;
	int crop_x, crop_y, crop_w, crop_h;	/* 0 size: the decoder's crop */
	int visible;
	VideoPicture *held[HELD];	/* held[0] newest */
	int width, height;		/* last stream size, for logging */
};

static int disp_screen_size(int disp, int *w, int *h)
{
	unsigned long args[4] = { 0 };
	*w = ioctl(disp, DISP_GET_SCN_WIDTH, args);
	*h = ioctl(disp, DISP_GET_SCN_HEIGHT, args);
	return (*w > 0 && *h > 0) ? 0 : -1;
}

struct cedar_video *cedar_video_open(void)
{
	struct cedar_video *cv = calloc(1, sizeof(*cv));
	if (!cv)
		return NULL;
	cv->disp = open("/dev/disp", O_RDWR);
	if (cv->disp < 0) {
		fprintf(stderr, "cedar_video: /dev/disp: %s\n", strerror(errno));
		goto fail;
	}
	if (disp_screen_size(cv->disp, &cv->screen_w, &cv->screen_h) < 0) {
		fprintf(stderr, "cedar_video: can't read the screen size\n");
		goto fail;
	}
	cv->win_w = cv->screen_w;
	cv->win_h = cv->screen_h;
	cv->visible = 1;

	AddVDPlugin();
	cv->memops = MemAdapterGetOpsS();
	if (!cv->memops || CdcMemOpen(cv->memops) < 0) {
		fprintf(stderr, "cedar_video: no ION memory adapter\n");
		goto fail;
	}
	cv->dec = CreateVideoDecoder();
	if (!cv->dec) {
		fprintf(stderr, "cedar_video: CreateVideoDecoder failed\n");
		goto fail;
	}

	VideoStreamInfo info;
	VConfig conf;
	memset(&info, 0, sizeof(info));
	memset(&conf, 0, sizeof(conf));
	info.eCodecFormat = VIDEO_CODEC_FORMAT_H264;
	info.bIsFramePackage = 1;	/* we hand over whole access units */
	conf.eOutputPixelFormat = PIXEL_FORMAT_NV21;
	conf.nDisplayHoldingFrameBufferNum = HELD;
	conf.nDecodeSmoothFrameBufferNum = 1;	/* low latency over smoothness */
	conf.nVbvBufferSize = 2 * 1024 * 1024;
	conf.memops = cv->memops;
	if (InitializeVideoDecoder(cv->dec, &info, &conf) != 0) {
		fprintf(stderr, "cedar_video: InitializeVideoDecoder failed\n");
		goto fail;
	}
	return cv;
fail:
	cedar_video_close(cv);
	return NULL;
}

int cedar_video_decode(struct cedar_video *cv, const void *au, size_t len, int64_t pts_us)
{
	char *buf, *ring;
	int buflen, ringlen;
	for (int tries = 0;; tries++) {
		if (RequestVideoStreamBuffer(cv->dec, (int)len, &buf, &buflen, &ring, &ringlen, 0) == 0 &&
		    (size_t)(buflen + ringlen) >= len)
			break;
		if (tries == 50) {
			fprintf(stderr, "cedar_video: no stream buffer for %zu bytes\n", len);
			return 0;	/* drop the frame, don't kill the session */
		}
		/* the stream buffer is full: decode to make room */
		DecodeVideoStream(cv->dec, 0, 0, 0, 0);
		usleep(2000);
	}
	size_t first = len < (size_t)buflen ? len : (size_t)buflen;
	memcpy(buf, au, first);
	if (len > first)
		memcpy(ring, (const char *)au + first, len - first);

	VideoStreamDataInfo d;
	memset(&d, 0, sizeof(d));
	d.pData = buf;
	d.nLength = (int)len;
	d.nPts = pts_us;
	d.nPcr = -1;
	d.bIsFirstPart = 1;
	d.bIsLastPart = 1;
	d.bValid = 1;
	if (SubmitVideoStreamData(cv->dec, &d, 0) != 0) {
		fprintf(stderr, "cedar_video: SubmitVideoStreamData failed\n");
		return 0;
	}
	for (;;) {
		int r = DecodeVideoStream(cv->dec, 0, 0, 0, 0);
		if (r == VDECODE_RESULT_NO_BITSTREAM || r == VDECODE_RESULT_NO_FRAME_BUFFER)
			return 0;
		if (r == VDECODE_RESULT_FRAME_DECODED || r == VDECODE_RESULT_KEYFRAME_DECODED ||
		    r == VDECODE_RESULT_OK)
			return 0;
		if (r == VDECODE_RESULT_RESOLUTION_CHANGE) {
			fprintf(stderr, "cedar_video: resolution change\n");
			continue;
		}
		if (r == VDECODE_RESULT_CONTINUE)
			continue;
		fprintf(stderr, "cedar_video: DecodeVideoStream returned %d\n", r);
		return r == VDECODE_RESULT_UNSUPPORTED ? -1 : 0;
	}
}

static void show(struct cedar_video *cv, VideoPicture *pic)
{
	struct disp_layer_config2 cfg;
	/* The reversing camera (facia-rear) has the layer: leave it alone. facia-rear signals us when done. */
	if (access("/tmp/facia-rear.on", F_OK) == 0)
		return;
	memset(&cfg, 0, sizeof(cfg));
	cfg.channel = 0;	/* video channel, has the scaler */
	cfg.layer_id = 0;
	cfg.enable = cv->visible && pic != NULL;
	if (pic) {
		int stride = pic->nLineStride ? pic->nLineStride : pic->nWidth;
		/* plane height as allocated: where the chroma plane starts */
		long coff = pic->pData1 - pic->pData0;
		int plane_h = (coff > 0 && stride > 0) ? (int)(coff / stride) : pic->nHeight;
		int cw = pic->nRightOffset - pic->nLeftOffset;
		int ch = pic->nBottomOffset - pic->nTopOffset;
		int cx = pic->nLeftOffset, cy = pic->nTopOffset;
		if (cw <= 0)
			cw = pic->nWidth;
		if (ch <= 0)
			ch = pic->nHeight;
		if (cv->crop_w > 0 && cv->crop_h > 0) {
			cx = cv->crop_x;
			cy = cv->crop_y;
			cw = cv->crop_w;
			ch = cv->crop_h;
		}
		/* nBufFd isn't filled in on this tree: ask the allocator */
		unsigned int yoff = 0;
		int fd = ion_alloc_get_dmabuf_fd(pic->pData0, &yoff);
		if (fd < 0 || yoff != 0) {
			fprintf(stderr, "cedar_video: no dma-buf for picture (fd %d, offset %u)\n", fd, yoff);
			return;
		}
		struct disp_fb_info2 *fb = &cfg.info.fb;
		cfg.info.mode = LAYER_MODE_BUFFER;
		cfg.info.zorder = 17;	/* above the UI framebuffer (16) */
		cfg.info.alpha_mode = 1;	/* global alpha */
		cfg.info.alpha_value = 0xff;
		cfg.info.screen_win.x = cv->win_x;
		cfg.info.screen_win.y = cv->win_y;
		cfg.info.screen_win.width = cv->win_w;
		cfg.info.screen_win.height = cv->win_h;
		fb->fd = fd;
		fb->format = DISP_FORMAT_YUV420_SP_VUVU;	/* NV21 */
		fb->size[0].width = stride;
		fb->size[0].height = plane_h;
		fb->size[1].width = stride / 2;
		fb->size[1].height = plane_h / 2;
		fb->color_space = DISP_BT601;
		fb->crop.x = (long long)cx << 32;
		fb->crop.y = (long long)cy << 32;
		fb->crop.width = (long long)cw << 32;
		fb->crop.height = (long long)ch << 32;
		fb->scan = DISP_SCAN_PROGRESSIVE;
		if (cw != cv->width || ch != cv->height) {
			cv->width = cw;
			cv->height = ch;
			fprintf(stderr, "cedar_video: %dx%d (stride %d, plane height %d, fd %d) -> %dx%d at %d,%d\n",
				cw, ch, stride, plane_h, fd, cv->win_w, cv->win_h, cv->win_x, cv->win_y);
		}
	}
	unsigned long args[4] = { 0, (unsigned long)&cfg, 1, 0 };
	if (ioctl(cv->disp, DISP_LAYER_SET_CONFIG2, args) < 0)
		fprintf(stderr, "cedar_video: DISP_LAYER_SET_CONFIG2: %s\n", strerror(errno));
}

/* Debug: when /tmp/cedar-dump exists, save the luma of the next picture, every 4th pixel, as a
 * PGM in /tmp/cedar-frame.pgm (to check the picture without looking at the screen). */
static void maybe_dump(VideoPicture *pic)
{
	if (access("/tmp/cedar-dump", F_OK) != 0)
		return;
	unlink("/tmp/cedar-dump");
	int stride = pic->nLineStride ? pic->nLineStride : pic->nWidth;
	int w = pic->nWidth / 4, h = pic->nHeight / 4;
	FILE *f = fopen("/tmp/cedar-frame.pgm.new", "w");
	if (!f)
		return;
	fprintf(f, "P5\n%d %d\n255\n", w, h);
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++)
			fputc(((unsigned char *)pic->pData0)[(y * 4) * stride + x * 4], f);
	fclose(f);
	rename("/tmp/cedar-frame.pgm.new", "/tmp/cedar-frame.pgm");
}

int cedar_video_show_latest(struct cedar_video *cv)
{
	VideoPicture *pic = NULL, *p;
	/* take everything that's ready; only the newest is worth showing */
	while ((p = RequestPicture(cv->dec, 0)) != NULL) {
		if (pic)
			ReturnPicture(cv->dec, pic);
		pic = p;
	}
	if (!pic)
		return 0;
	maybe_dump(pic);
	show(cv, pic);
	if (cv->held[HELD - 1])
		ReturnPicture(cv->dec, cv->held[HELD - 1]);
	memmove(&cv->held[1], &cv->held[0], (HELD - 1) * sizeof(cv->held[0]));
	cv->held[0] = pic;
	return 1;
}

void cedar_video_set_window(struct cedar_video *cv, int x, int y, int w, int h)
{
	cv->win_x = x;
	cv->win_y = y;
	cv->win_w = w;
	cv->win_h = h;
	if (cv->held[0])
		show(cv, cv->held[0]);
}

void cedar_video_set_crop(struct cedar_video *cv, int x, int y, int w, int h)
{
	cv->crop_x = x;
	cv->crop_y = y;
	cv->crop_w = w;
	cv->crop_h = h;
}

void cedar_video_set_visible(struct cedar_video *cv, int visible)
{
	cv->visible = visible;
	show(cv, cv->held[0]);
}

void cedar_video_reset(struct cedar_video *cv)
{
	int visible = cv->visible;
	cv->visible = 0;
	show(cv, NULL);
	cv->visible = visible;
	for (int i = 0; i < HELD; i++) {
		if (cv->held[i])
			ReturnPicture(cv->dec, cv->held[i]);
		cv->held[i] = NULL;
	}
	VideoPicture *p;
	while ((p = RequestPicture(cv->dec, 0)) != NULL)
		ReturnPicture(cv->dec, p);
	ResetVideoDecoder(cv->dec);
	cv->width = cv->height = 0;	/* log the size again */
}

void cedar_video_close(struct cedar_video *cv)
{
	if (!cv)
		return;
	if (cv->disp >= 0) {
		cv->visible = 0;
		show(cv, NULL);
	}
	for (int i = 0; i < HELD; i++)
		if (cv->held[i])
			ReturnPicture(cv->dec, cv->held[i]);
	if (cv->dec)
		DestroyVideoDecoder(cv->dec);
	if (cv->memops)
		CdcMemClose(cv->memops);
	if (cv->disp > 0)
		close(cv->disp);
	free(cv);
}
