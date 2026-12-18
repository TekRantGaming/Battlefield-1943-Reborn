// The benchmark's statistics, report files and comparison (benchmark_report.h), offline.
// Build (no game, no SDK):
//   clang++ -std=c++20 -I bf/src bf/tests/benchmark_tests.cpp bf/src/benchmark_report.cpp -o benchmark_tests
#include "benchmark_report.h"

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using namespace bf1943::benchmark;

namespace {
int failures = 0;
void Near(const char* what, double got, double want, double tolerance = 1e-6) {
  if (std::fabs(got - want) > tolerance) {
    std::printf("FAIL %s: %.6f, want %.6f\n", what, got, want);
    ++failures;
  }
}
void True(const char* what, bool ok) {
  if (!ok) {
    std::printf("FAIL %s\n", what);
    ++failures;
  }
}

Scope MakeScope(const std::string& id, const std::string& title, double fps, int version = 1) {
  Scope s;
  s.id = id, s.title = title, s.version = version;
  std::vector<float> ms(600, float(1000.0 / fps));
  s.frames = Summarize(std::span<const float>(ms));
  s.counters.cpu_other = 5, s.counters.gpu_other = 1;
  return s;
}

Report MakeReport(double wake, double guadal, int version = 1) {
  Report r;
  r.started = "2026-12-17 10:00:00", r.version = "0.4.8.12", r.commit = "abc123", r.build_kind = "release";
  r.cpu = "CPU", r.gpu = "GPU", r.driver = "1", r.output_w = 1920, r.output_h = 1080, r.render_w = 1920, r.render_h = 1080;
  Pass p;
  p.total = MakeScope("total", "Whole run", (wake + guadal) / 2);
  Scope classic = MakeScope("classic", "Classic", (wake + guadal) / 2);
  classic.children.push_back(MakeScope("classic.wake", "Wake Island", wake, version));
  classic.children.push_back(MakeScope("classic.guadalcanal", "Guadalcanal", guadal));
  p.sections.push_back(classic);
  r.pass_results.push_back(p);
  Summarize(r);
  return r;
}
}  // namespace

int main() {
  // 0. Busy: the means over a scope, or 3 s or more of bursts (another program over half the processor).
  {
    Counters c;
    c.cpu_other = 8, c.gpu_other = 1;
    True("quiet is not busy", !c.Busy());
    c.burst_s = 2.75;
    True("2.75 s of bursts is not busy", !c.Busy());
    c.burst_s = 3.0;
    True("3 s of bursts is busy", c.Busy());
    c.burst_s = 0, c.cpu_other = 31;
    True("a mean over 30% is busy", c.Busy());
  }
  // 1. The frame statistics: 99 frames of 10 ms and one of 100 ms.
  {
    std::vector<float> ms(99, 10.f);
    ms.push_back(100.f);
    const FrameStats s = Summarize(std::span<const float>(ms));
    True("count", s.count == 100);
    Near("seconds", s.seconds, 1.09);
    Near("average", s.average_fps, 100.0 / 1.09, 1e-6);
    Near("1% low (the slowest 1 frame)", s.low1_fps, 10.0);
    Near("0.1% low (the slowest 1 frame)", s.low01_fps, 10.0);
    Near("p50", s.p50_ms, 10.0);
    Near("p99", s.p99_ms, 10.0);  // nearest rank: the 99th of 100
    Near("worst", s.worst_ms, 100.0);
    True("one stutter", s.stutters == 1);
  }
  // 1% of 1000 frames is 10: the mean of the slowest 10.
  {
    std::vector<float> ms(990, 5.f);
    for (int i = 0; i < 10; ++i) ms.push_back(float(10 + i));  // 10..19, mean 14.5
    const FrameStats s = Summarize(std::span<const float>(ms));
    Near("1% low of 1000", s.low1_fps, 1000.0 / 14.5);
    Near("0.1% low of 1000 (the slowest one)", s.low01_fps, 1000.0 / 19.0);
    True("no stutter at 19 ms", s.stutters == 0);
  }
  // Bad samples are left out, and nothing gives zeros.
  {
    std::vector<float> ms = {0.f, -1.f, NAN, INFINITY};
    const FrameStats s = Summarize(std::span<const float>(ms));
    True("no frames", s.count == 0 && s.average_fps == 0);
  }
  // 2. Medians and the spread.
  Near("median odd", Median({3, 1, 2}), 2);
  Near("median even", Median({4, 1, 2, 3}), 2.5);
  Near("spread", SpreadPercent({100, 103, 97}), 6.0);
  True("confidence one pass", ConfidenceFor(1, 0) == Confidence::kOnePass);
  True("confidence high", ConfidenceFor(3, 2.9) == Confidence::kHigh);
  True("confidence medium", ConfidenceFor(3, 5) == Confidence::kMedium);
  True("confidence low", ConfidenceFor(3, 7) == Confidence::kLow);
  // 3. Three passes summarised: the median pass's figures and the spread between them.
  {
    Report r = MakeReport(100, 50);
    Report r2 = MakeReport(110, 50), r3 = MakeReport(90, 50);
    r.pass_results.push_back(r2.pass_results.front());
    r.pass_results.push_back(r3.pass_results.front());
    r.pass_results[1].number = 2, r.pass_results[2].number = 3;
    Summarize(r);
    const Summary* w = r.Find("classic.wake");
    True("wake summarised", w != nullptr);
    if (w) {
      Near("median of 100, 110, 90", w->median.average_fps, 100.0, 1e-3);
      Near("spread 20%", w->spread, 20.0, 1e-3);
      True("low confidence", w->confidence == Confidence::kLow);
    }
  }
  // 4. The report round trip through results.json.
  {
    Report r = MakeReport(123.25, 67.5);
    r.settings["native_ao_mode"] = "gtao";
    r.notes.push_back("Shaders were built during the run: \"quoted\"\nnew line");
    FeatureCost f;
    f.id = "ao", f.title = "Ambient occlusion", f.measured = true, f.on_gpu_ms = 3.5, f.off_gpu_ms = 2.0;
    r.features.push_back(f);
    r.pass_results.front().total.counters.gpu_passes.push_back({"GTAO", 1.25});
    const std::string json = ToJson(r);
    std::string error;
    const auto back = FromJson(json, &error);
    True("read back", back.has_value());
    if (back) {
      True("same json again", ToJson(*back) == json);
      const Summary* w = back->Find("classic.wake");
      True("wake read", w && std::fabs(w->median.average_fps - 123.25) < 0.01);
      True("note read", !back->notes.empty() && back->notes[0] == r.notes[0]);
      True("feature read", back->features.size() == 1 && std::fabs(back->features[0].CostMs() - 1.5) < 1e-9);
      True("setting read", back->settings.count("native_ao_mode") && back->settings.at("native_ao_mode") == "gtao");
    }
    True("not a report", !FromJson("{\"kind\":\"other\"}").has_value());
    True("broken", !FromJson("{\"kind\":").has_value());
    True("a newer schema refused", !FromJson("{\"kind\":\"1943-reborn-benchmark\",\"schema\":99}").has_value());
  }
  // 5. The comparison: 10% faster is faster, 2% is noise, a changed scene is not compared.
  {
    const Report a = MakeReport(100, 50);
    const Report b = MakeReport(110, 51);
    const Comparison c = Compare(a, b);
    auto verdict = [&](const char* id) {
      for (const CompareRow& r : c.rows)
        if (r.id == id) return r.verdict;
      return Verdict::kMissing;
    };
    True("wake faster", verdict("classic.wake") == Verdict::kFaster);
    True("guadalcanal within noise", verdict("classic.guadalcanal") == Verdict::kWithinNoise);
    True("no warnings", c.warnings.empty());
    const Report d = MakeReport(80, 50, 2);
    True("changed scene", [&] {
      for (const CompareRow& r : Compare(a, d).rows)
        if (r.id == "classic.wake") return r.verdict == Verdict::kChanged;
      return false;
    }());
    const Report slow = MakeReport(90, 50);
    True("slower", [&] {
      for (const CompareRow& r : Compare(a, slow).rows)
        if (r.id == "classic.wake") return r.verdict == Verdict::kSlower && std::fabs(r.change + 10) < 1e-3;
      return false;
    }());
  }
  // 6. The graph keeps a stutter: one 200 ms frame among 10 ms ones lands in its column.
  {
    std::vector<FrameRow> rows;
    for (int i = 0; i < 1000; ++i) rows.push_back({1, 0, 0, float(i) * 0.01f, i == 500 ? 200.f : 10.f});
    const std::vector<float> cols = PeakColumns(rows, 100);
    float peak = 0;
    for (float v : cols) peak = std::max(peak, v);
    Near("peak kept", peak, 200.0);
    const std::string svg = FrameTimesSvg(rows, {"Wake <Island> & co"});
    True("svg escaped", svg.find("&lt;Island&gt; &amp;") != std::string::npos);
  }
  // 7. The text report has the overall line.
  {
    const std::string text = ToText(MakeReport(100, 50));
    True("text overall", text.find("Overall: 75.0 FPS average") != std::string::npos);
  }
  // 8. D1005: the upscaler advice. perf-win's measured cases at 3200x1800 (RTX 4070 Ti).
  {
    auto report = [](const std::string& upscaler, int render_w, int render_h, std::vector<std::pair<double, double>> scenes) {
      Report r;
      r.upscaler = upscaler, r.output_w = 3200, r.output_h = 1800, r.render_w = render_w, r.render_h = render_h;
      Summary total;
      total.id = "total", total.gpu_frame_ms = 5, total.median.average_fps = 100;
      r.summaries.push_back(total);
      int i = 0;
      for (const auto& [fps, gpu] : scenes) {
        Summary s;
        s.id = "classic.scene" + std::to_string(i++), s.median.average_fps = fps, s.gpu_frame_ms = gpu;
        s.limit = gpu >= 0.85 * 1000.0 / fps ? "gpu" : "cpu";
        r.summaries.push_back(s);
      }
      return r;
    };
    // Classic, the client on 2 cores, FSR 3.1 Quality (c6): ~99 FPS, GPU ~4.7 ms: advised.
    True("c6 FSR Q advised", AdviseUpscaler(report("fsr_quality", 2133, 1200, {{99.3, 4.7}, {96, 4.9}, {104, 4.5}})) ==
                                 UpscalerAdvice::kProcessorLimited);
    // Reborn, FSR 3.1 Performance at NVIDIA's 110 cap (q03): 108 FPS, GPU 7.6 ms (19 ms at full size): not advised.
    True("reborn FSR P not advised", AdviseUpscaler(report("fsr_performance", 1600, 900, {{108, 7.6}, {107, 7.5}})) ==
                                         UpscalerAdvice::kNone);
    // GPU bound scenes, DLSS Quality: not advised.
    True("gpu bound not advised", AdviseUpscaler(report("dlss_quality", 2133, 1200, {{96, 10.0}, {90, 10.5}})) ==
                                      UpscalerAdvice::kNone);
    // Native modes and plain TAA save nothing: never advised.
    True("dlaa never", AdviseUpscaler(report("dlaa", 3200, 1800, {{99, 4.7}, {99, 4.7}})) == UpscalerAdvice::kNone);
    True("fsr native never", AdviseUpscaler(report("fsr_native", 3200, 1800, {{99, 4.7}, {99, 4.7}})) == UpscalerAdvice::kNone);
    True("taa never", AdviseUpscaler(report("taa", 3200, 1800, {{99, 4.7}, {99, 4.7}})) == UpscalerAdvice::kNone);
    // One timed scene is not enough to say.
    True("one scene not enough", AdviseUpscaler(report("fsr_quality", 2133, 1200, {{99.3, 4.7}})) == UpscalerAdvice::kNone);
    // The text report says it.
    True("text advice", ToText(report("fsr_quality", 2133, 1200, {{99.3, 4.7}, {96, 4.9}})).find("Upscaler: in most scenes") !=
                            std::string::npos);
  }
  if (failures) {
    std::printf("%d FAILED\n", failures);
    return 1;
  }
  std::printf("benchmark tests: all passed\n");
  return 0;
}
