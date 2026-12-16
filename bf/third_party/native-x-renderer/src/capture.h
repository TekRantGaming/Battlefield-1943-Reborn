// NativeXRenderer - frame captures for tests (D803): consecutive presented frames written as BMP files.
//
// NXR_CAPTURE="<seconds>[x<count>],..." (seconds since the renderer started) and NXR_CAPTURE_DIR=<folder>: from each
// time on, <count> consecutive frames (8 by default) as the player sees them (the back buffer before it is shown,
// HUD included) are copied into a ring of staging textures and written by a thread of their own once the GPU has
// finished them, so the frames stay consecutive and timed as in play. Without NXR_CAPTURE nothing is made or done.
// NXR_CAPTURE_FILE=<file>: while it exists, its first line "<count>" asks for that many frames at once (the file is
// deleted when taken): a test script times a burst to an event in the log.

#pragma once

#include <cstdint>

#include "DeviceContext.h"
#include "RenderDevice.h"
#include "TextureView.h"

namespace native_x_renderer {

class FrameCapture {
 public:
  // Reads the environment; false (and nothing else happens) without NXR_CAPTURE or NXR_CAPTURE_FILE.
  bool Initialize(Diligent::IRenderDevice* device);
  bool enabled() const { return enabled_; }
  // At each present, before the swap chain shows `back_buffer`: copies it when a burst is running, and writes the
  // frames the GPU has finished.
  // `presenting`: the number this frame gets when presented; `completed`: the last frame the GPU finished (the device's
  // frame fence).
  void OnPresent(Diligent::IDeviceContext* context, Diligent::ITextureView* back_buffer, uint64_t presenting,
                 uint64_t completed);
  ~FrameCapture();

 private:
  struct Impl;
  Impl* impl_ = nullptr;
  bool enabled_ = false;
};

}  // namespace native_x_renderer
