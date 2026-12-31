// Our own way to the screen on Windows: a swap chain of DXGI that is given what Vulkan drew (docs/r2d/pc.md, "Auto HDR").
//
// Windows' Auto HDR is a part of DXGI and sees no other pictures. NVIDIA's driver goes through DXGI with V-Sync alone. Without
// V-Sync it hands the pictures to the screen by itself, and in full screen it even takes the screen out of HDR for as long
// as the game has it. So on a screen with HDR and without V-Sync the pictures go this way: Vulkan draws into images of
// Direct3D 12, a copy on the card brings each into DXGI's own buffer, and DXGI shows it at once, torn where the mode is
// VK_PRESENT_MODE_IMMEDIATE_KHR. The other ways are as they were.
//
// Swapchain owns one and nobody else calls it. One thread at a time. Nothing links Direct3D: d3d12.dll and dxgi.dll are opened
// at the first use. Elsewhere than on Windows `create` says no.
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "vk.h"

namespace bf::render::backend {

class Device;

// Whether Windows' HDR is on on the screen that most of this window (a HWND) is on, by the player's own switch: a program that
// holds the screen in SDR does not change the answer. It takes less than 0.1 ms. False elsewhere.
bool hdr_on_screen(void* window);

class DxgiChain {
 public:
  DxgiChain();
  ~DxgiChain();
  DxgiChain(const DxgiChain&) = delete;
  DxgiChain& operator=(const DxgiChain&) = delete;

  // Direct3D 12 on the same card, and a fence that both know. It takes some 0.1 to 0.3 s, once.
  bool create(Device& device, std::string* error);
  const Device* device() const;
  // The swap chain on the window and `count` images to draw into. `torn`: a picture is shown at once, in the middle of a
  // refresh too. Without it the screen takes the newest at its next refresh. Neither waits.
  bool make(void* window, VkExtent2D size, uint32_t count, VkImageUsageFlags usage, bool torn, std::string* error);
  // The swap chain and the images. The caller has waited for Vulkan's queues.
  void end();
  bool made() const;

  static constexpr VkFormat kFormat = VK_FORMAT_R8G8B8A8_UNORM;
  const std::vector<VkImage>& images() const;
  // An image that the card is through with, or -1 when the time is over first.
  int acquire(uint64_t timeout_ns);
  // Shows an image, in VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, once `ready` is signalled.
  VkResult present(uint32_t index, VkSemaphore ready);

 private:
  struct State;
  std::unique_ptr<State> state_;
};

}  // namespace bf::render::backend
