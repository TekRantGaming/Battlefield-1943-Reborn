// NativeXRenderer - Apple MetalFX's spatial scaler on DiligentCore's Vulkan device, macOS only (internal; 26 Nov 2026).
//
// The fourth upscaler of presenting (scaling.h), beside the bilinear stretch, AMD FSR 1 and NVIDIA NIS: Apple's own
// spatial upscale of the composed picture, HUD included, in its display gamma (MetalFX's perceptual mode), sharpened
// after by FSR's RCAS. MetalFX takes Metal's objects, not Vulkan's: MoltenVK hands out the Metal texture behind each
// image and the Metal command queue behind the Vulkan queue (VK_EXT_metal_objects, asked for when the device is made,
// device.cpp). The scale is a command buffer of its own on that queue, committed right after the frame's Vulkan work
// so far: Metal runs a queue's command buffers in order and orders their use of the same (tracked) textures, so the
// scale reads what the frame drew and the passes after it read the scale.

#pragma once

#include <cstdint>
#include <memory>

#include "DeviceContext.h"
#include "RenderDevice.h"
#include "Texture.h"

namespace native_x_renderer {

class MetalFxSpatial {
 public:
  MetalFxSpatial();
  ~MetalFxSpatial();

  // Whether MetalFX's spatial scaler runs on the GPU `device` was made on (and the device can hand out its Metal
  // objects). Logs why not.
  static bool Supported(Diligent::IRenderDevice* device);

  // Scales the top-left `width` x `height` of `color` to the whole of `output` (a render target and storage image).
  // Ends the context's command buffer (submitted) first. The scaler is made on the first call and again when a size
  // or a format changes. False when it could not run (logged once).
  bool Scale(Diligent::IRenderDevice* device, Diligent::IDeviceContext* context, Diligent::ITexture* color,
             uint32_t width, uint32_t height, Diligent::ITexture* output);

 private:
  struct State;  // the Metal objects (metalfx.mm)
  std::unique_ptr<State> state_;
  bool failed_ = false;
};

}  // namespace native_x_renderer
