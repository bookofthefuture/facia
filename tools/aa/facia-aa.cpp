// facia-aa: a lean wireless Android Auto head unit for Facia displays, on aasdk.
//
// The phone arrives over Wi-Fi after facia-aawd's Bluetooth handshake and connects to TCP
// port 5288. One session at a time:
//   video     H.264 1280x720 (margins trimmed to the screen's shape) -> Cedar hardware
//             decoder -> display-engine video layer, scaled to the 1024x600 panel
//   audio     media (48 kHz stereo), guidance and system (16 kHz mono) -> ALSA
//   touch     GT911 multi-touch (evdev) -> touch reports
//   sensors   driving status (unrestricted), night mode (/tmp/facia-night exists), location from
//             the unit's GPS (facia-gps's /tmp/facia-gps.state) when a receiver is there
//   bluetooth our adapter address, so the phone knows which car it's talking to
//
// Leaving Android Auto (its "exit" / car icon) asks for native video focus: the video
// layer hides and facia-dash shows. SIGUSR1 brings Android Auto back; SIGUSR2 leaves it.
//
// The TLS head-unit credential is not part of this program or aasdk's build: aasdk reads
// it from $AASDK_CREDENTIAL (default /mnt/sd/aa/head_unit.pem) when a session starts.

#include <alsa/asoundlib.h>
#include <fcntl.h>
#include <linux/input.h>
#include <signal.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <fstream>
#include <cmath>
#include <sys/stat.h>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <boost/asio.hpp>

#include <aasdk/Channel/Bluetooth/BluetoothService.hpp>
#include <aasdk/Channel/Control/ControlServiceChannel.hpp>
#include <aasdk/Channel/InputSource/InputSourceService.hpp>
#include <aasdk/Channel/MediaSink/Audio/Channel/GuidanceAudioChannel.hpp>
#include <aasdk/Channel/MediaSink/Audio/Channel/MediaAudioChannel.hpp>
#include <aasdk/Channel/MediaSink/Audio/Channel/SystemAudioChannel.hpp>
#include <aasdk/Channel/MediaSink/Audio/Channel/TelephonyAudioChannel.hpp>
#include <aasdk/Channel/MediaSource/Audio/MicrophoneAudioChannel.hpp>
#include <aasdk/Channel/MediaSink/Video/Channel/VideoChannel.hpp>
#include <aasdk/Channel/SensorSource/SensorSourceService.hpp>
#include <aasdk/Error/Error.hpp>
#include <aasdk/Messenger/Cryptor.hpp>
#include <aasdk/Messenger/MessageInStream.hpp>
#include <aasdk/Messenger/MessageOutStream.hpp>
#include <aasdk/Messenger/Messenger.hpp>
#include <aasdk/TCP/TCPEndpoint.hpp>
#include <aasdk/TCP/TCPWrapper.hpp>
#include <aasdk/Transport/SSLWrapper.hpp>
#include <aasdk/Transport/TCPTransport.hpp>
#include <aap_protobuf/service/control/message/ServiceDiscoveryResponse.pb.h>
#include <aap_protobuf/service/sensorsource/message/DrivingStatus.pb.h>

#include "cedar_video.h"

namespace aap = aap_protobuf;
namespace ctl = aap_protobuf::service::control::message;
namespace media = aap_protobuf::service::media;
using aasdk::channel::SendPromise;
using Strand = boost::asio::io_service::strand;

// ---------------------------------------------------------------------------------------
// Settings

struct Settings {
	int port = 5288;
	std::string btAddress;		// our adapter, e.g. 00:11:22:33:44:55
	std::string touchDevice = "/dev/input/event0";
	std::string alsaDevice = "default";
	std::string micDevice = "mic";	// asound.conf: the codec's capture, mono
	std::string phoneSocket = "/tmp/facia-aa.phone";	// facia-hfp's call audio
	std::string musicSocket = "/tmp/facia-aa.music";	// facia-music's playback (local library)
	std::string name = "Facia";
	// how the phone names the car (facia-up fills these from the brand pack and car.conf)
	std::string make = "Facia", model = "Car", vehicleId = "facia-car", huMake = "Facia", huModel = "Facia";
	bool rightHandDrive = false;
	// The panel is 1024x600. Android Auto draws 1280x720; asking for 52 px of width margin
	// leaves a 1228x720 picture, the panel's shape, which the display engine scales down.
	int screenW = 1024, screenH = 600;
	int codecW = 1280, codecH = 720;
	int marginW = 52, marginH = 0;
	int density = 160;
	// A strip this many pixels tall along the bottom of the panel is left to facia-dash (now
	// playing, car status): Android Auto gets the rest, asked for in that shape.
	int strip = 0;
	int visH() const { return screenH - strip; }
	bool fps60 = false;
};
static Settings S;

static void logf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void logf(const char *fmt, ...)
{
	char ts[16];
	time_t t = time(nullptr);
	strftime(ts, sizeof ts, "%H:%M:%S", localtime(&t));
	fprintf(stderr, "%s facia-aa: ", ts);
	va_list ap;
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
}

static int64_t nowMicros()
{
	return std::chrono::duration_cast<std::chrono::microseconds>(
		std::chrono::steady_clock::now().time_since_epoch()).count();
}

template <typename T>
static SendPromise::Pointer promiseOn(Strand &strand, std::shared_ptr<T> self)
{
	auto p = SendPromise::defer(strand);
	p->then([]() {}, [self](const aasdk::error::Error &e) { self->onChannelError(e); });
	return p;
}

class Session;
static std::weak_ptr<Session> g_session;	// the live session, for the music input

// ---------------------------------------------------------------------------------------
// Audio: Android Auto sends up to four PCM streams at once (media 48 kHz stereo; guidance,
// system and telephony 16 kHz mono). The kernel has no SysV IPC, so ALSA's dmix can't mix
// them: we do, into one 48 kHz stereo output, lowering media while a voice stream plays.

class Mixer {
public:
	static constexpr unsigned kRate = 48000;
	static constexpr size_t kPeriod = 960;		// 20 ms
	static constexpr size_t kMaxQueued = kRate / 2;	// frames per stream: 0.5 s

	struct Stream {
		const char *name;
		unsigned rate, channels;
		bool voice;				// ducks media while it plays
		std::deque<int16_t> q;			// 48 kHz stereo, interleaved
		int16_t prev = 0;			// last mono sample, for upsampling
		bool active = false;
	};

	static Mixer &get()
	{
		static Mixer m;
		return m;
	}

	Stream *add(const char *name, unsigned rate, unsigned channels, bool voice)
	{
		std::lock_guard<std::mutex> l(m_);
		streams_.push_back(std::make_unique<Stream>());
		Stream *st = streams_.back().get();
		st->name = name;
		st->rate = rate;
		st->channels = channels;
		st->voice = voice;
		return st;
	}
	void remove(Stream *st)
	{
		std::lock_guard<std::mutex> l(m_);
		for (auto it = streams_.begin(); it != streams_.end(); ++it)
			if (it->get() == st) {
				streams_.erase(it);
				break;
			}
	}
	// Called when a call's audio starts (AA telephony or facia-hfp): local music pauses for it.
	std::function<void()> onCall;

	void setActive(Stream *st, bool on)
	{
		if (on && onCall && (strcmp(st->name, "phone") == 0 || strcmp(st->name, "telephony") == 0))
			onCall();
		{
			std::lock_guard<std::mutex> l(m_);
			st->active = on;
			if (!on)
				st->q.clear();
			if (on && !running_) {
				running_ = true;
				if (thread_.joinable())
					thread_.join();
				thread_ = std::thread(&Mixer::run, this);
			}
		}
		cv_.notify_all();
	}
	void write(Stream *st, const uint8_t *data, size_t len)
	{
		const int16_t *in = reinterpret_cast<const int16_t *>(data);
		size_t n = len / 2;
		std::lock_guard<std::mutex> l(m_);
		if (!st->active)
			return;
		if (st->rate == kRate && st->channels == 2) {
			st->q.insert(st->q.end(), in, in + n);
		} else if (st->channels == 1 && kRate % st->rate == 0) {
			// mono at 16 kHz (or any divisor): linear interpolation up to 48 kHz stereo
			unsigned k = kRate / st->rate;
			for (size_t i = 0; i < n; i++) {
				int16_t s = in[i];
				for (unsigned j = 1; j <= k; j++) {
					int16_t v = (int16_t)(st->prev + (int)(s - st->prev) * (int)j / (int)k);
					st->q.push_back(v);
					st->q.push_back(v);
				}
				st->prev = s;
			}
		}
		while (st->q.size() > kMaxQueued * 2)	// too far behind: drop the oldest
			st->q.pop_front();
		cv_.notify_all();
	}

	size_t queued(Stream *st)
	{
		std::lock_guard<std::mutex> l(m_);
		return st->q.size() / 2;
	}

private:
	void run()
	{
		snd_pcm_t *pcm = nullptr;
		int err = snd_pcm_open(&pcm, S.alsaDevice.c_str(), SND_PCM_STREAM_PLAYBACK, 0);
		if (err >= 0)
			err = snd_pcm_set_params(pcm, SND_PCM_FORMAT_S16_LE, SND_PCM_ACCESS_RW_INTERLEAVED,
						 2, kRate, 1, 80000);
		if (err < 0) {
			logf("audio: %s: %s", S.alsaDevice.c_str(), snd_strerror(err));
			if (pcm)
				snd_pcm_close(pcm);
			std::lock_guard<std::mutex> l(m_);
			running_ = false;
			return;
		}
		logf("audio: mixing to %s at %u Hz stereo", S.alsaDevice.c_str(), kRate);
		std::vector<int32_t> acc(kPeriod * 2);
		std::vector<int16_t> out(kPeriod * 2);
		for (;;) {
			{
				std::unique_lock<std::mutex> l(m_);
				bool any = false;
				for (auto &st : streams_)
					any |= st->active;
				if (!any) {
					running_ = false;
					break;
				}
				std::fill(acc.begin(), acc.end(), 0);
				bool voice = false, call = false;
				for (auto &st : streams_) {
					if (st->voice && !st->q.empty())
						voice = true;
					if (st->active && (strcmp(st->name, "phone") == 0 ||
							   (strcmp(st->name, "telephony") == 0 && !st->q.empty())))
						call = true;
				}
				for (auto &st : streams_) {
					size_t take = std::min(st->q.size(), acc.size());
					// media at 40% under a voice prompt, silent during a call (the phone
					// normally pauses it itself; this covers apps that don't)
					int gain = st->voice ? 10 : call ? 0 : voice ? 4 : 10;
					for (size_t i = 0; i < take; i++)
						acc[i] += st->q[i] * gain / 10;
					st->q.erase(st->q.begin(), st->q.begin() + take);
				}
			}
			for (size_t i = 0; i < acc.size(); i++)
				out[i] = (int16_t)std::max(-32768, std::min(32767, acc[i]));
			// silence when nothing is queued keeps the card running (no pops on resume)
			const int16_t *p = out.data();
			snd_pcm_uframes_t frames = kPeriod;
			while (frames > 0) {
				snd_pcm_sframes_t w = snd_pcm_writei(pcm, p, frames);
				if (w < 0) {
					if (snd_pcm_recover(pcm, (int)w, 1) < 0)
						break;
					continue;
				}
				p += w * 2;
				frames -= w;
			}
		}
		snd_pcm_drop(pcm);
		snd_pcm_close(pcm);
		logf("audio: output closed");
	}

	std::mutex m_;
	std::condition_variable cv_;
	std::vector<std::unique_ptr<Stream>> streams_;
	bool running_ = false;
	std::thread thread_;
};

// One Android Auto audio channel's way into the mixer.
class AlsaOut {
public:
	AlsaOut(const char *name, unsigned rate, unsigned channels)
		: st_(Mixer::get().add(name, rate, channels, strcmp(name, "media") != 0)) {}
	~AlsaOut()
	{
		stop();
		Mixer::get().remove(st_);
	}
	void start() { Mixer::get().setActive(st_, true); }
	void stop() { Mixer::get().setActive(st_, false); }
	void write(const uint8_t *data, size_t len) { Mixer::get().write(st_, data, len); }

private:
	Mixer::Stream *st_;
};

// ---------------------------------------------------------------------------------------
// Phone calls: facia-hfp sends the call's downlink audio as unix datagrams, [u32 rate][s16 mono],
// at 8 or 16 kHz. It plays as a voice stream (media ducked) until 0.5 s without a packet.

class PhoneInput {
public:
	static void start() { std::thread(&PhoneInput::run).detach(); }

private:
	static void run()
	{
		int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
		sockaddr_un a{};
		a.sun_family = AF_UNIX;
		strncpy(a.sun_path, S.phoneSocket.c_str(), sizeof a.sun_path - 1);
		unlink(a.sun_path);
		if (fd < 0 || bind(fd, (sockaddr *)&a, sizeof a) < 0) {
			logf("phone: can't listen on %s: %s", S.phoneSocket.c_str(), strerror(errno));
			if (fd >= 0)
				close(fd);
			return;
		}
		Mixer::Stream *st = nullptr;
		unsigned rate = 0;
		std::vector<uint8_t> buf(8192);
		for (;;) {
			pollfd p{fd, POLLIN, 0};
			int r = poll(&p, 1, st ? 500 : -1);
			if (r == 0) {		// call audio stopped
				logf("phone: audio stopped");
				Mixer::get().setActive(st, false);
				Mixer::get().remove(st);
				st = nullptr;
				continue;
			}
			ssize_t n = recv(fd, buf.data(), buf.size(), 0);
			if (n <= 4)
				continue;
			uint32_t rt;
			memcpy(&rt, buf.data(), 4);
			if (rt != 8000 && rt != 16000)
				continue;
			if (st && rt != rate) {
				Mixer::get().setActive(st, false);
				Mixer::get().remove(st);
				st = nullptr;
			}
			if (!st) {
				rate = rt;
				st = Mixer::get().add("phone", rate, 1, true);
				Mixer::get().setActive(st, true);
				logf("phone: audio at %u Hz", rate);
			}
			Mixer::get().write(st, buf.data() + 4, (size_t)(n - 4) & ~(size_t)1);
		}
	}
};

// ---------------------------------------------------------------------------------------
// Local music: facia-music connects to a unix stream socket while it plays and sends 48 kHz
// stereo s16. We read only while less than ~0.1 s is queued, so facia-music runs at the sound
// card's pace and a pause is heard at once. Closing the connection from here tells facia-music
// to pause: done when the phone takes the audio (play pressed in Android Auto) or a call starts.
// While music plays the phone is told it has lost audio focus, so it pauses its own media.

class MusicInput {
public:
	static MusicInput &get()
	{
		static MusicInput m;
		return m;
	}
	void start() { std::thread(&MusicInput::run, this).detach(); }

	// Set by the session: tell the phone to stop its media (local music has started).
	std::function<void()> onPlay;

	// Pause local music (the connection is shut; facia-music reads that as "paused by the car").
	void pause(const char *why)
	{
		std::lock_guard<std::mutex> l(m_);
		if (client_ >= 0) {
			logf("music: paused (%s)", why);
			shutdown(client_, SHUT_RDWR);
		}
	}
	bool playing()
	{
		std::lock_guard<std::mutex> l(m_);
		return client_ >= 0;
	}

private:
	static constexpr size_t kLow = Mixer::kRate / 10;	// frames: read more below 0.1 s

	void run()
	{
		int lfd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
		sockaddr_un a{};
		a.sun_family = AF_UNIX;
		strncpy(a.sun_path, S.musicSocket.c_str(), sizeof a.sun_path - 1);
		unlink(a.sun_path);
		if (lfd < 0 || bind(lfd, (sockaddr *)&a, sizeof a) < 0 || listen(lfd, 1) < 0) {
			logf("music: can't listen on %s: %s", S.musicSocket.c_str(), strerror(errno));
			if (lfd >= 0)
				close(lfd);
			return;
		}
		std::vector<uint8_t> buf(Mixer::kPeriod * 4);
		for (;;) {
			int c = accept4(lfd, nullptr, nullptr, SOCK_CLOEXEC);
			if (c < 0)
				continue;
			Mixer::Stream *st = Mixer::get().add("music", Mixer::kRate, 2, false);
			Mixer::get().setActive(st, true);
			{
				std::lock_guard<std::mutex> l(m_);
				client_ = c;
			}
			logf("music: playing");
			if (onPlay)
				onPlay();
			size_t odd = 0;	// bytes of a split frame carried to the next read
			for (;;) {
				if (Mixer::get().queued(st) > kLow) {
					usleep(5000);
					continue;
				}
				ssize_t n = recv(c, buf.data() + odd, buf.size() - odd, 0);
				if (n <= 0)
					break;
				size_t have = odd + (size_t)n, whole = have & ~(size_t)3;
				Mixer::get().write(st, buf.data(), whole);
				odd = have - whole;
				memmove(buf.data(), buf.data() + whole, odd);
			}
			{
				std::lock_guard<std::mutex> l(m_);
				client_ = -1;
			}
			close(c);
			Mixer::get().setActive(st, false);
			Mixer::get().remove(st);
			logf("music: stopped");
		}
	}

	std::mutex m_;
	int client_ = -1;
};

// ---------------------------------------------------------------------------------------
// Services

struct Service {
	virtual ~Service() = default;
	virtual void start() = 0;
	virtual void stop() {}
	virtual void fill(ctl::ServiceDiscoveryResponse &r) = 0;
};

static void sendOpenResponse(Strand &strand, auto channel, auto self)
{
	ctl::ChannelOpenResponse resp;
	resp.set_status(aap::shared::MessageStatus::STATUS_SUCCESS);
	channel->sendChannelOpenResponse(resp, promiseOn(strand, self));
}

// --- video -----------------------------------------------------------------------------

// One hardware decoder for the life of the process, on its own thread. Sessions come and
// go (a reconnecting phone replaces the old one), and creating or destroying a Cedar
// decoder while another is running hangs the video engine, so sessions only feed frames
// in, reset it and show or hide it. Frames are acknowledged to the phone on arrival, so a
// slow decode never stalls the connection: if the queue backs up, everything up to the
// next keyframe is dropped.
class VideoPipe {
public:
	static VideoPipe &get()
	{
		static VideoPipe *p = new VideoPipe;	// never destroyed: the thread outlives main
		return *p;
	}

	// A new stream: forget queued frames and decoder state, wait for a keyframe.
	void reset()
	{
		std::lock_guard<std::mutex> l(m_);
		q_.clear();
		pending_.clear();
		resetPending_ = true;
		needKey_ = true;
		frames_ = 0;
		cv_.notify_all();
	}
	void setVisible(bool v)
	{
		std::lock_guard<std::mutex> l(m_);
		visible_ = v;
		visiblePending_ = true;
		cv_.notify_all();
	}
	// Turn the layer off now and wait (briefly) until it is, for clean exits.
	void hideAndWait()
	{
		setVisible(false);
		std::unique_lock<std::mutex> l(m_);
		cv_.wait_for(l, std::chrono::milliseconds(500), [this] { return !visiblePending_; });
	}
	// Whether the phone's picture is on screen: touches go to the phone only then, and
	// facia-dash reads /tmp/facia-aa.video to stop taking touches meanwhile.
	bool shown() const { return shown_.load(); }

	void push(const uint8_t *data, size_t len, int64_t ts)
	{
		bool slice = false, key = false;
		for (size_t i = 0; i + 3 < len; i++) {
			if (data[i] == 0 && data[i + 1] == 0 && data[i + 2] == 1) {
				int t = data[i + 3] & 0x1f;
				if (t == 5 || t == 7)
					key = true;
				if (t >= 1 && t <= 5)
					slice = true;
			}
		}
		std::lock_guard<std::mutex> l(m_);
		// Codec config (SPS/PPS) can arrive on its own: keep it for the next picture,
		// which is what the decoder expects in frame mode.
		pending_.insert(pending_.end(), data, data + len);
		if (!slice)
			return;
		if (needKey_ && !key) {
			pending_.clear();
			dropped_++;
			return;
		}
		needKey_ = false;
		if (q_.size() >= kMaxQueue) {
			// fell behind: drop the backlog and this frame, resume at a keyframe
			dropped_ += q_.size() + 1;
			q_.clear();
			pending_.clear();
			needKey_ = true;
			logf("video: decoder behind, dropping to the next keyframe (%u dropped so far)", dropped_);
			return;
		}
		q_.push_back(Frame{std::move(pending_), ts});
		pending_.clear();
		cv_.notify_all();
	}

private:
	static constexpr size_t kMaxQueue = 6;
	struct Frame {
		std::vector<uint8_t> data;
		int64_t ts;
	};

	VideoPipe() { std::thread(&VideoPipe::run, this).detach(); }

	void run()
	{
		struct cedar_video *video = nullptr;
		for (;;) {
			Frame f;
			bool haveFrame = false, doReset = false, doVisible = false, visible = true;
			{
				std::unique_lock<std::mutex> l(m_);
				cv_.wait(l, [this] { return !q_.empty() || resetPending_ || visiblePending_; });
				doReset = resetPending_;
				resetPending_ = false;
				doVisible = visiblePending_;
				visible = visible_;
				if (!q_.empty()) {
					f = std::move(q_.front());
					q_.pop_front();
					haveFrame = true;
				}
			}
			if (!video && (haveFrame || doReset)) {
				video = cedar_video_open();
				if (video) {
					int uiW = S.codecW - S.marginW, uiH = S.codecH - S.marginH;
					cedar_video_set_crop(video, S.marginW / 2, S.marginH / 2, uiW, uiH);
					if (S.strip > 0)
						cedar_video_set_window(video, 0, 0, S.screenW, S.visH());
				} else {
					logf("video: no decoder");
				}
			}
			if (video && doReset) {
				cedar_video_reset(video);
				haveFrameEver_ = false;	// nothing on screen until the new stream's first picture
				setShown(false);
			}
			if (video && doVisible)
				cedar_video_set_visible(video, visible);
			if (doVisible || haveFrame)
				setShown(visible && video && haveFrameEver_);
			if (doVisible) {
				std::lock_guard<std::mutex> l(m_);
				visiblePending_ = false;
				cv_.notify_all();
			}
			if (!video || !haveFrame)
				continue;
			auto t0 = std::chrono::steady_clock::now();
			cedar_video_decode(video, f.data.data(), f.data.size(), f.ts);
			if (cedar_video_show_latest(video) && !haveFrameEver_) {
				haveFrameEver_ = true;
				std::lock_guard<std::mutex> l(m_);
				setShown(visible_);
			}
			auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
					  std::chrono::steady_clock::now() - t0).count();
			if (ms > 200)
				logf("video: one frame took %lld ms to decode", (long long)ms);
			unsigned n;
			{
				std::lock_guard<std::mutex> l(m_);
				n = ++frames_;
			}
			if (n == 1 || n % 900 == 0)
				logf("video: %u frames", n);
		}
	}

	void setShown(bool v)
	{
		if (shown_.exchange(v) == v && stateWritten_)
			return;
		stateWritten_ = true;
		if (FILE *f = fopen("/tmp/facia-aa.video.new", "w")) {
			fputs(v ? "shown\n" : "hidden\n", f);
			fclose(f);
			rename("/tmp/facia-aa.video.new", "/tmp/facia-aa.video");
		}
	}

	std::atomic<bool> shown_ {false};
	bool stateWritten_ = false, haveFrameEver_ = false;	// decoder thread only
	std::mutex m_;
	std::condition_variable cv_;
	std::deque<Frame> q_;
	std::vector<uint8_t> pending_;
	bool resetPending_ = false, visiblePending_ = false, visible_ = true, needKey_ = true;
	unsigned frames_ = 0, dropped_ = 0;
};

class VideoService : public Service,
		     public aasdk::channel::mediasink::video::IVideoMediaSinkServiceEventHandler,
		     public std::enable_shared_from_this<VideoService> {
public:
	VideoService(boost::asio::io_service &io, aasdk::messenger::IMessenger::Pointer m)
		: strand_(io), channel_(std::make_shared<aasdk::channel::mediasink::video::channel::VideoChannel>(strand_, std::move(m))) {}

	void start() override
	{
		strand_.dispatch([this, self = shared_from_this()] { channel_->receive(self); });
	}
	void stop() override
	{
		// Leave the decoder to the next session; just take the picture off the screen.
		// Done here, not on the strand, so it's ordered before a new session's "show".
		VideoPipe::get().setVisible(false);
	}
	void fill(ctl::ServiceDiscoveryResponse &r) override
	{
		auto *svc = r.add_channels();
		svc->set_id(static_cast<uint32_t>(channel_->getId()));
		auto *sink = svc->mutable_media_sink_service();
		sink->set_available_type(media::shared::message::MediaCodecType::MEDIA_CODEC_VIDEO_H264_BP);
		sink->set_available_while_in_call(true);
		auto *cfg = sink->add_video_configs();
		cfg->set_codec_resolution(S.codecW == 1920 ? media::sink::message::VIDEO_1920x1080
					  : S.codecW == 800 ? media::sink::message::VIDEO_800x480
							    : media::sink::message::VIDEO_1280x720);
		cfg->set_frame_rate(S.fps60 ? media::sink::message::VIDEO_FPS_60 : media::sink::message::VIDEO_FPS_30);
		cfg->set_width_margin(S.marginW);
		cfg->set_height_margin(S.marginH);
		cfg->set_density(S.density);
	}

	// Projection on/off from outside (facia-dash): runs on our strand.
	void setProjected(bool projected)
	{
		strand_.dispatch([this, self = shared_from_this(), projected] {
			projected_ = projected;
			VideoPipe::get().setVisible(projected);
			sendFocus(projected, true);
		});
	}

	void onChannelOpenRequest(const ctl::ChannelOpenRequest &) override
	{
		sendOpenResponse(strand_, channel_, shared_from_this());
		channel_->receive(shared_from_this());
	}
	void onMediaChannelSetupRequest(const media::shared::message::Setup &req) override
	{
		logf("video: setup, codec %d", (int)req.type());
		VideoPipe::get().reset();
		VideoPipe::get().setVisible(projected_);
		media::shared::message::Config resp;
		resp.set_status(media::shared::message::Config::STATUS_READY);
		resp.set_max_unacked(1);
		resp.add_configuration_indices(0);
		auto p = SendPromise::defer(strand_);
		p->then([this, self = shared_from_this()] { sendFocus(projected_, false); },
			[self = shared_from_this()](const aasdk::error::Error &e) { self->onChannelError(e); });
		channel_->sendChannelSetupResponse(resp, std::move(p));
		channel_->receive(shared_from_this());
	}
	void onMediaChannelStartIndication(const media::shared::message::Start &ind) override
	{
		session_ = ind.session_id();
		logf("video: start, session %d", session_);
		channel_->receive(shared_from_this());
	}
	void onMediaChannelStopIndication(const media::shared::message::Stop &) override
	{
		logf("video: stop");
		channel_->receive(shared_from_this());
	}
	void onMediaWithTimestampIndication(aasdk::messenger::Timestamp::ValueType ts,
					    const aasdk::common::DataConstBuffer &buf) override
	{
		VideoPipe::get().push(buf.cdata, buf.size, (int64_t)ts);
		media::source::message::Ack ack;
		ack.set_session_id(session_);
		ack.set_ack(1);
		channel_->sendMediaAckIndication(ack, promiseOn(strand_, shared_from_this()));
		channel_->receive(shared_from_this());
	}
	void onMediaIndication(const aasdk::common::DataConstBuffer &buf) override
	{
		onMediaWithTimestampIndication(0, buf);
	}
	void onVideoFocusRequest(const media::video::message::VideoFocusRequestNotification &req) override
	{
		bool projected = req.mode() == media::video::message::VIDEO_FOCUS_PROJECTED;
		logf("video: phone asks for %s focus", projected ? "projected" : "native");
		projected_ = projected;
		VideoPipe::get().setVisible(projected);
		sendFocus(projected, false);
		channel_->receive(shared_from_this());
	}
	void onChannelError(const aasdk::error::Error &e) override
	{
		if (e.getCode() != aasdk::error::ErrorCode::OPERATION_ABORTED)
			logf("video: channel error: %s", e.what());
	}

private:
	void sendFocus(bool projected, bool unsolicited)
	{
		media::video::message::VideoFocusNotification n;
		n.set_focus(projected ? media::video::message::VIDEO_FOCUS_PROJECTED
				      : media::video::message::VIDEO_FOCUS_NATIVE);
		n.set_unsolicited(unsolicited);
		channel_->sendVideoFocusIndication(n, promiseOn(strand_, shared_from_this()));
	}

	Strand strand_;
	std::shared_ptr<aasdk::channel::mediasink::video::channel::VideoChannel> channel_;
	int session_ = -1;
	bool projected_ = true;
};

// --- audio -----------------------------------------------------------------------------

template <typename ChannelT>
class AudioService : public Service,
		     public aasdk::channel::mediasink::audio::IAudioMediaSinkServiceEventHandler,
		     public std::enable_shared_from_this<AudioService<ChannelT>> {
public:
	AudioService(boost::asio::io_service &io, aasdk::messenger::IMessenger::Pointer m,
		     media::sink::message::AudioStreamType type, const char *name, unsigned rate, unsigned ch)
		: strand_(io), channel_(std::make_shared<ChannelT>(strand_, std::move(m))), type_(type),
		  rate_(rate), ch_(ch), out_(name, rate, ch) {}

	void start() override
	{
		strand_.dispatch([this, self = this->shared_from_this()] { channel_->receive(self); });
	}
	void stop() override { out_.stop(); }
	void fill(ctl::ServiceDiscoveryResponse &r) override
	{
		auto *svc = r.add_channels();
		svc->set_id(static_cast<uint32_t>(channel_->getId()));
		auto *sink = svc->mutable_media_sink_service();
		sink->set_available_type(media::shared::message::MediaCodecType::MEDIA_CODEC_AUDIO_PCM);
		sink->set_audio_type(type_);
		sink->set_available_while_in_call(true);
		auto *cfg = sink->add_audio_configs();
		cfg->set_sampling_rate(rate_);
		cfg->set_number_of_bits(16);
		cfg->set_number_of_channels(ch_);
	}
	void onChannelOpenRequest(const ctl::ChannelOpenRequest &) override
	{
		sendOpenResponse(strand_, channel_, this->shared_from_this());
		channel_->receive(this->shared_from_this());
	}
	void onMediaChannelSetupRequest(const media::shared::message::Setup &) override
	{
		media::shared::message::Config resp;
		resp.set_status(media::shared::message::Config::STATUS_READY);
		resp.set_max_unacked(1);
		resp.add_configuration_indices(0);
		channel_->sendChannelSetupResponse(resp, promiseOn(strand_, this->shared_from_this()));
		channel_->receive(this->shared_from_this());
	}
	void onMediaChannelStartIndication(const media::shared::message::Start &ind) override
	{
		session_ = ind.session_id();
		out_.start();
		channel_->receive(this->shared_from_this());
	}
	void onMediaChannelStopIndication(const media::shared::message::Stop &) override
	{
		session_ = -1;
		out_.stop();
		channel_->receive(this->shared_from_this());
	}
	void onMediaWithTimestampIndication(aasdk::messenger::Timestamp::ValueType,
					    const aasdk::common::DataConstBuffer &buf) override
	{
		out_.write(buf.cdata, buf.size);
		media::source::message::Ack ack;
		ack.set_session_id(session_);
		ack.set_ack(1);
		channel_->sendMediaAckIndication(ack, promiseOn(strand_, this->shared_from_this()));
		channel_->receive(this->shared_from_this());
	}
	void onMediaIndication(const aasdk::common::DataConstBuffer &buf) override
	{
		onMediaWithTimestampIndication(0, buf);
	}
	void onChannelError(const aasdk::error::Error &e) override
	{
		if (e.getCode() != aasdk::error::ErrorCode::OPERATION_ABORTED)
			logf("audio: channel error: %s", e.what());
	}

private:
	Strand strand_;
	std::shared_ptr<ChannelT> channel_;
	media::sink::message::AudioStreamType type_;
	unsigned rate_, ch_;
	AlsaOut out_;
	int session_ = -1;
};

// --- microphone ------------------------------------------------------------------------
// Android Auto expects a microphone channel (Assistant, calls). There's no microphone on
// the board yet: the channel opens and accepts sessions but sends no audio.

class MicrophoneService : public Service,
			  public aasdk::channel::mediasource::IMediaSourceServiceEventHandler,
			  public std::enable_shared_from_this<MicrophoneService> {
public:
	MicrophoneService(boost::asio::io_service &io, aasdk::messenger::IMessenger::Pointer m)
		: strand_(io), channel_(std::make_shared<aasdk::channel::mediasource::audio::MicrophoneAudioChannel>(strand_, std::move(m))) {}

	void start() override
	{
		strand_.dispatch([this, self = shared_from_this()] { channel_->receive(self); });
	}
	void fill(ctl::ServiceDiscoveryResponse &r) override
	{
		auto *svc = r.add_channels();
		svc->set_id(static_cast<uint32_t>(channel_->getId()));
		auto *src = svc->mutable_media_source_service();
		src->set_available_type(media::shared::message::MediaCodecType::MEDIA_CODEC_AUDIO_PCM);
		auto *cfg = src->mutable_audio_config();
		cfg->set_sampling_rate(16000);
		cfg->set_number_of_bits(16);
		cfg->set_number_of_channels(1);
	}
	void onChannelOpenRequest(const ctl::ChannelOpenRequest &) override
	{
		sendOpenResponse(strand_, channel_, shared_from_this());
		channel_->receive(shared_from_this());
	}
	void onMediaChannelSetupRequest(const media::shared::message::Setup &) override
	{
		media::shared::message::Config resp;
		resp.set_status(media::shared::message::Config::STATUS_READY);
		resp.set_max_unacked(1);
		resp.add_configuration_indices(0);
		channel_->sendChannelSetupResponse(resp, promiseOn(strand_, shared_from_this()));
		channel_->receive(shared_from_this());
	}
	void onMediaSourceOpenRequest(const media::source::message::MicrophoneRequest &req) override
	{
		logf("microphone: phone asks to %s it", req.open() ? "open" : "close");
		if (req.open())
			startCapture();
		else
			stopCapture();
		media::source::message::MicrophoneResponse resp;
		resp.set_status(aap::shared::MessageStatus::STATUS_SUCCESS);
		resp.set_session_id(0);
		channel_->sendMicrophoneOpenResponse(resp, promiseOn(strand_, shared_from_this()));
		channel_->receive(shared_from_this());
	}
	void stop() override { stopCapture(); }
	~MicrophoneService() override { stopCapture(); }
	void onMediaChannelAckIndication(const media::source::message::Ack &) override
	{
		channel_->receive(shared_from_this());
	}
	void onChannelError(const aasdk::error::Error &e) override
	{
		if (e.getCode() != aasdk::error::ErrorCode::OPERATION_ABORTED)
			logf("microphone: channel error: %s", e.what());
	}

private:
	// 16 kHz mono from S.micDevice in 20 ms chunks, each sent to the phone as it's read.
	void startCapture()
	{
		stopCapture();
		capturing_ = true;
		auto self = shared_from_this();
		thread_ = std::thread([this, self] {
			snd_pcm_t *pcm = nullptr;
			int err = snd_pcm_open(&pcm, S.micDevice.c_str(), SND_PCM_STREAM_CAPTURE, 0);
			if (err >= 0)
				err = snd_pcm_set_params(pcm, SND_PCM_FORMAT_S16_LE, SND_PCM_ACCESS_RW_INTERLEAVED, 1,
							 16000, 1, 100000);
			if (err < 0) {
				logf("microphone: %s: %s", S.micDevice.c_str(), snd_strerror(err));
				if (pcm)
					snd_pcm_close(pcm);
				return;
			}
			logf("microphone: capturing from %s", S.micDevice.c_str());
			std::vector<int16_t> buf(320);
			int skip = 16000 / 4;	// the codec's start-up click: drop the first 250 ms
			while (capturing_) {
				snd_pcm_sframes_t n = snd_pcm_readi(pcm, buf.data(), buf.size());
				if (n < 0) {
					if (snd_pcm_recover(pcm, (int)n, 1) < 0)
						break;
					continue;
				}
				if (skip > 0) {
					skip -= n;
					continue;
				}
				auto ts = std::chrono::duration_cast<std::chrono::microseconds>(
						  std::chrono::steady_clock::now().time_since_epoch()).count();
				aasdk::common::Data data(reinterpret_cast<uint8_t *>(buf.data()),
							 reinterpret_cast<uint8_t *>(buf.data() + n));
				strand_.dispatch([this, self, ts, data = std::move(data)] {
					if (capturing_)
						channel_->sendMediaSourceWithTimestampIndication(
							ts, data, promiseOn(strand_, self));
				});
			}
			snd_pcm_close(pcm);
			logf("microphone: closed");
		});
	}
	void stopCapture()
	{
		capturing_ = false;
		if (thread_.joinable()) {
			if (thread_.get_id() == std::this_thread::get_id())
				thread_.detach();
			else
				thread_.join();
		}
	}

	Strand strand_;
	std::shared_ptr<aasdk::channel::mediasource::audio::MicrophoneAudioChannel> channel_;
	std::atomic<bool> capturing_ {false};
	std::thread thread_;
};

// --- touch -----------------------------------------------------------------------------

class InputService : public Service,
		     public aasdk::channel::inputsource::IInputSourceServiceEventHandler,
		     public std::enable_shared_from_this<InputService> {
public:
	InputService(boost::asio::io_service &io, aasdk::messenger::IMessenger::Pointer m)
		: strand_(io), channel_(std::make_shared<aasdk::channel::inputsource::InputSourceService>(strand_, std::move(m))) {}
	~InputService() override { stop(); }

	void start() override
	{
		strand_.dispatch([this, self = shared_from_this()] { channel_->receive(self); });
	}
	void stop() override
	{
		running_ = false;
		if (thread_.joinable())
			thread_.join();
	}
	void fill(ctl::ServiceDiscoveryResponse &r) override
	{
		auto *svc = r.add_channels();
		svc->set_id(static_cast<uint32_t>(channel_->getId()));
		auto *in = svc->mutable_input_source_service();
		auto *ts = in->add_touchscreen();
		ts->set_width(S.codecW - S.marginW);
		ts->set_height(S.codecH - S.marginH);
	}
	void onChannelOpenRequest(const ctl::ChannelOpenRequest &) override
	{
		sendOpenResponse(strand_, channel_, shared_from_this());
		if (!running_.exchange(true))
			thread_ = std::thread(&InputService::readTouch, this);
		channel_->receive(shared_from_this());
	}
	void onKeyBindingRequest(const media::sink::message::KeyBindingRequest &) override
	{
		media::sink::message::KeyBindingResponse resp;
		resp.set_status(aap::shared::MessageStatus::STATUS_SUCCESS);
		channel_->sendKeyBindingResponse(resp, promiseOn(strand_, shared_from_this()));
		channel_->receive(shared_from_this());
	}
	void onChannelError(const aasdk::error::Error &e) override
	{
		if (e.getCode() != aasdk::error::ErrorCode::OPERATION_ABORTED)
			logf("input: channel error: %s", e.what());
	}

private:
	struct Pointer { int id = -1; int x = 0, y = 0; };
	static constexpr int kSlots = 10;

	void send(int action, int index, const Pointer *slots)
	{
		aap::service::inputsource::message::InputReport rep;
		rep.set_timestamp(nowMicros());
		auto *t = rep.mutable_touch_event();
		t->set_action(static_cast<aap::service::inputsource::message::PointerAction>(action));
		t->set_action_index(index);
		int uiW = S.codecW - S.marginW, uiH = S.codecH - S.marginH;
		for (int i = 0; i < kSlots; i++) {
			if (slots[i].id < 0)
				continue;
			auto *p = t->add_pointer_data();
			p->set_x(std::min(uiW - 1, std::max(0, (int)((int64_t)slots[i].x * uiW / xRange_))));
			// panel row, then the picture's (the picture fills the panel above any strip)
			int64_t py = (int64_t)slots[i].y * S.screenH / yRange_;
			p->set_y(std::min(uiH - 1, std::max(0, (int)(py * uiH / S.visH()))));
			p->set_pointer_id(i);
		}
		strand_.dispatch([this, self = shared_from_this(), rep] {
			channel_->sendInputReport(rep, promiseOn(strand_, self));
		});
	}
	// index of slot s among the pointers listed in a report
	static int indexOf(const Pointer *slots, int s)
	{
		int n = 0;
		for (int i = 0; i < s; i++)
			if (slots[i].id >= 0)
				n++;
		return n;
	}
	static int count(const Pointer *slots)
	{
		return indexOf(slots, kSlots);
	}

	void readTouch()
	{
		int fd = open(S.touchDevice.c_str(), O_RDONLY | O_NONBLOCK);
		if (fd < 0) {
			logf("touch: %s: %s", S.touchDevice.c_str(), strerror(errno));
			return;
		}
		struct input_absinfo ax {}, ay {};
		ioctl(fd, EVIOCGABS(ABS_MT_POSITION_X), &ax);
		ioctl(fd, EVIOCGABS(ABS_MT_POSITION_Y), &ay);
		xRange_ = ax.maximum > 0 ? ax.maximum + 1 : S.screenW;
		yRange_ = ay.maximum > 0 ? ay.maximum + 1 : S.screenH;
		logf("touch: %s, %dx%d", S.touchDevice.c_str(), xRange_, yRange_);

		// This board's GT911 driver (Allwinner-modified) reports one finger: tracking ID
		// is always 0 and never -1, and lifting is BTN_TOUCH 0. Drivers with real slots
		// (ABS_MT_SLOT) get the multi-touch path.
		unsigned long absbits[(ABS_MAX + 1 + 8 * sizeof(long) - 1) / (8 * sizeof(long))] = {0};
		ioctl(fd, EVIOCGBIT(EV_ABS, sizeof(absbits)), absbits);
		auto hasAbs = [&](int code) { return (absbits[code / (8 * sizeof(long))] >> (code % (8 * sizeof(long)))) & 1; };
		const bool slots = hasAbs(ABS_MT_SLOT);
		logf("touch: %s", slots ? "multi-touch slots" : "single touch (BTN_TOUCH)");

		Pointer cur[kSlots], prev[kSlots];
		int slot = 0;
		bool down = false;
		while (running_) {
			struct input_event ev[32];
			ssize_t n = read(fd, ev, sizeof ev);
			if (n <= 0) {
				usleep(5000);
				continue;
			}
			for (int i = 0; i < n / (ssize_t)sizeof(ev[0]); i++) {
				const auto &e = ev[i];
				if (e.type == EV_ABS) {
					if (e.code == ABS_MT_SLOT)
						slot = (e.value >= 0 && e.value < kSlots) ? e.value : 0;
					else if (e.code == ABS_MT_TRACKING_ID && slots)
						cur[slot].id = e.value;
					else if (e.code == ABS_MT_POSITION_X || (!slots && e.code == ABS_X))
						cur[slots ? slot : 0].x = e.value;
					else if (e.code == ABS_MT_POSITION_Y || (!slots && e.code == ABS_Y))
						cur[slots ? slot : 0].y = e.value;
				} else if (e.type == EV_KEY && e.code == BTN_TOUCH) {
					down = e.value != 0;
				} else if (e.type == EV_SYN && e.code == SYN_REPORT) {
					if (!slots)
						cur[0].id = down ? 0 : -1;
					report(prev, cur);
				}
			}
		}
		close(fd);
	}
	// Turn the change between two multi-touch states into Android touch actions.
	// A touch that lands on facia-dash's strip below the picture is facia-dash's, until it lifts.
	void report(Pointer *prev, const Pointer *raw)
	{
		Pointer cur[kSlots];
		for (int s = 0; s < kSlots; s++) {
			cur[s] = raw[s];
			if (raw[s].id < 0) {
				inStrip_[s] = false;
			} else if (prev[s].id < 0 && !inStrip_[s] && S.strip > 0 &&
				   (int64_t)raw[s].y * S.screenH / yRange_ >= S.visH()) {
				inStrip_[s] = true;
			}
			if (inStrip_[s])
				cur[s].id = -1;
		}
		if (!VideoPipe::get().shown()) {
			// facia-dash is on screen: the touch is its, not the phone's
			for (int s = 0; s < kSlots; s++)
				prev[s] = cur[s];
			return;
		}
		bool moved = false;
		for (int s = 0; s < kSlots; s++) {
			bool was = prev[s].id >= 0, is = cur[s].id >= 0;
			if (!was && is) {
				prev[s] = cur[s];
				int action = count(prev) == 1 ? 0 /*DOWN*/ : 5 /*POINTER_DOWN*/;
				send(action, indexOf(prev, s), prev);
			}
		}
		for (int s = 0; s < kSlots; s++) {
			if (prev[s].id >= 0 && cur[s].id >= 0 &&
			    (prev[s].x != cur[s].x || prev[s].y != cur[s].y)) {
				prev[s] = cur[s];
				moved = true;
			}
		}
		if (moved)
			send(2 /*MOVED*/, 0, prev);
		for (int s = 0; s < kSlots; s++) {
			if (prev[s].id >= 0 && cur[s].id < 0) {
				int action = count(prev) == 1 ? 1 /*UP*/ : 6 /*POINTER_UP*/;
				send(action, indexOf(prev, s), prev);
				prev[s].id = -1;
			}
		}
	}

	Strand strand_;
	std::shared_ptr<aasdk::channel::inputsource::InputSourceService> channel_;
	std::atomic<bool> running_ {false};
	std::thread thread_;
	int xRange_ = 1024, yRange_ = 600;
	bool inStrip_[kSlots] = {};
};

// --- sensors ---------------------------------------------------------------------------

class SensorService : public Service,
		      public aasdk::channel::sensorsource::ISensorSourceServiceEventHandler,
		      public std::enable_shared_from_this<SensorService> {
public:
	SensorService(boost::asio::io_service &io, aasdk::messenger::IMessenger::Pointer m)
		: strand_(io), timer_(io), locTimer_(io),
		  channel_(std::make_shared<aasdk::channel::sensorsource::SensorSourceService>(strand_, std::move(m))) {}

	void start() override
	{
		strand_.dispatch([this, self = shared_from_this()] { channel_->receive(self); });
	}
	void stop() override
	{
		strand_.dispatch([this, self = shared_from_this()] {
			stopped_ = true;
			boost::system::error_code ec;
			timer_.cancel(ec);
			locTimer_.cancel(ec);
		});
	}
	void fill(ctl::ServiceDiscoveryResponse &r) override
	{
		namespace sm = aap::service::sensorsource::message;
		auto *svc = r.add_channels();
		svc->set_id(static_cast<uint32_t>(channel_->getId()));
		auto *s = svc->mutable_sensor_source_service();
		s->add_sensors()->set_sensor_type(sm::SensorType::SENSOR_DRIVING_STATUS_DATA);
		s->add_sensors()->set_sensor_type(sm::SensorType::SENSOR_NIGHT_MODE);
		// The unit's own GPS (facia-gps), offered only when a receiver is there as the phone connects:
		// a car that offers location and then sends none can leave the phone's navigation without
		// a position. car.conf aa_location = off never offers it (see locationOff).
		Gps g;
		haveGps_ = readGps(g) && g.present && !locationOff();
		if (haveGps_) {
			s->add_sensors()->set_sensor_type(sm::SensorType::SENSOR_LOCATION);
			s->set_location_characterization(256);	// RAW_GPS_ONLY
			logf("sensor: offering the GPS (%s) as the car's location", g.port.c_str());
		}
	}
	void onChannelOpenRequest(const ctl::ChannelOpenRequest &) override
	{
		sendOpenResponse(strand_, channel_, shared_from_this());
		channel_->receive(shared_from_this());
	}
	void onSensorStartRequest(const aap::service::sensorsource::message::SensorRequest &req) override
	{
		namespace sm = aap::service::sensorsource::message;
		sm::SensorStartResponseMessage resp;
		resp.set_status(aap::shared::MessageStatus::STATUS_SUCCESS);
		auto p = SendPromise::defer(strand_);
		auto type = req.type();
		p->then([this, self = shared_from_this(), type] {
				if (type == sm::SensorType::SENSOR_DRIVING_STATUS_DATA) {
					sm::SensorBatch b;
					b.add_driving_status_data()->set_status(sm::DrivingStatus::DRIVE_STATUS_UNRESTRICTED);
					channel_->sendSensorEventIndication(b, promiseOn(strand_, self));
				} else if (type == sm::SensorType::SENSOR_NIGHT_MODE) {
					night_ = isNight();
					sendNight();
					poll();
				} else if (type == sm::SensorType::SENSOR_LOCATION && haveGps_) {
					logf("sensor: phone asked for the car's location");
					pollLocation();
				}
			},
			[self = shared_from_this()](const aasdk::error::Error &e) { self->onChannelError(e); });
		channel_->sendSensorStartResponse(resp, std::move(p));
		channel_->receive(shared_from_this());
	}
	void onChannelError(const aasdk::error::Error &e) override
	{
		if (e.getCode() != aasdk::error::ErrorCode::OPERATION_ABORTED)
			logf("sensor: channel error: %s", e.what());
	}

private:
	static bool isNight() { return access("/tmp/facia-night", F_OK) == 0; }

	// facia-gps's state file (tools/gps/facia-gps.c): key=value lines, rewritten at each fix report
	struct Gps {
		bool present = false;
		int fix = 0;
		unsigned long seq = 0;
		double lat = 0, lon = 0, kmh = 0, acc = 0, alt = 0, course = 0;
		bool haveAlt = false, haveCourse = false;
		std::string port;
	};
	static bool readGps(Gps &g)
	{
		struct stat st;
		if (stat("/tmp/facia-gps.state", &st) < 0 || time(nullptr) - st.st_mtime > 5)
			return false;
		FILE *f = fopen("/tmp/facia-gps.state", "r");
		if (!f)
			return false;
		char l[128];
		while (fgets(l, sizeof(l), f)) {
			char *v = strchr(l, '=');
			if (!v)
				continue;
			*v++ = 0;
			v[strcspn(v, "\n")] = 0;
			std::string k(l);
			if (k == "port") { g.port = v; g.present = *v != 0; }
			else if (k == "fix") g.fix = atoi(v);
			else if (k == "seq") g.seq = strtoul(v, nullptr, 10);
			else if (k == "lat") g.lat = atof(v);
			else if (k == "lon") g.lon = atof(v);
			else if (k == "kmh") g.kmh = atof(v);
			else if (k == "acc") g.acc = atof(v);
			else if (k == "alt") { g.haveAlt = *v != 0; g.alt = atof(v); }
			else if (k == "course") { g.haveCourse = *v != 0; g.course = atof(v); }
		}
		fclose(f);
		return true;
	}
	// facia-up sets FACIA_AA_LOCATION=off from car.conf's aa_location (the card isn't visible in the chroot)
	static bool locationOff()
	{
		const char *v = getenv("FACIA_AA_LOCATION");
		return v && (!strcmp(v, "off") || !strcmp(v, "no") || !strcmp(v, "0"));
	}
	// Every 250 ms: a new report with a fix goes to the phone (the receiver reports once a second).
	void pollLocation()
	{
		if (stopped_)
			return;
		Gps g;
		if (readGps(g) && g.fix && g.seq != lastSeq_) {
			lastSeq_ = g.seq;
			aap::service::sensorsource::message::SensorBatch b;
			auto *d = b.add_location_data();
			d->set_latitude_e7(static_cast<int32_t>(llround(g.lat * 1e7)));
			d->set_longitude_e7(static_cast<int32_t>(llround(g.lon * 1e7)));
			d->set_accuracy_e3(static_cast<uint32_t>(llround(g.acc * 1e3)));
			if (g.haveAlt)
				d->set_altitude_e2(static_cast<int32_t>(llround(g.alt * 1e2)));
			d->set_speed_e3(static_cast<int32_t>(llround(g.kmh / 3.6 * 1e3)));	// m/s
			if (g.haveCourse)
				d->set_bearing_e6(static_cast<int32_t>(llround(g.course * 1e6)));
			channel_->sendSensorEventIndication(b, promiseOn(strand_, shared_from_this()));
			if (!sentFix_) {
				sentFix_ = true;
				logf("sensor: sending the GPS position to the phone");
			}
		}
		locTimer_.expires_from_now(boost::posix_time::milliseconds(250));
		locTimer_.async_wait(strand_.wrap([this, self = shared_from_this()](const boost::system::error_code &ec) {
			if (!ec && !stopped_)
				pollLocation();
		}));
	}
	void sendNight()
	{
		aap::service::sensorsource::message::SensorBatch b;
		b.add_night_mode_data()->set_night_mode(night_);
		channel_->sendSensorEventIndication(b, promiseOn(strand_, shared_from_this()));
	}
	void poll()
	{
		if (stopped_)
			return;
		timer_.expires_from_now(boost::posix_time::seconds(2));
		timer_.async_wait(strand_.wrap([this, self = shared_from_this()](const boost::system::error_code &ec) {
			if (ec || stopped_)
				return;
			bool n = isNight();
			if (n != night_) {
				night_ = n;
				logf("sensor: night mode %s", n ? "on" : "off");
				sendNight();
			}
			poll();
		}));
	}

	Strand strand_;
	boost::asio::deadline_timer timer_;
	boost::asio::deadline_timer locTimer_;
	std::shared_ptr<aasdk::channel::sensorsource::SensorSourceService> channel_;
	bool night_ = false, stopped_ = false;
	bool haveGps_ = false, sentFix_ = false;
	unsigned long lastSeq_ = 0;
};

// --- bluetooth -------------------------------------------------------------------------

class BluetoothService : public Service,
			 public aasdk::channel::bluetooth::IBluetoothServiceEventHandler,
			 public std::enable_shared_from_this<BluetoothService> {
public:
	BluetoothService(boost::asio::io_service &io, aasdk::messenger::IMessenger::Pointer m)
		: strand_(io), channel_(std::make_shared<aasdk::channel::bluetooth::BluetoothService>(strand_, std::move(m))) {}

	void start() override
	{
		strand_.dispatch([this, self = shared_from_this()] { channel_->receive(self); });
	}
	void fill(ctl::ServiceDiscoveryResponse &r) override
	{
		namespace bm = aap::service::bluetooth::message;
		auto *svc = r.add_channels();
		svc->set_id(static_cast<uint32_t>(channel_->getId()));
		auto *bt = svc->mutable_bluetooth_service();
		bt->set_car_address(S.btAddress);
		bt->add_supported_pairing_methods(bm::BluetoothPairingMethod::BLUETOOTH_PAIRING_NUMERIC_COMPARISON);
		bt->add_supported_pairing_methods(bm::BluetoothPairingMethod::BLUETOOTH_PAIRING_PIN);
	}
	void onChannelOpenRequest(const ctl::ChannelOpenRequest &) override
	{
		sendOpenResponse(strand_, channel_, shared_from_this());
		channel_->receive(shared_from_this());
	}
	// The phone is already paired with us over Bluetooth (facia-aawd's handshake needs that),
	// and this aasdk can't answer pairing requests on this channel: note them and carry on.
	void onBluetoothPairingRequest(const aap::service::bluetooth::message::BluetoothPairingRequest &req) override
	{
		logf("bluetooth: phone %s asks to pair (method %d)", req.phone_address().c_str(),
		     (int)req.pairing_method());
		channel_->receive(shared_from_this());
	}
	void onBluetoothAuthenticationResult(const aap::service::bluetooth::message::BluetoothAuthenticationResult &r) override
	{
		logf("bluetooth: authentication result %d", (int)r.status());
		channel_->receive(shared_from_this());
	}
	void onChannelError(const aasdk::error::Error &e) override
	{
		if (e.getCode() != aasdk::error::ErrorCode::OPERATION_ABORTED)
			logf("bluetooth: channel error: %s", e.what());
	}

private:
	Strand strand_;
	std::shared_ptr<aasdk::channel::bluetooth::BluetoothService> channel_;
};

// ---------------------------------------------------------------------------------------
// One phone connection: TLS, the control channel and the services above.

class Session : public aasdk::channel::control::IControlServiceChannelEventHandler,
		public std::enable_shared_from_this<Session> {
public:
	using OnQuit = std::function<void()>;

	Session(boost::asio::io_service &io, aasdk::tcp::ITCPWrapper &tcpWrapper,
		std::shared_ptr<boost::asio::ip::tcp::socket> socket, OnQuit onQuit)
		: io_(io), strand_(io), onQuit_(std::move(onQuit)), pingTimer_(io)
	{
		auto endpoint = std::make_shared<aasdk::tcp::TCPEndpoint>(tcpWrapper, std::move(socket));
		transport_ = std::make_shared<aasdk::transport::TCPTransport>(io, endpoint);
		cryptor_ = std::make_shared<aasdk::messenger::Cryptor>(std::make_shared<aasdk::transport::SSLWrapper>());
		cryptor_->init();	// reads the head-unit credential; throws if it's missing
		messenger_ = std::make_shared<aasdk::messenger::Messenger>(io,
			std::make_shared<aasdk::messenger::MessageInStream>(io, transport_, cryptor_),
			std::make_shared<aasdk::messenger::MessageOutStream>(io, transport_, cryptor_));
		control_ = std::make_shared<aasdk::channel::control::ControlServiceChannel>(strand_, messenger_);

		namespace am = media::sink::message;
		video_ = std::make_shared<VideoService>(io, messenger_);
		services_.push_back(video_);
		services_.push_back(std::make_shared<AudioService<aasdk::channel::mediasink::audio::channel::MediaAudioChannel>>(
			io, messenger_, am::AUDIO_STREAM_MEDIA, "media", 48000, 2));
		services_.push_back(std::make_shared<AudioService<aasdk::channel::mediasink::audio::channel::GuidanceAudioChannel>>(
			io, messenger_, am::AUDIO_STREAM_GUIDANCE, "guidance", 16000, 1));
		services_.push_back(std::make_shared<AudioService<aasdk::channel::mediasink::audio::channel::SystemAudioChannel>>(
			io, messenger_, am::AUDIO_STREAM_SYSTEM_AUDIO, "system", 16000, 1));
		services_.push_back(std::make_shared<AudioService<aasdk::channel::mediasink::audio::channel::TelephonyAudioChannel>>(
			io, messenger_, am::AUDIO_STREAM_TELEPHONY, "telephony", 16000, 1));
		services_.push_back(std::make_shared<MicrophoneService>(io, messenger_));
		services_.push_back(std::make_shared<InputService>(io, messenger_));
		services_.push_back(std::make_shared<SensorService>(io, messenger_));
		if (!S.btAddress.empty())
			services_.push_back(std::make_shared<BluetoothService>(io, messenger_));
	}

	void start()
	{
		strand_.dispatch([this, self = shared_from_this()] {
			for (auto &s : services_)
				s->start();
			control_->sendVersionRequest(promiseOn(strand_, self));
			control_->receive(self);
			schedulePing();
		});
	}
	void stop()
	{
		strand_.dispatch([this, self = shared_from_this()] {
			if (stopped_)
				return;
			stopped_ = true;
			pingTimer_.cancel();
			for (auto &s : services_)
				s->stop();
			try {
				messenger_->stop();
				transport_->stop();
				cryptor_->deinit();
			} catch (...) {
			}
		});
	}
	void setProjected(bool p) { video_->setProjected(p); }

	// --- control channel ---
	void onVersionResponse(uint16_t major, uint16_t minor, aap::shared::MessageStatus status) override
	{
		logf("phone protocol version %u.%u, status %d", major, minor, (int)status);
		if (status == aap::shared::MessageStatus::STATUS_NO_COMPATIBLE_VERSION) {
			quit("no compatible protocol version");
			return;
		}
		try {
			cryptor_->doHandshake();
			control_->sendHandshake(cryptor_->readHandshakeBuffer(), promiseOn(strand_, shared_from_this()));
			control_->receive(shared_from_this());
		} catch (const aasdk::error::Error &e) {
			onChannelError(e);
		}
	}
	void onHandshake(const aasdk::common::DataConstBuffer &payload) override
	{
		try {
			cryptor_->writeHandshakeBuffer(payload);
			if (!cryptor_->doHandshake()) {
				control_->sendHandshake(cryptor_->readHandshakeBuffer(), promiseOn(strand_, shared_from_this()));
			} else {
				logf("TLS handshake done");
				ctl::AuthResponse auth;
				auth.set_status(aap::shared::MessageStatus::STATUS_SUCCESS);
				control_->sendAuthComplete(auth, promiseOn(strand_, shared_from_this()));
			}
			control_->receive(shared_from_this());
		} catch (const aasdk::error::Error &e) {
			onChannelError(e);
		}
	}
	void onServiceDiscoveryRequest(const ctl::ServiceDiscoveryRequest &req) override
	{
		logf("service discovery from \"%s\"", req.device_name().c_str());
		handshakeDone_ = true;
		ctl::ServiceDiscoveryResponse r;
		r.set_display_name(S.name);
		r.set_driver_position(S.rightHandDrive ? ctl::DriverPosition::DRIVER_POSITION_RIGHT
						       : ctl::DriverPosition::DRIVER_POSITION_LEFT);
		r.set_probe_for_support(false);
		auto *ping = r.mutable_connection_configuration()->mutable_ping_configuration();
		ping->set_tracked_ping_count(5);
		ping->set_timeout_ms(3000);
		ping->set_interval_ms(1000);
		ping->set_high_latency_threshold_ms(200);
		auto *hu = r.mutable_headunit_info();
		hu->set_make(S.make);
		hu->set_model(S.model);
		hu->set_year("2026");
		hu->set_vehicle_id(S.vehicleId);
		hu->set_head_unit_make(S.huMake);
		hu->set_head_unit_model(S.huModel);
		hu->set_head_unit_software_build("1");
		hu->set_head_unit_software_version("0.1");
		for (auto &s : services_)
			s->fill(r);
		control_->sendServiceDiscoveryResponse(r, promiseOn(strand_, shared_from_this()));
		control_->receive(shared_from_this());
		ready_ = true;
	}
	void onAudioFocusRequest(const ctl::AudioFocusRequest &req) override
	{
		// The phone wants the audio for its own media (play pressed in Android Auto): local
		// music gives way. Prompts (transient) just mix over it.
		if (req.audio_focus_type() == ctl::AudioFocusRequestType::AUDIO_FOCUS_GAIN)
			MusicInput::get().pause("the phone took the audio");
		ctl::AudioFocusNotification resp;
		resp.set_focus_state(req.audio_focus_type() == ctl::AudioFocusRequestType::AUDIO_FOCUS_RELEASE
					     ? ctl::AudioFocusStateType::AUDIO_FOCUS_STATE_LOSS
					     : ctl::AudioFocusStateType::AUDIO_FOCUS_STATE_GAIN);
		control_->sendAudioFocusResponse(resp, promiseOn(strand_, shared_from_this()));
		control_->receive(shared_from_this());
	}
	// Local music started: tell the phone it has lost the audio, so it pauses its media as it
	// would for a car's radio.
	void musicStarted()
	{
		strand_.dispatch([this, self = shared_from_this()] {
			if (!ready_)
				return;
			logf("music: telling the phone to pause its media");
			ctl::AudioFocusNotification n;
			n.set_focus_state(ctl::AudioFocusStateType::AUDIO_FOCUS_STATE_LOSS);
			n.set_unsolicited(true);
			control_->sendAudioFocusResponse(n, promiseOn(strand_, shared_from_this()));
		});
	}
	void onByeByeRequest(const ctl::ByeByeRequest &) override
	{
		logf("phone said goodbye");
		ctl::ByeByeResponse resp;
		auto p = SendPromise::defer(strand_);
		p->then([this, self = shared_from_this()] { quit("phone ended the session"); },
			[this, self = shared_from_this()](const aasdk::error::Error &) { quit("phone ended the session"); });
		control_->sendShutdownResponse(resp, std::move(p));
	}
	void onByeByeResponse(const ctl::ByeByeResponse &) override { quit("session ended"); }
	void onBatteryStatusNotification(const ctl::BatteryStatusNotification &) override
	{
		control_->receive(shared_from_this());
	}
	void onNavigationFocusRequest(const ctl::NavFocusRequestNotification &) override
	{
		ctl::NavFocusNotification resp;
		resp.set_focus_type(ctl::NavFocusType::NAV_FOCUS_PROJECTED);
		control_->sendNavigationFocusResponse(resp, promiseOn(strand_, shared_from_this()));
		control_->receive(shared_from_this());
	}
	void onVoiceSessionRequest(const ctl::VoiceSessionNotification &) override
	{
		control_->receive(shared_from_this());
	}
	void onPingRequest(const ctl::PingRequest &req) override
	{
		lastPing_ = std::chrono::steady_clock::now();
		pingSeen_ = true;
		ctl::PingResponse resp;
		resp.set_timestamp(req.timestamp());
		control_->sendPingResponse(resp, promiseOn(strand_, shared_from_this()));
		control_->receive(shared_from_this());
	}
	void onPingResponse(const ctl::PingResponse &) override
	{
		lastPing_ = std::chrono::steady_clock::now();
		pingSeen_ = true;
		control_->receive(shared_from_this());
	}
	void onChannelError(const aasdk::error::Error &e) override
	{
		if (e.getCode() == aasdk::error::ErrorCode::OPERATION_ABORTED || stopped_)
			return;
		quit(std::string("channel error: ") + e.what());
	}

private:
	bool ready_ = false;	// service discovery answered: focus messages may be sent
	// Liveness: we ping the phone every 2 s and it pings us. A connection can wedge with
	// TCP still up (the phone stops reading); with no ping either way for 10 s the session
	// is dead, so end it and let the phone reconnect. Armed once the first ping is seen,
	// so a phone that never pings isn't cut off.
	void schedulePing()
	{
		pingTimer_.expires_from_now(boost::posix_time::seconds(2));
		pingTimer_.async_wait(strand_.wrap([this, self = shared_from_this()](const boost::system::error_code &ec) {
			if (ec || stopped_)
				return;
			auto now = std::chrono::steady_clock::now();
			if (pingSeen_ && now - lastPing_ > std::chrono::seconds(10)) {
				quit("phone stopped answering (no ping for 10 s)");
				return;
			}
			if (handshakeDone_) {
				ctl::PingRequest req;
				req.set_timestamp(std::chrono::duration_cast<std::chrono::microseconds>(
							  now.time_since_epoch()).count());
				control_->sendPingRequest(req, promiseOn(strand_, self));
			}
			schedulePing();
		}));
	}

	void quit(const std::string &why)
	{
		if (quitting_.exchange(true))
			return;
		logf("session over: %s", why.c_str());
		io_.post(onQuit_);
	}

	boost::asio::io_service &io_;
	Strand strand_;
	OnQuit onQuit_;
	aasdk::transport::ITransport::Pointer transport_;
	aasdk::messenger::ICryptor::Pointer cryptor_;
	aasdk::messenger::IMessenger::Pointer messenger_;
	std::shared_ptr<aasdk::channel::control::ControlServiceChannel> control_;
	std::shared_ptr<VideoService> video_;
	std::vector<std::shared_ptr<Service>> services_;
	bool stopped_ = false;
	std::atomic<bool> quitting_ {false};
	boost::asio::deadline_timer pingTimer_;
	std::chrono::steady_clock::time_point lastPing_;
	bool pingSeen_ = false;
	bool handshakeDone_ = false;
};

// ---------------------------------------------------------------------------------------

// For the supervisor (facia-up watch): "connected" while a phone session runs, else "idle".
static void writeState(const char *state)
{
	FILE *f = fopen("/tmp/facia-aa.state.new", "w");
	if (!f)
		return;
	fprintf(f, "%s %ld\n", state, (long)time(nullptr));
	fclose(f);
	rename("/tmp/facia-aa.state.new", "/tmp/facia-aa.state");
}

class Server {
public:
	Server(boost::asio::io_service &io)
		: io_(io), acceptor_(io, boost::asio::ip::tcp::endpoint(boost::asio::ip::tcp::v4(), S.port)),
		  signals_(io, SIGUSR1, SIGUSR2), quitSignals_(io, SIGTERM, SIGINT), quitTimer_(io) {}

	void start()
	{
		writeState("idle");
		accept();
		waitSignal();
		// Stopping: end the session first so the video layer is switched off and the
		// dashboard shows again; a dead process would leave the layer on screen.
		quitSignals_.async_wait([this](const boost::system::error_code &ec, int sig) {
			if (ec)
				return;
			logf("signal %d: stopping", sig);
			finish();
		});
		logf("listening on port %d", S.port);
	}

private:
	void accept()
	{
		auto socket = std::make_shared<boost::asio::ip::tcp::socket>(io_);
		acceptor_.async_accept(*socket, [this, socket](const boost::system::error_code &ec) {
			if (ec) {
				logf("accept: %s", ec.message().c_str());
			} else {
				if (finishing_) {
					socket->close();	// exiting: the phone connects again to the fresh process
					return;
				}
				if (session_) {
					// The phone only reconnects when it has given up on the old
					// session, so that one is stale: replace it. (It often does this
					// once, about 10 s after connecting: that replacement works.)
					logf("new connection replaces the current session");
					endSession();
				}
				socket->set_option(boost::asio::ip::tcp::no_delay(true));
				logf("phone connected from %s", socket->remote_endpoint().address().to_string().c_str());
				try {
					// A session that ends by itself (the phone hung up or went quiet) ends
					// facia-aa too, and facia-up starts a fresh one: a later session in the
					// same process once decoded fine but left a green screen (2026-12-23).
					session_ = std::make_shared<Session>(io_, tcpWrapper_, socket, [this] {
						logf("session ended: exiting for a fresh start");
						finish();
					});
					session_->start();
					g_session = session_;
					writeState("connected");
				} catch (const std::exception &e) {
					logf("can't start a session: %s (is the head-unit credential in place?)", e.what());
					session_.reset();
				}
			}
			accept();
		});
	}
	// End the session, take the picture off the screen, and exit.
	void finish()
	{
		if (finishing_)
			return;
		finishing_ = true;
		endSession();
		quitTimer_.expires_from_now(boost::posix_time::milliseconds(300));
		quitTimer_.async_wait([](const boost::system::error_code &) {
			VideoPipe::get().hideAndWait();
			_exit(0);	// worker threads are still running: skip static destructors
		});
	}
	void endSession()
	{
		if (!session_)
			return;
		session_->stop();
		auto old = session_;
		session_.reset();
		writeState("idle");
		// let the stop run before the last reference goes
		io_.post([old] {});
	}
	void waitSignal()
	{
		signals_.async_wait([this](const boost::system::error_code &ec, int sig) {
			if (ec)
				return;
			if (session_)
				session_->setProjected(sig == SIGUSR1);
			waitSignal();
		});
	}

	boost::asio::io_service &io_;
	boost::asio::ip::tcp::acceptor acceptor_;
	boost::asio::signal_set signals_;
	boost::asio::signal_set quitSignals_;
	boost::asio::deadline_timer quitTimer_;
	aasdk::tcp::TCPWrapper tcpWrapper_;
	std::shared_ptr<Session> session_;
	bool finishing_ = false;
};

static void usage(const char *argv0)
{
	fprintf(stderr,
		"usage: %s [--port N] [--bt-address AA:BB:..] [--touch /dev/input/eventN]\n"
		"          [--alsa DEVICE] [--mic DEVICE] [--phone-socket PATH] [--music-socket PATH] [--name NAME]\n"
		"          [--make M] [--model M] [--vehicle-id ID] [--hu-make M] [--hu-model M] [--driver-side left|right] [--720p | --480p | --1080p] [--60fps]\n"
		"          [--margin-w N] [--margin-h N] [--density N] [--strip N]\n"
		"The head-unit TLS credential is read from $AASDK_CREDENTIAL (default\n"
		"/mnt/sd/aa/head_unit.pem): one PEM file with the certificate and the private key.\n",
		argv0);
}

int main(int argc, char **argv)
{
	for (int i = 1; i < argc; i++) {
		std::string a = argv[i];
		auto next = [&]() -> std::string {
			if (i + 1 >= argc) {
				usage(argv[0]);
				exit(2);
			}
			return argv[++i];
		};
		if (a == "--port") S.port = std::stoi(next());
		else if (a == "--bt-address") S.btAddress = next();
		else if (a == "--touch") S.touchDevice = next();
		else if (a == "--alsa") S.alsaDevice = next();
		else if (a == "--mic") S.micDevice = next();
		else if (a == "--phone-socket") S.phoneSocket = next();
		else if (a == "--music-socket") S.musicSocket = next();
		else if (a == "--name") S.name = next();
		else if (a == "--make") S.make = next();
		else if (a == "--model") S.model = next();
		else if (a == "--vehicle-id") S.vehicleId = next();
		else if (a == "--hu-make") S.huMake = next();
		else if (a == "--hu-model") S.huModel = next();
		else if (a == "--driver-side") S.rightHandDrive = next() == "right";
		else if (a == "--480p") { S.codecW = 800; S.codecH = 480; S.marginW = 0; S.marginH = 12; }
		else if (a == "--720p") { S.codecW = 1280; S.codecH = 720; S.marginW = 52; S.marginH = 0; }
		else if (a == "--1080p") { S.codecW = 1920; S.codecH = 1080; S.marginW = 77; S.marginH = 0; }
		else if (a == "--60fps") S.fps60 = true;
		else if (a == "--margin-w") S.marginW = std::stoi(next());
		else if (a == "--margin-h") S.marginH = std::stoi(next());
		else if (a == "--density") S.density = std::stoi(next());
		else if (a == "--strip") S.strip = std::stoi(next());
		else { usage(argv[0]); return 2; }
	}
	if (S.strip > 0 && S.strip < S.screenH / 2) {
		// the picture's shape: full width, the panel's height less the strip
		int uiH = S.codecW * S.visH() / S.screenW & ~1;
		if (uiH <= S.codecH) {
			S.marginW = 0;
			S.marginH = S.codecH - uiH;
		}
	} else {
		S.strip = 0;
	}
	setvbuf(stderr, nullptr, _IOLBF, 0);
	signal(SIGPIPE, SIG_IGN);
	signal(SIGHUP, SIG_IGN);	// keep running when the shell that started us goes away

	boost::asio::io_service io;
	boost::asio::io_service::work work(io);
	Server server(io);
	server.start();
	PhoneInput::start();
	Mixer::get().onCall = [] { MusicInput::get().pause("a call"); };
	MusicInput::get().onPlay = [] {
		if (auto s = g_session.lock())
			s->musicStarted();
	};
	MusicInput::get().start();

	std::vector<std::thread> threads;
	for (int i = 0; i < 3; i++)
		threads.emplace_back([&io] {
			for (;;) {
				try {
					io.run();
					break;
				} catch (const std::exception &e) {
					logf("io: %s", e.what());
				}
			}
		});
	for (auto &t : threads)
		t.join();
	return 0;
}
