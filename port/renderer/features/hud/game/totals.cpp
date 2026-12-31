// What our renderer did since its start, for Reborn's reports: the lines of its summary, of a mark and of each scene
// ask GetDiagnosticsTotals of the renderer's interface. NativeXRenderer 0.4.8.12 counts these in its diag.cpp.
//
// Its words for a pipeline are "ready at once" (within 20 ms, so out of the driver's cache) and "compiled". Ours say the
// same by what the driver told of the stored ones, and count one that a draw asked for first as compiled. "In play" is
// from the moment on when every stored pipeline is made. Zero because nobody measures them: the milliseconds of the
// pipelines and of the texture loads. The HD pictures and the swap chain are the features' own that make them.
//
// Also its line for a pipeline that came late (NotePipelineReady): in play each one that was ready more than 50 ms after
// a draw asked for it, 20 a minute at most, so that a report of missing objects names what was being made. With
// native_x_renderer_diagnostics those of the start too.
#include <chrono>
#include <cstdint>
#include <mutex>
#include <vector>

#include <rex/cvar.h>

#include "../../../backend/backend.h"
#include "../../../device/src/broken_bones.h"
#include "../../../draw/src/session.h"
#include "../../api/api.h"
#include "../../game/frame.h"

REXCVAR_DECLARE(bool, native_x_renderer_diagnostics);  // port/renderer/features/api/settings.cpp

namespace {

namespace api = bf::render::api;
namespace draw = bf::render::draw;
namespace features = bf::render::features;
using draw::DrawResult;

constexpr uint64_t kEvery = 32;          // frames between two looks at the counts
constexpr uint32_t kNamedAMinute = 20;  // slow pipelines in the log

std::mutex g_lock;  // of g_known: Reborn asks on threads of its own
api::DiagnosticsTotals g_known;

class Totals final : public features::Listener {
 public:
  explicit Totals(draw::HostSession* session) : session_(session) {}

  void present() override {
    if (++frames_ % kEvery) return;
    const api::DiagnosticsTotals now = count();
    {
      std::lock_guard hold(g_lock);
      g_known = now;
    }
    name_slow();
  }

 private:
  // Since the renderer's start.
  struct Draws {
    uint64_t translating, compiling, failed, waited, pipelines;
    double waited_ms;
  };
  Draws draws() const {
    const draw::HostDraws::Stats& s = session_->draws().stats();
    // The game's own draws. What a feature draws a second time is in HostDraws' results too, but the game's draw is in the
    // picture then: those have a line of their own in the log (HostDraws::take_late_repeats).
    const auto results = [&](DrawResult result) { return session_->stats().results[uint32_t(result)]; };
    Draws d{};
    d.translating = results(DrawResult::kNoTranslation);
    d.compiling = results(DrawResult::kCompiling);
    d.failed = results(DrawResult::kPipeline) + results(DrawResult::kShaderModule);
    d.waited = s.waits;
    d.waited_ms = s.waited_ms;
    d.pipelines = session_->draws().pipelines()->new_count();
    return d;
  }

  api::DiagnosticsTotals count() {
    const draw::StoredPipelines& stored = session_->stored_pipelines();
    const draw::StoredPipelines::Part of_list = stored.both();
    const draw::HostTextures::Stats& textures = session_->textures().stats();
    const Draws d = draws();
    api::DiagnosticsTotals t;
    t.frames = frames_;
    t.pipelines_failed = of_list.failed + stored.drawn_failed;
    t.pipelines_quick = stored.cached_known ? of_list.cached : 0;
    t.pipelines_slow = of_list.made - t.pipelines_quick + d.pipelines;
    t.pipelines = t.pipelines_quick + t.pipelines_slow + t.pipelines_failed;
    t.shader_failures = session_->maker().stats().refused;
    t.texture_loads = textures.loads;
    t.texture_load_bytes = textures.loaded_bytes;
    const bf_shaders::ShaderStore::Stats kept = session_->store_stats();
    t.stored_shaders = kept.shaders;
    t.stored_translations = kept.translations;
    t.stored_pipelines = kept.pipelines;
    t.stored_bytes = kept.bytes;
    t.storage_failed = kept.failed;
    t.skipped_translating = d.translating;
    t.skipped_compiling = d.compiling;
    t.skipped_failed = d.failed;
    t.waited = d.waited;
    t.waited_ms = d.waited_ms;
    t.bad_constant_draws = bf::device::g_broken_bones.load(std::memory_order_relaxed);
    if (!playing_ && (stored.finished() || !stored.open)) playing_ = true, before_play_ = d;
    if (playing_) {
      t.play_pipelines = d.pipelines - before_play_.pipelines;
      t.play_skipped_translating = d.translating - before_play_.translating;
      t.play_skipped_compiling = d.compiling - before_play_.compiling;
      t.play_skipped_failed = d.failed - before_play_.failed;
      t.play_waited = d.waited - before_play_.waited;
      t.play_waited_ms = d.waited_ms - before_play_.waited_ms;
    }
    return t;
  }

  void name_slow() {
    session_->draws().pipelines()->take_slow(slow_);
    if (slow_.empty() || !(playing_ || REXCVAR_GET(native_x_renderer_diagnostics))) return;
    const auto now = std::chrono::steady_clock::now();
    if (now - minute_ >= std::chrono::minutes(1)) minute_ = now, named_ = 0;
    for (const draw::Pipelines::Slow& slow : slow_) {
      if (named_++ >= kNamedAMinute) return;
      bf::render::backend::log(0, "slow pipeline%s: ready %.0f ms after it was asked for (VS %016llX, PS %016llX); its "
                               "draws waited or were left out meanwhile", playing_ ? " in play" : "", slow.ms,
                               static_cast<unsigned long long>(slow.vertex), static_cast<unsigned long long>(slow.pixel));
    }
  }

  draw::HostSession* session_;
  std::vector<draw::Pipelines::Slow> slow_;
  std::chrono::steady_clock::time_point minute_{};
  uint32_t named_ = 0;
  uint64_t frames_ = 0;
  bool playing_ = false;
  Draws before_play_{};
};

// Made once and never freed: the session it counts for lives to the end of the process.
Totals* g_totals = nullptr;

void attach(const features::FeatureHost& host) {
  if (g_totals || !host.frame || !host.session || !host.session->created()) return;
  g_totals = new Totals(host.session);
  host.frame->add(g_totals, features::kTellPresent);
  api::set_diagnostics_totals_provider([] {
    std::lock_guard hold(g_lock);
    return g_known;
  });
}

features::GameFeature g_feature{"totals", &attach, nullptr};
[[maybe_unused]] const bool g_added = features::add_game_feature(g_feature);

}  // namespace
