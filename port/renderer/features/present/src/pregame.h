// The pages before the game on our present (task T-0210, row 27 of docs/renderer-parity.md): Reborn's launcher and its
// first start's pages, which are Dear ImGui dialogs of the UI system. NativeXRenderer 0.4.8.7's pre game presenter
// (pregame.cpp; MIT, Copyright (c) 2026 Gustavo Garcia): a device and swap chain of their own on the game's window, with
// the overlay, until the renderer starts. One frame per call on the UI thread: the window's size (minimized: nothing),
// the swap chain's image cleared to black, the UI system's overlay frame drawn over it, the image shown. Stopped before
// the renderer makes its own device on the same window; Dear ImGui's textures are then made again by the renderer's
// overlay.
//
// The owner makes the device on the window's surface, its allocator and a command pool (NativeXRenderer's
// Device::Create), and hands them in. The overlay frame comes from a callback: the glue asks the UI system for it
// (IUISystem::DrawOverlays with ../game/overlay_imgui.h), the test hands a frame in directly.
//
// Host C++20 with the Vulkan headers. Nothing of ReXGlue, NativeXRenderer or DiligentCore. One thread.
#pragma once
#include <cstdint>
#include <functional>
#include <string>

#include "../../../backend/backend.h"
#include "overlay.h"
#include "passes.h"
#include "presenter.h"

namespace bf::render::present {

class PreGame {
 public:
  // Records the overlay frame into `cmd` over `target`, with `overlay`.
  using DrawOverlays = std::function<void(VkCommandBuffer cmd, const PassTarget& target, Overlay& overlay)>;

  PreGame() = default;
  PreGame(const PreGame&) = delete;
  PreGame& operator=(const PreGame&) = delete;
  ~PreGame() { destroy(); }

  // StartPreGamePresenter: the passes, the overlay and the swap chain on `surface` (the window's client size).
  bool create(backend::Device& device, backend::Allocator& allocator, backend::CommandPool& pool,
              backend::Surface& surface, uint32_t width, uint32_t height, const PresenterConfig& config,
              std::string* error);
  // PresentPreGameFrame. `width` and `height` are the window's client size now. With `copy_to`, the frame's picture is
  // copied into that buffer too (rows of width x 4 bytes; for the test). Returns whether a frame was shown.
  bool frame(uint32_t width, uint32_t height, const DrawOverlays& draw, VkBuffer copy_to = VK_NULL_HANDLE);
  // The overlay, for StopPreGamePresenter's ReleaseTextures, which the caller answers on Dear ImGui's textures before
  // destroy.
  Overlay& overlay() { return overlay_; }
  Passes& passes() { return passes_; }
  // StopPreGamePresenter's end: the GPU's work done, everything released.
  void destroy();

  const Presenter& presenter() const { return presenter_; }
  uint64_t frames() const { return frames_; }
  uint64_t point() const { return point_; }  // of the last submit

 private:
  backend::Device* device_ = nullptr;
  backend::CommandPool* pool_ = nullptr;
  Passes passes_;
  Overlay overlay_;
  Presenter presenter_;
  uint64_t frames_ = 0, point_ = 0;
};

}  // namespace bf::render::present
