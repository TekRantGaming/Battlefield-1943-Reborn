// What changes from one pipeline of a frame to the next, and what each kind of change costs the driver (bench --binds):
// how many binds, and how many pipelines, would go if a state were set by a call of its own instead (the dynamic states
// of VK_EXT_extended_dynamic_state 1 to 3).
#pragma once
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <unordered_set>
#if defined(_MSC_VER)
#include <intrin.h>
#else
#include <x86intrin.h>
#endif

#include "../../backend/vk.h"
#include "../src/pipelines.h"
#include "../src/session.h"

namespace bf::render::draw {

class BindKinds {
 public:
  using Key = Pipelines::Key;

  void wrap(HostSession& session) {
    self_ = this;
    session_ = &session;
    real_ = session.device().fn.vkCmdBindPipeline;
    session.device().fn.vkCmdBindPipeline = &bind;
  }
  void clear() {
    for (Kind& k : kinds_) k = {};
    all_ = left_[0] = left_[1] = 0;
  }

  void print(double frames) {
    const auto begun = std::chrono::steady_clock::now();
    const uint64_t first = __rdtsc();
    while (std::chrono::steady_clock::now() - begun < std::chrono::milliseconds(50)) {
    }
    const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - begun).count() /
                      double(__rdtsc() - first);
    static const char* const names[kKinds] = {"first of a command buffer, or after another's", "both shaders",
                                              "the pixel shader", "the vertex shader", "the targets or samples",
                                              "the topology", "only states of set 1 and 2",
                                              "blending too (set 3)", "nothing of the key"};
    std::printf("what a pipeline has other than the one before it, a frame:\n");
    for (uint32_t i = 0; i < kKinds; ++i) {
      if (kinds_[i].calls)
        std::printf("  %-46s %7.1f  %7.3f ms  %6.0f ns each\n", names[i], double(kinds_[i].calls) / frames,
                    double(kinds_[i].ticks) * ns / 1e6 / frames, double(kinds_[i].ticks) * ns / double(kinds_[i].calls));
    }
    std::printf("binds that are left when the states of set 1 and 2 are set by calls: %.1f of %.1f; of set 3 too: %.1f\n",
                double(left_[0]) / frames, double(all_) / frames, double(left_[1]) / frames);
    std::printf("pipelines: %zu; %zu without the states of set 1 and 2; %zu without those of set 3 too\n", seen_[0].size(),
                seen_[1].size(), seen_[2].size());
  }

  // The key without what sets 1 and 2 (`sets` 1) or 1 to 3 (`sets` 2) can set by a call.
  static Key without(Key key, int sets) {
    FixedState& s = key.state;
    s.cull_mode = s.front_face = s.depth_test = s.depth_write = s.depth_compare = s.stencil_test = 0;
    s.front = s.back = {};
    s.stencil_compare_mask = s.stencil_write_mask = 0;
    s.depth_bias_constant = 0;
    s.depth_bias_slope = 0.0f;
    // Within a class of topologies (Primitive).
    key.topology = key.topology >= 4 && key.topology <= 6 ? 4 : key.topology >= 2 && key.topology <= 3 ? 2 : key.topology;
    if (sets > 1) {
      s.polygon_mode = s.depth_clamp = 0;
      for (BlendTarget& t : s.targets) t = {};
    }
    return key;
  }

 private:
  enum : uint32_t { kFirst, kBoth, kPixel, kVertex, kTargets, kTopology, kStates, kBlend, kSame, kKinds };
  struct Kind {
    uint64_t calls = 0, ticks = 0;
  };

  static VKAPI_ATTR void VKAPI_CALL bind(VkCommandBuffer cmd, VkPipelineBindPoint point, VkPipeline pipeline) {
    BindKinds& t = *self_;
    // What the draw that binds it is. A resolve or a clear has a pipeline of its own: the draw before it still stands
    // there, so a bind outside a draw counts as the same.
    const HostDraws::Last& last = t.session_->draws().last();
    const bool ours = point == VK_PIPELINE_BIND_POINT_GRAPHICS && last.vertex;
    Key now{};
    if (ours) {
      now.state = last.fixed.state;
      now.state.depth_bias_constant = now.state.depth_bias_constant || now.state.depth_bias_slope != 0.0f;
      now.state.depth_bias_slope = 0.0f;  // the values are dynamic already
      now.vertex = last.vertex->index;
      now.pixel = last.pixel ? last.pixel->index : UINT32_MAX;
      now.topology = uint8_t(last.primitives.host_type);
      now.samples = uint8_t(last.samples);
    }
    uint32_t kind = kFirst;
    ++t.all_;
    if (ours && t.known_ && t.cmd_ == cmd) {
      const Key &a = t.before_, &b = now;
      const bool vertex = a.vertex != b.vertex, pixel = a.pixel != b.pixel;
      const bool one = without(a, 1) == without(b, 1), two = without(a, 2) == without(b, 2);
      kind = vertex && pixel                                        ? kBoth
             : pixel                                                ? kPixel
             : vertex                                               ? kVertex
             : a == b                                               ? kSame
             : one                                                  ? kStates
             : two                                                  ? kBlend
             : std::memcmp(a.formats, b.formats, sizeof(a.formats)) || a.samples != b.samples ? kTargets
                                                                                              : kTopology;
      t.left_[0] += !one;
      t.left_[1] += !two;
    } else {
      ++t.left_[0];
      ++t.left_[1];
    }
    if (ours) {
      t.before_ = now;
      t.seen_[0].insert(now);
      t.seen_[1].insert(without(now, 1));
      t.seen_[2].insert(without(now, 2));
    }
    t.known_ = ours;
    t.cmd_ = cmd;
    const uint64_t begun = __rdtsc();
    t.real_(cmd, point, pipeline);
    t.kinds_[kind].ticks += __rdtsc() - begun;
    ++t.kinds_[kind].calls;
  }

  static inline BindKinds* self_ = nullptr;
  HostSession* session_ = nullptr;
  PFN_vkCmdBindPipeline real_ = nullptr;
  VkCommandBuffer cmd_ = VK_NULL_HANDLE;
  bool known_ = false;
  Key before_{};
  Kind kinds_[kKinds];
  uint64_t all_ = 0, left_[2] = {};
  std::unordered_set<Key, Pipelines::KeyHash> seen_[3];
};

}  // namespace bf::render::draw
