// The weather's sounds (D512; the user, 14 Dec 2026: "Make sure we get the proper AtmosphereKit weather audio hooked up
// too. This will replace our current weather audio"): the measured sound set over the measured CC0 set of recordings,
// as WeatherSphere's sound_set.rs plays it (AtmosphereKit's weather_sounds_sample.json; its docs/runtime.md sections 8
// and 8.1): the rain's and the wind's beds on four world axes, rain hits in light rain, the far rumble by the thunder,
// each strike's thunder 0.15 s a km after it, and the whole quieter and low-passed under shelter. No ducking: the game's
// own loudness never turns the weather down ("get rid of it and use the atmospherekit audio as it's measured to be
// used"). Until 14 Dec (D512) our own recordings (Rain_*.mp3, Wind_*.mp3, the thunders) through port/weather_mix.
//
// This file is the set's adapter to the game: the files' decoding (Ogg pages read here, Vorbis by the SDK's FFmpeg's
// decoder built into bf_vorbis), the threads, the volume and what the renderer says. The files ship in
// data\sounds\weather next to bf1943.exe (WeatherSphere's data/sounds/weather, CC0: its NOTICE.md).
//
// The world is NativeXRenderer's (CurrentWorldState: a match's server's, or the player's own settings) and the strikes
// are the sky's own (LightningStrikes: the same flashes the sky lights). The clips are decoded into 48 kHz stereo and
// mixed into the game's own 5.1 as it goes to the system (audio_settings.cpp's XAudioSubmitRenderDriverFrame) at
// Master x Weather volume (not Effects: the Weather slider alone sets it, live). The whole fades out and in as the
// reference data's state mixes do: dead or on the deploy screen 2.5 s out and 2.5 s in; out of a match, between rounds
// or under our menus 1 s out and 2.5 s in. A clip is decoded the first time it is wanted and let go a minute after its
// sounds are silent.

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

#include <SDL3/SDL.h>  // the news window's storm: a sound stream of its own
#include <native_x_renderer/native_x_renderer.h>
#include <rex/cvar.h>

#include "audio_devices.h"
#include "capture_points.h"
#include "port/weather_mix.h"  // Resample, StrikeShot, the storm's aim (WeatherSphere: LICENSE-WeatherSphere.md)
#include "weathersphere.h"     // WeatherSphere's Rust core, through its C interface (LICENSE-WeatherSphere.md)
#include "news_video.h"

namespace bf1943 {
extern std::atomic<float> g_sea_level;  // shader_prep.cpp: the level's water height (NaN: not known yet)
}  // namespace bf1943
#include <rex/logging.h>

extern "C" {
#include "libavcodec/avcodec.h"
#include "libavutil/frame.h"
#include "libavutil/mem.h"
#include "libavutil/samplefmt.h"
// The SDK's FFmpeg's Vorbis decoder, built into bf_vorbis (CMakeLists.txt): not in the SDK's codec list, so taken by
// name.
extern AVCodec ff_vorbis_decoder;
}

REXCVAR_DEFINE_DOUBLE(bf_weather_volume, 100.0, "BF1943/Audio",
                      "How loud the weather's sounds are (rain, wind, thunder), 0 to 100 (%)");
REXCVAR_DECLARE(double, bf_master_volume);   // audio_settings.cpp

namespace bf1943 {
bool InMatch();                                // auto_join.cpp
bool LocalOnFoot();                            // look.cpp
bool LocalSeatedNow();                         // hud_glyphs.cpp
extern std::atomic<bool> g_game_audio_muted;   // audio_settings.cpp: our menus mute the game
std::filesystem::path ExecutableDir();         // shader_prep.cpp

namespace {
namespace fs = std::filesystem;
using namespace ::weathersphere;  // kRate, Wave, Resample, StrikeShot

// Between two rounds (TekRantGaming, 20 Nov 2026: after a full storm "the game would end and load the next match ... you
// could hear the storm. And then once you were in, you could actually see the storm, and then the clouds would begin to
// retreat"): from a round's end (WeatherRoundOver) or the next level's load (WeatherLevelLoading) until that level is
// in (WeatherLevelIn) the weather is silent; the steady clock's ticks since then, 0 while a round runs.
std::atomic<int64_t> g_between_since{0};
// D221's window: once the next level is in, the match's world is taken at once (not eased) this long, so a host that
// says the new round's weather a few seconds after the load (it reads the round from its server each second) still
// shows its first frame clear.
constexpr double kNewRoundSettle = 20.0;
// A round's end with no next level after this long (a server that stays on its end of round screen): the weather's
// sounds again.
constexpr double kBetweenAtMost = 180.0;
// D512: the reference data's state mixes (AtmosphereKit docs/runtime.md section 8.1): dead or on the deploy screen the
// weather fades out over 2.5 s and back in over 2.5 s; leaving for the menus (here: out of a match, between rounds,
// our menus up) out over 1 s and in over 2.5 s.
constexpr float kDeadOut = 2.5f, kDeadIn = 2.5f, kMenuOut = 1.0f, kMenuIn = 2.5f;
// D300: the match's wind blows toward -(6, 3) of x and z (sky.cpp MatchWindWay): it comes from +(6, 3).
constexpr float kUpwind[2] = {0.894427f, 0.447214f};

int64_t SteadyTicks() { return std::chrono::steady_clock::now().time_since_epoch().count(); }

#if defined(BF_DEV_TOOLS)
// BF_DEV_WEATHER_SOUND_LOG=1 (tests, which run with the volume at 0): the weather mixed at full volume (the master and
// weather volumes taken as 100, unless BF_DEV_WEATHER_SOUND_VOLUMES says otherwise) but never given to the speakers:
// logged each second, and recorded to BF_DEV_WEATHER_SOUND_OUT's file at its real level, while the PC stays silent.
const bool g_test_sound = [] {
  const char* v = std::getenv("BF_DEV_WEATHER_SOUND_LOG");
  return v && *v == '1';
}();
#else
constexpr bool g_test_sound = false;
#endif

// An Ogg Vorbis file at `path` as 48 kHz stereo (a mono file doubled; linear resampling from the files' 44.1 kHz).
// The Ogg pages are read here (the first logical stream only): its first three packets are the Vorbis headers (given
// to the decoder Xiph-laced), the rest its audio, cut to the last page's granule position (the file's own length).
bool DecodeOgg(const fs::path& path, Wave& out) {
  std::ifstream f(path, std::ios::binary);
  if (!f) return false;
  const std::vector<uint8_t> file((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
  std::vector<std::vector<uint8_t>> packets;
  std::vector<uint8_t> part;
  int64_t last_granule = -1;
  uint32_t serial = 0;
  bool first = true;
  for (size_t at = 0; at + 27 <= file.size();) {
    if (std::memcmp(&file[at], "OggS", 4) != 0) return false;
    const uint8_t segments = file[at + 26];
    if (at + 27 + segments > file.size()) return false;
    int64_t granule;
    uint32_t page_serial;
    std::memcpy(&granule, &file[at + 6], 8);
    std::memcpy(&page_serial, &file[at + 14], 4);
    if (first) serial = page_serial, first = false;
    size_t data = at + 27 + segments;
    const bool ours = page_serial == serial;
    for (uint8_t k = 0; k < segments; ++k) {
      const uint8_t len = file[at + 27 + k];
      if (data + len > file.size()) return false;
      if (ours) {
        part.insert(part.end(), file.begin() + ptrdiff_t(data), file.begin() + ptrdiff_t(data + len));
        if (len < 255) packets.push_back(std::move(part)), part.clear();
      }
      data += len;
    }
    if (ours && granule >= 0) last_granule = granule;
    at = data;
  }
  if (packets.size() < 4) return false;
  // The headers Xiph-laced: 2, the first two's lengths in 255s and a rest, then the three.
  std::vector<uint8_t> extra{2};
  for (int h = 0; h < 2; ++h) {
    size_t n = packets[size_t(h)].size();
    for (; n >= 255; n -= 255) extra.push_back(255);
    extra.push_back(uint8_t(n));
  }
  for (int h = 0; h < 3; ++h) extra.insert(extra.end(), packets[size_t(h)].begin(), packets[size_t(h)].end());
  AVCodecContext* ctx = avcodec_alloc_context3(&ff_vorbis_decoder);
  AVPacket* packet = av_packet_alloc();
  AVFrame* frame = av_frame_alloc();
  std::vector<float> lr;  // at the file's own rate
  int rate = 0;
  bool ok = ctx && packet && frame;
  if (ok) {
    ctx->extradata = static_cast<uint8_t*>(av_mallocz(extra.size() + AV_INPUT_BUFFER_PADDING_SIZE));
    ok = ctx->extradata != nullptr;
    if (ok) std::memcpy(ctx->extradata, extra.data(), extra.size()), ctx->extradata_size = int(extra.size());
  }
  ok = ok && avcodec_open2(ctx, &ff_vorbis_decoder, nullptr) == 0;
  auto take = [&] {
    while (avcodec_receive_frame(ctx, frame) == 0) {
      rate = frame->sample_rate;
      const int ch = std::max(1, frame->channels);
      if (AVSampleFormat(frame->format) != AV_SAMPLE_FMT_FLTP) continue;
      for (int i = 0; i < frame->nb_samples; ++i)
        for (int c = 0; c < 2; ++c) lr.push_back(reinterpret_cast<const float*>(frame->extended_data[std::min(c, ch - 1)])[i]);
    }
  };
  if (ok) {
    std::vector<uint8_t> padded;
    for (size_t k = 3; k < packets.size(); ++k) {
      padded.assign(packets[k].begin(), packets[k].end());
      padded.resize(packets[k].size() + AV_INPUT_BUFFER_PADDING_SIZE, 0);
      packet->data = padded.data(), packet->size = int(packets[k].size());
      if (avcodec_send_packet(ctx, packet) == 0) take();
    }
    avcodec_send_packet(ctx, nullptr);
    take();
  }
  av_frame_free(&frame);
  av_packet_free(&packet);
  avcodec_free_context(&ctx);
  if (!ok || rate <= 0 || lr.size() < 4) return false;
  if (last_granule > 0 && size_t(last_granule) * 2 < lr.size()) lr.resize(size_t(last_granule) * 2);
  Resample(lr, rate, out);
  return true;
}

// The set and its clips, under one lock.
struct Mixer {
  std::mutex mutex;
  WsSoundSet* set = nullptr;
  std::array<std::shared_ptr<const Wave>, WS_SOUND_SET_CLIPS> waves{};
  std::array<bool, WS_SOUND_SET_CLIPS> loading{}, missing{};
  std::array<double, WS_SOUND_SET_CLIPS> unwanted_since{};
  fs::path dir;
#if defined(BF_DEV_TOOLS)
  // BF_DEV_WEATHER_SOUND_OUT=<file.wav> (tests): the weather's part of the game's sound also written to that file (as
  // a stereo device hears it, the 5.1 folded), 48 kHz stereo 16 bit, from the first sound on.
  std::string out_path;
  std::vector<int16_t> out;
#endif
};
Mixer g_mix;
std::atomic<bool> g_started{false};

double Now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

// The game's sound frame (WeatherAudioFrame): the set's block added into its 5.1.
void MixInto(float* frame, int n) {
  std::lock_guard lock(g_mix.mutex);
  if (!g_mix.set) return;
  WsWave waves[WS_SOUND_SET_CLIPS];
  const WsWave* ptrs[WS_SOUND_SET_CLIPS];
  for (int k = 0; k < WS_SOUND_SET_CLIPS; ++k) {
    const Wave* w = g_mix.waves[size_t(k)].get();
    waves[k] = WsWave{w ? w->lr.data() : nullptr, w ? w->lr.size() : 0};
    ptrs[k] = w ? &waves[k] : nullptr;
  }
  float add[6][kBlock] = {};
  n = ws_sound_set_mix(g_mix.set, ptrs, std::min(n, kBlock), add);
  for (int i = 0; i < n; ++i)
    for (int c : {kFL, kFR, kBL, kBR})
      if (!g_test_sound) frame[c * 256 + i] += add[c][i];
#if defined(BF_DEV_TOOLS)
  if (!g_mix.out_path.empty()) FoldToStereo(add, n, g_mix.out);
#endif
}

// The clip's wave, decoded on a thread of its own the first time it is asked for (null until then, or without its
// file).
std::shared_ptr<const Wave> Want(int clip) {
  std::lock_guard lock(g_mix.mutex);
  g_mix.unwanted_since[size_t(clip)] = -1.0;
  if (g_mix.waves[size_t(clip)] || g_mix.loading[size_t(clip)] || g_mix.missing[size_t(clip)]) return g_mix.waves[size_t(clip)];
  g_mix.loading[size_t(clip)] = true;
  const char* name = ws_sound_set_clip_file(clip);
  const fs::path path = g_mix.dir / fs::path(name ? name : "");  // (ASCII names)
  std::thread([clip, path] {
    // perf-0486 (30 Nov 2026): at low priority (a decode asked for in play took the game's threads' time slices on a 2
    // or 4 core PC). The sound is silent until it is ready anyway.
    SDL_SetCurrentThreadPriority(SDL_THREAD_PRIORITY_LOW);
    auto w = std::make_shared<Wave>();
    const auto from = std::chrono::steady_clock::now();
    const bool ok = DecodeOgg(path, *w);
    std::lock_guard lock(g_mix.mutex);
    g_mix.loading[size_t(clip)] = false;
    if (!ok) {
      g_mix.missing[size_t(clip)] = true;
      REXLOG_WARN("BF weather sounds: {} could not be read: that sound is silent", path.string());
      return;
    }
    g_mix.waves[size_t(clip)] = std::move(w);
    REXLOG_INFO("BF weather sounds: {} ready ({:.2f} s, {} ms to decode)", ws_sound_set_clip_file(clip),
                double(g_mix.waves[size_t(clip)]->frames()) / kRate,
                std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - from).count());
  }).detach();
  return nullptr;
}

#if defined(BF_DEV_TOOLS)
void WriteOut() {
  std::vector<int16_t> copy;
  std::string path;
  {
    std::lock_guard lock(g_mix.mutex);
    copy = g_mix.out, path = g_mix.out_path;
  }
  if (path.empty() || copy.empty()) return;
  WriteWav(path, copy);
}
#endif

// D208: the hurricane's aim and the strikes' targets, twice a second: the level's middle (its capture points'), and the
// places two or more players stand within 120 m of each other (the camera's player among them), each group's middle
// rounded to 50 m and the groups in order, so every player's game takes the same ones (the strikes are worked out on
// each game from the world's clock).
void TellStormWhere() {
  std::vector<std::array<double, 2>> points;
  for (const CapturePoint& c : CapturePoints()) points.push_back({double(c.x), double(c.z)});
  float x, z, reach;
  if (MapArea(points, x, z, reach)) native_x_renderer::SetMapArea(x, z, reach);  // D213
  std::vector<std::array<float, 2>> at;
  for (const MapPlayer& m : MapPlayers()) at.push_back({m.x, m.z});
  float eye[3], right[3], forward[3];
  double age = 1e9;
  if (native_x_renderer::ListenerView(eye, right, forward, &age) && age < 2.0) at.push_back({eye[0], eye[2]});
  const std::vector<std::array<float, 2>> sorted = PlayerGroups(at);
  std::vector<float> groups;
  for (const auto& g : sorted) groups.push_back(g[0]), groups.push_back(g[1]);
  native_x_renderer::SetPlayerGroups(groups.data(), uint32_t(std::min<size_t>(sorted.size(), 8)));
}

// The clips each driver's sounds play (sound_set.rs CLIP_FILES' order).
constexpr int kRainClips[] = {0, 1, 2, 3, 4, 5, 6, 7}, kWindClips[] = {8, 9, 10, 11, 12},
              kThunderClips[] = {13, 14, 15, 16, 17, 18, 19};

// Ten times a second: what the weather says to the set, and the strikes whose thunder is on its way.
void Run() {
  g_mix.dir = ExecutableDir() / "data" / "sounds" / "weather";
  std::error_code ec;
  if (!fs::is_directory(g_mix.dir, ec)) {
    REXLOG_INFO("BF weather sounds: no {} : no weather sounds", g_mix.dir.string());
    return;
  }
  {
    std::lock_guard lock(g_mix.mutex);
    g_mix.set = ws_sound_set_new(uint64_t(SteadyTicks()));
    g_mix.unwanted_since.fill(-1.0);
  }
  REXLOG_INFO("BF weather sounds: the measured sound set (D512) from {}, mixed into the game's own 5.1", g_mix.dir.string());
#if defined(BF_DEV_TOOLS)
  if (const char* v = std::getenv("BF_DEV_WEATHER_SOUND_OUT"); v && *v) {
    std::lock_guard lock(g_mix.mutex);
    g_mix.out_path = v;
  }
  // BF_DEV_WEATHER_SOUND_VOLUMES=<master>,<weather>[/<master>,<weather>...] (tests with BF_DEV_WEATHER_SOUND_LOG):
  // those volumes (0 to 100) instead of 100 and 100, each step held 20 s from when the weather is first heard (the
  // Weather slider at 100, 50 and 0 in one run: 100,100/100,50/100,0).
  std::vector<std::array<double, 2>> test_volumes;
  if (const char* v = std::getenv("BF_DEV_WEATHER_SOUND_VOLUMES"); v && *v) {
    for (const char* at = v; at && *at;) {
      const char* c = std::strchr(at, ',');
      test_volumes.push_back({std::atof(at), c ? std::atof(c + 1) : 100.0});
      at = std::strchr(at, '/');
      if (at) ++at;
    }
  }
  double heard_since = -1.0;
  size_t test_step = 0;
  double written_at = 0.0;
#endif
  double last_clock = -1.0;
  double said_at = 0.0;
  int said_state = -1;
  for (;;) {
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    const double now = Now();
    // Between two rounds (g_between_since): silent, and the thunder still on its way dropped.
    bool between = false;
    if (const int64_t since = g_between_since.load(std::memory_order_relaxed); since != 0) {
      const double for_s = std::chrono::duration<double>(std::chrono::steady_clock::duration(SteadyTicks() - since)).count();
      if (!InMatch() || for_s > kBetweenAtMost) {
        g_between_since.store(0, std::memory_order_relaxed);
        REXLOG_INFO("BF weather sounds: {} (between two rounds for {:.0f} s): the weather heard again",
                    InMatch() ? "no next level came" : "the match was left", for_s);
      } else {
        between = true;
      }
    }
    static bool was_between = false;
    if (between && !was_between) {
      std::lock_guard lock(g_mix.mutex);
      ws_sound_set_hush(g_mix.set);
    }
    was_between = between;
    const bool playing = InMatch() && !between;
    static double told_at = 0.0;
    if (now - told_at > 0.5) told_at = now, TellStormWhere();  // D208
    const native_x_renderer::WorldState w = native_x_renderer::CurrentWorldState();
    const bool muted = g_game_audio_muted.load(std::memory_order_relaxed);
    // The soldier alive in the world: on foot or in a seat (dead, the kill camera and the deploy screen neither).
    bool in_world = LocalOnFoot() || LocalSeatedNow();
#if defined(BF_DEV_TOOLS)
    // BF_DEV_WEATHER_SOUND_ALIVE=1 (tests whose camera tours without the soldier's own camera): taken as alive.
    static const bool test_alive = [] {
      const char* v = std::getenv("BF_DEV_WEATHER_SOUND_ALIVE");
      return v && *v == '1';
    }();
    in_world = in_world || test_alive;
#endif
    // The state mixes: 0 heard, 1 dead or on the deploy screen, 2 out of a match, between rounds or under our menus.
    const int state = !playing || muted ? 2 : !in_world ? 1 : 0;
    if (state != said_state) {
      said_state = state;
      REXLOG_INFO("BF weather sounds: {}", state == 0   ? "in the world: heard (faded in over 2.5 s)"
                                           : state == 1 ? "dead or on the deploy screen: faded out over 2.5 s"
                                                        : "out of a match, between rounds or in our menus: faded out over 1 s");
    }
    WsSoundSetInputs in = ws_sound_set_inputs_default();
    in.audible = state == 0;
    in.fade_out_s = state == 1 ? kDeadOut : kMenuOut;
    in.fade_in_s = kDeadIn;  // (the menus' fade in is 2.5 s too: kMenuIn)
#if defined(BF_DEV_TOOLS)
    double test_master = 100.0, test_weather = 100.0;
    if (state == 0 && heard_since < 0.0) heard_since = now;
    if (!test_volumes.empty()) {
      const size_t step = heard_since < 0.0 ? 0 : std::min(test_volumes.size() - 1, size_t((now - heard_since) / 20.0));
      if (step != test_step || heard_since == now)
        REXLOG_INFO("BF weather sounds (test): master {:.0f}, weather {:.0f} from now", test_volumes[step][0], test_volumes[step][1]);
      test_step = step, test_master = test_volumes[step][0], test_weather = test_volumes[step][1];
    }
    const double master = g_test_sound ? test_master : REXCVAR_GET(bf_master_volume);
    const double weather = g_test_sound ? test_weather : REXCVAR_GET(bf_weather_volume);
#else
    const double master = REXCVAR_GET(bf_master_volume), weather = REXCVAR_GET(bf_weather_volume);
#endif
    in.volume = float(std::clamp(master, 0.0, 100.0) / 100.0 * std::clamp(weather, 0.0, 100.0) / 100.0);
    if (playing) {
      // The drivers (D512): the rain where the camera is (the renderer's rain map, D298: its rain, not its snow), the
      // wind's (speed - 0.5) / 16 with its speed in m/s where the camera is (D299), and the thunder's measured value
      // over 10 (the reference data's thunder knob: its driver sqrt(rate / full rate) is that knob when the rate
      // grows with its square).
      double rain_age = 1e9;
      const float rain = native_x_renderer::RainHere(&rain_age);
      in.rain = rain_age < 2.0 ? std::clamp(rain, 0.0f, 1.0f) : 0.0f;
      double wind_age = 1e9;
      const float here = native_x_renderer::WindHere(&wind_age);
      const float speed = (1.0f + 19.0f * std::clamp(w.wind, 0.0f, 1.0f)) * (wind_age < 2.0 ? here : 1.0f);
      in.wind = std::clamp((speed - 0.5f) / 16.0f, 0.0f, 1.0f);
      in.thunder = native_x_renderer::ThunderDriver(std::max(w.storm, w.weather));
    }
    // Under cover (the renderer's look about twice a second: most of five places round the camera under something).
    double cover_age = 1e9;
    const bool covered = native_x_renderer::EyeCovered(&cover_age) && cover_age < 2.0;
    static bool said_covered = false;
    if (covered != said_covered) {
      said_covered = covered;
      REXLOG_INFO("BF weather sounds: the camera is {}", covered ? "under cover (the weather at 0.2, low-passed to 600 Hz)" : "in the open");
    }
    in.shelter = covered ? 1.0f : 0.0f;
    float eye[3], view_right[3], view_forward[3];
    double view_age = 1e9;
    const bool view = native_x_renderer::ListenerView(eye, view_right, view_forward, &view_age) && view_age < 1.0;
    in.view_known = view;
    if (view) std::copy(view_right, view_right + 3, in.right), std::copy(view_forward, view_forward + 3, in.forward);
    in.upwind[0] = kUpwind[0], in.upwind[1] = kUpwind[1];
    // The clips wanted: each driver's while it is on (and a minute after: then let go).
    for (const auto& [on, clips, count] : {std::tuple{in.rain > 0.0f, kRainClips, std::size(kRainClips)},
                                           std::tuple{in.wind > 0.0f, kWindClips, std::size(kWindClips)},
                                           std::tuple{in.thunder > 0.0f, kThunderClips, std::size(kThunderClips)}}) {
      for (size_t k = 0; k < count; ++k) {
        if (on) {
          Want(clips[k]);
          continue;
        }
        std::lock_guard lock(g_mix.mutex);
        double& since = g_mix.unwanted_since[size_t(clips[k])];
        if (since < 0.0) since = now;
        else if (now - since > 60.0 && g_mix.waves[size_t(clips[k])]) g_mix.waves[size_t(clips[k])].reset();
      }
    }
    // The strikes since the last look on the world's clock (a jump of more than five seconds, as on joining or an
    // admin's change, starts afresh); each one's thunder from where the sky flashed (sky.cpp lights it at the middle
    // of the eye's 4 km square and the strike's offset from there). Without a camera known: from the square's middle.
    if (playing && std::max(w.storm, w.weather) >= 0.6f) {
      const double clock = w.cloud_seconds;
      if (last_clock < 0.0 || clock < last_clock || clock - last_clock > 5.0) last_clock = clock;
      native_x_renderer::LightningStrike strikes[8];
      const uint32_t n = native_x_renderer::LightningStrikes(last_clock, clock, std::max(w.storm, w.weather), strikes, 8);
      last_clock = clock;
      Listener lv;
      lv.known = view;
      if (view) std::copy(eye, eye + 3, lv.eye);
      for (uint32_t i = 0; i < n; ++i) {
        const StrikeSound ss = StrikeShot(strikes[i].x, strikes[i].z, strikes[i].bolt, strikes[i].strength, lv);
        {
          std::lock_guard lock(g_mix.mutex);
          ws_sound_set_thunder(g_mix.set, ss.distance / 1000.0f, view, ss.dx, ss.dz);
        }
#if defined(BF_DEV_TOOLS)
        constexpr double kSayEvery = 0.0;  // tests: every strike
#else
        constexpr double kSayEvery = 30.0;
#endif
        if (now - said_at >= kSayEvery) {
          said_at = now;
          REXLOG_INFO("BF weather sounds: a strike {:.0f} m off: its thunder in {:.1f} s{}", ss.distance,
                      0.15 * ss.distance / 1000.0, ss.distance > 25000.0f ? " (past 25 km: none)" : "");
        }
      }
    } else {
      last_clock = -1.0;
    }
    {
      std::lock_guard lock(g_mix.mutex);
      ws_sound_set_inputs(g_mix.set, &in);
    }
#if defined(BF_DEV_TOOLS)
    if (now - written_at > 5.0) written_at = now, WriteOut();
    // BF_DEV_WEATHER_SOUND_LOG=1 (g_test_sound): each second the drivers, each bed's gain heard, the one-shots, the
    // shelter and the whole's volume: the weather heard or not, without a speaker.
    static double logged_at = 0.0;
    if (g_test_sound && now - logged_at >= 1.0) {
      logged_at = now;
      WsSoundSetStats st;
      double at_s;
      {
        std::lock_guard lock(g_mix.mutex);
        st = ws_sound_set_stats(g_mix.set);
        at_s = double(g_mix.out.size() / 2) / kRate;
      }
      std::string beds;
      for (int b = 0; b < WS_SOUND_SET_BEDS; ++b)
        if (st.beds[b] > 0.0f) beds += fmt::format(" {} {:.4f}", ws_sound_set_bed_name(b), st.beds[b]);
      REXLOG_INFO("BF weather sounds (test): {}; drivers rain {:.2f}, wind {:.2f}, thunder {:.2f}; beds heard:{}; "
                  "hits {}, thunders {} (coming {}); shelter {:.2f}; volume {:.2f} (fade {:.2f}); {:.1f} s in the recording",
                  state == 0 ? "heard" : state == 1 ? "dead or deploying" : "menus or not in a match", st.rain, st.wind,
                  st.thunder, beds.empty() ? " none" : beds, st.hits, st.thunders, st.thunders_coming, st.shelter,
                  st.volume, st.fade, at_s);
    }
#endif
  }
}

}  // namespace

// From the menu driver (auto_join.cpp), on the game's thread, as the game's own menu hears them: a round's end (its
// WinningTeamIsSet), the next level's load beginning in a match (playerRoleReady; also a server's change of map
// without a round's end) and that level in (the second gameIsReady). The weather is silent from the first of them
// until the last; and from the load on, D221: the match's world is taken at once, not eased from the last round's
// storm, and what its rain left is dried (the round's own weather comes from its host: Night Ops' clear night).
void WeatherRoundOver() {
  int64_t none = 0;
  if (g_between_since.compare_exchange_strong(none, SteadyTicks(), std::memory_order_relaxed))
    REXLOG_INFO("BF weather sounds: the round is over: silent until the next level is in");
}

void WeatherLevelLoading() {
  int64_t none = 0;
  const bool first = g_between_since.compare_exchange_strong(none, SteadyTicks(), std::memory_order_relaxed);
  native_x_renderer::SnapWorld(kBetweenAtMost);  // until the level is in (WeatherLevelIn)
  REXLOG_INFO("BF weather sounds: the next level is loading: {}the match's world taken at once (D221)",
              first ? "silent until it is in, " : "");
}

void WeatherLevelIn() {
  native_x_renderer::SnapWorld(kNewRoundSettle);
  g_between_since.store(0, std::memory_order_relaxed);
  REXLOG_INFO("BF weather sounds: the next level is in: the weather heard again; its world taken at once for {:.0f} s (D221)",
              kNewRoundSettle);
}

// Started once with the world's sync (world_sync.cpp).
void StartWeatherAudio() {
  if (g_started.exchange(true)) return;
  std::thread(Run).detach();
}

// At start-up (bf1943_app.cpp): WeatherSphere's Rust core (third_party/weathersphere, through its C interface) is
// linked and answers: its version, and the wind's speed at its default setting, in the log.
void NoteWeatherSphere() {
  const WsWeatherState s = ws_weather_state_default();
  REXLOG_INFO("WeatherSphere core {} linked (wind {:.0f}%: {:.1f} m/s)", ws_version(), s.wind * 100.0f,
              ws_wind_speed_ms(&s));
}

// From the game's sound thread, each frame it hands the system (audio_settings.cpp): `frame` its 256 samples of each
// of the 6 channels one after the other (host floats, the master volume and the menus' mute applied). `game_db` (the
// game's own loudness) is no longer used: no ducking (D512).
void WeatherAudioFrame(float* frame, int samples, float) {
  if (!g_started.load(std::memory_order_relaxed)) return;
  MixInto(frame, samples);
}


// ---- The news window's storm (news_video.h StormSound; TekRantGaming, 23 Nov 2026): a medium rain and a wind on loop
// and the strikes' thunder, from the same recordings as a match's weather (D512: the measured CC0 set's MediumRain_1,
// BrownianNoise_1 and CloseThunder_1 to _3; Want: decoded once, shared with it), on an SDL stream of their own (our menus mute the game, and the window also shows before the game runs).
// Its level: full at the window's opening (the rain at its bed's full level, the wind about 6 dB under it), held 3 s, then faded out with a cosine to silence 15 s after the opening,
// so the trailer's sound in the window soon has the room to itself.
namespace news {
namespace {
constexpr double kStormHold = 3.0, kStormSilent = 15.0, kStormCloseFade = 0.5;
constexpr float kStormRain = 0.5f, kStormWind = 0.25f;
// The thunders (D512: the measured CC0 set's close thunders): their gains (the sound set's thunder at 1.55 km, 4 km and
// 6.5 km: -9.63 dB and its 1.94 dB master times 1.3, 0.85 and 0.4), and a wait (s) before each, a close crack at once,
// a distant strike and lightning in the clouds later.
constexpr float kThunderGain[3] = {0.53f, 0.35f, 0.16f};
constexpr int kThunderSound[3] = {14, 15, 16};  // CloseThunder_1 to _3 (sound_set.rs CLIP_FILES)
constexpr double kThunderSkip[3] = {0.0, 0.0, 0.0}, kThunderWait[3] = {0.0, 0.6, 1.0};
constexpr int kStormRainClip = 2, kStormWindClip = 8;  // MediumRain_1, BrownianNoise_1

struct StormVoice {
  std::shared_ptr<const Wave> wave;
  size_t at = 0;
  int64_t wait = 0;
  float gain = 1.0f;
};
struct Storm {
  std::mutex mutex;
  SDL_AudioStream* stream = nullptr;
  bool no_device = false, open = false;
  int64_t frame = 0;   // frames mixed since the opening
  float close = 1.0f;  // the close's fade (1 while open)
  float volume = 0.0f;
  size_t rain_at = 0, wind_at = 0;
  std::vector<StormVoice> thunder;
  double last_log = -1.0;
  float log_power = 0.0f;
  int64_t log_frames = 0;
#if defined(BF_DEV_TOOLS)
  // BF_DEV_NEWS_STORM_OUT=<file.wav> (tests, run at volume 0): the storm as the speakers would have it at full volume.
  std::string out_path;
  std::vector<int16_t> out;
#endif
};
Storm g_storm;

float StormFade(double t) {
  if (t < kStormHold) return 1.0f;
  if (t >= kStormSilent) return 0.0f;
  return float(0.5 + 0.5 * std::cos((t - kStormHold) / (kStormSilent - kStormHold) * 3.14159265));
}

// SDL's audio thread asks for more.
void SDLCALL MixStorm(void*, SDL_AudioStream* stream, int additional, int) {
  float buffer[512 * 2];
  while (additional > 0) {
    const int frames = std::min(512, additional / 8);
    if (frames <= 0) break;
    std::shared_ptr<const Wave> rain, wind;
    {
      std::lock_guard lock(g_mix.mutex);
      rain = g_mix.waves[kStormRainClip], wind = g_mix.waves[kStormWindClip];
    }
    {
      std::lock_guard lock(g_storm.mutex);
      for (int i = 0; i < frames; ++i) {
        const double t = double(g_storm.frame + i) / kRate;
        if (!g_storm.open) g_storm.close = std::max(0.0f, g_storm.close - float(1.0 / (kStormCloseFade * kRate)));
        const float level = StormFade(t) * g_storm.close;
        float l = 0.0f, r = 0.0f;
        if (level > 0.0f) {
          if (rain && rain->frames()) {
            const size_t k = (g_storm.rain_at++ % rain->frames()) * 2;
            l += rain->lr[k] * kStormRain, r += rain->lr[k + 1] * kStormRain;
          }
          if (wind && wind->frames()) {
            const size_t k = (g_storm.wind_at++ % wind->frames()) * 2;
            l += wind->lr[k] * kStormWind, r += wind->lr[k + 1] * kStormWind;
          }
          for (StormVoice& v : g_storm.thunder) {
            if (v.wait > 0) {
              --v.wait;
              continue;
            }
            if (v.at >= v.wave->frames()) continue;
            l += v.wave->lr[v.at * 2] * v.gain, r += v.wave->lr[v.at * 2 + 1] * v.gain;
            ++v.at;
          }
          l *= level / 32768.0f, r *= level / 32768.0f;
        }
        g_storm.log_power += 0.5f * (l * l + r * r), ++g_storm.log_frames;
#if defined(BF_DEV_TOOLS)
        if (!g_storm.out_path.empty()) {
          g_storm.out.push_back(int16_t(std::lround(std::clamp(l, -1.0f, 1.0f) * 32767.0f)));
          g_storm.out.push_back(int16_t(std::lround(std::clamp(r, -1.0f, 1.0f) * 32767.0f)));
        }
#endif
        buffer[i * 2] = std::clamp(l * g_storm.volume, -1.0f, 1.0f);
        buffer[i * 2 + 1] = std::clamp(r * g_storm.volume, -1.0f, 1.0f);
      }
      g_storm.frame += frames;
      g_storm.thunder.erase(std::remove_if(g_storm.thunder.begin(), g_storm.thunder.end(),
                                           [](const StormVoice& v) { return v.wait <= 0 && v.at >= v.wave->frames(); }),
                            g_storm.thunder.end());
    }
    SDL_PutAudioStreamData(stream, buffer, frames * 8);
    additional -= frames * 8;
  }
}

#if defined(BF_DEV_TOOLS)
void WriteStormOut() {
  if (g_storm.out_path.empty() || g_storm.out.empty()) return;
  std::ofstream f(g_storm.out_path, std::ios::binary | std::ios::trunc);
  auto u32 = [&](uint32_t v) { f.write(reinterpret_cast<const char*>(&v), 4); };
  auto u16 = [&](uint16_t v) { f.write(reinterpret_cast<const char*>(&v), 2); };
  const uint32_t bytes = uint32_t(g_storm.out.size() * 2);
  f.write("RIFF", 4), u32(36 + bytes), f.write("WAVEfmt ", 8), u32(16), u16(1), u16(2), u32(kRate), u32(kRate * 4),
      u16(4), u16(16), f.write("data", 4), u32(bytes);
  f.write(reinterpret_cast<const char*>(g_storm.out.data()), std::streamsize(bytes));
}
#endif

void WantStormSounds() {
  {
    std::lock_guard lock(g_mix.mutex);
    if (g_mix.dir.empty()) g_mix.dir = ExecutableDir() / "data" / "sounds" / "weather";
  }
  for (int s : {kStormRainClip, kStormWindClip, kThunderSound[0], kThunderSound[1], kThunderSound[2]}) Want(s);
}
}  // namespace

void StormPrepare() { WantStormSounds(); }

void StormSound(bool open) {
  const double now = Now();
  std::unique_lock lock(g_storm.mutex);
  g_storm.volume = float(std::clamp(REXCVAR_GET(bf_master_volume), 0.0, 100.0) / 100.0 *
                         std::clamp(REXCVAR_GET(bf_weather_volume), 0.0, 100.0) / 100.0);  // (D512: not Effects)
  if (open && !g_storm.open) {  // the window opened: the storm from its start
    g_storm.open = true, g_storm.frame = 0, g_storm.close = 1.0f, g_storm.thunder.clear(), g_storm.last_log = now;
    g_storm.log_power = 0.0f, g_storm.log_frames = 0;
    lock.unlock();
    WantStormSounds();
    lock.lock();
#if defined(BF_DEV_TOOLS)
    if (const char* out = std::getenv("BF_DEV_NEWS_STORM_OUT"); out && *out) g_storm.out_path = out, g_storm.out.clear();
#endif
    REXLOG_INFO("BF news storm: the window opened: rain, wind and thunder, faded to silence over {:.0f} s (volume {:.2f})",
                kStormSilent, g_storm.volume);
    if (!g_storm.stream && !g_storm.no_device) {
      if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        REXLOG_WARN("BF news storm: SDL's audio did not start ({}): silent", SDL_GetError());
        g_storm.no_device = true;
        return;
      }
      const SDL_AudioSpec spec{SDL_AUDIO_F32, 2, kRate};
      lock.unlock();  // the callback takes the lock: never open the device holding it
      SDL_AudioStream* stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, MixStorm, nullptr);
      lock.lock();
      if (!stream) {
        REXLOG_WARN("BF news storm: no sound device ({}): silent", SDL_GetError());
        g_storm.no_device = true;
        return;
      }
      g_storm.stream = stream;
      bf1943::audio_devices::FollowMono(stream);  // Accessibility > Mono audio
      SDL_ResumeAudioStreamDevice(stream);
    }
    return;
  }
  if (!open && g_storm.open) {
    g_storm.open = false;
    REXLOG_INFO("BF news storm: the window closed {:.1f} s after it opened: faded out", double(g_storm.frame) / kRate);
  }
  // Once a second while it sounds: its level (the tests' evidence of the fade).
  if (g_storm.stream && now - g_storm.last_log >= 1.0 && g_storm.log_frames > 0) {
    const float db = 10.0f * std::log10(std::max(1e-10f, g_storm.log_power / float(g_storm.log_frames)));
    REXLOG_INFO("BF news storm: {:.0f} s, {:.1f} dB (fade {:.0f}%)", double(g_storm.frame) / kRate, db,
                100.0f * StormFade(double(g_storm.frame) / kRate) * g_storm.close);
    g_storm.last_log = now, g_storm.log_power = 0.0f, g_storm.log_frames = 0;
  }
  // Silent (faded out, or closed and its fade done): the stream let go (outside the lock: it waits for its callback).
  const double t = double(g_storm.frame) / kRate;
  if (g_storm.stream && (t >= kStormSilent + 0.5 || (!g_storm.open && g_storm.close <= 0.0f))) {
    SDL_AudioStream* stream = g_storm.stream;
    g_storm.stream = nullptr;
#if defined(BF_DEV_TOOLS)
    WriteStormOut();
#endif
    REXLOG_INFO("BF news storm: silent after {:.1f} s: its sound stream closed", t);
    lock.unlock();
    SDL_DestroyAudioStream(stream);
  }
}

void StormThunder(int kind) {
  if (kind < 0 || kind > 2) return;
  std::shared_ptr<const Wave> wave;
  {
    std::lock_guard lock(g_mix.mutex);
    wave = g_mix.waves[kThunderSound[kind]];
  }
  std::lock_guard lock(g_storm.mutex);
  const double t = double(g_storm.frame) / kRate;
  if (!g_storm.stream || !g_storm.open || t >= kStormSilent) return;  // after the fade the flashes are silent
  if (!wave) {
    REXLOG_INFO("BF news storm: a strike's thunder not decoded yet: silent");
    return;
  }
  StormVoice v;
  v.wave = wave, v.gain = kThunderGain[kind];
  v.at = std::min(wave->frames(), size_t(kThunderSkip[kind] * kRate));
  v.wait = int64_t(kThunderWait[kind] * kRate);
  g_storm.thunder.push_back(std::move(v));
  REXLOG_INFO("BF news storm: thunder ({}) {:.1f} s after the opening", kind == 0 ? "close" : kind == 1 ? "distant" : "clouds", t);
}

}  // namespace news

}  // namespace bf1943
