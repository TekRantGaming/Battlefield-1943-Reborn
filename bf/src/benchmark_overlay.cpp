// The benchmark's live overlay (docs/BENCHMARK.md "Overlay"): a dark glass panel at the top left while a run plays,
// in the new UI's film colours: the section, scene and shot, how far the run is and the time left, this scene's
// figures so far, the last 240 frames' times, and a warning while other programs use the PC. F2 hides and shows it
// (the performance metrics' key: they are off while a run plays). Drawn by the UI hider (free_cam.cpp) after it hides
// the game's other overlays, so this one is always on top while a run plays.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

#include <imgui.h>
#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/ui/imgui_dialog.h>

#include "benchmark.h"
#include "lang.h"
#include "launcher_kit.h"

namespace bf1943 {
bool GameMenuOpen();  // game_menu.cpp

namespace {

namespace kit = bf1943::kit;

std::string Minutes(double seconds) {
  const int m = int(std::ceil(seconds / 60.0));
  return m <= 1 ? std::string(TR("about a minute left")) : TRF("about {} minutes left", m);
}

bool g_hidden = false;  // F2 while a run plays

}  // namespace

// From the UI hider (free_cam.cpp), every frame, right after it has wiped our other overlays: so the order the
// overlays are drawn in cannot hide this one.
bool DrawPresetTest(ImGuiIO& io);  // ours, game_menu.cpp
void DrawBenchmarkOverlay(ImGuiIO& io) {
  if (DrawPresetTest(io)) return;  // ours: nothing is seen of the battle while the settings are tried out
  {
    using benchmark::Phase;
    const Phase phase = benchmark::PhaseNow();
    const bool playing = phase == Phase::kLoading || phase == Phase::kSettling || phase == Phase::kMeasuring;
    if (!playing) {
      g_hidden = false;
      return;
    }
    // F2 (the performance metrics' key) while a run plays: this overlay hidden or shown instead.
    if (rex::cvar::GetFlagByName("bf_performance_metrics") != "off") {
      rex::cvar::SetFlagByName("bf_performance_metrics", "off");
      g_hidden = !g_hidden;
    }
    const kit::Fonts& f = kit::GetFonts();
    if (g_hidden || GameMenuOpen()) return;
    const benchmark::LiveView v = benchmark::Live();
    if (!f.ui || !f.ui_bold) return;
    ImDrawList* d = ImGui::GetForegroundDrawList();
    const float u = io.DisplaySize.y / 720.0f;
    const ImVec2 a{18 * u, 18 * u}, b{a.x + 330 * u, a.y + 196 * u};
    kit::FilmGlass(d, a, b, u, kit::film::kTint, 8 * u);
    float y = a.y + 12 * u;
    const float x = a.x + 14 * u, right = b.x - 14 * u;
    // The heading: BENCHMARK, and the pass and scene counts at the right.
    kit::Spaced(d, f.ui_bold, 11 * u, {x, y}, kit::glass::kYellow, TR("BENCHMARK"), 1.5f * u);
    std::string count = TRF("Scene {} of {}", v.scene_index + 1, v.scene_count);
    if (v.passes > 1) count = TRF("Pass {} of {}", v.pass, v.passes) + "  \xC2\xB7  " + count;
    kit::PixelText(d, f.ui, 11 * u, {right - kit::TextWidth(f.ui, 11 * u, count), y}, kit::film::kText2, count.c_str());
    y += 20 * u;
    // The section and scene, the shot (or what is happening before it is measured).
    // (Once when the scene's title is its section's: "Settings, Potato to Ultra" twice was drawn before.)
    std::string title = TR(v.section.c_str());
    if (v.scene != v.section) title += std::string("  \xC2\xB7  ") + TR(v.scene.c_str());
    kit::PixelText(d, f.ui_bold, 18 * u, {x, y}, kit::film::kText, title.c_str());
    y += 24 * u;
    std::string what = phase == Phase::kLoading    ? std::string(TR("Loading the level (not measured)"))
                       : phase == Phase::kSettling ? std::string(TR("Getting ready (not measured)"))
                                                   : std::string(TR(v.shot.c_str()));
    // Feature cost: the feature's state now ("Global illumination  ·  Off").
    if (phase == Phase::kMeasuring && !v.state.empty()) what += std::string("  \xC2\xB7  ") + TR(v.state.c_str());
    kit::PixelText(d, f.ui, 13 * u, {x, y}, kit::film::kText2, what.c_str());
    y += 22 * u;
    // The run's progress and the time left.
    kit::Track(d, {x, y}, {right, y + 4 * u}, float(v.progress), true);
    y += 9 * u;
    const std::string left = Minutes(v.remaining_s);
    kit::PixelText(d, f.ui, 11 * u, {x, y}, kit::film::kText3, left.c_str());
    y += 20 * u;
    // Now, this scene's average and 1% low.
    const float col = (right - x) / 3;
    auto figure = [&](int i, const char* label, double fps) {
      const float cx = x + col * float(i);
      kit::Spaced(d, f.ui_bold, 9 * u, {cx, y}, kit::film::kText3, TR(label), 1.2f * u);
      char b[16];
      std::snprintf(b, sizeof(b), fps > 0 ? "%.0f" : "-", fps);
      kit::PixelText(d, f.ui_bold, 22 * u, {cx, y + 12 * u}, kit::film::kText, b);
      kit::PixelText(d, f.ui, 10 * u, {cx + kit::TextWidth(f.ui_bold, 22 * u, b) + 4 * u, y + 23 * u}, kit::film::kText3,
                     "FPS");
    };
    figure(0, "NOW", v.fps_now);
    figure(1, "AVERAGE", phase == Phase::kMeasuring ? v.fps_average : 0);
    figure(2, "1% LOW", phase == Phase::kMeasuring ? v.low1 : 0);
    y += 44 * u;
    // The last frames' times: the 16.7 and 33.3 ms lines (60 and 30 FPS), the top at 50 ms or the slowest frame.
    const ImVec2 ga{x, y}, gb{right, b.y - 12 * u};
    d->AddRectFilled(ga, gb, IM_COL32(0, 0, 0, 70), 3 * u);
    float top = 50.f;
    for (float ms : v.graph) top = std::max(top, std::min(ms * 1.15f, 250.f));
    for (float line : {16.667f, 33.333f}) {
      const float ly = gb.y - (gb.y - ga.y) * line / top;
      d->AddLine({ga.x, ly}, {gb.x, ly}, IM_COL32(255, 255, 255, 40), 1.f);
    }
    if (v.graph.size() > 1) {
      std::vector<ImVec2> pts;
      pts.reserve(v.graph.size());
      for (size_t i = 0; i < v.graph.size(); ++i) {
        const float px = ga.x + (gb.x - ga.x) * float(i) / float(v.graph.size() - 1);
        const float py = gb.y - (gb.y - ga.y) * std::min(1.f, v.graph[i] / top);
        pts.push_back({px, py});
      }
      d->AddPolyline(pts.data(), int(pts.size()), IM_COL32(139, 213, 80, 255), 0, 1.2f * u);
    }
    // Other programs busy: the figures are not this PC's best.
    if (v.busy) {
      const char* t = TR("OTHER PROGRAMS ARE BUSY");
      const float w = kit::TextWidth(f.ui_bold, 10 * u, t) + 14 * u;
      const ImVec2 pa{right - w, ga.y + 4 * u}, pb{right - 4 * u, ga.y + 20 * u};
      d->AddRectFilled({pa.x - 4 * u, pa.y}, pb, kit::film::kRed, 3 * u);
      kit::PixelText(d, f.ui_bold, 10 * u, {pa.x + 3 * u, pa.y + 2 * u}, kit::film::kText, t);
    }
    // How to stop it, under the panel.
    const char* hint = TR("B or Esc: cancel   F2: hide");
    kit::PixelText(d, f.ui, 10 * u, {a.x + 2 * u, b.y + 5 * u}, IM_COL32(245, 241, 230, 170), hint);
  }
}

}  // namespace bf1943
