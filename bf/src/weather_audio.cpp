// The weather's sounds (the user, 17 Nov 2026: "I have my own audio files I want to use for the weather system"; the
// files ship in data\sounds\weather next to bf1943.exe): rain in three strengths cross-faded with the world's weather,
// the wind with its wind, a low rumble under a storm, and each lightning strike's thunder after the time its sound
// takes to come (343 m/s): a close strike's crack, a distant strike or a rumble in the clouds by how far it is.
//
// The mix (levels, cross-fades, panning, muffling, the turn down) is WeatherSphere's port/weather_mix.cpp; this
// file is its adapter to the game: the files' decoding, the threads, the volumes and what the renderer says.
//
// The world is NativeXRenderer's (CurrentWorldState: a match's server's, or the player's own settings) and the strikes
// are the sky's own (LightningStrikes: the same flashes the sky lights). The MP3s are decoded by the SDK's FFmpeg (its
// MP3 decoder and parser) into 48 kHz stereo, each loop with its end faded into its start so it repeats without a seam,
// and mixed into the game's own 5.1 as it goes to the system (audio_settings.cpp's XAudioSubmitRenderDriverFrame) at
// Master x Effects x Weather volume: the thunder placed round the speakers where its strike was (D185), the rain and
// the wind muffled under cover, the whole turned down for a moment while the game is loud (D187). Silent outside a
// match, and faded out while our menus mute the game. A loop is decoded the first time it is wanted and let go a
// minute after it is silent.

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
#include <vector>

#include <SDL3/SDL.h>  // the news window's storm: a sound stream of its own
#include <native_x_renderer/native_x_renderer.h>
#include <rex/cvar.h>

#include "capture_points.h"
#include "port/weather_mix.h"  // the mix itself (WeatherSphere, MIT OR Apache-2.0)
#include "weathersphere.h"     // WeatherSphere's Rust core, through its C interface (MIT OR Apache-2.0)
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
}

REXCVAR_DEFINE_DOUBLE(bf_weather_volume, 100.0, "BF1943/Audio",
                      "How loud the weather's sounds are (rain, wind, thunder), 0 to 100 (%)");
REXCVAR_DECLARE(double, bf_master_volume);   // audio_settings.cpp
REXCVAR_DECLARE(double, bf_effects_volume);  // game_options.cpp

namespace bf1943 {
bool InMatch();                                // auto_join.cpp
extern std::atomic<bool> g_game_audio_muted;   // audio_settings.cpp: our menus mute the game
std::filesystem::path ExecutableDir();         // shader_prep.cpp

namespace {
namespace fs = std::filesystem;
using namespace ::weathersphere;  // kRate, Wave, the sounds, the mixer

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

int64_t SteadyTicks() { return std::chrono::steady_clock::now().time_since_epoch().count(); }

#if defined(BF_DEV_TOOLS)
// BF_DEV_WEATHER_SOUND_LOG=1 (tests, which run with the volume at 0): the weather mixed at full volume (the master,
// effects and weather volumes taken as 100) but never given to the speakers: logged each second, and recorded to
// BF_DEV_WEATHER_SOUND_OUT's file at its real level, while the PC stays silent.
const bool g_test_sound = [] {
  const char* v = std::getenv("BF_DEV_WEATHER_SOUND_LOG");
  return v && *v == '1';
}();
#else
constexpr bool g_test_sound = false;
#endif

// The MP3 at `path` as 48 kHz stereo (linear resampling: rain and wind are noise, and the files are 44.1 or 48 kHz).
bool DecodeMp3(const fs::path& path, Wave& out) {
  std::ifstream f(path, std::ios::binary);
  if (!f) return false;
  std::vector<uint8_t> file((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
  if (file.size() < 128) return false;
  const AVCodec* codec = avcodec_find_decoder(AV_CODEC_ID_MP3);
  AVCodecParserContext* parser = av_parser_init(AV_CODEC_ID_MP3);
  AVCodecContext* ctx = codec ? avcodec_alloc_context3(codec) : nullptr;
  AVPacket* packet = av_packet_alloc();
  AVFrame* frame = av_frame_alloc();
  std::vector<float> lr;  // at the file's own rate
  int rate = 0;
  bool ok = parser && ctx && packet && frame && avcodec_open2(ctx, codec, nullptr) == 0;
  auto take = [&] {
    while (avcodec_receive_frame(ctx, frame) == 0) {
      rate = frame->sample_rate;
      const int ch = std::max(1, frame->channels);
      const auto fmt = AVSampleFormat(frame->format);
      for (int i = 0; i < frame->nb_samples; ++i)
        for (int c = 0; c < 2; ++c) {
          const int k = std::min(c, ch - 1);
          float v = 0.0f;
          if (fmt == AV_SAMPLE_FMT_FLTP) v = reinterpret_cast<const float*>(frame->extended_data[k])[i];
          else if (fmt == AV_SAMPLE_FMT_FLT) v = reinterpret_cast<const float*>(frame->extended_data[0])[i * ch + k];
          else if (fmt == AV_SAMPLE_FMT_S16P) v = reinterpret_cast<const int16_t*>(frame->extended_data[k])[i] / 32768.0f;
          else if (fmt == AV_SAMPLE_FMT_S16) v = reinterpret_cast<const int16_t*>(frame->extended_data[0])[i * ch + k] / 32768.0f;
          lr.push_back(v);
        }
    }
  };
  if (ok) {
    // The padded input FFmpeg's parser reads past the end of.
    file.resize(file.size() + AV_INPUT_BUFFER_PADDING_SIZE, 0);
    const uint8_t* data = file.data();
    int left = int(file.size() - AV_INPUT_BUFFER_PADDING_SIZE);
    while (left > 0) {
      uint8_t* pkt = nullptr;
      int pkt_size = 0;
      const int used = av_parser_parse2(parser, ctx, &pkt, &pkt_size, data, left, AV_NOPTS_VALUE, AV_NOPTS_VALUE, 0);
      if (used < 0) break;
      data += used, left -= used;
      if (pkt_size > 0) {
        packet->data = pkt, packet->size = pkt_size;
        if (avcodec_send_packet(ctx, packet) == 0) take();
      }
      if (used == 0 && pkt_size == 0) break;
    }
    uint8_t* pkt = nullptr;
    int pkt_size = 0;
    av_parser_parse2(parser, ctx, &pkt, &pkt_size, nullptr, 0, AV_NOPTS_VALUE, AV_NOPTS_VALUE, 0);
    if (pkt_size > 0) {
      packet->data = pkt, packet->size = pkt_size;
      if (avcodec_send_packet(ctx, packet) == 0) take();
    }
    avcodec_send_packet(ctx, nullptr);
    take();
  }
  av_frame_free(&frame);
  av_packet_free(&packet);
  avcodec_free_context(&ctx);
  if (parser) av_parser_close(parser);
  if (!ok || rate <= 0 || lr.size() < 4) return false;
  Resample(lr, rate, out);
  return true;
}

// The mix's state (weather_mix.h MixerState), with the sounds it plays and how they are loaded, under one lock.
struct Mixer : MixerState {
  std::mutex mutex;
  std::array<std::shared_ptr<const Wave>, kSoundCount> waves{};
  std::array<bool, kSoundCount> loading{}, missing{};
  fs::path dir;
#if defined(BF_DEV_TOOLS)
  // BF_DEV_WEATHER_SOUND_OUT=<file.wav> (tests): the weather's part of the game's sound also written to that file (as
  // a stereo device hears it, the 5.1 folded), 48 kHz stereo 16 bit, from the first sound on.
  std::string out_path;
  std::vector<int16_t> out;
  double duck_said = 0.0;
#endif
};
Mixer g_mix;
std::atomic<bool> g_started{false};

double Now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

// The game's sound frame (WeatherAudioFrame): the weather's mix (weather_mix.cpp Mix) added into its 5.1.
void MixInto(float* frame, int n, float game_db) {
  std::lock_guard lock(g_mix.mutex);
  if (g_mix.volume <= 0.0f && g_mix.volume_target <= 0.0f && !g_test_sound) return;  // (tests: the silence recorded too)
  // The camera now, for the thunder's direction.
  Listener view;
  double age = 1e9;
  view.known = native_x_renderer::ListenerView(view.eye, view.right, view.forward, &age) && age < 1.0;
  const Wave* waves[kSoundCount];
  for (int k = 0; k < kSoundCount; ++k) waves[k] = g_mix.waves[k].get();
  float add[6][kBlock];
  n = Mix(g_mix, waves, view, game_db, n, add);
  for (int i = 0; i < n; ++i)
    for (int c : {kFL, kFR, kBL, kBR})
      if (!g_test_sound) frame[c * 256 + i] += add[c][i];
#if defined(BF_DEV_TOOLS)
  if (!g_mix.out_path.empty()) FoldToStereo(add, n, g_mix.out);
#endif
}

// The sound's wave, decoded on a thread of its own the first time it is asked for (null until then, or without its
// file).
std::shared_ptr<const Wave> Want(int sound) {
  std::lock_guard lock(g_mix.mutex);
  if (g_mix.waves[sound] || g_mix.loading[sound] || g_mix.missing[sound]) return g_mix.waves[sound];
  g_mix.loading[sound] = true;
  const fs::path path = g_mix.dir / kSoundFiles[sound];
  std::thread([sound, path] {
    // perf-0486 (30 Nov 2026): at low priority. A loop takes 0.3 to 0.7 s of a core to decode, asked for in play (the
    // rain when the storm arrives); on a 2 or 4 core PC that decode took the game's threads' time slices (slow frames
    // at the storm's start). The sound is silent until it is ready anyway.
    SDL_SetCurrentThreadPriority(SDL_THREAD_PRIORITY_LOW);
    auto w = std::make_shared<Wave>();
    const auto from = std::chrono::steady_clock::now();
    const bool ok = DecodeMp3(path, *w);
    if (ok && sound < kLoops) MakeLoop(*w);
    std::lock_guard lock(g_mix.mutex);
    g_mix.loading[sound] = false;
    if (!ok) {
      g_mix.missing[sound] = true;
      REXLOG_WARN("BF weather sounds: {} could not be read: that sound is silent", path.string());
      return;
    }
    g_mix.waves[sound] = std::move(w);
    REXLOG_INFO("BF weather sounds: {} ready ({:.1f} s, {} ms to decode)", kSoundFiles[sound],
                double(g_mix.waves[sound]->frames()) / kRate,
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

// Ten times a second: what the weather asks of each loop, and the strikes whose thunder is on its way.
void Run() {
  g_mix.dir = ExecutableDir() / "data" / "sounds" / "weather";
  std::error_code ec;
  if (!fs::is_directory(g_mix.dir, ec)) {
    REXLOG_INFO("BF weather sounds: no {} : no weather sounds", g_mix.dir.string());
    return;
  }
  REXLOG_INFO("BF weather sounds: from {}, mixed into the game's own 5.1", g_mix.dir.string());
#if defined(BF_DEV_TOOLS)
  if (const char* v = std::getenv("BF_DEV_WEATHER_SOUND_OUT"); v && *v) {
    std::lock_guard lock(g_mix.mutex);
    g_mix.out_path = v;
  }
#endif
  double last_clock = -1.0;
  double said_at = 0.0;
#if defined(BF_DEV_TOOLS)
  double written_at = 0.0;
#endif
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
      g_mix.shots.clear();
    }
    was_between = between;
    const bool playing = InMatch() && !between;
    static double told_at = 0.0;
    if (now - told_at > 0.5) told_at = now, TellStormWhere();  // D208
    const native_x_renderer::WorldState w = native_x_renderer::CurrentWorldState();
    const float volume = g_test_sound ? 1.0f
                                      : float(std::clamp(REXCVAR_GET(bf_master_volume), 0.0, 100.0) / 100.0 *
                                              std::clamp(REXCVAR_GET(bf_effects_volume), 0.0, 100.0) / 100.0 *
                                              std::clamp(REXCVAR_GET(bf_weather_volume), 0.0, 100.0) / 100.0);
    const bool muted = g_game_audio_muted.load(std::memory_order_relaxed);
    // What each loop is asked for (weather_mix.cpp LoopTargets): from the match's weather, the camera's height over the
    // cloud base (D212), the rain and the wind where the camera is (the renderer's rain map and wind field, D298, D299).
    LoopInputs li;
    li.playing = playing;
    if (playing) {
      li.weather = w.weather, li.storm = w.storm, li.wind = w.wind, li.cloud_height = w.cloud_height;
      float eye[3], right[3], forward[3];
      double age = 1e9;
      const float sea = g_sea_level.load(std::memory_order_relaxed);
      if (native_x_renderer::ListenerView(eye, right, forward, &age) && age < 2.0 && std::isfinite(sea))
        li.eye_height_known = true, li.eye_height = eye[1] - sea;
      double rain_age = 1e9;
      li.rain_here = native_x_renderer::RainHere(&rain_age);
      li.rain_here_known = rain_age < 2.0;
      double wind_age = 1e9;
      li.wind_here = native_x_renderer::WindHere(&wind_age);
      li.wind_here_known = wind_age < 2.0;
    }
    const std::array<float, kLoops> want = LoopTargets(li);
    const bool any = std::any_of(want.begin(), want.end(), [](float v) { return v > 0.0f; });
    (void)any;
    // Under cover (the renderer's look about twice a second: most of five places round the camera under something),
    // while it rains.
    double cover_age = 1e9;
    const bool covered = native_x_renderer::EyeCovered(&cover_age) && cover_age < 2.0;
    static bool said_covered = false;
    if (covered != said_covered) {
      said_covered = covered;
      REXLOG_INFO("BF weather sounds: the camera is {} (the rain and the wind {})", covered ? "under cover" : "in the open",
                  covered ? "muffled" : "as they are");
    }
    for (int l = 0; l < kLoops; ++l)
      if (want[l] > 0.0f) Want(l);
    // The strikes since the last look on the world's clock (a jump of more than five seconds, as on joining or an
    // admin's change, starts afresh); each one's thunder comes from where the sky flashed (sky.cpp lights it at the
    // middle of the eye's 4 km square and the strike's offset from there) and waits as long as its sound takes to
    // come from there to the camera. Without a camera known: from the square's middle, both sides alike.
    std::vector<Shot> shots;
    // D208: the strikes are the match's storm's (they fall only under it, wherever the camera is).
    if (playing && std::max(w.storm, w.weather) >= 0.6f) {
      const double clock = w.cloud_seconds;
      if (last_clock < 0.0 || clock < last_clock || clock - last_clock > 5.0) last_clock = clock;
      native_x_renderer::LightningStrike strikes[8];
      const uint32_t n = native_x_renderer::LightningStrikes(last_clock, clock, std::max(w.storm, w.weather), strikes, 8);
      last_clock = clock;
      float eye[3], view_right[3], view_forward[3];
      double age = 1e9;
      const bool view = native_x_renderer::ListenerView(eye, view_right, view_forward, &age) && age < 1.0;
      Listener lv;
      lv.known = view;
      if (view) std::copy(eye, eye + 3, lv.eye);
      for (uint32_t i = 0; i < n; ++i) {
        // Its sound, gain, wait and place (weather_mix.cpp StrikeShot: D207, D208, D225).
        const StrikeSound ss = StrikeShot(strikes[i].x, strikes[i].z, strikes[i].bolt, strikes[i].strength, lv);
        const Shot& s = ss.shot;
        const float distance = ss.distance, dx = ss.dx, dz = ss.dz;
        if (Want(s.sound)) shots.push_back(s);
#if defined(BF_DEV_TOOLS)
        constexpr double kSayEvery = 0.0;  // tests: every strike
#else
        constexpr double kSayEvery = 30.0;
#endif
        if (now - said_at >= kSayEvery) {
          said_at = now;
          // Its bearing from the camera's facing (degrees, to the right positive), when placed.
          float bearing = 0.0f;
          if (view) {
            const float side = dx * view_right[0] + dz * view_right[2];
            const float front = dx * view_forward[0] + dz * view_forward[2];
            bearing = std::atan2(side / std::max(1e-6f, std::hypot(view_right[0], view_right[2])),
                                 front / std::max(1e-6f, std::hypot(view_forward[0], view_forward[2]))) *
                      57.29578f;
          }
          REXLOG_INFO("BF weather sounds: a strike {:.0f} m off{}: {} in {:.1f} s", distance,
                      view ? fmt::format(", {:.0f} degrees from the view", bearing) : std::string(" (no view)"),
                      kSoundFiles[s.sound], double(distance) / 343.0);
        }
      }
      for (int k = kStrikeClose; k <= kStrikeClouds; ++k) Want(k);  // ready before the first strike's thunder
    } else {
      last_clock = -1.0;
    }
    {
      std::lock_guard lock(g_mix.mutex);
      g_mix.volume_target = playing && !muted ? volume : 0.0f;
      g_mix.master = g_test_sound ? 1.0f : float(std::clamp(REXCVAR_GET(bf_master_volume), 0.0, 100.0) / 100.0);
      g_mix.shelter_target = covered ? 1.0f : 0.0f;
      for (int l = 0; l < kLoops; ++l) {
        Loop& p = g_mix.loops[l];
        p.target = want[l];
        // A minute silent: its wave let go (decoded again when wanted).
        if (p.target <= 0.0f && p.gain <= 0.0f) {
          if (p.silent_since < 0.0) p.silent_since = now;
          else if (now - p.silent_since > 60.0 && g_mix.waves[l]) g_mix.waves[l].reset(), p.at = 0;
        } else {
          p.silent_since = -1.0;
        }
      }
      for (const Shot& s : shots) {
        if (g_mix.shots.size() >= 16) break;  // (far thunder waits up to half a minute: 6 dropped some)
        g_mix.shots.push_back(s);
#if defined(BF_DEV_TOOLS)
        // Tests: where its thunder starts in BF_DEV_WEATHER_SOUND_OUT's file (about: the device's buffer ahead).
        if (!g_mix.out_path.empty())
          REXLOG_INFO("BF weather sounds: that thunder from {:.1f} s in the recording", double(g_mix.out.size() / 2 + s.wait) / kRate);
#endif
      }
    }
#if defined(BF_DEV_TOOLS)
    if (now - written_at > 5.0) written_at = now, WriteOut();
    // BF_DEV_WEATHER_SOUND_LOG=1 (g_test_sound): each second what each loop is asked for and plays now (its gain),
    // the whole's volume and the thunder on its way: the rain heard or not, without a speaker.
    static double logged_at = 0.0;
    if (g_test_sound && now - logged_at >= 1.0) {
      logged_at = now;
      std::lock_guard lock(g_mix.mutex);
      std::string gains;
      for (int l = 0; l < kLoops; ++l) gains += fmt::format(" {:.2f}/{:.2f}", want[l], g_mix.loops[l].gain);
      REXLOG_INFO("BF weather sounds (test): {}; the match's weather {:.0f}%, here {:.0f}%; loops asked/playing (rain soft, "
                  "medium, storm, wind, tornado, rumble):{}; the whole's volume {:.2f}; thunder on its way {}",
                  between ? "between two rounds, silent" : playing ? "in a round" : "not in a match", w.storm * 100.0f,
                  w.weather * 100.0f, gains, g_mix.volume, g_mix.shots.size());
    }
    // Tests: each second the weather was turned down for the game's loudness, by how much at most, where in the
    // recording, and the game's loudness then against its usual.
    {
      std::lock_guard lock(g_mix.mutex);
      if (now - g_mix.duck_said > 1.0 && g_mix.duck_most > 1.0f) {
        REXLOG_INFO("BF weather sounds: turned down {:.1f} dB under the game's {:.1f} dB (usual {:.1f}; the rain and wind {:.1f}), {:.1f} s in the recording, {}",
                    g_mix.duck_most, g_mix.duck_game, g_mix.usual_db, g_mix.bed_db, double(g_mix.out.size() / 2) / kRate,
                    g_mix.shelter > 0.5f ? "under cover" : "in the open");
        g_mix.duck_most = 0.0f, g_mix.duck_said = now;
      }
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
// of the 6 channels one after the other (host floats, the master volume and the menus' mute applied), `game_db` the
// game's own loudness in it before those (dB, RMS of the five full channels).
void WeatherAudioFrame(float* frame, int samples, float game_db) {
  if (!g_started.load(std::memory_order_relaxed)) return;
  MixInto(frame, samples, game_db);
}


// ---- The news window's storm (news_video.h StormSound; TekRantGaming, 23 Nov 2026): the medium rain and the hurricane's
// wind on loop and the strikes' thunder, from the same recordings as a match's weather (Want: decoded once, shared
// with it), on an SDL stream of their own (our menus mute the game, and the window also shows before the game runs).
// Its level: full at the window's opening (the rain at its own level, the wind about 6 dB under it: the hurricane's
// recording is 14 dB louder than the rain's), held 3 s, then faded out with a cosine to silence 15 s after the opening,
// so the trailer's sound in the window soon has the room to itself.
namespace news {
namespace {
constexpr double kStormHold = 3.0, kStormSilent = 15.0, kStormCloseFade = 0.5;
constexpr float kStormRain = 0.85f, kStormWind = 0.12f;
// The thunders: their gains, and their recordings' quiet start cut (s) or a wait (s) before them, so each one's first
// sound comes as far after its flash as the strike is away: a close crack 0.12 s on, a distant strike 1.4 s on (480 m),
// lightning in the clouds 1 s on. The recordings' first sound: 0.57 s, 1.94 s and 0.73 s in.
constexpr float kThunderGain[3] = {0.55f, 0.45f, 0.47f};
constexpr int kThunderSound[3] = {kStrikeClose, kStrikeDistant, kStrikeClouds};
constexpr double kThunderSkip[3] = {0.45, 0.54, 0.0}, kThunderWait[3] = {0.0, 0.0, 0.27};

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
      rain = g_mix.waves[kRainMedium], wind = g_mix.waves[kWindHurricane];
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
  for (int s : {int(kRainMedium), int(kWindHurricane), int(kStrikeClose), int(kStrikeDistant), int(kStrikeClouds)}) Want(s);
}
}  // namespace

void StormPrepare() { WantStormSounds(); }

void StormSound(bool open) {
  const double now = Now();
  std::unique_lock lock(g_storm.mutex);
  g_storm.volume = float(std::clamp(REXCVAR_GET(bf_master_volume), 0.0, 100.0) / 100.0 *
                         std::clamp(REXCVAR_GET(bf_effects_volume), 0.0, 100.0) / 100.0 *
                         std::clamp(REXCVAR_GET(bf_weather_volume), 0.0, 100.0) / 100.0);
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
