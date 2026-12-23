/* Minimal MPEG-TS writer for one H.264 stream (facia-cam). Header-only; tested on the PC by
 * tools/cam/ts-test.c. */
#ifndef FACIA_TS_H
#define FACIA_TS_H
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>


#define TS_PMT_PID 0x1000
#define TS_VID_PID 0x100

static uint32_t crc32_mpeg(const uint8_t *p, int n)
{
	uint32_t crc = 0xffffffff;
	while (n--) {
		crc ^= (uint32_t)*p++ << 24;
		for (int i = 0; i < 8; i++)
			crc = crc & 0x80000000 ? (crc << 1) ^ 0x04c11db7 : crc << 1;
	}
	return crc;
}

struct ts {
	FILE *f;
	uint8_t cc[3];	/* continuity counters: PAT, PMT, video */
};

static void ts_psi(struct ts *ts, int pid, int ccidx, const uint8_t *sec, int len)
{
	uint8_t p[188];
	memset(p, 0xff, sizeof(p));
	p[0] = 0x47;
	p[1] = 0x40 | (pid >> 8);
	p[2] = pid & 0xff;
	p[3] = 0x10 | (ts->cc[ccidx]++ & 0x0f);
	p[4] = 0;	/* pointer field */
	memcpy(p + 5, sec, len);
	fwrite(p, 1, 188, ts->f);
}

static void ts_tables(struct ts *ts)
{
	uint8_t s[32];
	uint32_t crc;
	/* PAT: program 1 -> PMT */
	int n = 0;
	s[n++] = 0x00;			/* table id */
	s[n++] = 0xb0;
	s[n++] = 13;			/* section length */
	s[n++] = 0x00; s[n++] = 0x01;	/* transport stream id */
	s[n++] = 0xc1;			/* version 0, current */
	s[n++] = 0; s[n++] = 0;
	s[n++] = 0x00; s[n++] = 0x01;	/* program 1 */
	s[n++] = 0xe0 | (TS_PMT_PID >> 8); s[n++] = TS_PMT_PID & 0xff;
	crc = crc32_mpeg(s, n);
	s[n++] = crc >> 24; s[n++] = crc >> 16; s[n++] = crc >> 8; s[n++] = crc;
	ts_psi(ts, 0, 0, s, n);
	/* PMT: one H.264 stream, which also carries the PCR */
	n = 0;
	s[n++] = 0x02;
	s[n++] = 0xb0;
	s[n++] = 18;
	s[n++] = 0x00; s[n++] = 0x01;	/* program 1 */
	s[n++] = 0xc1;
	s[n++] = 0; s[n++] = 0;
	s[n++] = 0xe0 | (TS_VID_PID >> 8); s[n++] = TS_VID_PID & 0xff;	/* PCR PID */
	s[n++] = 0xf0; s[n++] = 0;	/* no program info */
	s[n++] = 0x1b;			/* H.264 */
	s[n++] = 0xe0 | (TS_VID_PID >> 8); s[n++] = TS_VID_PID & 0xff;
	s[n++] = 0xf0; s[n++] = 0;
	crc = crc32_mpeg(s, n);
	s[n++] = crc >> 24; s[n++] = crc >> 16; s[n++] = crc >> 8; s[n++] = crc;
	ts_psi(ts, TS_PMT_PID, 1, s, n);
}

/* One access unit (Annex-B, gathered from up to three pieces) as a PES, PTS in 90 kHz units. */
static void ts_frame(struct ts *ts, int key, int64_t pts, const uint8_t **part, const int *plen, int nparts)
{
	uint8_t hdr[19];
	int total = 0, h = 0;
	static const uint8_t aud[6] = { 0, 0, 0, 1, 0x09, 0xf0 };

	if (key)
		ts_tables(ts);
	hdr[h++] = 0; hdr[h++] = 0; hdr[h++] = 1; hdr[h++] = 0xe0;	/* video stream 0 */
	hdr[h++] = 0; hdr[h++] = 0;	/* length 0: unbounded (video) */
	hdr[h++] = 0x80;		/* MPEG-2 marker bits */
	hdr[h++] = 0x80;		/* PTS only */
	hdr[h++] = 5;
	hdr[h++] = 0x21 | ((pts >> 29) & 0x0e);
	hdr[h++] = pts >> 22;
	hdr[h++] = 0x01 | ((pts >> 14) & 0xfe);
	hdr[h++] = pts >> 7;
	hdr[h++] = 0x01 | ((pts << 1) & 0xfe);

	/* gather into one buffer: PES header, AUD, then the pieces */
	for (int i = 0; i < nparts; i++)
		total += plen[i];
	static uint8_t *buf;
	static int cap;
	int need = h + (int)sizeof(aud) + total;
	if (need > cap) {
		cap = need + 65536;
		buf = realloc(buf, cap);
		if (!buf)
			abort();
	}
	int n = 0;
	memcpy(buf, hdr, h); n += h;
	memcpy(buf + n, aud, sizeof(aud)); n += sizeof(aud);
	for (int i = 0; i < nparts; i++) {
		memcpy(buf + n, part[i], plen[i]);
		n += plen[i];
	}

	int off = 0, first = 1;
	while (off < n) {
		uint8_t p[188];
		int af = 0;	/* adaptation field length including its length byte, 0 = none */
		int left = n - off;
		p[0] = 0x47;
		p[1] = (first ? 0x40 : 0) | (TS_VID_PID >> 8);
		p[2] = TS_VID_PID & 0xff;
		uint8_t afbuf[184];
		int afl = 0;
		if (first && key) {
			/* random access point, with a PCR 100 ms before the PTS */
			int64_t pcr = pts - 9000;
			if (pcr < 0)
				pcr = 0;
			afbuf[afl++] = 0;		/* length, filled in below */
			afbuf[afl++] = 0x50;		/* random access, PCR */
			afbuf[afl++] = pcr >> 25;
			afbuf[afl++] = pcr >> 17;
			afbuf[afl++] = pcr >> 9;
			afbuf[afl++] = pcr >> 1;
			afbuf[afl++] = ((pcr & 1) << 7) | 0x7e;
			afbuf[afl++] = 0;
		}
		int room = 184 - afl;
		if (left < room) {	/* last packet: stuff the adaptation field */
			int stuff = room - left;
			if (afl == 0) {
				afbuf[afl++] = 0;	/* length byte */
				stuff--;
				if (stuff > 0) {
					afbuf[afl++] = 0x00;	/* flags */
					stuff--;
				}
			}
			while (stuff-- > 0)
				afbuf[afl++] = 0xff;
			room = 184 - afl;
		}
		if (afl) {
			afbuf[0] = afl - 1;
			af = afl;
		}
		p[3] = (af ? 0x30 : 0x10) | (ts->cc[2]++ & 0x0f);
		memcpy(p + 4, afbuf, af);
		int take = 184 - af;
		if (take > left)
			take = left;
		memcpy(p + 4 + af, buf + off, take);
		off += take;
		fwrite(p, 1, 188, ts->f);
		first = 0;
	}
}

#endif
