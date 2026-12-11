// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
//
// The weather's sound mix: rain in three strengths cross-faded with the weather, the wind with its wind, a far rumble
// under a storm, and each lightning strike's thunder after the time its sound takes to come (343 m/s), placed round
// four corner speakers by its bearing; the rain and the wind muffled under cover; the whole turned down for a moment
// while the game is loud. A thin C++ face over WeatherSphere's Rust core (crates/weathersphere-core/src/mix.rs; C: the
// ws_mix* functions in weathersphere.h): link weathersphere::port, which brings weathersphere::ffi.
//
// The caller (the game's adapter) owns the decoded sounds, the threads and the locking: it decodes each file to
// floats and calls Resample (and MakeLoop for a loop), asks LoopTargets ten times a second for what each loop should
// play and StrikeShot for each lightning strike, and on its sound thread calls Mix for each block of up to 256
// samples, adding the result into its 5.1 output.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace weathersphere {

constexpr int kRate = 48000;  // the mix's sample rate

// The sounds, by the files' names.
enum Sound {
  kRainSoft, kRainMedium, kRainStorm, kWindHurricane, kWindTornado, kThunderDistant,  // loops
  kStrikeClose, kStrikeDistant, kStrikeClouds,                                       // one per strike
  kSoundCount
};
extern const char* const kSoundFiles[kSoundCount];
constexpr int kLoops = kThunderDistant + 1;

// A block's 5.1 channels (front left, front right, centre, LFE, back left, back right): the mix uses the four corners.
constexpr int kFL = 0, kFR = 1, kBL = 4, kBR = 5;
constexpr int kBlock = 256;  // the most samples mixed at once

// A decoded sound: 48 kHz stereo, 16 bit.
struct Wave {
  std::vector<int16_t> lr;
  size_t frames() const { return lr.size() / 2; }
};

// A decoded file's interleaved stereo floats at its own `rate` as a Wave at kRate (linear resampling: rain and wind
// are noise, and the files are 44.1 or 48 kHz). `lr` must hold at least two frames and `rate` be positive.
void Resample(const std::vector<float>& lr, int rate, Wave& out);
// A loop's end faded into its start (equal power, over two seconds or a tenth of it), the faded end cut: played round
// and round it has no seam.
void MakeLoop(Wave& w);
// A bearing's gains in the four corner speakers (front left, front right, back left, back right): equal power between
// the two either side of it, the speakers at -30, 30, -110 and 110 degrees. `bearing` in radians from the listener's
// facing, to the right positive.
void QuadPan(float bearing, float g[4]);
// Smoothstep from a to b.
float Smooth(float a, float b, float x);

struct Loop {
  float gain = 0.0f;     // now (moved toward `target` a little each sample)
  float target = 0.0f;   // what the weather asks for
  size_t at = 0;         // its place, frames
  double silent_since = -1.0;
  float low[2] = {};     // its muffling's low pass (the listener under cover)
};
struct Shot {
  int sound = 0;
  int64_t wait = 0;      // frames before it starts (the thunder's way to the listener)
  size_t at = 0;
  float gain = 1.0f;
  // Where the sky flashed (world metres, x and z), when the listener was known: the thunder comes from there, panned
  // by where the listener faces as it plays. Unplaced: from all round, as the file is.
  bool placed = false;
  float x = 0.0f, z = 0.0f;
  bool begun = false;
  float pan[4] = {};     // its gains now in the front left, front right, back left and back right speakers
  float cut = 1.0f;      // its low pass now (behind the listener, or under cover, duller)
  float low[2] = {};
};

// The mix's state between blocks. The caller sets volume_target (0 to 1: its master, effects and weather volumes
// and its fades), shelter_target (1 under cover, 0 in the open), master (its master volume, 0 to 1) and each loop's
// target, and adds Shots; Mix moves the rest.
struct MixerState {
  std::array<Loop, kLoops> loops{};
  std::vector<Shot> shots;
  float volume = 0.0f, volume_target = 0.0f;
  float shelter = 0.0f, shelter_target = 0.0f;
  // The game's loud moments: how far the weather is turned down now (dB), the game's usual loudness (dB, followed
  // over some seconds) and how long the turn down is held before it lets go.
  float duck_db = 0.0f, usual_db = -200.0f, game_power = 0.0f;  // (-200: none yet)
  float duck_hold = 0.0f;
  // The rain and the wind's own loudness as the game's is measured (dB, over about 60 ms, before the turn down), and
  // the master volume (the game's loudness is taken before it, the weather's after it).
  float bed_power = 0.0f, bed_db = -200.0f, master = 1.0f;
  float last_duck = 1.0f, last_duck_shot = 1.0f;  // the last block's turn down (eased across the next)
  float duck_most = 0.0f, duck_game = -99.0f;     // the most it was turned down since the caller last reset it, and the game then
};

// The listener: where it is and faces (world metres; y up), when known.
struct Listener {
  bool known = false;
  float eye[3] = {}, right[3] = {}, forward[3] = {};
};

// One block: the loops at their gains and the strikes due, mixed into `out` (zeroed first; only kFL, kFR, kBL and kBR
// written), each sample ready to add into the caller's 5.1 at the same place. `waves[s]` is sound s's Wave or null
// (not decoded). `game_db`: the game's own loudness in its block (dB, RMS), before its master volume. Returns the
// samples mixed (n, at most kBlock). Shots that are done, or whose Wave is null, are dropped.
int Mix(MixerState& m, const Wave* const waves[kSoundCount], const Listener& view, float game_db, int n,
        float out[6][kBlock]);

// A block's mix as a stereo device hears it (the 5.1 folded: the front, the back at 0.707, scaled by 0.586), 16 bit,
// appended to `lr`.
void FoldToStereo(const float out[6][kBlock], int n, std::vector<int16_t>& lr);
// Interleaved 16 bit stereo at kRate written as a WAV file at `path` (UTF-8; false: it could not be written).
bool WriteWav(const std::string& path, const std::vector<int16_t>& lr);

// What the weather asks of each loop (0 to 1, before the volume).
struct LoopInputs {
  bool playing = false;          // in a round (else every loop silent)
  float weather = 0.0f;          // 0 fair to 1 a storm
  float storm = 0.0f;            // the storm's strength, 0 to 1
  float wind = 0.0f;             // the match's wind, 0 to 1
  float cloud_height = 250.0f;   // the cloud base over the water, metres
  bool eye_height_known = false;
  float eye_height = 0.0f;       // the listener's height over the water, metres
  bool rain_here_known = false;
  float rain_here = 0.0f;        // the rain where the listener is (under a rain cloud), 0 to 1
  bool wind_here_known = false;
  float wind_here = 1.0f;        // the wind where the listener is, as a share of the match's
};
std::array<float, kLoops> LoopTargets(const LoopInputs& in);

// A lightning strike's thunder. `x`, `z`: its offset from the middle of the 4 km square round the listener (as the sky
// lights it); `bolt`: a bolt to the ground (else a flash in the clouds); `strength` 0 to 1. With the listener known,
// the shot is placed where the sky flashed; without, it is unplaced and taken from the square's middle.
struct StrikeSound {
  Shot shot;
  float distance = 0.0f;  // metres (at least 150)
  float dx = 0.0f, dz = 0.0f;  // from the listener to the strike
};
StrikeSound StrikeShot(float x, float z, bool bolt, float strength, const Listener& view);

// The level's middle and reach (the hurricane's aim and size, D208, D213): the capture points' middle, and their
// farthest from it plus 300 m. False when there are none.
bool MapArea(const std::vector<std::array<double, 2>>& points, float& x, float& z, float& reach);
// The places two or more players stand within 120 m of each other (the strikes' targets, D208): each group's middle
// rounded to 50 m, the groups in order, as x, z pairs (every player's game takes the same ones).
std::vector<std::array<float, 2>> PlayerGroups(const std::vector<std::array<float, 2>>& at);

}  // namespace weathersphere
