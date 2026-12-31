// The features on a session: what tells the frame (features/game/frame.h) of the game's draws, clears, Resolves and
// Presents, and attaches the features of its list. The program uses it (port/app/src/bind_features.cpp), and
// test/program checks it with this track's features.
//
// It listens to the session itself, so whoever draws with the session needs to tell it only the Resolves (the caller's
// address decides what one is) and the Present:
//   - SessionHook: a draw before anything of it is recorded, and a depth clear. Here the frame tells the
//     moments that come before a draw, and a feature may leave a draw out.
//   - DrawHook::after: a draw that was recorded, with what it decided. Here the frame classes it.
//   - DrawClassifier: the class of a draw before it is recorded, asked only while a feature has a hook on the draws.
//
// It runs at each of the frame's draws, a few thousand, so it looks nothing up: the draw path hands on the shaders'
// records and bindings, the state holds the registers, and one DrawInfo is filled again and again. While no feature
// asks for anything that comes from the draws (Frame::wants_draws), it is not told of them at all, for whole frames.
//
// Everything is on the thread that uses the session.
#pragma once
#include <cstdint>
#include <cstdio>

#include "../../draw/src/session.h"
#include "../game/frame.h"
#include "../game/kept_draws.h"
#include "gpu_benchmark.h"
#include "gpu_sections.h"

namespace bf::render::features {

class SessionFeatures final : public draw::SessionHook,
                              public draw::DrawHook,
                              public draw::DrawClassifier {
 public:
  SessionFeatures() = default;
  SessionFeatures(const SessionFeatures&) = delete;
  SessionFeatures& operator=(const SessionFeatures&) = delete;
  ~SessionFeatures() override { detach(); }

  // Attaches the features of the list (game_features), in its order, and listens. A process does it once: a feature
  // keeps what it was given. The session must live until detach. Returns the features attached.
  uint32_t attach(draw::HostSession& session);
  // Listens no more. The features stay as they are; nothing may call them after the session is gone.
  void detach();
  bool attached() const { return session_ != nullptr; }

  // The game's Resolve before the session's, and after it. `physical` is guest physical memory from GPU address 0,
  // `size` bytes, for NativeXRenderer's D165 (null: nothing is written): the outcome's `zeroed` says how many bytes of
  // its destination it cleared, which the caller announces.
  void resolve_before(const ResolveCall& call);
  const ResolveOutcome& resolve_after(uint8_t* physical, uint64_t size);
  const ResolveCall& resolve_call() const { return resolve_; }  // the last one told
  // The game's Present, before the frame's commands are submitted: what a feature records here is this frame's.
  // `number`: the frame's in the API's answers (FrameDiagnostics::frame).
  void present(uint64_t number);
  void present() { present(frame_.frames() + 1); }
  // No HUD over a frame with a 3D view, from the next draw on.
  void set_hud_hidden(bool on);
  // Whether the draws of the frame that runs are told.
  bool tells_draws() const { return tells_draws_; }

  Frame& frame() { return frame_; }
  KeptDraws& kept() { return kept_; }
  const GpuSections& sections() const { return sections_; }
  // The frame's counts, then each feature's own report.
  void report(FILE* out) const;

  // SessionHook.
  bool draw_start(const draw::DrawCall& call) override;
  void depth_clear(draw::Target& target, bool resolve) override;
  // DrawHook.
  uint32_t calls() const override { return tells_draws_ ? draw::kHookAfter : 0; }
  void after(VkCommandBuffer cmd, const draw::DrawHookInfo& draw, draw::DrawResult result) override;
  // DrawClassifier.
  bool classes(const draw::DrawHookInfo& draw, uint32_t& classes) override;

 private:
  void follow_wants();
  void fill(const draw::DrawHookInfo& draw);
  static bool vertex_view(void* self, uint32_t binding, VertexTextureView& out);

  draw::HostSession* session_ = nullptr;
  Frame frame_;
  KeptDraws kept_;
  GpuSections sections_;
  GpuBenchmark benchmark_;
  DrawStart start_;
  DrawInfo info_;                          // of the draw being told
  const draw::DrawCall* call_ = nullptr;   // and its call
  bool filled_ = false;                    // info_ is this draw's already (classes, then after)
  draw::GuestSurface scene_depth_;         // the main view's depth, while a view is open
  ResolveCall resolve_;
  ResolveOutcome outcome_;
  bool resolving_ = false;
  bool tells_draws_ = true;
  uint32_t models_version_ = 0;
  uint32_t features_ = 0;
  uint64_t started_ = 0, told_ = 0, classed_ = 0, classes_asked_ = 0, untold_ = 0;
};

}  // namespace bf::render::features
