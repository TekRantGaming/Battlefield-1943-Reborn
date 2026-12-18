// The benchmark's results (docs/BENCHMARK.md): the figures of each scope (the whole run, a section, a scene, a shot),
// the report's files (results.json, results.txt, frames.csv, frame-times.svg), reading a saved report back, and the
// comparison of two reports. No game, window or renderer here, so bf/tests/benchmark_tests.cpp checks every rule
// offline:
//   clang++ -std=c++20 -I bf/src bf/tests/benchmark_tests.cpp bf/src/benchmark_report.cpp -o benchmark_tests
#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace bf1943::benchmark {

// results.json's schema; a reader takes this one and older ones it knows.
constexpr int kSchema = 1;
// A frame longer than this is a stutter (King Kong's rule, the industry's usual 50 ms).
constexpr double kStutterMs = 50.0;
// Other programs' share above which a scene is marked busy: the processors' time outside the game and its own server
// (percent of all logical processors; Windows' own work is about 5 to 15 of it with the game alone), and the GPU's
// busiest engine less the game's own (percent).
constexpr double kBusyOtherCpu = 30.0;
constexpr double kBusyOtherGpu = 15.0;
// A burst: other programs above these in a reading (4 a second), for kBusyBurstSeconds or more of a scope, marks it busy
// too (a compile of a minute in a 75 s scene stayed under the means above, 17 Dec 2026, and cost the scene's 1% low).
constexpr double kBurstOtherCpu = 50.0;
constexpr double kBurstOtherGpu = 30.0;
constexpr double kBusyBurstSeconds = 3.0;
// The run-to-run noise assumed for one pass (percent): the average FPS, and the 1% low (noisier).
constexpr double kNoiseAverage = 3.0;
constexpr double kNoiseLow = 6.0;

// Frame time figures of a run of frames (milliseconds in, as presented by the game's swap).
struct FrameStats {
  uint64_t count = 0;
  double seconds = 0;
  double average_fps = 0;  // frames / seconds
  double low1_fps = 0;     // 1000 / the mean of the slowest ceil(N/100) frame times
  double low01_fps = 0;    // the same of the slowest ceil(N/1000)
  double p50_ms = 0, p95_ms = 0, p99_ms = 0, worst_ms = 0;  // nearest rank
  uint64_t stutters = 0;  // frames over kStutterMs
};
FrameStats Summarize(std::span<const float> frame_ms);

// What else was measured over a scope (means over its time; -1: not measured or not available on this PC).
struct Counters {
  double gpu_frame_ms = -1;   // the GPU's work for one frame (the renderer's whole-frame timer)
  double cpu_game = -1;       // the game's process, percent of all logical processors
  double cpu_server = -1;     // the benchmark's own match server (a separate process on this PC)
  double cpu_other = -1;      // everything else on the PC
  double gpu_load = -1;       // the GPU's busiest engine, every program
  double gpu_other = -1;      // the same less the game's own use
  double vram_mib = -1;       // the game's dedicated video memory
  double ram_mib = -1;        // the game's working set
  double gpu_clock_mhz = -1, gpu_temp_c = -1;
  double burst_s = 0;         // seconds other programs were above the burst levels (kBurstOtherCpu, kBurstOtherGpu)
  uint64_t pipelines = 0;     // pipelines (shaders) built while measured
  std::vector<std::pair<std::string, double>> gpu_passes;  // the renderer's passes, GPU ms a frame
  bool Busy() const {
    return cpu_other > kBusyOtherCpu || gpu_other > kBusyOtherGpu || burst_s >= kBusyBurstSeconds;
  }
};

// What limited a scope, from its frame time and the GPU's: the GPU when its work fills most of the frame.
enum class Limit { kUnknown, kGpu, kCpu, kCapped };
Limit LimitOf(const FrameStats& f, const Counters& c, double cap_fps);
const char* LimitId(Limit l);  // "gpu", "cpu", "capped", "unknown" (results.json; the pages translate their own)

struct Scope {
  std::string id;     // stable across builds: "classic", "classic.wake", "classic.wake.orbit"
  std::string title;  // English, as the page's key (translated where it is drawn)
  int version = 1;    // the scene's script version: a change makes old results "changed, not comparable"
  FrameStats frames;
  Counters counters;
  std::string limit = "unknown";
  std::vector<Scope> children;  // a section's scenes, a scene's shots
};

// One pass over the timeline: its sections (each with scenes, each with shots), and the whole pass.
struct Pass {
  int number = 1;
  Scope total;
  std::vector<Scope> sections;
};

// A scope over every pass: the median of each figure, and how far the passes' average FPS spread.
enum class Confidence { kOnePass, kHigh, kMedium, kLow };
const char* ConfidenceId(Confidence c);  // "one_pass", "high", "medium", "low"
struct Summary {
  std::string id, title;
  int version = 1;
  FrameStats median;
  double spread = 0;  // (max - min) / median of the passes' average FPS, percent; 0 with one pass
  Confidence confidence = Confidence::kOnePass;
  bool busy = false;  // a pass of it was marked busy
  std::string limit = "unknown";
  double gpu_frame_ms = -1;
  uint64_t pipelines = 0;
};
double Median(std::vector<double> v);
double SpreadPercent(const std::vector<double>& v);
Confidence ConfidenceFor(size_t passes, double spread);

// Feature cost: one enhancement off, then on, then off, the camera on a slow lap (docs/BENCHMARK.md "Feature cost").
struct FeatureCost {
  std::string id, title;
  bool measured = false;      // false: needs a restart, or not offered on this PC (why says)
  std::string why;
  double on_fps = 0, off_fps = 0;
  double on_gpu_ms = -1, off_gpu_ms = -1;
  double CostMs() const;      // GPU ms it adds (the frame time's difference when the GPU timer is not there)
};

struct Report {
  int schema = kSchema;
  std::string started;   // local time, "2026-12-17 10:42:05"
  std::string folder;    // the report's folder name, yyyymmdd-hhmmss
  double duration_s = 0;
  bool complete = true;
  // The build.
  std::string version, commit, build_kind;  // build_kind: "release" or "dev"
  bool dirty = false;
  // The PC.
  std::string cpu, gpu, driver, os, api;
  double ram_gib = 0;
  int cores = 0, threads = 0;
  // The picture.
  int output_w = 0, output_h = 0, render_w = 0, render_h = 0;
  std::string upscaler, preset;
  double refresh_hz = 0;
  double cap_fps = 0;  // the frame limit during the run (0: none)
  bool vsync = false;
  std::map<std::string, std::string> settings;  // every graphics setting as it was (cvar name = value)
  // The run's options.
  std::vector<std::string> sections;  // as asked: classic, reborn, christmas, features
  int passes = 1;
  bool keep_limit = false;
  // The measurements.
  std::vector<Pass> pass_results;
  std::vector<Summary> summaries;  // the whole run, each section, each scene and shot, in timeline order
  std::vector<FeatureCost> features;
  std::vector<std::string> notes;  // what the reader should know (shaders built, busy, a fallback used)

  const Summary* Find(const std::string& id) const;
};

// Fills `summaries` from `pass_results` (call once every pass is in).
void Summarize(Report& r);

std::string ToJson(const Report& r);
std::optional<Report> FromJson(const std::string& text, std::string* error = nullptr);
std::string ToText(const Report& r);  // English: results.txt (a player pastes it in Discord or an issue)
// frames.csv: pass,scene,shot,seconds,frame_ms; one row a frame.
struct FrameRow {
  uint16_t pass, scene, shot;
  float t;   // seconds since the pass's measuring started (loading not counted)
  float ms;
};
std::string FramesCsv(std::span<const FrameRow> rows, const std::vector<std::string>& scene_ids,
                      const std::vector<std::vector<std::string>>& shot_ids);
// frame-times.svg: every frame of pass 1, the peak in each column kept (a stutter is never averaged away), the scenes
// marked along it.
std::string FrameTimesSvg(std::span<const FrameRow> rows, const std::vector<std::string>& scene_titles);
// The graph's columns: the peak frame time in each of `columns` equal slices of the frames' time (for the page too).
std::vector<float> PeakColumns(std::span<const FrameRow> rows, size_t columns, int pass = 1);

// Two reports, scope by scope.
enum class Verdict { kFaster, kSlower, kWithinNoise, kChanged, kMissing, kBusy };
const char* VerdictId(Verdict v);
struct CompareRow {
  std::string id, title;
  int depth = 0;  // 0 the whole run, 1 a section, 2 a scene, 3 a shot
  double a_fps = 0, b_fps = 0, a_low = 0, b_low = 0;
  double change = 0, low_change = 0;  // percent, b against a (positive: b faster)
  double noise = 0;  // percent: the margin within which the change is noise
  Verdict verdict = Verdict::kMissing;
};
struct Comparison {
  std::vector<CompareRow> rows;
  std::vector<std::string> warnings;  // English: other PC, other settings, other resolution
};
// `a` the older (the baseline), `b` the newer.
Comparison Compare(const Report& a, const Report& b);
std::string CompareText(const Comparison& c, const Report& a, const Report& b);

// D1005 (TekRantGaming's decision 1, 17 Dec 2026: the player's upscaler is never switched for them; advice after the
// benchmark is welcome): whether the run's upscaler could not raise the frame rate on this PC. A temporal upscaler
// (FSR 3.1, DLSS, XeSS) drawing the view below the output's size saves graphics card time and costs some processor
// time of its own (its motion vectors, the provider's call). Where the processor, not the graphics card, sets the
// frame rate, the saving buys nothing: Classic with the client on 2 cores of a Ryzen 7 7800X3D, RTX 4070 Ti at
// 3200x1800, ran off 105.0 FPS, FSR 3.1 Quality 99.3, DLSS Quality 102.3 (perf-win run c6).
// kProcessorLimited when, in at least half of the scenes timed on the GPU (and two at least), the graphics card would
// still not be the limit at the output's full size: its frame time, half of it taken as growing with the pixels
// drawn (the view's passes; the rest, the upscale, post and HUD, already at the output's size), stays under 85% of
// the frame time (LimitOf's line for "graphics card"). Cautious on purpose: Reborn Operations on that PC with FSR 3.1
// Performance (GPU 7.6 ms at 108 FPS: 19 ms at the full size) does not get it.
enum class UpscalerAdvice { kNone, kProcessorLimited };
UpscalerAdvice AdviseUpscaler(const Report& r);

}  // namespace bf1943::benchmark
