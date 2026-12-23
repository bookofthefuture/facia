/*
 * facia-aawd: the Bluetooth side of wireless Android Auto, over BlueZ's D-Bus API.
 *
 * - Sets the adapter up: powered, alias (default "Facia"), pairable, and discoverable
 *   while pairing is allowed.
 * - Registers a pairing agent that accepts without input (NoInputNoOutput). It only accepts
 *   new pairings while discoverable; already-paired phones are always accepted.
 * - Registers two RFCOMM profiles:
 *     Android Auto wireless 4de17a00-52cb-11e6-bdf4-0800200c9a66 (server, channel 8)
 *     HSP headset            00001108-...  (so the phone has a profile to connect to)
 *   With --hfp, facia-hfp registers the hands-free profile instead, and no headset profile here.
 * - Periodically asks paired phones to connect (HSP AG, or HFP AG with --hfp), which prompts
 *   Android Auto on the phone to open the wireless profile.
 * - On the wireless profile's connection, runs the handshake: send WifiStartRequest(ip, port),
 *   answer WifiInfoRequest with WifiInfoResponse(ssid, key, bssid, WPA2, dynamic), then read
 *   the phone's two status messages. The phone then joins the Wi-Fi and connects to ip:port.
 *
 * Messages: [u16 payload length][u16 id] big-endian, then a protobuf (encoded by hand here).
 * The protocol facts come from WirelessAndroidAutoDongle (MIT); this is a separate
 * implementation.
 *
 * usage: facia-aawd --ssid S --key K --bssid AA:BB:.. --ip A.B.C.D [--port 5288]
 *                [--name Facia] [--pair-seconds 0|N]   (0: always pairable)
 */
#include <arpa/inet.h>
#include <dbus/dbus.h>
#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <poll.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define BLUEZ "org.bluez"
#define ADAPTER "/org/bluez/hci0"
#define AGENT_PATH "/facia/agent"
#define AAW_PATH "/facia/aawireless"
#define HSP_PATH "/facia/hsp"
#define AAW_UUID "4de17a00-52cb-11e6-bdf4-0800200c9a66"
#define HSP_HS_UUID "00001108-0000-1000-8000-00805f9b34fb"
#define HSP_AG_UUID "00001112-0000-1000-8000-00805f9b34fb"
#define HFP_AG_UUID "0000111f-0000-1000-8000-00805f9b34fb"

enum { WifiStartRequest = 1, WifiInfoRequest = 2, WifiInfoResponse = 3, WifiVersionRequest = 4,
       WifiVersionResponse = 5, WifiConnectStatus = 6, WifiStartResponse = 7 };

static struct {
	const char *ssid, *key, *bssid, *ip, *name;
	int port, pair_seconds, hfp;
} cfg = { NULL, NULL, NULL, NULL, "Facia", 5288, 0, 0 };

static DBusConnection *bus;
static int hsp_fd = -1;          /* keep the headset link open */
static time_t pair_until;        /* 0: pairing always allowed */
static time_t session_until;     /* skip reconnect attempts while a session is recent */

static void logf_(const char *fmt, ...)
{
	va_list ap;
	time_t t = time(NULL);
	struct tm tm;
	localtime_r(&t, &tm);
	fprintf(stderr, "%02d:%02d:%02d facia-aawd: ", tm.tm_hour, tm.tm_min, tm.tm_sec);
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
}
#define LOG(...) logf_(__VA_ARGS__)

static int pairing_open(void)
{
	return cfg.pair_seconds == 0 || time(NULL) < pair_until;
}

/* ---------- protobuf (hand-encoded) ---------- */

static int pb_varint(uint8_t *p, uint32_t v)
{
	int n = 0;
	do {
		p[n] = v & 0x7f;
		v >>= 7;
		if (v)
			p[n] |= 0x80;
		n++;
	} while (v);
	return n;
}

static int pb_string(uint8_t *p, int field, const char *s)
{
	int n = 0, l = strlen(s);
	p[n++] = (field << 3) | 2;
	n += pb_varint(p + n, l);
	memcpy(p + n, s, l);
	return n + l;
}

static int pb_int(uint8_t *p, int field, uint32_t v)
{
	p[0] = field << 3;
	return 1 + pb_varint(p + 1, v);
}

/* ---------- handshake ---------- */

static int write_all(int fd, const uint8_t *b, int n)
{
	while (n > 0) {
		int w = write(fd, b, n);
		if (w < 0 && errno == EINTR)
			continue;
		if (w <= 0)
			return -1;
		b += w;
		n -= w;
	}
	return 0;
}

static int read_full(int fd, uint8_t *b, int n, int timeout_ms)
{
	while (n > 0) {
		struct pollfd p = { fd, POLLIN, 0 };
		if (poll(&p, 1, timeout_ms) <= 0)
			return -1;
		int r = read(fd, b, n);
		if (r < 0 && errno == EINTR)
			continue;
		if (r <= 0)
			return -1;
		b += r;
		n -= r;
	}
	return 0;
}

static int send_msg(int fd, int id, const uint8_t *pl, int len)
{
	uint8_t b[512];
	if (len > (int)sizeof(b) - 4)
		return -1;
	b[0] = len >> 8, b[1] = len, b[2] = id >> 8, b[3] = id;
	memcpy(b + 4, pl, len);
	return write_all(fd, b, len + 4);
}

static int read_msg(int fd, int timeout_ms)
{
	uint8_t h[4], pl[1024];
	if (read_full(fd, h, 4, timeout_ms) < 0)
		return -1;
	int len = h[0] << 8 | h[1], id = h[2] << 8 | h[3];
	if (len > (int)sizeof(pl) || read_full(fd, pl, len, timeout_ms) < 0)
		return -1;
	char hex[64] = "";
	for (int i = 0; i < len && i < 24; i++)
		sprintf(hex + 2 * i, "%02x", pl[i]);
	LOG("phone -> message %d, %d bytes %s", id, len, hex);
	return id;
}

static void handshake(int fd)
{
	int fl = fcntl(fd, F_GETFL);
	fcntl(fd, F_SETFL, fl & ~O_NONBLOCK);

	uint8_t pl[400];
	int n = pb_string(pl, 1, cfg.ip);
	n += pb_int(pl + n, 2, cfg.port);
	if (send_msg(fd, WifiStartRequest, pl, n) < 0) {
		LOG("send WifiStartRequest failed: %s", strerror(errno));
		return;
	}
	LOG("sent WifiStartRequest (%s:%d)", cfg.ip, cfg.port);

	int id = read_msg(fd, 10000);
	if (id != WifiInfoRequest) {
		LOG("expected WifiInfoRequest, got %d; giving up", id);
		return;
	}
	n = pb_string(pl, 1, cfg.ssid);
	n += pb_string(pl + n, 2, cfg.key);
	n += pb_string(pl + n, 3, cfg.bssid);
	n += pb_int(pl + n, 4, 8);   /* WPA2_PERSONAL */
	n += pb_int(pl + n, 5, 1);   /* DYNAMIC */
	if (send_msg(fd, WifiInfoResponse, pl, n) < 0) {
		LOG("send WifiInfoResponse failed: %s", strerror(errno));
		return;
	}
	LOG("sent WifiInfoResponse (ssid %s, bssid %s)", cfg.ssid, cfg.bssid);

	/* WifiStartResponse and WifiConnectStatus */
	for (int i = 0; i < 2; i++)
		if (read_msg(fd, 20000) < 0)
			break;
	session_until = time(NULL) + 60;
	LOG("handshake done; the phone should now join %s and connect to %s:%d", cfg.ssid, cfg.ip, cfg.port);
}

/* ---------- D-Bus helpers ---------- */

static void append_variant(DBusMessageIter *it, int type, const void *v)
{
	char sig[2] = { (char)type, 0 };
	DBusMessageIter var;
	dbus_message_iter_open_container(it, DBUS_TYPE_VARIANT, sig, &var);
	dbus_message_iter_append_basic(&var, type, v);
	dbus_message_iter_close_container(it, &var);
}

static void dict_entry(DBusMessageIter *dict, const char *key, int type, const void *v)
{
	DBusMessageIter e;
	dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, NULL, &e);
	dbus_message_iter_append_basic(&e, DBUS_TYPE_STRING, &key);
	append_variant(&e, type, v);
	dbus_message_iter_close_container(dict, &e);
}

static DBusMessage *call(DBusMessage *m)
{
	DBusError err;
	dbus_error_init(&err);
	DBusMessage *r = dbus_connection_send_with_reply_and_block(bus, m, 10000, &err);
	if (!r) {
		LOG("%s.%s: %s", dbus_message_get_interface(m), dbus_message_get_member(m), err.message);
		dbus_error_free(&err);
	}
	dbus_message_unref(m);
	return r;
}

static int set_adapter(const char *prop, int type, const void *v)
{
	const char *iface = "org.bluez.Adapter1";
	DBusMessage *m = dbus_message_new_method_call(BLUEZ, ADAPTER, "org.freedesktop.DBus.Properties", "Set");
	DBusMessageIter it;
	dbus_message_iter_init_append(m, &it);
	dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &iface);
	dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &prop);
	append_variant(&it, type, v);
	DBusMessage *r = call(m);
	if (r)
		dbus_message_unref(r);
	return r ? 0 : -1;
}

static void register_profile(const char *path, const char *uuid, const char *name, int server, uint16_t channel)
{
	DBusMessage *m = dbus_message_new_method_call(BLUEZ, "/org/bluez", "org.bluez.ProfileManager1", "RegisterProfile");
	DBusMessageIter it, dict;
	dbus_message_iter_init_append(m, &it);
	dbus_message_iter_append_basic(&it, DBUS_TYPE_OBJECT_PATH, &path);
	dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &uuid);
	dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "{sv}", &dict);
	dict_entry(&dict, "Name", DBUS_TYPE_STRING, &name);
	if (server) {
		const char *role = "server";
		dbus_bool_t yes = TRUE;
		dict_entry(&dict, "Role", DBUS_TYPE_STRING, &role);
		dict_entry(&dict, "Channel", DBUS_TYPE_UINT16, &channel);
		dict_entry(&dict, "RequireAuthentication", DBUS_TYPE_BOOLEAN, &yes);
	}
	dbus_message_iter_close_container(&it, &dict);
	DBusMessage *r = call(m);
	if (r) {
		LOG("profile %s registered (%s)", name, uuid);
		dbus_message_unref(r);
	}
}

static void register_agent(void)
{
	const char *path = AGENT_PATH, *cap = "NoInputNoOutput";
	DBusMessage *m = dbus_message_new_method_call(BLUEZ, "/org/bluez", "org.bluez.AgentManager1", "RegisterAgent");
	dbus_message_append_args(m, DBUS_TYPE_OBJECT_PATH, &path, DBUS_TYPE_STRING, &cap, DBUS_TYPE_INVALID);
	DBusMessage *r = call(m);
	if (r)
		dbus_message_unref(r);
	m = dbus_message_new_method_call(BLUEZ, "/org/bluez", "org.bluez.AgentManager1", "RequestDefaultAgent");
	dbus_message_append_args(m, DBUS_TYPE_OBJECT_PATH, &path, DBUS_TYPE_INVALID);
	r = call(m);
	if (r) {
		LOG("pairing agent registered (NoInputNoOutput)");
		dbus_message_unref(r);
	}
}

static int device_paired(const char *dev)
{
	const char *iface = "org.bluez.Device1", *prop = "Paired";
	DBusMessage *m = dbus_message_new_method_call(BLUEZ, dev, "org.freedesktop.DBus.Properties", "Get");
	dbus_message_append_args(m, DBUS_TYPE_STRING, &iface, DBUS_TYPE_STRING, &prop, DBUS_TYPE_INVALID);
	DBusMessage *r = call(m);
	dbus_bool_t v = FALSE;
	if (r) {
		DBusMessageIter it, var;
		if (dbus_message_iter_init(r, &it) && dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_VARIANT) {
			dbus_message_iter_recurse(&it, &var);
			if (dbus_message_iter_get_arg_type(&var) == DBUS_TYPE_BOOLEAN)
				dbus_message_iter_get_basic(&var, &v);
		}
		dbus_message_unref(r);
	}
	return v;
}

/* Ask every paired device to connect its headset AG side (async: the reply may only come
 * after our own profile handler has run). */
static void connect_paired(void)
{
	DBusMessage *m = dbus_message_new_method_call(BLUEZ, "/", "org.freedesktop.DBus.ObjectManager", "GetManagedObjects");
	DBusMessage *r = call(m);
	if (!r)
		return;
	DBusMessageIter it, objs;
	dbus_message_iter_init(r, &it);
	dbus_message_iter_recurse(&it, &objs);
	while (dbus_message_iter_get_arg_type(&objs) == DBUS_TYPE_DICT_ENTRY) {
		DBusMessageIter e, ifaces;
		const char *path;
		dbus_message_iter_recurse(&objs, &e);
		dbus_message_iter_get_basic(&e, &path);
		dbus_message_iter_next(&e);
		dbus_message_iter_recurse(&e, &ifaces);
		int is_dev = 0;
		while (dbus_message_iter_get_arg_type(&ifaces) == DBUS_TYPE_DICT_ENTRY) {
			DBusMessageIter ie;
			const char *name;
			dbus_message_iter_recurse(&ifaces, &ie);
			dbus_message_iter_get_basic(&ie, &name);
			if (!strcmp(name, "org.bluez.Device1"))
				is_dev = 1;
			dbus_message_iter_next(&ifaces);
		}
		if (is_dev && device_paired(path)) {
			const char *uuid = cfg.hfp ? HFP_AG_UUID : HSP_AG_UUID;
			DBusMessage *c = dbus_message_new_method_call(BLUEZ, path, "org.bluez.Device1", "ConnectProfile");
			dbus_message_append_args(c, DBUS_TYPE_STRING, &uuid, DBUS_TYPE_INVALID);
			dbus_connection_send(bus, c, NULL);
			dbus_message_unref(c);
			LOG("asked %s to connect", path);
		}
		dbus_message_iter_next(&objs);
	}
	dbus_message_unref(r);
}

/* ---------- exported objects ---------- */

static DBusHandlerResult reply_empty(DBusMessage *msg)
{
	DBusMessage *r = dbus_message_new_method_return(msg);
	dbus_connection_send(bus, r, NULL);
	dbus_message_unref(r);
	return DBUS_HANDLER_RESULT_HANDLED;
}

static DBusHandlerResult reply_error(DBusMessage *msg, const char *name, const char *text)
{
	DBusMessage *r = dbus_message_new_error(msg, name, text);
	dbus_connection_send(bus, r, NULL);
	dbus_message_unref(r);
	return DBUS_HANDLER_RESULT_HANDLED;
}

static DBusHandlerResult agent_handler(DBusConnection *c, DBusMessage *msg, void *data)
{
	(void)c, (void)data;
	const char *member = dbus_message_get_member(msg);
	const char *dev = NULL;
	if (!dbus_message_has_interface(msg, "org.bluez.Agent1"))
		return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
	DBusMessageIter it;
	if (dbus_message_iter_init(msg, &it) && dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_OBJECT_PATH)
		dbus_message_iter_get_basic(&it, &dev);

	if (!strcmp(member, "RequestConfirmation") || !strcmp(member, "RequestAuthorization")) {
		if (!pairing_open()) {
			LOG("agent: %s from %s refused (pairing closed)", member, dev ? dev : "?");
			return reply_error(msg, "org.bluez.Error.Rejected", "pairing closed");
		}
		LOG("agent: %s from %s accepted", member, dev ? dev : "?");
		return reply_empty(msg);
	}
	if (!strcmp(member, "AuthorizeService")) {
		if (dev && (device_paired(dev) || pairing_open()))
			return reply_empty(msg);
		return reply_error(msg, "org.bluez.Error.Rejected", "not paired");
	}
	if (!strcmp(member, "Release") || !strcmp(member, "Cancel") || !strcmp(member, "DisplayPasskey") ||
	    !strcmp(member, "DisplayPinCode"))
		return reply_empty(msg);
	/* RequestPinCode / RequestPasskey: legacy pairing needs input we don't have. */
	return reply_error(msg, "org.bluez.Error.Rejected", "no input");
}

static DBusHandlerResult profile_handler(DBusConnection *c, DBusMessage *msg, void *data)
{
	(void)c;
	int is_aaw = data != NULL;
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
		LOG("%s connection from %s (fd %d)", is_aaw ? "Android Auto wireless" : "headset", dev, fd);
		reply_empty(msg);
		dbus_connection_flush(bus);
		if (is_aaw) {
			handshake(fd);
			close(fd);
		} else {
			if (hsp_fd >= 0)
				close(hsp_fd);
			hsp_fd = fd;
		}
		return DBUS_HANDLER_RESULT_HANDLED;
	}
	if (!strcmp(member, "RequestDisconnection")) {
		if (!is_aaw && hsp_fd >= 0) {
			close(hsp_fd);
			hsp_fd = -1;
		}
		LOG("%s disconnected", is_aaw ? "Android Auto wireless" : "headset");
		return reply_empty(msg);
	}
	if (!strcmp(member, "Release"))
		return reply_empty(msg);
	return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
}

static void usage(void)
{
	fprintf(stderr, "usage: facia-aawd --ssid S --key K --bssid AA:BB:CC:DD:EE:FF --ip A.B.C.D "
			"[--port 5288] [--name Facia] [--pair-seconds N] [--hfp]\n");
	exit(2);
}

int main(int argc, char **argv)
{
	static const struct option opts[] = {
		{ "ssid", 1, 0, 's' }, { "key", 1, 0, 'k' }, { "bssid", 1, 0, 'b' }, { "ip", 1, 0, 'i' },
		{ "port", 1, 0, 'p' }, { "name", 1, 0, 'n' }, { "pair-seconds", 1, 0, 'P' },
		{ "hfp", 0, 0, 'H' }, { 0, 0, 0, 0 }
	};
	int o;
	while ((o = getopt_long(argc, argv, "", opts, NULL)) != -1) {
		switch (o) {
		case 's': cfg.ssid = optarg; break;
		case 'k': cfg.key = optarg; break;
		case 'b': cfg.bssid = optarg; break;
		case 'i': cfg.ip = optarg; break;
		case 'p': cfg.port = atoi(optarg); break;
		case 'n': cfg.name = optarg; break;
		case 'P': cfg.pair_seconds = atoi(optarg); break;
		case 'H': cfg.hfp = 1; break;
		default: usage();
		}
	}
	if (!cfg.ssid || !cfg.key || !cfg.bssid || !cfg.ip)
		usage();
	setvbuf(stderr, NULL, _IOLBF, 0);

	DBusError err;
	dbus_error_init(&err);
	bus = dbus_bus_get(DBUS_BUS_SYSTEM, &err);
	if (!bus) {
		LOG("system bus: %s", err.message);
		return 1;
	}

	static const DBusObjectPathVTable agent_vt = { .message_function = agent_handler };
	static const DBusObjectPathVTable prof_vt = { .message_function = profile_handler };
	dbus_connection_register_object_path(bus, AGENT_PATH, &agent_vt, NULL);
	dbus_connection_register_object_path(bus, AAW_PATH, &prof_vt, (void *)1);
	dbus_connection_register_object_path(bus, HSP_PATH, &prof_vt, NULL);

	dbus_bool_t yes = TRUE;
	uint32_t zero = 0;
	set_adapter("Powered", DBUS_TYPE_BOOLEAN, &yes);
	set_adapter("Alias", DBUS_TYPE_STRING, &cfg.name);
	set_adapter("Pairable", DBUS_TYPE_BOOLEAN, &yes);
	set_adapter("PairableTimeout", DBUS_TYPE_UINT32, &zero);
	set_adapter("DiscoverableTimeout", DBUS_TYPE_UINT32, &zero);
	if (cfg.pair_seconds)
		pair_until = time(NULL) + cfg.pair_seconds;
	set_adapter("Discoverable", DBUS_TYPE_BOOLEAN, &yes);
	LOG("adapter \"%s\" up, discoverable %s", cfg.name,
	    cfg.pair_seconds ? "for a while" : "(pairing always open)");

	register_agent();
	register_profile(AAW_PATH, AAW_UUID, "AA Wireless", 1, 8);
	if (!cfg.hfp)
		register_profile(HSP_PATH, HSP_HS_UUID, "HSP HS", 0, 0);

	time_t next_connect = 0, discoverable_on = 1;
	while (dbus_connection_read_write_dispatch(bus, 1000)) {
		time_t now = time(NULL);
		if (cfg.pair_seconds && discoverable_on && now >= pair_until) {
			dbus_bool_t no = FALSE;
			set_adapter("Discoverable", DBUS_TYPE_BOOLEAN, &no);
			discoverable_on = 0;
			LOG("pairing window closed");
		}
		if (now >= next_connect && now >= session_until) {
			connect_paired();
			next_connect = now + 20;
		}
	}
	return 0;
}
