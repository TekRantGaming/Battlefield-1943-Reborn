// Settings > Audio, King Kong's page: Master volume scales every audio frame the game hands the system
// (XAudioSubmitRenderDriverFrame: 256 samples on 6 channels, big endian floats), so it applies at once to all
// game audio. Music, effects and voices use the game's own sound categories (game_options.cpp).
// XAudioGetVoiceCategoryVolume, the system's volume per voice category, is logged once per category, to see
// whether the game asks for one (a way to its music volume).

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <chrono>
#include <string>

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/ppc/context.h>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#include <unistd.h>
#endif
#include "compat/sdk_module.h"

REXCVAR_DEFINE_DOUBLE(bf_master_volume, 100.0, "BF1943/Audio", "How loud all game audio is, 0 to 100 (%)");

namespace {

PPCFunc* RuntimeExport(const char* name) {
#if defined(_WIN32)
  static HMODULE runtime = bf1943::SdkModule("rexkernel");  // v0.11: the kernel and XAM exports (__imp__*) are rexkernel's
  return reinterpret_cast<PPCFunc*>(GetProcAddress(runtime, name));
#else
  return reinterpret_cast<PPCFunc*>(dlsym(RTLD_NEXT, name));
#endif
}

constexpr uint32_t kFrameSamples = 256 * 6;

}  // namespace

namespace bf1943 {
// Our menus outside a match (game_menu.cpp): the game's own sound is silent there (its start's logo sound and title
// music behind our Getting ready page, its hidden menu's music; TekRantGaming, 10 Nov: they played over ours). The mute's
// gain moves a step a frame, about 0.3 s from one end to the other, so it never clicks.
std::atomic<bool> g_game_audio_muted{false};
void SetGameAudioMuted(bool muted) { g_game_audio_muted.store(muted, std::memory_order_relaxed); }
void WeatherAudioFrame(float* frame, int samples, float game_db);  // weather_audio.cpp
void EventMusicFrame(float* frame, int samples);  // event_music.cpp: Community Night 1's song
void ChristmasAudioFrame(float* frame, int samples, float game_db);  // christmas_audio.cpp: the event's sounds (D418)
}  // namespace bf1943

// XAudioSubmitRenderDriverFrame(driver, samples): each sample scaled by the master volume before the system has it,
// and the weather's sounds added (weather_audio.cpp). The frame is each channel's 256 samples one after the other
// (front left, front right, centre, LFE, back left, back right; the SDK's audio reads it so).
extern "C" REX_FUNC(__imp__XAudioSubmitRenderDriverFrame) {
  static PPCFunc* original = RuntimeExport("__imp__XAudioSubmitRenderDriverFrame");
  static const bool off = [] {
    const char* v = std::getenv("BF_AB_OFF");
    return v && std::string(v).find("audio") != std::string::npos;
  }();
  if (off) {
    if (original) original(ctx, base);
    return;
  }
  const double volume = std::clamp(REXCVAR_GET(bf_master_volume), 0.0, 100.0) / 100.0;
  // The menus' mute, ramped across this frame from the last frame's gain to this one's (256 frames of 6 channels,
  // about 5.3 ms at 48 kHz; 56 of them from silent to full).
  static float gain = 1.0f;
  const float from = gain, target = bf1943::g_game_audio_muted.load(std::memory_order_relaxed) ? 0.0f : 1.0f;
  if (gain < target) gain = std::min(target, gain + 1.0f / 56.0f);
  else if (gain > target) gain = std::max(target, gain - 1.0f / 56.0f);
  if (ctx.r4.u32) {
    uint8_t* p = base + ctx.r4.u32;
    float frame[kFrameSamples];
    double loud = 0.0;
    for (uint32_t i = 0; i < kFrameSamples; ++i) {
      const uint8_t* q = p + i * 4;
      const uint32_t bits = uint32_t(q[0]) << 24 | uint32_t(q[1]) << 16 | uint32_t(q[2]) << 8 | q[3];
      std::memcpy(&frame[i], &bits, 4);
      if (!std::isfinite(frame[i])) frame[i] = 0.0f;
      if (i / 256 != 3) loud += double(frame[i]) * frame[i];  // (not the LFE)
      // The ramp along the frame's samples (each channel's own 256: i % 256; until 17 Nov it ran along the whole).
      frame[i] = float(frame[i] * volume * (from + (gain - from) * (float(i % 256) / 256.0f)));
    }
    const float game_db = float(10.0 * std::log10(loud / (256.0 * 5.0) + 1e-12));
    bf1943::WeatherAudioFrame(frame, 256, game_db);
    bf1943::EventMusicFrame(frame, 256);
    bf1943::ChristmasAudioFrame(frame, 256, game_db);
    for (uint32_t i = 0; i < kFrameSamples; ++i, p += 4) {
      uint32_t bits;
      std::memcpy(&bits, &frame[i], 4);
      p[0] = uint8_t(bits >> 24), p[1] = uint8_t(bits >> 16), p[2] = uint8_t(bits >> 8), p[3] = uint8_t(bits);
    }
  }
#if defined(BF_DEV_TOOLS)
  // BF_DEV_GAME_AUDIO_OUT=<file>: the whole mix as the player hears it (after the master volume, the weather and the
  // event's song), down to stereo, raw 32-bit float little endian at 48 kHz (ffmpeg -f f32le -ar 48000 -ac 2), for
  // clips of a test run with its sound; the log notes the first frame's time to line it up with the frame dumps.
  // The file is <file>.<process id>.f32.
  static FILE* mix_out = [] {
    const char* v = std::getenv("BF_DEV_GAME_AUDIO_OUT");
    if (!v || !*v) return static_cast<FILE*>(nullptr);
#if defined(_WIN32)
    const unsigned long pid = GetCurrentProcessId();
#else
    const unsigned long pid = (unsigned long)getpid();
#endif
    const std::string path = std::string(v) + "." + std::to_string(pid) + ".f32";  // (a local server runs too)
    FILE* f = std::fopen(path.c_str(), "wb");
    if (f) REXLOG_INFO("BF game audio out: {}", path);
    return f;
  }();
  if (mix_out && ctx.r4.u32) {
    static bool first = true;
    if (first) {
      first = false;
      REXLOG_INFO("BF game audio out: the first frame");
    }
    const uint8_t* q = base + ctx.r4.u32;
    float ch[6][256];
    for (uint32_t i = 0; i < kFrameSamples; ++i, q += 4) {
      const uint32_t bits = uint32_t(q[0]) << 24 | uint32_t(q[1]) << 16 | uint32_t(q[2]) << 8 | q[3];
      std::memcpy(&ch[i / 256][i % 256], &bits, 4);
    }
    float st[512];
    for (int i = 0; i < 256; ++i) {
      st[2 * i] = ch[0][i] + 0.707f * (ch[2][i] + ch[4][i]);
      st[2 * i + 1] = ch[1][i] + 0.707f * (ch[2][i] + ch[5][i]);
    }
    std::fwrite(st, sizeof(st), 1, mix_out);
    static uint64_t n = 0;
    if (++n % 64 == 0) std::fflush(mix_out);
    // Every 16 frames (85 ms of sound) the count so far with the log's time: a frame dump slows the game, and its
    // sound with it, so a clip lines its frames up by these (the sound's own time), not by the clock.
    if (n % 16 == 0) REXLOG_INFO("BF game audio out: {} samples", n * 256);
  }
  // BF_DEV_AUDIO_LEVEL=1: the frames' RMS level, logged every 5 s (tests of the volume rows without listening).
  static const bool level = std::getenv("BF_DEV_AUDIO_LEVEL") != nullptr;
  if (level && ctx.r4.u32) {
    static double sum = 0;
    static uint64_t n = 0;
    static auto last = std::chrono::steady_clock::now();
    const uint8_t* q = base + ctx.r4.u32;
    for (uint32_t i = 0; i < kFrameSamples; ++i, q += 4) {
      uint32_t bits = uint32_t(q[0]) << 24 | uint32_t(q[1]) << 16 | uint32_t(q[2]) << 8 | q[3];
      float v;
      std::memcpy(&v, &bits, 4);
      sum += double(v) * v, ++n;
    }
    if (std::chrono::steady_clock::now() - last > std::chrono::seconds(5)) {
      REXLOG_INFO("BF audio level: RMS {:.5f} over {} samples", n ? std::sqrt(sum / double(n)) : 0.0, n);
      sum = 0, n = 0, last = std::chrono::steady_clock::now();
    }
  }
#endif
  if (original) original(ctx, base);
}

// XAudioGetVoiceCategoryVolume(category, &volume): which categories the game asks about (once each).
extern "C" REX_FUNC(__imp__XAudioGetVoiceCategoryVolume) {
  static PPCFunc* original = RuntimeExport("__imp__XAudioGetVoiceCategoryVolume");
  static std::atomic<uint32_t> seen{0};
  const uint32_t category = ctx.r3.u32;
  if (category < 32 && !(seen.fetch_or(1u << category) & (1u << category)))
    REXLOG_INFO("BF audio: the game asks for voice category {}'s volume (lr {:08X})", category, uint32_t(ctx.lr));
  if (original) original(ctx, base);
}
