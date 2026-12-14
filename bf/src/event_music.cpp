// Community Night 1 (TekRantGaming, 3 Dec 2026; an event): the song the server streams to every player during a Night
// Ops storm (server/community_night.py), played in the game's own sound, and the sky lit as a disco by its beats
// (NativeXRenderer SetDisco: the clouds, the horizon, the distance and ground fog, the storm and the lightning, in the
// beat's colour). The game ships none of the song: the server sends it, MP3 frames of 24 ms each with their look
// (tools/community_night/encode_music.py: the bass, mids and highs, the beats and bars), so every player's sky follows
// the same beats. No player controls ("People know what they're in for when they're joining this"): the master volume
// only.
//
// The comms thread (comms.cpp) hands the packets in (EventMusicPacket) and decodes the frames in order a little ahead
// (EventMusicPump); the game's sound thread takes 256 samples at a time into its frame (EventMusicFrame, from
// audio_settings.cpp) after a quarter second is buffered, and from the frame playing sets the sky.
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <chrono>
#include <deque>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include <native_x_renderer/native_x_renderer.h>
#include <rex/cvar.h>
#include <rex/logging.h>

extern "C" {
#include "libavcodec/avcodec.h"
#include "libavutil/frame.h"
#include "libavutil/samplefmt.h"
}

REXCVAR_DECLARE(double, bf_master_volume);  // audio_settings.cpp

namespace bf1943 {
bool InMatch();  // auto_join.cpp

namespace {
constexpr int kRate = 48000, kFrameSamples = 1152, kLook = 6;
constexpr size_t kPrebuffer = 12;    // frames buffered before it plays: 0.29 s (the network's jitter)
constexpr size_t kMostBuffered = 50;  // 1.2 s: more (the server's clock a little faster than this sound card's) drops
constexpr double kSilentStop = 3.0;  // no packet for this long: faded out (the player left, the server went)

// The beats' colours (linear, saturated), one a beat in this order; the sky's top takes the one three on.
constexpr float kColours[8][3] = {
    {1.0f, 0.0f, 0.75f},  // magenta
    {0.0f, 0.85f, 1.0f},  // cyan
    {1.0f, 0.8f, 0.0f},   // yellow
    {0.15f, 0.25f, 1.0f}, // blue
    {0.1f, 1.0f, 0.2f},   // green
    {1.0f, 0.3f, 0.0f},   // orange
    {0.6f, 0.1f, 1.0f},   // purple
    {1.0f, 0.05f, 0.1f},  // red
};
// The neon80s theme's beats (TekRantGaming, 3 Dec 2026: "80s retro Far Cry Blood Dragon ... the neon colours, you
// know, the purple"): pinks, purples and cyans only.
constexpr float kNeonColours[8][3] = {  // (pinks and purples: cn1_t13's cyan and blue beats read as a plain night's
                                        // sky, not Blood Dragon's, and cn1_t16's softened cyan a grey-blue; the cyan is
                                        // the lighthouse's and the lamps'. A quarter toward white, TekRantGaming on
                                        // cn1_t14: "a little too dark and too intense")
    {1.0f, 0.25f, 0.775f},  // hot pink
    {0.663f, 0.25f, 1.0f},  // violet
    {1.0f, 0.362f, 0.588f}, // neon rose
    {0.8f, 0.55f, 1.0f},    // lavender
    {0.887f, 0.25f, 1.0f},  // purple
    {1.0f, 0.475f, 0.887f}, // pink
    {0.588f, 0.31f, 1.0f},  // deep violet
    {1.0f, 0.25f, 1.0f},    // magenta
};
constexpr double kThemeHold = 6.0;  // the theme's look stays this long after its last packet (a song's change: 2 s)

struct Decoded {
  std::array<float, kFrameSamples * 2> lr{};
  uint8_t look[kLook] = {};
  uint32_t index = 0;
};

struct Raw {
  std::vector<uint8_t> mp3;
  uint8_t look[kLook] = {};
};

// Shared between the comms thread and the sound thread.
struct Shared {
  std::mutex mutex;
  std::deque<Decoded> ready;
  bool playing = false;  // the server's state (false: fade out)
  float gain = 0.0f;     // the server's gain for the song
  uint16_t play = 0;
  double last_packet = -1.0;
  uint32_t flush = 0;  // a new play: the sound thread lets go of what it was playing
  uint8_t theme = 0;   // the server's map theme (1 neon80s; packet version 2)
  bool disco = true;   // the beats light the sky (version 2's flag 1; always in version 1)
  uint8_t show = 0;    // Wake Island's show: the look (flags' bits 1 and 2; NativeXRenderer Disco::show)
  std::chrono::steady_clock::time_point theme_until{};  // the theme's look held to then
} g;

// The comms thread's own.
struct Receiver {
  std::map<uint32_t, Raw> raw;
  uint32_t next = 0;
  bool have_next = false;
  uint16_t play = 0;
  bool any = false;
  AVCodecContext* ctx = nullptr;
  AVPacket* packet = nullptr;
  AVFrame* frame = nullptr;
  uint8_t last_look[kLook] = {};
  int decoded = 0, concealed = 0, dropped = 0;
  double said_at = 0.0;
} r;

// The sound thread's own.
struct Player {
  bool started = false;  // the buffer filled and it plays (false: waiting for kPrebuffer)
  size_t at = 0;         // the sample within ready.front()
  float fade = 0.0f;     // 0 to 1
  float pulse = 0.0f, bass = 0.0f, high = 0.0f, bolt = 0.0f;
  uint32_t beat = 0, flash_beat = 0, bar = 0;
  uint32_t flush = 0;
  float colour[3] = {}, colour2[3] = {};
  float theme_fade = 0.0f;  // the theme's look, 0 to 1 (its own fade: on in 1.5 s, off in 3 s)
  uint8_t theme = 0;
  uint8_t show = 0;  // the show's look (held through its fade out)
  uint32_t song_beat = 0;
  bool sent = false;  // the renderer holds a look of ours (SetDisco once more to clear it)
  std::atomic<int> underruns{0};
  uint32_t last_index = 0;
#if defined(BF_DEV_TOOLS)
  std::string out_path;  // BF_DEV_EVENT_MUSIC_OUT=<file.wav>: what was mixed in, at full volume
  std::vector<int16_t> out;
#endif
} p;

bool OpenDecoder() {
  if (r.ctx) return true;
  const AVCodec* codec = avcodec_find_decoder(AV_CODEC_ID_MP3);
  r.ctx = codec ? avcodec_alloc_context3(codec) : nullptr;
  r.packet = av_packet_alloc();
  r.frame = av_frame_alloc();
  if (!r.ctx || !r.packet || !r.frame || avcodec_open2(r.ctx, codec, nullptr) != 0) {
    REXLOG_WARN("BF event music: no MP3 decoder");
    avcodec_free_context(&r.ctx);
    return false;
  }
  return true;
}

// One frame's MP3 bytes to 1152 stereo samples (silence where the decoder gives none).
void DecodeOne(const Raw& in, Decoded& out) {
  if (!OpenDecoder() || in.mp3.empty()) return;
  if (av_new_packet(r.packet, int(in.mp3.size())) != 0) return;
  std::memcpy(r.packet->data, in.mp3.data(), in.mp3.size());
  int at = 0;
  if (avcodec_send_packet(r.ctx, r.packet) == 0) {
    while (avcodec_receive_frame(r.ctx, r.frame) == 0) {
      const int ch = std::max(1, r.frame->channels);
      const auto fmt = AVSampleFormat(r.frame->format);
      for (int i = 0; i < r.frame->nb_samples && at < kFrameSamples; ++i, ++at)
        for (int c = 0; c < 2; ++c) {
          const int k = std::min(c, ch - 1);
          float v = 0.0f;
          if (fmt == AV_SAMPLE_FMT_FLTP) v = reinterpret_cast<const float*>(r.frame->extended_data[k])[i];
          else if (fmt == AV_SAMPLE_FMT_FLT) v = reinterpret_cast<const float*>(r.frame->extended_data[0])[i * ch + k];
          else if (fmt == AV_SAMPLE_FMT_S16P) v = reinterpret_cast<const int16_t*>(r.frame->extended_data[k])[i] / 32768.0f;
          else if (fmt == AV_SAMPLE_FMT_S16) v = reinterpret_cast<const int16_t*>(r.frame->extended_data[0])[i * ch + k] / 32768.0f;
          out.lr[size_t(at) * 2 + c] = v;
        }
    }
  }
  av_packet_unref(r.packet);
}

void Push(Decoded&& d) {
  std::lock_guard lock(g.mutex);
  if (g.ready.size() >= kMostBuffered) g.ready.pop_front(), ++r.dropped;
  g.ready.push_back(std::move(d));
}

uint16_t U16(const uint8_t* b) { return uint16_t(b[0] << 8 | b[1]); }
uint32_t U32(const uint8_t* b) { return uint32_t(b[0]) << 24 | uint32_t(b[1]) << 16 | uint32_t(b[2]) << 8 | b[3]; }

#if defined(BF_DEV_TOOLS)
void WriteWav(const std::string& path, const std::vector<int16_t>& lr) {
  std::ofstream f(path, std::ios::binary);
  const uint32_t bytes = uint32_t(lr.size() * 2);
  auto u32 = [&](uint32_t v) { f.write(reinterpret_cast<const char*>(&v), 4); };
  auto u16 = [&](uint16_t v) { f.write(reinterpret_cast<const char*>(&v), 2); };
  f.write("RIFF", 4), u32(36 + bytes), f.write("WAVEfmt ", 8), u32(16), u16(1), u16(2), u32(kRate), u32(kRate * 4),
      u16(4), u16(16), f.write("data", 4), u32(bytes);
  f.write(reinterpret_cast<const char*>(lr.data()), bytes);
}
#endif
}  // namespace

// The server's C_MUSIC (13; comms.cpp): version, state, the play's number, the gain, how many frames, (version 2) the
// map's theme and the flags (1: the beats' disco), then the frames (each its number, its MP3 bytes' length, its look,
// the bytes).
void EventMusicPacket(const uint8_t* b, size_t n, double now) {
  if (n < 9 || (b[0] != 1 && b[0] != 2) || (b[0] == 2 && n < 11)) return;
  const uint8_t theme = b[0] == 2 ? b[9] : 0;
  const bool disco = b[0] == 2 ? (b[10] & 1) != 0 : true;
  const uint8_t show = b[0] == 2 ? uint8_t((b[10] >> 1) & 7) : 0;  // (bits 1 to 3: 4 the Christmas show, D611)
  const bool playing = b[1] == 1;
  const uint16_t play = U16(b + 2);
  float gain;
  {
    const uint32_t bits = U32(b + 4);
    std::memcpy(&gain, &bits, 4);
  }
  const int count = b[8];
  if (!std::isfinite(gain)) gain = 0.0f;
  gain = std::clamp(gain, 0.0f, 4.0f);
  if (playing && (!r.any || play != r.play)) {
    // A new play (or the first heard): from its frames on, what was waiting from the last let go.
    r.raw.clear(), r.have_next = false, r.play = play, r.any = true;
    std::lock_guard lock(g.mutex);
    g.ready.clear(), ++g.flush;
    REXLOG_INFO("BF event music: the server's song, play {}", play);
  }
  {
    std::lock_guard lock(g.mutex);
    if (play == r.play || !playing) {
      if (g.playing != playing)
        REXLOG_INFO("BF event music: {} (play {})", playing ? "playing" : "stopped by the server", play);
      g.playing = playing, g.play = play;
      if (playing) g.gain = gain;
    }
    g.last_packet = now;
    if (g.theme != theme) REXLOG_INFO("BF event music: the map's theme {}", theme);
    g.theme = theme;
    if (play == r.play || !playing) {
      if (g.show != show && playing) REXLOG_INFO("BF event music: the show's look {}", show);
      g.disco = disco;
      if (playing) g.show = show;  // (a stop keeps the look for its fade)
    }
    if (theme) g.theme_until = std::chrono::steady_clock::now() + std::chrono::milliseconds(int(kThemeHold * 1000));
  }
  if (!playing || play != r.play) return;
  size_t at = b[0] == 2 ? 11 : 9;
  for (int k = 0; k < count; ++k) {
    if (at + 6 + kLook > n) return;
    const uint32_t index = U32(b + at);
    const uint16_t len = U16(b + at + 4);
    if (at + 6 + kLook + len > n || len > 1500) return;
    if (!r.have_next) r.next = index, r.have_next = true;
    if (index >= r.next && !r.raw.count(index) && index - r.next < 200) {
      Raw& w = r.raw[index];
      std::memcpy(w.look, b + at + 6, kLook);
      w.mp3.assign(b + at + 6 + kLook, b + at + 6 + kLook + len);
    }
    at += 6 + kLook + len;
  }
}

// The comms thread, each step: the frames decoded in order (a frame lost twice over passed as silence once a few
// after it are here), and a stream gone quiet stopped.
void EventMusicPump(double now) {
  {
    std::lock_guard lock(g.mutex);
    if (g.playing && g.last_packet >= 0.0 && now - g.last_packet > kSilentStop) {
      g.playing = false;
      REXLOG_INFO("BF event music: nothing from the server for {:.0f} s: faded out", now - g.last_packet);
    }
  }
  while (r.have_next && !r.raw.empty()) {
    auto it = r.raw.begin();
    Decoded d;
    if (it->first == r.next) {
      DecodeOne(it->second, d);
      std::memcpy(d.look, it->second.look, kLook);
      std::memcpy(r.last_look, it->second.look, kLook);
      r.raw.erase(it);
      ++r.decoded;
    } else if (it->first > r.next + 3) {
      std::memcpy(d.look, r.last_look, kLook);
      d.look[3] = 0;  // (no beat in a lost frame)
      ++r.concealed;
    } else {
      break;  // the next may still come
    }
    d.index = r.next++;
    Push(std::move(d));
  }
  if (now - r.said_at > 30.0 && r.decoded) {
    r.said_at = now;
    size_t ready;
    {
      std::lock_guard lock(g.mutex);
      ready = g.ready.size();
    }
    REXLOG_INFO("BF event music: {} frames decoded, {} lost, {} dropped (ahead), {} buffered, {} underruns", r.decoded,
                r.concealed, r.dropped, ready, p.underruns.load());
  }
}

// Leaving the server (comms.cpp Leave): everything let go; the sky's disco ends with the fade.
void EventMusicReset() {
  r.raw.clear(), r.have_next = false, r.any = false;
  std::lock_guard lock(g.mutex);
  g.playing = false, g.theme = 0;
}

// The game's sound thread, each frame it hands the system (audio_settings.cpp, after the weather's): `frame` its 256
// samples of each of the 6 channels one after the other. The song in the front speakers and, softer, the back ones,
// at the server's gain and the master volume, faded in over half a second and out over two.
// D612: the server's song is heard now (playing, or fading out): the Christmas event's own carols and jingles keep
// quiet meanwhile (christmas_audio.cpp). Set by EventMusicFrame on the sound thread.
std::atomic<bool> g_event_music_heard{false};
bool EventMusicHeard() { return g_event_music_heard.load(std::memory_order_relaxed); }

void EventMusicFrame(float* frame, int samples) {
  samples = std::min(samples, 256);
#if defined(BF_DEV_TOOLS)
  static const bool dev_init = [] {
    if (const char* v = std::getenv("BF_DEV_EVENT_MUSIC_OUT")) p.out_path = v;
    return true;
  }();
  (void)dev_init;
#endif
  float mix[2][256] = {};
  bool any = false, beats = true;
  float gain;
  {
    std::lock_guard lock(g.mutex);
    if (p.flush != g.flush) p.flush = g.flush, p.started = false, p.at = 0;
    const bool want = g.playing && InMatch();
    g_event_music_heard.store(want || p.fade > 0.0f, std::memory_order_relaxed);  // D612
    // The map's theme (neon80s): its own fade, held through a song's change (kThemeHold), so the look never dips.
    const bool theme_on = g.theme && InMatch() && std::chrono::steady_clock::now() < g.theme_until;
    if (g.theme) p.theme = g.theme;
    const float tdt = float(samples) / kRate;
    p.theme_fade = std::clamp(p.theme_fade + (theme_on ? tdt / 1.5f : -tdt / 3.0f), 0.0f, 1.0f);
    beats = g.disco;
    p.show = g.show;
    if (!want && p.fade <= 0.0f) {
      if (!g.playing) g.ready.clear();
      p.started = false, p.at = 0;
      p.pulse = p.bass = p.bolt = 0.0f;
      if (p.theme_fade > 0.0f || p.sent) {
        native_x_renderer::Disco d{};
        d.theme = p.theme_fade > 0.0f ? p.theme : 0u, d.theme_amount = p.theme_fade;
        native_x_renderer::SetDisco(d);
        p.sent = p.theme_fade > 0.0f;
      }
      return;
    }
    if (!p.started && g.ready.size() >= kPrebuffer) p.started = true;
    gain = g.gain;
    const float dt = 1.0f / kRate;
    for (int i = 0; i < samples; ++i) {
      if (!p.started || g.ready.empty()) {
        if (p.started) p.started = false, ++p.underruns;  // ran dry: waits for the buffer again
        // (quiet as it waits: the fade falls; a gap, not a click)
        p.fade = std::max(0.0f, p.fade - dt / 0.05f);
        continue;
      }
      Decoded& d = g.ready.front();
      if (p.at == 0) {
        // A new frame: its look.
        const uint8_t* lk = d.look;
        p.last_index = d.index;
        const uint32_t beat = U16(lk + 4);
        p.song_beat = beat;
        if (lk[3] & 1) {  // a beat: its colour, and the light; a bar's first beat brightest
          p.pulse = std::max(p.pulse, (lk[3] & 2) ? 1.0f : 0.75f);
          p.beat = beat, ++p.flash_beat;
          if (lk[3] & 2) p.bolt = 1.0f, ++p.bar;  // a bar's first beat: its lightning bolt
          const auto& tab = p.theme == 1 ? kNeonColours : kColours;
          const float* c = tab[beat % 8];
          const float* c2 = tab[(beat + 3) % 8];
          std::memcpy(p.colour, c, sizeof(p.colour)), std::memcpy(p.colour2, c2, sizeof(p.colour2));
        } else if (p.colour[0] + p.colour[1] + p.colour[2] <= 0.0f) {
          const auto& tab = p.theme == 1 ? kNeonColours : kColours;
          std::memcpy(p.colour, tab[beat % 8], sizeof(p.colour));
          std::memcpy(p.colour2, tab[(beat + 3) % 8], sizeof(p.colour2));
        }
        if (lk[3] & 4) p.pulse = std::max(p.pulse, 0.55f);  // a kick
        p.bass += (lk[0] / 255.0f - p.bass) * 0.5f, p.high += (lk[2] / 255.0f - p.high) * 0.5f;
      }
      const float want_fade = want ? 1.0f : 0.0f;
      p.fade += std::clamp(want_fade - p.fade, -dt / 2.0f, dt / 0.5f);
      mix[0][i] = d.lr[p.at * 2], mix[1][i] = d.lr[p.at * 2 + 1];
      any = true;
      if (++p.at >= kFrameSamples) p.at = 0, g.ready.pop_front();
      p.pulse *= 1.0f - dt / 0.16f;  // (about 0.16 s to fade: e^-1 each 160 ms)
      p.bolt *= 1.0f - dt / 0.12f;
    }
  }
  const float master = float(std::clamp(REXCVAR_GET(bf_master_volume), 0.0, 100.0) / 100.0);
  const float v = gain * p.fade * p.fade * master;
  if (any) {
    for (int i = 0; i < samples; ++i) {
      const float l = mix[0][i] * v, rr = mix[1][i] * v;
      frame[0 * 256 + i] += l, frame[1 * 256 + i] += rr;  // front left and right
      frame[4 * 256 + i] += l * 0.35f, frame[5 * 256 + i] += rr * 0.35f;  // back left and right
    }
  }
#if defined(BF_DEV_TOOLS)
  if (!p.out_path.empty()) {
    for (int i = 0; i < samples; ++i)
      for (int c = 0; c < 2; ++c)
        p.out.push_back(int16_t(std::lround(std::clamp(mix[c][i] * gain * p.fade * p.fade, -1.0f, 1.0f) * 32767.0f)));
    static size_t written = 0;
    if (p.out.size() - written >= size_t(kRate) * 2 * 5) written = p.out.size(), WriteWav(p.out_path, p.out);
  }
#endif
  native_x_renderer::Disco disco{};
  disco.amount = beats ? p.fade : 0.0f;  // (a song without the disco: the theme's look alone)
  disco.theme = p.theme_fade > 0.0f ? p.theme : 0u, disco.theme_amount = p.theme_fade;
  p.sent = true;
  std::memcpy(disco.color, p.colour, sizeof(disco.color));
  std::memcpy(disco.color2, p.colour2, sizeof(disco.color2));
  disco.pulse = std::clamp(p.pulse, 0.0f, 1.0f);
  disco.bass = p.bass, disco.high = p.high;
  disco.beat = p.flash_beat;
  disco.bolt = p.bolt > 0.02f ? std::clamp(p.bolt, 0.0f, 1.0f) : 0.0f;
  disco.bar = p.bar;
  disco.show = p.show, disco.show_amount = p.show ? p.fade : 0.0f;
  disco.song_time = float((double(p.last_index) * kFrameSamples + double(p.at)) / kRate);
  disco.song_beat = p.song_beat;
  native_x_renderer::SetDisco(disco);
}

#if defined(BF_DEV_TOOLS)
// BF_DEV_EVENT_MUSIC=<file.bfmusic> (tests, no server): the comms thread plays the server's part from the file, as
// community_night.py sends it (each frame twice, on its time), from BF_DEV_EVENT_MUSIC_DELAY seconds (default 5) into
// the first match, looping; BF_DEV_EVENT_MUSIC_LOSS=<0 to 1> drops that share of the packets (the loss's test);
// BF_DEV_EVENT_MUSIC_FLAGS=<n> sends version 2's flags (Wake Island's show: 1 the disco, the look times 2) and
// BF_DEV_EVENT_MUSIC_SEEK=<seconds> starts that far into the song.
void EventMusicDevFeed(double now) {
  static const char* path = std::getenv("BF_DEV_EVENT_MUSIC");
  if (!path || !*path) return;
  static std::vector<std::vector<uint8_t>> frames;  // each: its look, then its MP3 bytes
  static double frame_s = 0.0, start = -1.0, loss = 0.0;
  static float gain = 0.0f;
  static uint32_t sent = 0;
  static int flags = -1;
  static std::vector<uint8_t> last;
  static bool loaded = [] {
    std::ifstream f(path, std::ios::binary);
    std::vector<uint8_t> d((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (d.size() < 28 || std::memcmp(d.data(), "BFMUSIC1", 8) != 0) {
      REXLOG_WARN("BF event music: BF_DEV_EVENT_MUSIC {} is not a .bfmusic", path);
      return false;
    }
    const uint32_t rate = U32(d.data() + 8), samples = U32(d.data() + 12), count = U32(d.data() + 16);
    const uint32_t gbits = U32(d.data() + 24);
    std::memcpy(&gain, &gbits, 4);
    frame_s = double(samples) / rate;
    size_t at = 28;
    for (uint32_t i = 0; i < count && at + 2 + kLook <= d.size(); ++i) {
      const uint16_t n = U16(d.data() + at);
      frames.emplace_back(d.begin() + at + 2, d.begin() + std::min(d.size(), at + 2 + kLook + n));
      at += 2 + kLook + n;
    }
    if (const char* v = std::getenv("BF_DEV_EVENT_MUSIC_LOSS")) loss = std::clamp(std::atof(v), 0.0, 1.0);
    if (const char* v = std::getenv("BF_DEV_EVENT_MUSIC_FLAGS"); v && *v) flags = std::clamp(std::atoi(v), 0, 255);
    if (const char* v = std::getenv("BF_DEV_EVENT_MUSIC_SEEK"); v && *v) sent = uint32_t(std::max(0.0, std::atof(v)) / frame_s);
    REXLOG_INFO("BF event music: BF_DEV_EVENT_MUSIC {}: {} frames, gain {:.3f}, loss {:.0f}%", path, frames.size(), gain,
                loss * 100);
    return !frames.empty();
  }();
  if (!loaded) return;
  if (start < 0.0) {
    static double match_at = -1.0;
    if (!InMatch()) return;
    if (match_at < 0.0) match_at = now;
    const char* v = std::getenv("BF_DEV_EVENT_MUSIC_DELAY");
    if (now - match_at < (v ? std::atof(v) : 5.0)) return;
    start = now - sent * frame_s;
    REXLOG_INFO("BF event music: BF_DEV_EVENT_MUSIC starts (frame {}, flags {})", sent, flags);
  }
  const uint32_t due = uint32_t((now - start) / frame_s) + 1;
  static uint32_t seed = 12345;
  while (sent < due) {
    const std::vector<uint8_t>& f = frames[sent % frames.size()];
    std::vector<uint8_t> cur(6);
    cur[0] = uint8_t(sent >> 24), cur[1] = uint8_t(sent >> 16), cur[2] = uint8_t(sent >> 8), cur[3] = uint8_t(sent);
    const uint16_t len = uint16_t(f.size() - kLook);
    cur[4] = uint8_t(len >> 8), cur[5] = uint8_t(len);
    cur.insert(cur.end(), f.begin(), f.end());
    std::vector<uint8_t> body = {uint8_t(flags >= 0 ? 2 : 1), 1, 0, 1};
    uint32_t gb;
    std::memcpy(&gb, &gain, 4);
    for (int k = 3; k >= 0; --k) body.push_back(uint8_t(gb >> (k * 8)));
    body.push_back(uint8_t(last.empty() ? 1 : 2));
    if (flags >= 0) body.push_back(0), body.push_back(uint8_t(flags));  // (version 2: the theme, the flags)
    body.insert(body.end(), last.begin(), last.end());
    body.insert(body.end(), cur.begin(), cur.end());
    seed = seed * 1664525u + 1013904223u;
    if (double(seed >> 8) / double(1 << 24) >= loss) EventMusicPacket(body.data(), body.size(), now);
    last = std::move(cur), ++sent;
  }
  EventMusicPump(now);
}
#endif

}  // namespace bf1943
