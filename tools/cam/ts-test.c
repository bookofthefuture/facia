/* PC test for ts.h: wrap an Annex-B H.264 file in MPEG-TS, one access unit per PES, the way
 * facia-cam does (SPS/PPS stay in the stream). Check the result with ffprobe.
 *   ts-test IN.h264 OUT.ts [fps] */
#include "ts.h"

static int is_au_start(const uint8_t *p, size_t i, size_t n, int *type)
{
	if (i + 4 >= n || p[i] || p[i + 1] || p[i + 2] != 1)
		return 0;
	*type = p[i + 3] & 0x1f;
	return 1;
}

int main(int argc, char **argv)
{
	if (argc < 3)
		return 2;
	FILE *in = fopen(argv[1], "rb");
	if (!in)
		return 1;
	fseek(in, 0, SEEK_END);
	long n = ftell(in);
	fseek(in, 0, SEEK_SET);
	uint8_t *d = malloc(n);
	if (fread(d, 1, n, in) != (size_t)n)
		return 1;
	struct ts ts = { 0 };
	ts.f = fopen(argv[2], "wb");
	int fps = argc > 3 ? atoi(argv[3]) : 30;
	/* split into access units: an AU ends before the NAL after its slice (SPS/PPS/SEI/AUD or the
	 * next slice) */
	long start = 0, frames = 0;
	int seen_slice = 0, key = 0;
	for (long i = 0; i <= n; i++) {
		int t = -1;
		int boundary = i == n || is_au_start(d, i, n, &t);
		if (!boundary)
			continue;
		if (i == n || (seen_slice && (t == 7 || t == 8 || t == 6 || t == 9 || t == 1 || t == 5))) {
			/* the previous AU is [start, i) (minus a 4-byte start code's leading zero) */
			long end = i;
			if (i < n && end > 0 && d[end - 1] == 0)
				end--;
			const uint8_t *part[1] = { d + start };
			int plen[1] = { (int)(end - start) };
			ts_frame(&ts, key, frames * 90000 / fps + 90000, part, plen, 1);
			frames++;
			start = end;
			seen_slice = 0;
			key = 0;
		}
		if (t == 1 || t == 5)
			seen_slice = 1;
		if (t == 5)
			key = 1;
	}
	fclose(ts.f);
	printf("%ld frames\n", frames);
	return 0;
}
