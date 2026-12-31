// The Christmas event's sounds (NativeXRenderer D418, docs/CHRISTMAS-EVENT.md piece 3), made here as the game runs:
// nothing recorded, nothing downloaded, no sound of the game's own used.
//
// - Music: four carols whose tunes are hundreds of years old and free of any rights (Jingle Bells, 1857; We Wish You a
//   Merry Christmas, a West Country carol; Deck the Halls, a Welsh tune; Silent Night, 1818), played quietly on a
//   celesta (a music box's bright bell: struck partials that ring and fade), a soft plucked bass and a string pad,
//   one after another with a minute and a half of quiet between them. Under the battle: it gives way when the game
//   is loud (the frame's own loudness, as the weather's sounds take it).
// - When the air raid's bombers come into view (the renderer sees their draws: ChristmasBombersSeconds) after more
//   than a minute without them: sleigh bells shaken and a deep "Ho, ho, ho!" (a voice made of a pulse and its three
//   vowel formants, with a breath before each "o"), once a run.
//
// - Since 13 Dec 2026 the bells' shakes and the "Ho, ho, ho!" are recordings (xmas_sfx.h: CC0, data/christmas/sounds
//   bells_shake.mp3 and ho_ho_ho_merry.mp3), read on a thread of their own; the made ones stand in until they are read
//   or when the files are missing. The carols stay made here.
//
// Only while the event is on (native_x_renderer::ChristmasOn: the event server's word) and in a match; it fades in and
// out over two seconds. Mixed into the game's own frame (audio_settings.cpp), so the master volume applies.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <random>
#include <vector>

#include <SDL3/SDL_thread.h>
#include <native_x_renderer/native_x_renderer.h>
#include <rex/logging.h>

#include <memory>
#include <thread>

#include "xmas_sfx.h"

namespace bf1943 {
bool InMatch();  // auto_join.cpp
bool EventMusicHeard();  // event_music.cpp (D612)

namespace {
constexpr int kRate = 48000;
constexpr float kPi = 3.14159265f;
enum Channel { kFL = 0, kFR = 1, kC = 2, kLFE = 3, kBL = 4, kBR = 5 };

float Midi(float note) { return 440.0f * std::pow(2.0f, (note - 69.0f) / 12.0f); }

// ---- The carols. Each a melody (a note and its beats; 0: a rest) and its chords (a root and a kind, a bar each or as
// listed), with its tempo.
struct Note {
  float pitch, beats;
};
struct Chord {
  float root;  // MIDI note
  int kind;    // 0 major, 1 minor, 2 dominant seventh
  float beats;
};
struct Carol {
  const char* name;
  float bpm;
  std::vector<Note> melody;
  std::vector<Chord> chords;
  bool bells;  // sleigh bells on the beat
};

// Pitches: C4 60, D4 62, E4 64, F4 65, F#4 66, G4 67, A4 69, B4 71, C5 72, C#5 73, D5 74, E5 76, F5 77, F#5 78, G5 79.
std::vector<Carol> Carols() {
  std::vector<Carol> c;
  // Jingle Bells (James Lord Pierpont, 1857): the chorus twice, in G.
  {
    Carol k{"Jingle Bells", 112, {}, {}, true};
    const std::vector<Note> a = {{71, 1}, {71, 1}, {71, 2}, {71, 1}, {71, 1}, {71, 2}, {71, 1}, {74, 1}, {67, 1.5f},
                                 {69, 0.5f}, {71, 4}, {72, 1}, {72, 1}, {72, 1.5f}, {72, 0.5f}, {72, 1}, {71, 1},
                                 {71, 1}, {71, 0.5f}, {71, 0.5f}};
    const std::vector<Note> end1 = {{71, 1}, {69, 1}, {69, 1}, {71, 1}, {69, 2}, {74, 2}};
    const std::vector<Note> end2 = {{74, 1}, {74, 1}, {72, 1}, {69, 1}, {67, 4}};
    for (int round = 0; round < 2; ++round) {
      k.melody.insert(k.melody.end(), a.begin(), a.end());
      k.melody.insert(k.melody.end(), end1.begin(), end1.end());
      k.melody.insert(k.melody.end(), a.begin(), a.end());
      k.melody.insert(k.melody.end(), end2.begin(), end2.end());
      for (const Chord& ch : std::initializer_list<Chord>{{67, 0, 4}, {67, 0, 4}, {67, 0, 4}, {67, 0, 4}, {60, 0, 4},
                                                          {67, 0, 4}, {69, 2, 4}, {62, 2, 4}, {67, 0, 4}, {67, 0, 4},
                                                          {67, 0, 4}, {67, 0, 4}, {60, 0, 4}, {67, 0, 4}, {62, 2, 4},
                                                          {67, 0, 4}})
        k.chords.push_back(ch);
    }
    c.push_back(std::move(k));
  }
  // We Wish You a Merry Christmas (English West Country, traditional), in G, 3/4.
  {
    Carol k{"We Wish You a Merry Christmas", 132, {}, {}, false};
    k.melody = {{0, 2},     {62, 1},    {67, 1},    {67, 0.5f}, {69, 0.5f}, {67, 0.5f}, {66, 0.5f}, {64, 1},
                {64, 1},    {64, 1},    {69, 1},    {69, 0.5f}, {71, 0.5f}, {69, 0.5f}, {67, 0.5f}, {66, 1},
                {62, 1},    {62, 1},    {71, 1},    {71, 0.5f}, {72, 0.5f}, {71, 0.5f}, {69, 0.5f}, {67, 1},
                {64, 1},    {62, 0.5f}, {62, 0.5f}, {64, 1},    {69, 1},    {66, 1},    {67, 3}};
    k.chords = {{67, 0, 3}, {67, 0, 3}, {60, 0, 3}, {69, 2, 3}, {62, 0, 3}, {71, 2, 3},
                {64, 1, 3}, {60, 0, 1.5f}, {62, 2, 1.5f}, {67, 0, 3}};
    c.push_back(std::move(k));
  }
  // Deck the Halls (a Welsh tune, Nos Galan), in G.
  {
    Carol k{"Deck the Halls", 120, {}, {}, false};
    const std::vector<Note> line = {{74, 1.5f}, {72, 0.5f}, {71, 1},    {69, 1},    {67, 1},    {69, 1},
                                    {71, 1},    {67, 1},    {69, 0.5f}, {71, 0.5f}, {72, 0.5f}, {69, 0.5f},
                                    {71, 1.5f}, {69, 0.5f}, {67, 1},    {66, 1},    {67, 4}};
    k.melody = line;
    k.melody.insert(k.melody.end(), line.begin(), line.end());
    for (const Note& n : std::initializer_list<Note>{{69, 1.5f}, {71, 0.5f}, {72, 1},    {69, 1},    {71, 1.5f},
                                                     {72, 0.5f}, {74, 1},    {69, 1},    {71, 0.5f}, {73, 0.5f},
                                                     {74, 1},    {76, 0.5f}, {78, 0.5f}, {79, 1},    {78, 1},
                                                     {76, 1},    {74, 2}})
      k.melody.push_back(n);
    for (const Note& n : std::initializer_list<Note>{{74, 1.5f}, {72, 0.5f}, {71, 1},    {69, 1},    {67, 1},
                                                     {69, 1},    {71, 1},    {67, 1},    {76, 0.5f}, {76, 0.5f},
                                                     {76, 0.5f}, {76, 0.5f}, {74, 1.5f}, {72, 0.5f}, {71, 1},
                                                     {69, 1},    {67, 2}})
      k.melody.push_back(n);
    const std::vector<Chord> verse = {{67, 0, 4}, {67, 0, 2}, {62, 2, 2}, {62, 2, 4}, {67, 0, 4}};
    for (int r = 0; r < 2; ++r) k.chords.insert(k.chords.end(), verse.begin(), verse.end());
    for (const Chord& ch : std::initializer_list<Chord>{{62, 0, 4}, {67, 0, 2}, {62, 0, 2}, {69, 2, 4}, {62, 0, 4},
                                                        {67, 0, 4}, {67, 0, 2}, {64, 1, 2}, {60, 0, 2}, {62, 2, 2},
                                                        {67, 0, 4}})
      k.chords.push_back(ch);
    c.push_back(std::move(k));
  }
  // Silent Night (Franz Xaver Gruber, 1818), in C, 3/4, slow.
  {
    Carol k{"Silent Night", 84, {}, {}, false};
    k.melody = {{67, 1.5f}, {69, 0.5f}, {67, 1},    {64, 3},    {67, 1.5f}, {69, 0.5f}, {67, 1},    {64, 3},
                {74, 2},    {74, 1},    {71, 3},    {72, 2},    {72, 1},    {67, 3},    {69, 2},    {69, 1},
                {72, 1.5f}, {71, 0.5f}, {69, 1},    {67, 1.5f}, {69, 0.5f}, {67, 1},    {64, 3},    {69, 2},
                {69, 1},    {72, 1.5f}, {71, 0.5f}, {69, 1},    {67, 1.5f}, {69, 0.5f}, {67, 1},    {64, 3},
                {74, 2},    {74, 1},    {77, 1.5f}, {74, 0.5f}, {71, 1},    {72, 3},    {76, 3},    {72, 1},
                {67, 1},    {64, 1},    {67, 1.5f}, {65, 0.5f}, {62, 1},    {60, 6}};
    k.chords = {{60, 0, 6}, {60, 0, 6}, {67, 2, 6}, {60, 0, 6}, {65, 0, 6}, {60, 0, 6},
                {65, 0, 6}, {60, 0, 6}, {67, 2, 6}, {60, 0, 6}, {60, 0, 3}, {67, 2, 3}, {60, 0, 6}};
    c.push_back(std::move(k));
  }
  return c;
}

// ---- Voices.
struct Voice {
  float freq = 0, amp = 0, age = 0, length = 0;
  int kind = 0;  // 0 celesta, 1 plucked bass, 2 pad, 3 a sleigh bell's jingle, 4 a recording, 5 the laugh's recording
  float pan = 0.5f;
  float phase[4] = {};
  std::shared_ptr<const std::vector<float>> pcm;  // kinds 4 and 5: the recording, played `freq` times as fast
};

// The recordings (read once on a thread of their own: never on the sound thread).
struct Recordings {
  std::shared_ptr<const std::vector<float>> bells, laugh;
};
std::atomic<bool> g_rec_ready{false};
Recordings g_rec;
void ReadRecordings() {
  static std::atomic<bool> started{false};
  if (started.exchange(true)) return;
  std::thread([] {
    SDL_SetCurrentThreadPriority(SDL_THREAD_PRIORITY_LOW);  // ours: a match is played meanwhile
    std::vector<float> bells, laugh;
    if (xmas_sfx::Load("bells_shake", 0.8f, bells)) g_rec.bells = std::make_shared<const std::vector<float>>(std::move(bells));
    if (xmas_sfx::Load("ho_ho_ho_merry", 0.9f, laugh)) g_rec.laugh = std::make_shared<const std::vector<float>>(std::move(laugh));
    g_rec_ready = true;
  }).detach();
}

// A one-pole low pass and a two-pole resonator (the voice's formants).
struct Resonator {
  float a1 = 0, a2 = 0, gain = 0, y1 = 0, y2 = 0;
  void Set(float freq, float bandwidth) {
    const float r = std::exp(-kPi * bandwidth / kRate);
    a1 = 2.0f * r * std::cos(2.0f * kPi * freq / kRate);
    a2 = -r * r;
    gain = (1.0f - r) * 2.0f * std::sin(2.0f * kPi * freq / kRate);  // about 1 at the formant's peak
  }
  float Run(float x) {
    const float y = gain * x + a1 * y1 + a2 * y2;
    y2 = y1, y1 = y;
    return y;
  }
};

// "Ho, ho, ho!": three syllables, each a breath (noise through the vowel's formants) then the voiced "o" (a pulse train
// through them), the pitch falling a little within each and from one to the next.
struct Laugh {
  bool on = false;
  float t = 0;
  Resonator f[3];
  float pulse_phase = 0;
  std::minstd_rand rng{7};
};

struct State {
  std::vector<Carol> carols;
  std::vector<Voice> voices;
  int carol = -1;
  size_t note = 0, chord = 0;
  double note_left = 0, chord_left = 0, beat_left = 0;
  double rest_left = 25.0;  // seconds before the first carol (once in a match with the event on)
  float fade = 0.0f;        // the whole event's sound, 0 to 1
  float duck = 1.0f;        // the music under the battle
  Laugh laugh;
  int bells_left = 0;       // shakes still to come (the raid's)
  double bell_wait = 0;
  bool raid_armed = true;
  std::minstd_rand rng{1943};
  bool said = false;
} g;

void Start(int kind, float freq, float amp, float length, float pan) {
  if (g.voices.size() >= 96) return;
  Voice v;
  v.kind = kind, v.freq = freq, v.amp = amp, v.length = length, v.pan = pan;
  for (float& p : v.phase) p = std::uniform_real_distribution<float>(0.0f, 1.0f)(g.rng);
  g.voices.push_back(v);
}

// A shake of the sleigh's bells: the recording (a little faster or slower each time, left or right), else a cluster of
// small jingles a few milliseconds apart.
void Shake(float amp) {
  std::uniform_real_distribution<float> u(0.0f, 1.0f);
  if (g_rec_ready && g_rec.bells) {
    if (g.voices.size() >= 128) return;
    Voice v;
    v.kind = 4, v.pcm = g_rec.bells;
    v.freq = 0.93f + 0.14f * u(g.rng);
    v.amp = amp * 3.0f * (0.75f + 0.25f * u(g.rng));  // (the made shake: seven jingles, about 3x the one recording)
    v.length = float(v.pcm->size()) / (v.freq * kRate);
    v.pan = 0.3f + 0.4f * u(g.rng);
    g.voices.push_back(std::move(v));
    return;
  }
  for (int k = 0; k < 7; ++k) {
    Voice v;
    v.kind = 3;
    v.freq = 2600.0f + 1500.0f * u(g.rng);
    v.amp = amp * (0.6f + 0.4f * u(g.rng));
    v.length = 0.35f;
    v.pan = 0.3f + 0.4f * u(g.rng);
    v.age = -0.045f * u(g.rng);  // (a negative age: starts that much later)
    for (float& p : v.phase) p = u(g.rng);
    if (g.voices.size() < 128) g.voices.push_back(v);
  }
}

float VoiceSample(Voice& v) {
  const float dt = 1.0f / kRate;
  v.age += dt;
  if (v.age < 0.0f) return 0.0f;
  const float t = v.age;
  float s = 0.0f;
  switch (v.kind) {
    case 4:
    case 5: {  // a recording, read with a linear step
      const std::vector<float>& p = *v.pcm;
      const float at = t * v.freq * float(kRate);
      const size_t k = size_t(at);
      if (k + 1 >= p.size()) return 0.0f;
      const float f = at - float(k);
      s = p[k] * (1.0f - f) + p[k + 1] * f;
      break;
    }
    case 0: {  // celesta: a struck bar's partials (1, 4, 10 times; the high ones die fast) and a soft hammer
      const float partials[3] = {1.0f, 4.0f, 10.03f}, amps[3] = {1.0f, 0.25f, 0.08f}, decay[3] = {2.2f, 7.0f, 18.0f};
      for (int k = 0; k < 3; ++k) {
        v.phase[k] += v.freq * partials[k] * dt;
        v.phase[k] -= std::floor(v.phase[k]);
        s += amps[k] * std::exp(-decay[k] * t) * std::sin(2.0f * kPi * v.phase[k]);
      }
      s *= std::min(t * 400.0f, 1.0f);
      break;
    }
    case 1: {  // a plucked bass: a sine and its octave, fading
      v.phase[0] += v.freq * dt, v.phase[0] -= std::floor(v.phase[0]);
      v.phase[1] += v.freq * 2.0f * dt, v.phase[1] -= std::floor(v.phase[1]);
      s = (std::sin(2.0f * kPi * v.phase[0]) + 0.3f * std::sin(2.0f * kPi * v.phase[1]) * std::exp(-6.0f * t)) *
          std::exp(-1.6f * t) * std::min(t * 200.0f, 1.0f);
      break;
    }
    case 2: {  // the strings' pad: three slightly detuned sines with a little second harmonic, slow in and out
      const float detune[3] = {0.997f, 1.0f, 1.0031f};
      for (int k = 0; k < 3; ++k) {
        v.phase[k] += v.freq * detune[k] * dt;
        v.phase[k] -= std::floor(v.phase[k]);
        const float x = 2.0f * kPi * v.phase[k];
        s += std::sin(x) + 0.18f * std::sin(2.0f * x);
      }
      s *= (1.0f / 3.0f) * std::min(t / 0.6f, 1.0f) * std::clamp((v.length - t) / 0.8f, 0.0f, 1.0f);
      break;
    }
    case 3: {  // a jingle: a small bell's inharmonic ring and the rattle of its ball
      const float ratio[4] = {1.0f, 1.51f, 2.13f, 2.72f};
      for (int k = 0; k < 4; ++k) {
        v.phase[k] += v.freq * ratio[k] * dt;
        v.phase[k] -= std::floor(v.phase[k]);
        s += std::sin(2.0f * kPi * v.phase[k]) * (1.0f / float(k + 1));
      }
      const float noise = std::uniform_real_distribution<float>(-1.0f, 1.0f)(g.rng);
      s = (s * 0.6f + noise * 0.4f * std::exp(-60.0f * t)) * std::exp(-14.0f * t);
      break;
    }
  }
  return s * v.amp;
}

float LaughSample() {
  Laugh& l = g.laugh;
  if (!l.on) return 0.0f;
  const float dt = 1.0f / kRate;
  l.t += dt;
  if (l.t < 0.0f) return 0.0f;  // (waiting for its start)
  constexpr float kSyllable = 0.30f, kGap = 0.11f, kBreath = 0.07f;
  const int syllable = int(l.t / (kSyllable + kGap));
  if (syllable >= 3) {
    l.on = false;
    return 0.0f;
  }
  const float in = l.t - float(syllable) * (kSyllable + kGap);
  if (in > kSyllable) return 0.0f;
  // The "o" of a deep voice: F1 470, F2 820, F3 2450 Hz (a little open on the first, rounder on the last).
  const float open = 1.0f - 0.08f * float(syllable);
  l.f[0].Set(470.0f * open, 90.0f), l.f[1].Set(820.0f * open, 110.0f), l.f[2].Set(2450.0f, 170.0f);
  const float noise = std::uniform_real_distribution<float>(-1.0f, 1.0f)(l.rng);
  float source;
  if (in < kBreath) {  // the "h": breath alone
    source = noise * 0.55f * std::sin(kPi * in / kBreath * 0.5f);
  } else {
    const float v = in - kBreath, len = kSyllable - kBreath;
    const float f0 = (108.0f - 9.0f * float(syllable)) * (1.0f - 0.10f * v / len);
    l.pulse_phase += f0 * dt;
    if (l.pulse_phase >= 1.0f) l.pulse_phase -= 1.0f;
    // A glottal pulse (Rosenberg's shape: open over 60 %, closing faster) and a little breath with it.
    const float p = l.pulse_phase;
    const float glottal = p < 0.4f ? 0.5f * (1.0f - std::cos(kPi * p / 0.4f)) : p < 0.6f ? std::cos(kPi * (p - 0.4f) / 0.4f) : 0.0f;
    const float env = std::min(v / 0.03f, 1.0f) * std::clamp((len - v) / 0.09f, 0.0f, 1.0f);
    source = (glottal - 0.3f + noise * 0.08f) * env;
  }
  const float y = l.f[0].Run(source) * 1.0f + l.f[1].Run(source) * 0.6f + l.f[2].Run(source) * 0.15f;
  return y * 3.0f;  // about -11 dB on its own, so -20 dB in the front pair (xl4: un-normalised filters gave +3 dB)
}

void ChordNotes(const Chord& c, float out[3]) {
  const float third = c.kind == 1 ? 3.0f : 4.0f;
  const float fifth = c.kind == 2 ? 10.0f : 7.0f;  // (the seventh in place of the fifth: three notes in all)
  float root = c.root;
  while (root > 57.0f) root -= 12.0f;  // the pad round A3 to G#3 and up
  out[0] = root, out[1] = root + third, out[2] = root + fifth;
}

void Step(double dt) {
  // The bombers: a run seen after more than a minute without them brings the sleigh's bells and the laugh.
  double bombers = native_x_renderer::ChristmasBombersSeconds();
  // BF_XMAS_TEST_RAID=<s> (tests): the bombers taken as seen that many seconds after the event's sound began.
  static const double test_raid = [] {
    const char* v = std::getenv("BF_XMAS_TEST_RAID");
    return v && *v ? std::atof(v) : -1.0;
  }();
  static double since = 0.0;
  since += dt;
  if (test_raid >= 0.0 && since >= test_raid && since < test_raid + 1.0) bombers = 0.0;
  if (bombers > 60.0) g.raid_armed = true;
  if (g.raid_armed && bombers < 0.5) {
    g.raid_armed = false;
    g.bells_left = 16, g.bell_wait = 0.0;
    if (g_rec_ready && g_rec.laugh) {
      Voice v;
      v.kind = 5, v.pcm = g_rec.laugh, v.freq = 1.0f, v.amp = 1.0f, v.pan = 0.5f;
      v.age = -0.9f;  // (after the first few shakes)
      v.length = float(v.pcm->size()) / kRate;
      g.voices.push_back(std::move(v));
    } else {
      g.laugh = Laugh{};
      g.laugh.on = true;
      g.laugh.t = -0.9f;  // (after the first few shakes)
    }
    REXLOG_INFO("BF Christmas sounds (D418): the air raid's bombers seen: sleigh bells and \"Ho, ho, ho!\"");
  }
  if (g.bells_left > 0) {
    g.bell_wait -= dt;
    if (g.bell_wait <= 0.0) {
      Shake(0.10f * (0.5f + 0.5f * float(g.bells_left) / 16.0f));
      --g.bells_left;
      g.bell_wait = 0.19;
    }
  }
  // The music.
  if (g.carol < 0) {
    g.rest_left -= dt;
    if (g.rest_left > 0.0) return;
    static int next = 0;
    g.carol = next++ % int(g.carols.size());
    g.note = g.chord = 0;
    g.note_left = g.chord_left = g.beat_left = 0.0;
    REXLOG_INFO("BF Christmas sounds (D418): {}", g.carols[size_t(g.carol)].name);
  }
  const Carol& c = g.carols[size_t(g.carol)];
  const double beat = 60.0 / c.bpm;
  g.note_left -= dt, g.chord_left -= dt, g.beat_left -= dt;
  if (g.note_left <= 0.0) {
    if (g.note >= c.melody.size()) {
      if (g.chord_left <= 0.0) {
        g.carol = -1;
        g.rest_left = 90.0;
      }
      return;
    }
    const Note& n = c.melody[g.note++];
    if (n.pitch > 0) Start(0, Midi(n.pitch + 12.0f), 0.16f, 3.0f, 0.55f);
    g.note_left += n.beats * beat;
  }
  if (g.chord_left <= 0.0 && g.chord < c.chords.size()) {
    const Chord& ch = c.chords[g.chord++];
    float notes[3];
    ChordNotes(ch, notes);
    const float len = float(ch.beats * beat);
    for (float n : notes) Start(2, Midi(n), 0.035f, len + 0.4f, 0.5f);
    Start(1, Midi(ch.root - 24.0f + (ch.root - 24.0f < 36.0f ? 12.0f : 0.0f)), 0.12f, 2.5f, 0.5f);
    g.chord_left += ch.beats * beat;
  }
  if (c.bells && g.beat_left <= 0.0) {
    Shake(0.035f);
    g.beat_left += beat;
  }
}

}  // namespace

// From the game's sound thread, each frame (audio_settings.cpp): `frame` the 6 channels' 256 samples each, one after
// the other (host floats, the master volume applied), `game_db` the game's own loudness in it (dB).
void ChristmasAudioFrame(float* frame, int samples, float game_db) {
  // D612 (TekRantGaming, 14 Dec 2026: "our other little Christmas jingles ... don't play during the duration of the
  // song"): while the server's song is heard (the boss round's Kinetic Krampus, D611), they fade out over two seconds
  // and wait; the carols start again 25 s after it.
  const bool want = native_x_renderer::ChristmasOn() && InMatch() && !EventMusicHeard();
  {
    static bool said_quiet = false;
    if (EventMusicHeard() != said_quiet) {
      said_quiet = !said_quiet;
      REXLOG_INFO("BF Christmas sounds (D612): {}", said_quiet ? "quiet while the server's song plays"
                                                               : "the server's song is over: back after a rest");
    }
  }
  if (!want && g.fade <= 0.0f) {
    g.voices.clear();
    g.laugh.on = false;
    g.carol = -1;
    g.rest_left = 25.0;
    return;
  }
  if (g.carols.empty()) g.carols = Carols();
  ReadRecordings();
  if (!g.said) {
    g.said = true;
    REXLOG_INFO("BF Christmas sounds (D418): on (carols, sleigh bells, the raid's laugh)");
  }
  // Under the battle: down to a quarter (-12 dB) as the game's own sound goes from -30 to -12 dB.
  const float duck_to = 1.0f - 0.75f * std::clamp((game_db + 30.0f) / 18.0f, 0.0f, 1.0f);
  const double block = double(samples) / kRate;
  Step(block);
  for (int i = 0; i < samples; ++i) {
    const float fade_step = 1.0f / (2.0f * kRate);
    g.fade = want ? std::min(1.0f, g.fade + fade_step) : std::max(0.0f, g.fade - fade_step);
    g.duck += (duck_to - g.duck) * (1.0f / (0.4f * kRate));
    float left = 0.0f, right = 0.0f, effects_l = 0.0f, effects_r = 0.0f, laugh = 0.0f;
    for (Voice& v : g.voices) {
      const float s = VoiceSample(v);
      if (v.kind == 5) {  // the laugh's recording: where the made laugh was mixed
        laugh += s;
        continue;
      }
      const bool effect = v.kind >= 3;
      (effect ? effects_l : left) += s * (1.0f - v.pan);
      (effect ? effects_r : right) += s * v.pan;
    }
    laugh += LaughSample();
    const float music = 0.5f * g.duck * g.fade, fx = 0.8f * g.fade;
    frame[kFL * 256 + i] += left * music + effects_l * fx + laugh * fx * 0.5f;
    frame[kFR * 256 + i] += right * music + effects_r * fx + laugh * fx * 0.5f;
    frame[kC * 256 + i] += laugh * fx * 0.6f;
    frame[kBL * 256 + i] += left * music * 0.35f + effects_l * fx * 0.3f;
    frame[kBR * 256 + i] += right * music * 0.35f + effects_r * fx * 0.3f;
  }
  g.voices.erase(std::remove_if(g.voices.begin(), g.voices.end(), [](const Voice& v) { return v.age > v.length; }),
                 g.voices.end());
}

}  // namespace bf1943
