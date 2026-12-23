/* facia-music: plays the music library on a USB drive (mounted by media-up at /run/media) through
 * facia-aa's mixer, controlled by facia-dash's Music screen.
 *
 * Library: the track list and tags come from MiniDLNA's database (/tmp/media-db/files.db), which
 * media-up keeps up to date; tracks are grouped into albums here (by album tag and folder).
 * Playback: ffmpeg decodes, libswresample converts to 48 kHz stereo s16, and the samples go to
 * facia-aa's music socket. facia-aa reads only as fast as it plays, so this runs at the sound card's
 * pace. facia-aa closes the connection to pause us (play pressed in Android Auto, or a call).
 * Control: line commands on a unix socket (default /tmp/facia-music.sock), one reply per command:
 * data lines, then "OK" or "ERR <why>". Fields are tab-separated.
 *
 *   status                 S state pos_ms dur_ms index count title artist album art lib_gen tracks note
 *   albums [ARTIST]        G lib_gen, then A id album artist tracks art
 *   artists                G lib_gen, then R artist albums
 *   tracks ALBUM           T n title artist dur_ms
 *   play ALBUM [N]         play album ALBUM from track N (0 = first)
 *   shuffle                every track, shuffled
 *   toggle | pause | resume | next | prev | stop | seek SECONDS
 *   art ID SIZE            P path: the album art as SIZE x SIZE BGRA (LVGL's ARGB8888), made on demand
 *                          (from a cover image in the folder, MiniDLNA's, or one embedded in a track)
 *
 * The queue and position are saved beside the database, so a restart (or the car turning off)
 * resumes where it left off: paused, or playing if it was playing and the autoplay file exists
 * (facia-dash's Workshop > System switch).
 */
#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
#include <sqlite3.h>
#include <turbojpeg.h>

#define RATE 48000
#define LATENCY_MS 150	/* socket buffer + facia-aa's queue: subtracted from the position shown */

static const char *db_path = "/tmp/media-db/files.db";
static const char *state_path = "/tmp/media-db/facia-music.state";
static const char *autoplay_path = "/tmp/media-db/autoplay";	/* present: resume playing at start-up */
static const char *ctl_path = "/tmp/facia-music.sock";
static const char *out_path = "/tmp/facia-aa.music";
static const char *art_dir = "/tmp/facia-music";

static void logf_(const char *fmt, ...)
{
	char t[16];
	time_t now = time(NULL);
	va_list ap;
	strftime(t, sizeof t, "%H:%M:%S", localtime(&now));
	fprintf(stderr, "%s facia-music: ", t);
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
}

/* ---------- library ---------- */

struct track {
	char *path, *title, *artist, *album_tag, *dir, *albumartist;
	int dur_ms, disc, no, art, album;
};
struct album {
	char *name, *artist;
	int first, count, art;
};

static struct {
	struct track *t;
	int nt;
	struct album *a;
	int na;
	int *order;		/* track indexes, grouped by album in album order */
	int gen;
	time_t mtime;
	off_t size;
	time_t checked;
} lib;

static char *xstrdup(const char *s) { return strdup(s ? s : ""); }

static const char *sortkey(const char *s)
{
	if (!strncasecmp(s, "the ", 4))
		s += 4;
	return s;
}

static char *clean(const char *s)
{
	char *r = xstrdup(s), *p;
	for (p = r; *p; p++)
		if (*p == '\t' || *p == '\n' || *p == '\r')
			*p = ' ';
	return r;
}

/* the folder an album lives in: a "CD1"/"Disc 2" folder counts as its parent */
static char *album_dir(const char *path)
{
	char *d = xstrdup(path), *s = strrchr(d, '/'), *b;
	if (s)
		*s = 0;
	b = strrchr(d, '/');
	if (b) {
		const char *n = b + 1;
		if (!strncasecmp(n, "cd", 2))
			n += 2;
		else if (!strncasecmp(n, "disc", 4) || !strncasecmp(n, "disk", 4))
			n += 4;
		else
			n = NULL;
		if (n) {
			while (*n == ' ' || *n == '_' || *n == '-')
				n++;
			if (isdigit((unsigned char)*n)) {
				while (isdigit((unsigned char)*n))
					n++;
				if (!*n)
					*b = 0;
			}
		}
	}
	return d;
}

static int parse_dur(const char *s)	/* MiniDLNA's "h:mm:ss.mmm" */
{
	int h = 0, m = 0;
	double sec = 0;
	if (!s || sscanf(s, "%d:%d:%lf", &h, &m, &sec) != 3)
		return 0;
	return (int)((h * 3600 + m * 60 + sec) * 1000);
}

static int cmp_track(const void *x, const void *y)
{
	const struct track *a = &lib.t[*(const int *)x], *b = &lib.t[*(const int *)y];
	int r = strcasecmp(a->album_tag, b->album_tag);
	if (!r)
		r = strcmp(a->dir, b->dir);
	if (!r)
		r = a->disc - b->disc;
	if (!r)
		r = a->no - b->no;
	if (!r)
		r = strcmp(a->path, b->path);
	return r;
}

static int cmp_album(const void *x, const void *y)
{
	const struct album *a = x, *b = y;
	int r = strcasecmp(sortkey(a->artist), sortkey(b->artist));
	return r ? r : strcasecmp(sortkey(a->name), sortkey(b->name));
}

static void lib_free(void)
{
	for (int i = 0; i < lib.nt; i++) {
		struct track *t = &lib.t[i];
		free(t->path); free(t->title); free(t->artist); free(t->album_tag); free(t->dir); free(t->albumartist);
	}
	for (int i = 0; i < lib.na; i++) {
		free(lib.a[i].name);
		free(lib.a[i].artist);
	}
	free(lib.t); free(lib.a); free(lib.order);
	lib.t = NULL; lib.a = NULL; lib.order = NULL;
	lib.nt = lib.na = 0;
}

static int mounted(const char *path);
static int art_register(const char *dir, const char *track, int dlna);

static void lib_load(void)
{
	sqlite3 *db;
	sqlite3_stmt *q;
	int cap = 0;

	lib_free();
	lib.gen++;
	if (sqlite3_open_v2(db_path, &db, SQLITE_OPEN_READONLY, NULL) != SQLITE_OK) {
		sqlite3_close(db);
		return;
	}
	sqlite3_busy_timeout(db, 2000);
	if (sqlite3_prepare_v2(db, "SELECT PATH, TITLE, ARTIST, CREATOR, ALBUM, DISC, TRACK, DURATION, ALBUM_ART "
				   "FROM DETAILS WHERE MIME LIKE 'audio/%'", -1, &q, NULL) != SQLITE_OK) {
		logf_("library: %s", sqlite3_errmsg(db));
		sqlite3_close(db);
		return;
	}
	while (sqlite3_step(q) == SQLITE_ROW) {
		const char *path = (const char *)sqlite3_column_text(q, 0);
		const char *title = (const char *)sqlite3_column_text(q, 1);
		const char *artist = (const char *)sqlite3_column_text(q, 2);
		const char *creator = (const char *)sqlite3_column_text(q, 3);
		const char *album = (const char *)sqlite3_column_text(q, 4);
		struct track *t;
		if (!path || !mounted(path))
			continue;
		if (lib.nt == cap) {
			cap = cap ? cap * 2 : 256;
			lib.t = realloc(lib.t, cap * sizeof *lib.t);
		}
		t = &lib.t[lib.nt++];
		memset(t, 0, sizeof *t);
		t->path = xstrdup(path);
		t->dir = album_dir(path);
		if (title && *title) {
			t->title = clean(title);
		} else {	/* untagged: the file name without its extension */
			const char *b = strrchr(path, '/');
			char *e;
			t->title = clean(b ? b + 1 : path);
			if ((e = strrchr(t->title, '.')))
				*e = 0;
		}
		t->artist = clean(artist && *artist ? artist : "Unknown artist");
		t->albumartist = clean(creator && *creator ? creator : t->artist);
		if (album && *album) {
			t->album_tag = clean(album);
		} else {	/* untagged: the folder's name */
			const char *b = strrchr(t->dir, '/');
			t->album_tag = clean(b ? b + 1 : t->dir);
		}
		t->disc = sqlite3_column_int(q, 5);
		t->no = sqlite3_column_int(q, 6);
		t->dur_ms = parse_dur((const char *)sqlite3_column_text(q, 7));
		t->art = sqlite3_column_int(q, 8);
	}
	sqlite3_finalize(q);
	sqlite3_close(db);

	lib.order = malloc((lib.nt + 1) * sizeof(int));
	for (int i = 0; i < lib.nt; i++)
		lib.order[i] = i;
	qsort(lib.order, lib.nt, sizeof(int), cmp_track);
	lib.a = calloc(lib.nt + 1, sizeof *lib.a);
	for (int i = 0; i < lib.nt;) {
		struct track *f = &lib.t[lib.order[i]];
		struct album *a = &lib.a[lib.na];
		int j = i, same = 1;
		a->first = i;
		a->art = 0;
		while (j < lib.nt && !strcasecmp(lib.t[lib.order[j]].album_tag, f->album_tag) &&
		       !strcmp(lib.t[lib.order[j]].dir, f->dir)) {
			struct track *t = &lib.t[lib.order[j]];
			if (strcmp(t->albumartist, f->albumartist))
				same = 0;
			if (!a->art && t->art)
				a->art = t->art;
			j++;
		}
		a->count = j - i;
		a->art = art_register(f->dir, f->path, a->art);
		a->name = xstrdup(f->album_tag);
		a->artist = xstrdup(same ? f->albumartist : "Various artists");
		lib.na++;
		i = j;
	}
	/* sort albums by artist, then name; renumber the tracks' album ids */
	qsort(lib.a, lib.na, sizeof *lib.a, cmp_album);
	for (int i = 0; i < lib.na; i++)
		for (int k = 0; k < lib.a[i].count; k++)
			lib.t[lib.order[lib.a[i].first + k]].album = i;
	logf_("library: %d tracks in %d albums", lib.nt, lib.na);
}

/* the drives mounted now (the database keeps a drive's tracks after it is unplugged) */
static char mounts[1024];

static void mounts_read(char *b, size_t n)
{
	FILE *f = fopen("/proc/mounts", "r");
	char line[512], dev[256], dir[256];
	size_t o = 0;
	b[0] = 0;
	if (!f)
		return;
	while (fgets(line, sizeof line, f))
		if (sscanf(line, "%255s %255s", dev, dir) == 2 && !strncmp(dir, "/run/media/", 11) && o + strlen(dir) + 2 < n)
			o += sprintf(b + o, "%s/\n", dir);
	fclose(f);
}

static int mounted(const char *path)
{
	const char *p = mounts;
	if (getenv("FACIA_MUSIC_ANY_PATH"))	/* testing on a PC: no /run/media there */
		return 1;
	while (*p) {
		const char *e = strchr(p, '\n');
		if (!e)
			break;
		if (!strncmp(path, p, e - p))
			return 1;
		p = e + 1;
	}
	return 0;
}

/* reload when MiniDLNA's database or the drives change (checked at most every 2 s) */
static void lib_check(void)
{
	struct stat st;
	char m[sizeof mounts];
	time_t now = time(NULL);
	if (now - lib.checked < 2 && lib.gen)
		return;
	lib.checked = now;
	mounts_read(m, sizeof m);
	if (strcmp(m, mounts)) {
		strcpy(mounts, m);
		lib.mtime = 0;	/* force a reload */
	}
	if (stat(db_path, &st) < 0) {
		if (lib.nt || !lib.gen)
			lib_load();
		lib.mtime = 0;
		return;
	}
	if (st.st_mtime != lib.mtime || st.st_size != lib.size || !lib.gen) {
		lib.mtime = st.st_mtime;
		lib.size = st.st_size;
		lib_load();
	}
}

/* ---------- player state ---------- */

enum { STOPPED, PLAYING, PAUSED };
static const char *state_name[] = { "stop", "play", "pause" };

struct qitem {
	char *path, *title, *artist, *album;
	int dur_ms, art;
};

static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
static struct {
	struct qitem *q;
	int n, idx;
	int state;
	int trackgen;		/* bumped by anything that changes the current track */
	int seek_ms;		/* -1: none */
	int pos_ms, dur_ms;
	char note[96];
	int dirty;		/* state worth saving */
	time_t saved;
} P = { .seek_ms = -1 };

static void queue_free(void)
{
	for (int i = 0; i < P.n; i++) {
		free(P.q[i].path); free(P.q[i].title); free(P.q[i].artist); free(P.q[i].album);
	}
	free(P.q);
	P.q = NULL;
	P.n = P.idx = 0;
}

static void queue_add(const struct track *t)
{
	struct qitem *i;
	P.q = realloc(P.q, (P.n + 1) * sizeof *P.q);
	i = &P.q[P.n++];
	i->path = xstrdup(t->path);
	i->title = xstrdup(t->title);
	i->artist = xstrdup(t->artist);
	i->album = xstrdup(t->album_tag);
	i->dur_ms = t->dur_ms;
	i->art = t->album >= 0 && t->album < lib.na ? lib.a[t->album].art : 0;
}

/* jump to queue entry IDX at POS (mu held) */
static void jump(int idx, int pos_ms, int state)
{
	P.idx = idx;
	P.trackgen++;
	P.seek_ms = pos_ms;
	P.pos_ms = pos_ms;
	P.dur_ms = idx < P.n ? P.q[idx].dur_ms : 0;
	P.state = state;
	P.note[0] = 0;
	P.dirty = 1;
	pthread_cond_broadcast(&cv);
}

/* Saved state: "idx pos_ms" then one path per line. Paths are looked up in the library again. */
static void state_save(void)
{
	char tmp[256];
	FILE *f;
	snprintf(tmp, sizeof tmp, "%s.new", state_path);
	if (!(f = fopen(tmp, "w")))
		return;
	fprintf(f, "%d %d %d\n", P.idx, P.pos_ms, P.state == PLAYING);
	for (int i = 0; i < P.n; i++)
		fprintf(f, "%s\n", P.q[i].path);
	if (fclose(f) == 0)
		rename(tmp, state_path);
	P.dirty = 0;
	P.saved = time(NULL);
}

static const struct track *lib_find(const char *path)
{
	for (int i = 0; i < lib.nt; i++)
		if (!strcmp(lib.t[i].path, path))
			return &lib.t[i];
	return NULL;
}

static void state_load(void)
{
	FILE *f = fopen(state_path, "r");
	char line[1024];
	int idx = 0, pos = 0, was_playing = 0;
	if (!f)
		return;
	if (!fgets(line, sizeof line, f) || sscanf(line, "%d %d %d", &idx, &pos, &was_playing) < 2) {
		fclose(f);
		return;
	}
	lib_check();
	while (fgets(line, sizeof line, f)) {
		const struct track *t;
		line[strcspn(line, "\n")] = 0;
		if ((t = lib_find(line)))
			queue_add(t);
		else if (P.n <= idx && idx > 0)
			idx--;	/* a track before the current one has gone */
	}
	fclose(f);
	if (P.n) {
		if (idx >= P.n) {
			idx = 0;
			pos = 0;
		}
		int play = was_playing && access(autoplay_path, F_OK) == 0;
		jump(idx, pos, play ? PLAYING : PAUSED);
		P.dirty = 0;
		logf_("resuming %d tracks at %d, %s", P.n, idx + 1, play ? "playing" : "paused");
	}
}

/* ---------- output to facia-aa ---------- */

static int out = -1;

static void out_close(void)
{
	if (out >= 0)
		close(out);
	out = -1;
}

static int out_open(void)
{
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	int fd, sz = 16384;	/* ~85 ms: a pause or skip is heard quickly */
	if (out >= 0)
		return 0;
	fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	strncpy(a.sun_path, out_path, sizeof a.sun_path - 1);
	setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &sz, sizeof sz);
	if (connect(fd, (struct sockaddr *)&a, sizeof a) < 0) {
		close(fd);
		return -1;
	}
	out = fd;
	return 0;
}

/* -1: facia-aa closed the connection (it wants us paused) */
static int out_write(const uint8_t *p, size_t n)
{
	while (n) {
		ssize_t w = send(out, p, n, MSG_NOSIGNAL);
		if (w < 0) {
			if (errno == EINTR)
				continue;
			out_close();
			return -1;
		}
		p += w;
		n -= w;
	}
	return 0;
}

/* ---------- decoding ---------- */

enum { T_END, T_CHANGED, T_ERROR };

static int play_track(const char *path, int gen)
{
	AVFormatContext *fmt = NULL;
	AVCodecContext *dec = NULL;
	SwrContext *swr = NULL;
	AVPacket *pkt = av_packet_alloc();
	AVFrame *fr = av_frame_alloc();
	uint8_t *buf = NULL;
	int bufsz = 0, si, ret = T_ERROR, err;
	int64_t base_ms = 0, frames = 0;
	AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
	const AVCodec *codec;

	if ((err = avformat_open_input(&fmt, path, NULL, NULL)) < 0) {
		logf_("%s: %s", path, av_err2str(err));
		goto done;
	}
	if (avformat_find_stream_info(fmt, NULL) < 0)
		goto done;
	si = av_find_best_stream(fmt, AVMEDIA_TYPE_AUDIO, -1, -1, &codec, 0);
	if (si < 0)
		goto done;
	dec = avcodec_alloc_context3(codec);
	avcodec_parameters_to_context(dec, fmt->streams[si]->codecpar);
	if (avcodec_open2(dec, codec, NULL) < 0)
		goto done;
	if (swr_alloc_set_opts2(&swr, &stereo, AV_SAMPLE_FMT_S16, RATE, &dec->ch_layout, dec->sample_fmt,
				dec->sample_rate, 0, NULL) < 0)
		goto done;
	av_opt_set_int(swr, "filter_size", 32, 0);	/* better than the default for 44.1 -> 48 kHz */
	if (swr_init(swr) < 0)
		goto done;
	pthread_mutex_lock(&mu);
	if (fmt->duration > 0 && P.trackgen == gen)
		P.dur_ms = (int)(fmt->duration / 1000);
	pthread_mutex_unlock(&mu);

	for (;;) {
		int r;
		pthread_mutex_lock(&mu);
		if (P.trackgen != gen || P.state == STOPPED) {
			pthread_mutex_unlock(&mu);
			ret = T_CHANGED;
			break;
		}
		if (P.state == PAUSED) {
			out_close();
			while (P.state == PAUSED && P.trackgen == gen)
				pthread_cond_wait(&cv, &mu);
			/* resume where the listener was, not where the decoder had got to */
			if (P.trackgen == gen && P.state == PLAYING && P.seek_ms < 0)
				P.seek_ms = P.pos_ms;
			pthread_mutex_unlock(&mu);
			continue;
		}
		if (P.seek_ms >= 0) {
			int64_t ms = P.seek_ms;
			P.seek_ms = -1;
			pthread_mutex_unlock(&mu);
			if (ms > 0)
				av_seek_frame(fmt, -1, ms * 1000, AVSEEK_FLAG_BACKWARD);
			else
				av_seek_frame(fmt, -1, 0, AVSEEK_FLAG_BACKWARD | AVSEEK_FLAG_ANY);
			avcodec_flush_buffers(dec);
			swr_init(swr);
			base_ms = ms;
			frames = 0;
			continue;
		}
		pthread_mutex_unlock(&mu);

		r = av_read_frame(fmt, pkt);
		if (r < 0) {
			avcodec_send_packet(dec, NULL);	/* drain */
		} else if (pkt->stream_index != si) {
			av_packet_unref(pkt);
			continue;
		} else {
			avcodec_send_packet(dec, pkt);
			av_packet_unref(pkt);
		}
		while (avcodec_receive_frame(dec, fr) == 0) {
			int need = swr_get_out_samples(swr, fr->nb_samples), got;
			if (need * 4 > bufsz) {
				bufsz = need * 4;
				buf = realloc(buf, bufsz);
			}
			got = swr_convert(swr, &buf, need, (const uint8_t **)fr->extended_data, fr->nb_samples);
			av_frame_unref(fr);
			if (got <= 0)
				continue;
			while (out_open() < 0) {	/* facia-aa not running (yet) */
				pthread_mutex_lock(&mu);
				snprintf(P.note, sizeof P.note, "No sound output (Android Auto service not running)");
				int stop = P.trackgen != gen || P.state != PLAYING;
				pthread_mutex_unlock(&mu);
				if (stop)
					break;
				usleep(500000);
			}
			if (out < 0)
				break;
			if (out_write(buf, got * 4) < 0) {
				pthread_mutex_lock(&mu);
				if (P.state == PLAYING && P.trackgen == gen) {
					P.state = PAUSED;
					snprintf(P.note, sizeof P.note, "Paused for the phone");
					P.dirty = 1;
				}
				pthread_mutex_unlock(&mu);
				break;
			}
			frames += got;
			pthread_mutex_lock(&mu);
			if (P.trackgen == gen) {
				int64_t pos = base_ms + frames * 1000 / RATE - LATENCY_MS;
				P.pos_ms = (int)(pos < base_ms ? base_ms : pos);
				P.note[0] = 0;
			}
			pthread_mutex_unlock(&mu);
		}
		if (r < 0) {
			/* paused (by the car) while draining the end: resume from the position later */
			pthread_mutex_lock(&mu);
			int paused = P.state == PAUSED && P.trackgen == gen;
			pthread_mutex_unlock(&mu);
			if (!paused) {
				ret = T_END;
				break;
			}
		}
	}
done:
	free(buf);
	swr_free(&swr);
	avcodec_free_context(&dec);
	avformat_close_input(&fmt);
	av_packet_free(&pkt);
	av_frame_free(&fr);
	return ret;
}

static void *player(void *arg)
{
	int errors = 0;
	for (;;) {
		char *path;
		int gen, r;
		pthread_mutex_lock(&mu);
		while (!(P.state == PLAYING && P.idx < P.n)) {
			if (P.state != PLAYING)
				out_close();
			pthread_cond_wait(&cv, &mu);
		}
		path = strdup(P.q[P.idx].path);
		gen = P.trackgen;
		pthread_mutex_unlock(&mu);

		r = play_track(path, gen);
		free(path);

		pthread_mutex_lock(&mu);
		if (r != T_CHANGED && P.trackgen == gen) {
			errors = r == T_ERROR ? errors + 1 : 0;
			if (r == T_ERROR)
				snprintf(P.note, sizeof P.note, "Couldn't play a track: skipped");
			if (P.idx + 1 < P.n && errors < P.n) {
				char note[96];
				memcpy(note, P.note, sizeof note);
				jump(P.idx + 1, 0, PLAYING);
				if (r == T_ERROR)
					memcpy(P.note, note, sizeof note);
			} else {	/* end of the queue: back to its start, stopped */
				jump(0, 0, STOPPED);
				errors = 0;
			}
		}
		pthread_mutex_unlock(&mu);
	}
	return arg;
}

/* ---------- album art ----------
 * Each album gets an art id: an entry here with its folder, its first track and MiniDLNA's art id
 * (0 if none). Ids last for the life of the process, across library reloads. Which picture is
 * worked out when it's first asked for: a cover image in the folder (JPEG or PNG; cover, folder,
 * front, album... first, else any), then MiniDLNA's, then a picture embedded in the first track. */

struct art_src {
	char *dir, *track;
	int dlna;
};
static struct art_src *arts;
static int narts;

static int art_register(const char *dir, const char *track, int dlna)
{
	for (int i = 0; i < narts; i++)
		if (!strcmp(arts[i].dir, dir)) {
			if (dlna && !arts[i].dlna)
				arts[i].dlna = dlna;
			return i + 1;
		}
	arts = realloc(arts, (narts + 1) * sizeof *arts);
	arts[narts].dir = xstrdup(dir);
	arts[narts].track = xstrdup(track);
	arts[narts].dlna = dlna;
	return ++narts;
}

static int is_image(const char *n)
{
	const char *e = strrchr(n, '.');
	return e && (!strcasecmp(e, ".jpg") || !strcasecmp(e, ".jpeg") || !strcasecmp(e, ".png"));
}

/* the best cover image in DIR, or 0 */
static int folder_image(const char *dir, char *out, size_t n)
{
	static const char *names[] = { "cover", "folder", "front", "album", "albumart", "albumartsmall", "thumb" };
	DIR *d = opendir(dir);
	struct dirent *e;
	int best = 99;

	if (!d)
		return 0;
	while ((e = readdir(d))) {
		int rank = 50;	/* any other image */
		if (e->d_name[0] == '.' || !is_image(e->d_name))
			continue;
		for (int i = 0; i < (int)(sizeof names / sizeof *names); i++) {
			size_t l = strlen(names[i]);
			if (!strncasecmp(e->d_name, names[i], l) && e->d_name[l] == '.') {
				rank = i;
				break;
			}
		}
		if (rank < best) {
			best = rank;
			snprintf(out, n, "%s/%s", dir, e->d_name);
		}
	}
	closedir(d);
	return best < 99;
}

/* JPEG bytes -> BGRA at the smallest built-in scale that still covers SIZE */
static uint8_t *jpeg_bgra(const uint8_t *jpg, unsigned long n, int size, int *w, int *h)
{
	tjhandle tj = tjInitDecompress();
	int sub, cs, nsf, jw, jh;
	tjscalingfactor *sf, best = { 1, 1 };
	uint8_t *rgb = NULL;

	if (!tj)
		return NULL;
	if (tjDecompressHeader3(tj, jpg, n, &jw, &jh, &sub, &cs) == 0) {
		sf = tjGetScalingFactors(&nsf);
		for (int i = 0; i < nsf; i++) {
			int a = TJSCALED(jw, sf[i]), b = TJSCALED(jh, sf[i]);
			if (a >= size && b >= size && a * b < TJSCALED(jw, best) * TJSCALED(jh, best))
				best = sf[i];
		}
		*w = TJSCALED(jw, best);
		*h = TJSCALED(jh, best);
		rgb = malloc((size_t)*w * *h * 4);
		if (rgb && tjDecompress2(tj, jpg, n, rgb, *w, 0, *h, TJPF_BGRA, TJFLAG_FASTDCT) < 0) {
			free(rgb);
			rgb = NULL;
		}
	}
	tjDestroy(tj);
	return rgb;
}

/* a decoded frame (PNG and the like) -> BGRA */
static uint8_t *frame_bgra(const AVFrame *f, int *w, int *h)
{
	uint8_t *o = malloc((size_t)f->width * f->height * 4);
	if (!o)
		return NULL;
	*w = f->width;
	*h = f->height;
	for (int y = 0; y < f->height; y++) {
		const uint8_t *r = f->data[0] + (size_t)y * f->linesize[0];
		uint8_t *d = o + (size_t)y * f->width * 4;
		for (int x = 0; x < f->width; x++, d += 4) {
			uint8_t R, G, B;
			switch (f->format) {
			case AV_PIX_FMT_RGB24: R = r[x * 3]; G = r[x * 3 + 1]; B = r[x * 3 + 2]; break;
			case AV_PIX_FMT_RGBA: R = r[x * 4]; G = r[x * 4 + 1]; B = r[x * 4 + 2]; break;
			case AV_PIX_FMT_RGB48BE: R = r[x * 6]; G = r[x * 6 + 2]; B = r[x * 6 + 4]; break;
			case AV_PIX_FMT_RGBA64BE: R = r[x * 8]; G = r[x * 8 + 2]; B = r[x * 8 + 4]; break;
			case AV_PIX_FMT_GRAY8: R = G = B = r[x]; break;
			case AV_PIX_FMT_YA8: R = G = B = r[x * 2]; break;
			case AV_PIX_FMT_GRAY16BE: R = G = B = r[x * 2]; break;
			case AV_PIX_FMT_YA16BE: R = G = B = r[x * 4]; break;
			case AV_PIX_FMT_PAL8: {
				uint32_t c = ((const uint32_t *)f->data[1])[r[x]];
				R = c >> 16; G = c >> 8; B = c;
				break;
			}
			default:
				free(o);
				return NULL;
			}
			d[0] = B; d[1] = G; d[2] = R; d[3] = 255;
		}
	}
	return o;
}

/* Any picture ffmpeg can open (an image file, or an audio file's embedded cover) -> BGRA */
static uint8_t *av_bgra(const char *path, int size, int *w, int *h)
{
	AVFormatContext *fmt = NULL;
	AVPacket *pkt = av_packet_alloc(), *use = NULL;
	AVCodecContext *dec = NULL;
	AVFrame *fr = av_frame_alloc();
	uint8_t *out = NULL;
	int si = -1;

	if (avformat_open_input(&fmt, path, NULL, NULL) < 0)
		goto done;
	avformat_find_stream_info(fmt, NULL);
	for (unsigned i = 0; i < fmt->nb_streams; i++)
		if (fmt->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_VIDEO &&
		    (si < 0 || (fmt->streams[i]->disposition & AV_DISPOSITION_ATTACHED_PIC)))
			si = i;
	if (si < 0)
		goto done;
	if (fmt->streams[si]->disposition & AV_DISPOSITION_ATTACHED_PIC) {
		use = &fmt->streams[si]->attached_pic;
	} else {
		while (av_read_frame(fmt, pkt) >= 0) {
			if (pkt->stream_index == si) {
				use = pkt;
				break;
			}
			av_packet_unref(pkt);
		}
	}
	if (!use || use->size < 4)
		goto done;
	if (use->data[0] == 0xff && use->data[1] == 0xd8) {	/* JPEG: turbojpeg scales as it decodes */
		out = jpeg_bgra(use->data, use->size, size, w, h);
	} else {
		const AVCodec *c = avcodec_find_decoder(fmt->streams[si]->codecpar->codec_id);
		if (!c || !(dec = avcodec_alloc_context3(c)))
			goto done;
		avcodec_parameters_to_context(dec, fmt->streams[si]->codecpar);
		if (avcodec_open2(dec, c, NULL) == 0 && avcodec_send_packet(dec, use) == 0) {
			avcodec_send_packet(dec, NULL);
			if (avcodec_receive_frame(dec, fr) == 0)
				out = frame_bgra(fr, w, h);
		}
	}
done:
	if (use == pkt)
		av_packet_unref(pkt);
	av_packet_free(&pkt);
	av_frame_free(&fr);
	avcodec_free_context(&dec);
	avformat_close_input(&fmt);
	return out;
}

/* centre square of RGB (BGRA, SW x SH), box-filtered to SIZE, written to DST */
static int write_scaled(const uint8_t *rgb, int sw, int sh, int size, const char *dst)
{
	int side = sw < sh ? sw : sh, ox = (sw - side) / 2, oy = (sh - side) / 2, ret = -1;
	uint8_t *outp = malloc((size_t)size * size * 4);
	char tmp[300];
	FILE *o;

	if (!outp)
		return -1;
	for (int y = 0; y < size; y++) {
		int y0 = oy + y * side / size, y1 = oy + (y + 1) * side / size;
		if (y1 <= y0)
			y1 = y0 + 1;
		for (int x = 0; x < size; x++) {
			int x0 = ox + x * side / size, x1 = ox + (x + 1) * side / size;
			unsigned sum[3] = { 0, 0, 0 }, c = 0;
			if (x1 <= x0)
				x1 = x0 + 1;
			for (int yy = y0; yy < y1; yy++)
				for (int xx = x0; xx < x1; xx++) {
					const uint8_t *p = rgb + ((size_t)yy * sw + xx) * 4;
					sum[0] += p[0]; sum[1] += p[1]; sum[2] += p[2];
					c++;
				}
			uint8_t *d = outp + ((size_t)y * size + x) * 4;
			d[0] = sum[0] / c; d[1] = sum[1] / c; d[2] = sum[2] / c; d[3] = 255;
		}
	}
	snprintf(tmp, sizeof tmp, "%s.new", dst);
	if ((o = fopen(tmp, "wb"))) {
		if (fwrite(outp, 4, (size_t)size * size, o) == (size_t)size * size && fclose(o) == 0)
			ret = rename(tmp, dst);
		else
			unlink(tmp);
	}
	free(outp);
	return ret;
}

static uint8_t *image_bgra(const char *path, int size, int *w, int *h)
{
	FILE *f;
	uint8_t hdr[2] = { 0, 0 }, *buf, *out = NULL;
	long n;

	if (!(f = fopen(path, "rb")))
		return NULL;
	if (fread(hdr, 1, 2, f) == 2 && hdr[0] == 0xff && hdr[1] == 0xd8) {	/* JPEG */
		fseek(f, 0, SEEK_END);
		n = ftell(f);
		fseek(f, 0, SEEK_SET);
		if (n > 0 && n < 32 << 20 && (buf = malloc(n))) {
			if (fread(buf, 1, n, f) == (size_t)n)
				out = jpeg_bgra(buf, n, size, w, h);
			free(buf);
		}
		fclose(f);
		return out;
	}
	fclose(f);
	return av_bgra(path, size, w, h);
}

static int dlna_art_path(int id, char *out, size_t n)
{
	sqlite3 *db;
	sqlite3_stmt *q;
	int ok = 0;
	if (sqlite3_open_v2(db_path, &db, SQLITE_OPEN_READONLY, NULL) == SQLITE_OK) {
		sqlite3_busy_timeout(db, 2000);
		if (sqlite3_prepare_v2(db, "SELECT PATH FROM ALBUM_ART WHERE ID = ?", -1, &q, NULL) == SQLITE_OK) {
			sqlite3_bind_int(q, 1, id);
			if (sqlite3_step(q) == SQLITE_ROW && sqlite3_column_text(q, 0)) {
				snprintf(out, n, "%s", sqlite3_column_text(q, 0));
				ok = 1;
			}
			sqlite3_finalize(q);
		}
	}
	sqlite3_close(db);
	return ok;
}

static int art_path(int id, int size, char *dst, size_t dn)
{
	struct stat st;
	char src[1024], tdir[1024];
	struct art_src a;
	uint8_t *rgb = NULL;
	int w = 0, h = 0, ret;

	if (id <= 0 || size < 16 || size > 512)
		return -1;
	snprintf(dst, dn, "%s/art-%d-%d.bgra", art_dir, id, size);
	if (stat(dst, &st) == 0)
		return st.st_size > 0 ? 0 : -1;	/* empty: looked before, found nothing */
	pthread_mutex_lock(&mu);
	if (id > narts) {
		pthread_mutex_unlock(&mu);
		return -1;
	}
	a.dir = xstrdup(arts[id - 1].dir);
	a.track = xstrdup(arts[id - 1].track);
	a.dlna = arts[id - 1].dlna;
	pthread_mutex_unlock(&mu);

	snprintf(tdir, sizeof tdir, "%s", a.track);
	if (strrchr(tdir, '/'))
		*strrchr(tdir, '/') = 0;
	if (folder_image(a.dir, src, sizeof src) || (strcmp(tdir, a.dir) && folder_image(tdir, src, sizeof src)))
		rgb = image_bgra(src, size, &w, &h);
	if (!rgb && a.dlna && dlna_art_path(a.dlna, src, sizeof src))
		rgb = image_bgra(src, size, &w, &h);
	if (!rgb)
		rgb = av_bgra(a.track, size, &w, &h);	/* embedded in the first track */
	mkdir(art_dir, 0755);
	if (rgb && w > 0 && h > 0) {
		ret = write_scaled(rgb, w, h, size, dst);
	} else {
		FILE *e = fopen(dst, "w");	/* remember there's none */
		if (e)
			fclose(e);
		ret = -1;
	}
	free(rgb);
	free(a.dir);
	free(a.track);
	return ret;
}

/* ---------- control ---------- */

static void reply(FILE *f, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vfprintf(f, fmt, ap);
	va_end(ap);
	fputc('\n', f);
}

static void handle(FILE *f, char *line)
{
	char *cmd = strtok(line, " "), *arg = strtok(NULL, "");
	if (!cmd) {
		reply(f, "ERR empty");
		return;
	}
	if (!strcmp(cmd, "status")) {
		pthread_mutex_lock(&mu);
		lib_check();
		struct qitem *c = P.idx < P.n ? &P.q[P.idx] : NULL;
		reply(f, "S\t%s\t%d\t%d\t%d\t%d\t%s\t%s\t%s\t%d\t%d\t%d\t%s", state_name[P.state], P.pos_ms, P.dur_ms,
		      P.idx, P.n, c ? c->title : "", c ? c->artist : "", c ? c->album : "", c ? c->art : 0,
		      lib.gen, lib.nt, P.note);
		pthread_mutex_unlock(&mu);
	} else if (!strcmp(cmd, "albums")) {
		pthread_mutex_lock(&mu);
		lib_check();
		reply(f, "G\t%d", lib.gen);
		for (int i = 0; i < lib.na; i++)
			if (!arg || !strcmp(arg, lib.a[i].artist))
				reply(f, "A\t%d\t%s\t%s\t%d\t%d", i, lib.a[i].name, lib.a[i].artist, lib.a[i].count,
				      lib.a[i].art);
		pthread_mutex_unlock(&mu);
	} else if (!strcmp(cmd, "artists")) {
		pthread_mutex_lock(&mu);
		lib_check();
		reply(f, "G\t%d", lib.gen);
		for (int i = 0; i < lib.na;) {	/* albums are sorted by artist */
			int j = i;
			while (j < lib.na && !strcmp(lib.a[j].artist, lib.a[i].artist))
				j++;
			reply(f, "R\t%s\t%d", lib.a[i].artist, j - i);
			i = j;
		}
		pthread_mutex_unlock(&mu);
	} else if (!strcmp(cmd, "tracks") && arg) {
		int a = atoi(arg);
		pthread_mutex_lock(&mu);
		if (a >= 0 && a < lib.na)
			for (int k = 0; k < lib.a[a].count; k++) {
				struct track *t = &lib.t[lib.order[lib.a[a].first + k]];
				reply(f, "T\t%d\t%s\t%s\t%d", k, t->title, t->artist, t->dur_ms);
			}
		pthread_mutex_unlock(&mu);
	} else if (!strcmp(cmd, "play") && arg) {
		int a = -1, n = 0;
		sscanf(arg, "%d %d", &a, &n);
		pthread_mutex_lock(&mu);
		if (a < 0 || a >= lib.na) {
			pthread_mutex_unlock(&mu);
			reply(f, "ERR no such album");
			return;
		}
		queue_free();
		for (int k = 0; k < lib.a[a].count; k++)
			queue_add(&lib.t[lib.order[lib.a[a].first + k]]);
		jump(n >= 0 && n < P.n ? n : 0, 0, PLAYING);
		pthread_mutex_unlock(&mu);
	} else if (!strcmp(cmd, "shuffle")) {
		pthread_mutex_lock(&mu);
		lib_check();
		if (lib.nt) {
			queue_free();
			for (int i = 0; i < lib.nt; i++)
				queue_add(&lib.t[i]);
			for (int i = P.n - 1; i > 0; i--) {
				int j = rand() % (i + 1);
				struct qitem t = P.q[i];
				P.q[i] = P.q[j];
				P.q[j] = t;
			}
			jump(0, 0, PLAYING);
		}
		pthread_mutex_unlock(&mu);
	} else if (!strcmp(cmd, "toggle") || !strcmp(cmd, "pause") || !strcmp(cmd, "resume")) {
		pthread_mutex_lock(&mu);
		int play = !strcmp(cmd, "resume") || (!strcmp(cmd, "toggle") && P.state != PLAYING);
		if (play && P.n) {
			if (P.state == STOPPED)
				jump(P.idx, 0, PLAYING);
			else
				P.state = PLAYING;
		} else if (!play && P.state == PLAYING) {
			P.state = PAUSED;
		}
		P.note[0] = 0;
		P.dirty = 1;
		pthread_cond_broadcast(&cv);
		pthread_mutex_unlock(&mu);
	} else if (!strcmp(cmd, "next") || !strcmp(cmd, "prev")) {
		pthread_mutex_lock(&mu);
		int st = P.state == STOPPED ? PLAYING : P.state;
		if (!strcmp(cmd, "next")) {
			if (P.idx + 1 < P.n)
				jump(P.idx + 1, 0, st);
		} else if (P.pos_ms > 3000 || P.idx == 0) {	/* back to the start of this one */
			jump(P.idx, 0, st);
		} else {
			jump(P.idx - 1, 0, st);
		}
		pthread_mutex_unlock(&mu);
	} else if (!strcmp(cmd, "stop")) {
		pthread_mutex_lock(&mu);
		jump(P.idx, 0, STOPPED);
		pthread_mutex_unlock(&mu);
	} else if (!strcmp(cmd, "seek") && arg) {
		pthread_mutex_lock(&mu);
		int ms = (int)(atof(arg) * 1000);
		if (ms < 0)
			ms = 0;
		if (P.n && P.state != STOPPED) {
			P.seek_ms = ms;
			P.pos_ms = ms;
			P.dirty = 1;
			pthread_cond_broadcast(&cv);
		}
		pthread_mutex_unlock(&mu);
	} else if (!strcmp(cmd, "art") && arg) {
		int id = 0, size = 0;
		char p[256];
		sscanf(arg, "%d %d", &id, &size);
		if (art_path(id, size, p, sizeof p) < 0) {
			reply(f, "ERR no art");
			return;
		}
		reply(f, "P\t%s", p);
	} else {
		reply(f, "ERR unknown command");
		return;
	}
	reply(f, "OK");
}

static void *client(void *arg)
{
	int fd = (int)(intptr_t)arg;
	FILE *in = fdopen(fd, "r"), *o = fdopen(dup(fd), "w");
	char line[512];
	while (in && o && fgets(line, sizeof line, in)) {
		line[strcspn(line, "\r\n")] = 0;
		handle(o, line);
		fflush(o);
	}
	if (in)
		fclose(in);
	if (o)
		fclose(o);
	return NULL;
}

/* save the queue and position now and then (on the card: not too often) */
static void *saver(void *arg)
{
	for (;;) {
		sleep(5);
		pthread_mutex_lock(&mu);
		time_t now = time(NULL);
		if (P.dirty || (P.state == PLAYING && now - P.saved >= 60))
			state_save();
		pthread_mutex_unlock(&mu);
	}
	return arg;
}

int main(int argc, char **argv)
{
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	pthread_t th;
	int lfd;

	for (int i = 1; i + 1 < argc; i += 2) {
		if (!strcmp(argv[i], "--db")) db_path = argv[i + 1];
		else if (!strcmp(argv[i], "--state")) state_path = argv[i + 1];
		else if (!strcmp(argv[i], "--autoplay")) autoplay_path = argv[i + 1];
		else if (!strcmp(argv[i], "--socket")) ctl_path = argv[i + 1];
		else if (!strcmp(argv[i], "--out")) out_path = argv[i + 1];
		else if (!strcmp(argv[i], "--art-dir")) art_dir = argv[i + 1];
		else {
			fprintf(stderr, "usage: %s [--db FILE] [--state FILE] [--socket PATH] [--out PATH] [--art-dir DIR]\n",
				argv[0]);
			return 2;
		}
	}
	setvbuf(stderr, NULL, _IOLBF, 0);
	signal(SIGPIPE, SIG_IGN);
	signal(SIGHUP, SIG_IGN);
	srand(time(NULL) ^ getpid());
	av_log_set_level(AV_LOG_ERROR);

	lfd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	strncpy(a.sun_path, ctl_path, sizeof a.sun_path - 1);
	unlink(ctl_path);
	if (lfd < 0 || bind(lfd, (struct sockaddr *)&a, sizeof a) < 0 || listen(lfd, 4) < 0) {
		logf_("can't listen on %s: %s", ctl_path, strerror(errno));
		return 1;
	}
	chmod(ctl_path, 0666);
	pthread_mutex_lock(&mu);
	state_load();
	pthread_mutex_unlock(&mu);
	pthread_create(&th, NULL, player, NULL);
	pthread_create(&th, NULL, saver, NULL);
	logf_("ready on %s", ctl_path);
	for (;;) {
		int c = accept4(lfd, NULL, NULL, SOCK_CLOEXEC);
		if (c < 0)
			continue;
		pthread_create(&th, NULL, client, (void *)(intptr_t)c);
		pthread_detach(th);
	}
}
