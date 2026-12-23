/*
 * facia-hfp: Bluetooth hands-free (HFP 1.7, hands-free side) for phone calls.
 *
 * With wireless Android Auto the call's control and UI go through Android Auto, but the call
 * audio goes over Bluetooth HFP: the phone opens a SCO voice link to the head unit while a
 * call is up. This daemon:
 * - registers the hands-free profile with BlueZ (org.bluez.ProfileManager1) and takes the
 *   RFCOMM link the phone (or facia-aawd's ConnectProfile) opens;
 * - runs the service-level connection: AT+BRSF, AT+CIND=?, AT+CIND?, AT+CMER, then AT+CLIP
 *   and AT+VGS/VGM; it logs the call indicators and answers nothing it doesn't know with OK
 *   (we're the HF: the phone is the AG and does the answering);
 * - listens for SCO. Voice is CVSD (8 kHz, 16-bit linear on the HCI side: voice setting
 *   0x0060; no codec negotiation is offered, so the phone never picks mSBC);
 * - sends received audio to facia-aa's mixer (unix datagram socket, [u32 rate][s16 mono...]),
 *   which owns the sound card;
 * - sends microphone audio (ALSA "mic" at 16 kHz, filtered down to 8 kHz) back, one packet per received packet,
 *   so the SCO link paces both directions.
 *
 * usage: facia-hfp [--mic DEVICE] [--out SOCKET] [--mic-gain DB]
 *   (defaults: mic, /tmp/facia-aa.phone, 0 dB on top of the codec's mic gain)
 */
#include <alsa/asoundlib.h>
#include <bluetooth/bluetooth.h>
#include <bluetooth/sco.h>
#include <dbus/dbus.h>
#include <errno.h>
#include <getopt.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#define BLUEZ "org.bluez"
#define HF_PATH "/facia/hfp"
#define HFP_HF_UUID "0000111e-0000-1000-8000-00805f9b34fb"

/* HF features: CLI presentation (bit 2), remote volume control (bit 4). Same bits in SDP. */
#define HF_FEATURES 0x0014

static const char *mic_dev = "mic", *out_path = "/tmp/facia-aa.phone";
static int mic_gain_db = 0;	/* extra gain on top of the codec's: +12 dB overdrove CVSD (harsh) */
static DBusConnection *bus;

static void logf_(const char *fmt, ...)
{
	va_list ap;
	time_t t = time(NULL);
	struct tm tm;
	localtime_r(&t, &tm);
	fprintf(stderr, "%02d:%02d:%02d facia-hfp: ", tm.tm_hour, tm.tm_min, tm.tm_sec);
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
}
#define LOG(...) logf_(__VA_ARGS__)

/* ---------- service-level connection (AT commands over RFCOMM) ---------- */

static int rf_fd = -1;
static char rf_buf[1024];
static int rf_len;
static enum { SLC_IDLE, SLC_BRSF, SLC_CIND_TEST, SLC_CIND, SLC_CMER, SLC_CLIP, SLC_UP } slc;
static char ind_names[20][24];	/* indicator order from +CIND=? */
static int ind_count;

static void at_send(const char *cmd)
{
	char b[128];
	int n = snprintf(b, sizeof(b), "%s\r", cmd);
	if (rf_fd >= 0 && write(rf_fd, b, n) != n)
		LOG("rfcomm write failed: %s", strerror(errno));
	LOG("> %s", cmd);
}

static void rf_close(const char *why)
{
	if (rf_fd >= 0) {
		close(rf_fd);
		LOG("service link closed (%s)", why);
	}
	rf_fd = -1;
	rf_len = 0;
	slc = SLC_IDLE;
}

/* +CIND: ("service",(0,1)),("call",(0,1)),... : keep the names in order */
static void parse_cind_test(const char *s)
{
	ind_count = 0;
	while ((s = strchr(s, '"')) && ind_count < 20) {
		const char *e = strchr(s + 1, '"');
		if (!e)
			break;
		int n = e - s - 1;
		if (n > 23)
			n = 23;
		memcpy(ind_names[ind_count], s + 1, n);
		ind_names[ind_count][n] = 0;
		ind_count++;
		s = strchr(e, ')');	/* skip the range */
		if (!s)
			break;
	}
}

static const char *ind_name(int i)
{
	return i >= 1 && i <= ind_count ? ind_names[i - 1] : "?";
}

static void at_line(const char *l)
{
	LOG("< %s", l);
	if (!strncmp(l, "+CIND: (", 8) || !strncmp(l, "+CIND:(", 7)) {
		parse_cind_test(l);
		return;
	}
	if (!strncmp(l, "+CIND:", 6)) {
		const char *p = l + 6;
		for (int i = 1; *p && i <= ind_count; i++) {
			LOG("indicator %s = %d", ind_name(i), atoi(p));
			p = strchr(p, ',');
			if (!p)
				break;
			p++;
		}
		return;
	}
	if (!strncmp(l, "+CIEV:", 6)) {
		int i = 0, v = 0;
		if (sscanf(l + 6, "%d,%d", &i, &v) == 2)
			LOG("indicator %s -> %d", ind_name(i), v);
		return;
	}
	if (!strcmp(l, "ERROR") && slc != SLC_UP) {
		/* the optional steps may fail; the required ones may not */
		if (slc == SLC_CLIP) {
			slc = SLC_UP;
			LOG("service link up (no caller ID)");
		} else {
			rf_close("phone refused the setup");
		}
		return;
	}
	if (strcmp(l, "OK"))
		return;	/* RING, +CLIP, +BRSF, +VGS ...: logged above */
	switch (slc) {
	case SLC_BRSF: slc = SLC_CIND_TEST; at_send("AT+CIND=?"); break;
	case SLC_CIND_TEST: slc = SLC_CIND; at_send("AT+CIND?"); break;
	case SLC_CIND: slc = SLC_CMER; at_send("AT+CMER=3,0,0,1"); break;
	case SLC_CMER: slc = SLC_CLIP; at_send("AT+CLIP=1"); break;
	case SLC_CLIP:
		slc = SLC_UP;
		LOG("service link up");
		at_send("AT+VGS=12");
		break;
	default: break;
	}
}

static void rf_read(void)
{
	int n = read(rf_fd, rf_buf + rf_len, sizeof(rf_buf) - 1 - rf_len);
	if (n <= 0) {
		rf_close(n == 0 ? "phone hung up the link" : strerror(errno));
		return;
	}
	rf_len += n;
	rf_buf[rf_len] = 0;
	char *s = rf_buf, *e;
	while ((e = strpbrk(s, "\r\n"))) {
		*e = 0;
		if (*s)
			at_line(s);
		s = e + 1;
	}
	rf_len = strlen(s);
	memmove(rf_buf, s, rf_len + 1);
	if (rf_len >= (int)sizeof(rf_buf) - 1)
		rf_len = 0;	/* garbage without line ends */
}

static void rf_start(int fd)
{
	rf_close("replaced");
	rf_fd = fd;
	slc = SLC_BRSF;
	char b[32];
	snprintf(b, sizeof(b), "AT+BRSF=%d", HF_FEATURES);
	at_send(b);
}

/* ---------- SCO audio ---------- */

static int out_fd = -1;
static struct sockaddr_un out_addr;
static volatile int sco_running;

static void to_mixer(const int16_t *s, int n)
{
	uint8_t b[4 + 2 * 512];
	uint32_t rate = 8000;
	if (n > 512)
		n = 512;
	memcpy(b, &rate, 4);
	memcpy(b + 4, s, 2 * n);
	sendto(out_fd, b, 4 + 2 * n, MSG_DONTWAIT, (struct sockaddr *)&out_addr, sizeof(out_addr));
}

/* Microphone ring buffer, filled by its own thread so a slow read never stalls SCO. */
static int16_t mic_ring[8000];
static unsigned mic_w, mic_r;
static pthread_mutex_t mic_m = PTHREAD_MUTEX_INITIALIZER;

static void *mic_thread(void *arg)
{
	(void)arg;
	snd_pcm_t *pcm = NULL;
	int err = snd_pcm_open(&pcm, mic_dev, SND_PCM_STREAM_CAPTURE, 0);
	if (err >= 0)
		err = snd_pcm_set_params(pcm, SND_PCM_FORMAT_S16_LE, SND_PCM_ACCESS_RW_INTERLEAVED, 1, 16000, 1,
					 60000);
	if (err < 0) {
		LOG("microphone %s: %s (sending silence)", mic_dev, snd_strerror(err));
		if (pcm)
			snd_pcm_close(pcm);
		return NULL;
	}
	/* Capture at 16 kHz and decimate to 8 kHz here: the codec's own 8 kHz mode sounds sharp and
	 * peaky (Tom's A/B, 2026-12-21), 16 kHz sounds clean. 31-tap windowed-sinc low-pass, 3.5 kHz. */
	enum { TAPS = 31 };
	static float h[TAPS];
	static float hist[TAPS];
	int hpos = 0, phase = 0;
	{
		float sum = 0;
		for (int i = 0; i < TAPS; i++) {
			float m = i - (TAPS - 1) / 2.0f, fc = 3500.0f / 16000.0f;
			float sinc = m == 0 ? 2 * fc : sinf(2 * (float)M_PI * fc * m) / ((float)M_PI * m);
			float win = 0.54f - 0.46f * cosf(2 * (float)M_PI * i / (TAPS - 1));	/* Hamming */
			h[i] = sinc * win;
			sum += h[i];
		}
		for (int i = 0; i < TAPS; i++)
			h[i] /= sum;
		memset(hist, 0, sizeof(hist));
	}
	int16_t b16[160], b[80];
	int skip = 2000;	/* the codec's start-up click: 250 ms (at 8 kHz) */
	/* gain in Q8; above 0.5 full scale a soft knee (tanh-like) instead of hard clipping */
	int g = (int)(256.0 * pow(10.0, mic_gain_db / 20.0));
	while (sco_running) {
		snd_pcm_sframes_t n16 = snd_pcm_readi(pcm, b16, 160);
		if (n16 < 0) {
			if (snd_pcm_recover(pcm, (int)n16, 1) < 0)
				break;
			continue;
		}
		int n = 0;
		for (int i = 0; i < n16; i++) {
			hist[hpos] = b16[i];
			hpos = (hpos + 1) % TAPS;
			if ((phase ^= 1) == 0) {
				float acc = 0;
				for (int k = 0; k < TAPS; k++)
					acc += h[k] * hist[(hpos + k) % TAPS];
				b[n++] = (int16_t)(acc > 32767 ? 32767 : acc < -32768 ? -32768 : acc);
			}
		}
		if (skip > 0) {
			skip -= n;
			continue;
		}
		for (int i = 0; i < n; i++) {
			float x = (float)b[i] * g / 256.0f / 32768.0f;
			float ax = fabsf(x);
			if (ax > 0.5f)	/* soft knee: 0.5..inf -> 0.5..1 */
				ax = 0.5f + 0.5f * tanhf((ax - 0.5f) * 2.0f);
			b[i] = (int16_t)(copysignf(ax, x) * 32767.0f);
		}
		pthread_mutex_lock(&mic_m);
		for (int i = 0; i < n; i++) {
			if (mic_w - mic_r >= sizeof(mic_ring) / 2)
				mic_r++;	/* full: drop the oldest */
			mic_ring[mic_w++ % (sizeof(mic_ring) / 2)] = b[i];
		}
		pthread_mutex_unlock(&mic_m);
	}
	snd_pcm_close(pcm);
	return NULL;
}

static void *sco_thread(void *arg)
{
	int fd = (int)(intptr_t)arg;
	struct sco_options so;
	socklen_t sl = sizeof(so);
	int mtu = 48;
	if (getsockopt(fd, SOL_SCO, SCO_OPTIONS, &so, &sl) == 0 && so.mtu > 0 && so.mtu <= 512)
		mtu = so.mtu;
	LOG("voice link up (SCO MTU %d)", mtu);

	sco_running = 1;
	mic_w = mic_r = 0;
	pthread_t mt;
	pthread_create(&mt, NULL, mic_thread, NULL);

	uint8_t in[512];
	int16_t outb[256];
	unsigned long pkts = 0, bytes = 0, underruns = 0;
	int buffering = 1;
	int16_t last = 0;
	time_t t0 = time(NULL);
	for (;;) {
		struct pollfd p = { fd, POLLIN, 0 };
		int r = poll(&p, 1, 3000);
		if (r == 0) {
			if (!pkts)
				LOG("no voice data after 3 s: is SCO routed over HCI? (Realtek config: PCM pins?)");
			continue;
		}
		int n = read(fd, in, sizeof(in));
		if (n <= 0)
			break;
		pkts++;
		bytes += n;
		to_mixer((int16_t *)in, n / 2);

		/* As much microphone audio back as we received. The mic arrives in 10 ms reads and SCO
		 * takes 7.5 ms at a time, so keep a jitter buffer: start (and restart after running dry)
		 * only once 60 ms is queued, and trim back to 120 ms if the clocks drift apart. While
		 * buffering, send the last sample held (fading) rather than hard zeros. */
		int want = n / 2;
		pthread_mutex_lock(&mic_m);
		unsigned have = mic_w - mic_r;
		if (have > 1600)
			mic_r = mic_w - 960;
		if (buffering && have >= 480)
			buffering = 0;
		for (int i = 0; i < want; i++) {
			if (!buffering && mic_w != mic_r) {
				last = mic_ring[mic_r++ % (sizeof(mic_ring) / 2)];
			} else {
				if (!buffering)
					underruns++;
				buffering = 1;
				last = last * 7 / 8;
			}
			outb[i] = last;
		}
		pthread_mutex_unlock(&mic_m);
		for (int off = 0; off < want * 2; off += mtu) {
			int len = want * 2 - off < mtu ? want * 2 - off : mtu;
			if (write(fd, (uint8_t *)outb + off, len) < 0)
				break;
		}
		if (pkts == 1 || time(NULL) - t0 >= 10) {
			LOG("voice: %lu packets, %lu bytes in, mic underruns %lu", pkts, bytes, underruns);
			t0 = time(NULL);
		}
	}
	sco_running = 0;
	pthread_join(mt, NULL);
	close(fd);
	LOG("voice link closed after %lu packets", pkts);
	return NULL;
}

static int sco_listen(void)
{
	int fd = socket(PF_BLUETOOTH, SOCK_SEQPACKET, BTPROTO_SCO);
	if (fd < 0) {
		LOG("SCO socket: %s", strerror(errno));
		return -1;
	}
	struct sockaddr_sco a;
	memset(&a, 0, sizeof(a));
	a.sco_family = AF_BLUETOOTH;
	bacpy(&a.sco_bdaddr, BDADDR_ANY);
	if (bind(fd, (struct sockaddr *)&a, sizeof(a)) < 0 || listen(fd, 1) < 0) {
		LOG("SCO listen: %s", strerror(errno));
		close(fd);
		return -1;
	}
	struct bt_voice v = { .setting = BT_VOICE_CVSD_16BIT };
	setsockopt(fd, SOL_BLUETOOTH, BT_VOICE, &v, sizeof(v));
	return fd;
}

/* ---------- D-Bus: the profile object ---------- */

static DBusMessage *call(DBusMessage *m)
{
	DBusError err;
	dbus_error_init(&err);
	DBusMessage *r = dbus_connection_send_with_reply_and_block(bus, m, 5000, &err);
	dbus_message_unref(m);
	if (!r) {
		LOG("%s", err.message);
		dbus_error_free(&err);
	}
	return r;
}

static void dict_entry(DBusMessageIter *dict, const char *key, int type, const void *val)
{
	DBusMessageIter e, v;
	char sig[2] = { (char)type, 0 };
	dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, NULL, &e);
	dbus_message_iter_append_basic(&e, DBUS_TYPE_STRING, &key);
	dbus_message_iter_open_container(&e, DBUS_TYPE_VARIANT, sig, &v);
	dbus_message_iter_append_basic(&v, type, val);
	dbus_message_iter_close_container(&e, &v);
	dbus_message_iter_close_container(dict, &e);
}

static int register_profile(void)
{
	DBusMessage *m = dbus_message_new_method_call(BLUEZ, "/org/bluez", "org.bluez.ProfileManager1", "RegisterProfile");
	const char *path = HF_PATH, *uuid = HFP_HF_UUID, *name = "Hands-Free";
	uint16_t features = HF_FEATURES, version = 0x0107;
	DBusMessageIter it, dict;
	dbus_message_iter_init_append(m, &it);
	dbus_message_iter_append_basic(&it, DBUS_TYPE_OBJECT_PATH, &path);
	dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &uuid);
	dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "{sv}", &dict);
	dict_entry(&dict, "Name", DBUS_TYPE_STRING, &name);
	dict_entry(&dict, "Features", DBUS_TYPE_UINT16, &features);
	dict_entry(&dict, "Version", DBUS_TYPE_UINT16, &version);
	dbus_message_iter_close_container(&it, &dict);
	DBusMessage *r = call(m);
	if (!r)
		return -1;
	dbus_message_unref(r);
	LOG("hands-free profile registered");
	return 0;
}

static DBusHandlerResult reply_empty(DBusMessage *msg)
{
	DBusMessage *r = dbus_message_new_method_return(msg);
	dbus_connection_send(bus, r, NULL);
	dbus_message_unref(r);
	return DBUS_HANDLER_RESULT_HANDLED;
}

static DBusHandlerResult profile_handler(DBusConnection *c, DBusMessage *msg, void *data)
{
	(void)c, (void)data;
	const char *member = dbus_message_get_member(msg);
	if (!dbus_message_has_interface(msg, "org.bluez.Profile1"))
		return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
	if (!strcmp(member, "NewConnection")) {
		const char *dev = "?";
		int fd = -1;
		DBusMessageIter it;
		dbus_message_iter_init(msg, &it);
		dbus_message_iter_get_basic(&it, &dev);
		dbus_message_iter_next(&it);
		dbus_message_iter_get_basic(&it, &fd);
		LOG("hands-free connection from %s", dev);
		reply_empty(msg);
		rf_start(fd);
		return DBUS_HANDLER_RESULT_HANDLED;
	}
	if (!strcmp(member, "RequestDisconnection")) {
		rf_close("phone disconnected");
		return reply_empty(msg);
	}
	if (!strcmp(member, "Release"))
		return reply_empty(msg);
	return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
}

int main(int argc, char **argv)
{
	static const struct option opts[] = { { "mic", 1, 0, 'm' }, { "out", 1, 0, 'o' },
		{ "mic-gain", 1, 0, 'g' }, { 0, 0, 0, 0 } };
	int o;
	while ((o = getopt_long(argc, argv, "", opts, NULL)) != -1) {
		switch (o) {
		case 'm': mic_dev = optarg; break;
		case 'g': mic_gain_db = atoi(optarg); break;
		case 'o': out_path = optarg; break;
		default:
			fprintf(stderr, "usage: facia-hfp [--mic DEVICE] [--out SOCKET] [--mic-gain DB]\n");
			return 2;
		}
	}
	setvbuf(stderr, NULL, _IOLBF, 0);

	out_fd = socket(AF_UNIX, SOCK_DGRAM, 0);
	memset(&out_addr, 0, sizeof(out_addr));
	out_addr.sun_family = AF_UNIX;
	snprintf(out_addr.sun_path, sizeof(out_addr.sun_path), "%s", out_path);

	DBusError err;
	dbus_error_init(&err);
	bus = dbus_bus_get(DBUS_BUS_SYSTEM, &err);
	if (!bus) {
		LOG("system bus: %s", err.message);
		return 1;
	}
	static const DBusObjectPathVTable vt = { .message_function = profile_handler };
	dbus_connection_register_object_path(bus, HF_PATH, &vt, NULL);
	if (register_profile() < 0)
		return 1;
	int sco = sco_listen();
	if (sco < 0)
		return 1;
	LOG("waiting for the phone");

	for (;;) {
		dbus_connection_read_write_dispatch(bus, 0);
		struct pollfd p[3];
		int np = 0, dfd = -1;
		dbus_connection_get_unix_fd(bus, &dfd);
		p[np++] = (struct pollfd){ dfd, POLLIN, 0 };
		p[np++] = (struct pollfd){ sco, POLLIN, 0 };
		if (rf_fd >= 0)
			p[np++] = (struct pollfd){ rf_fd, POLLIN, 0 };
		if (poll(p, np, 1000) < 0 && errno != EINTR)
			break;
		if (p[1].revents & POLLIN) {
			int s = accept(sco, NULL, NULL);
			if (s >= 0) {
				if (sco_running) {
					LOG("second voice link refused");
					close(s);
				} else {
					pthread_t t;
					pthread_create(&t, NULL, sco_thread, (void *)(intptr_t)s);
					pthread_detach(t);
				}
			}
		}
		if (np == 3 && (p[2].revents & (POLLIN | POLLHUP | POLLERR)))
			rf_read();
	}
	return 0;
}
