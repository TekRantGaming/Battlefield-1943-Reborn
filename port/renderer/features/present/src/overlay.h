// The SDK's ImGui overlays on our present (task T-0210, docs/renderer-feature-present.md, D75): the keyboard, the
// message boxes, Reborn's menus, launcher and F8 panel, the pages before the game. NativeXRenderer 0.4.8.7's Overlay
// (overlay.cpp; MIT, Copyright (c) 2026 Gustavo Garcia). Under SDK 0.11 and later the UI system holds the dialogs; a
// renderer that presents itself asks it for one overlay frame per presented frame (IUISystem::DrawOverlays), and the
// UI system hands Dear ImGui's draw data to the renderer's IOverlayRenderer on the presenting thread, inside that call.
// The renderer applies Dear ImGui 1.92's texture requests (create, update, destroy) and draws the frame over its image.
//
// This class has no ReXGlue or Dear ImGui type. `../game/overlay_imgui.h` turns an ImDrawData into an OverlayFrame
// and writes the textures' answers back, as NativeXRenderer's RenderOverlays, UpdateTextures and Upload do.
//
// Host C++20 with the Vulkan headers. Nothing of ReXGlue, NativeXRenderer or DiligentCore. Every call on the
// presenting thread.
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "../../../backend/backend.h"
#include "passes.h"

namespace bf::render::present {

// A texture of the overlay on the GPU (Dear ImGui's font atlas, an icon). Its address is the texture's id in the
// draw data, as NativeXRenderer hands out its TextureEntry.
struct OverlayTexture {
  backend::Image image;
  VkImageView view = VK_NULL_HANDLE;
};

// What a texture of the draw data asks for (ImTextureStatus).
enum class OverlayWant : uint8_t { kNone, kCreate, kUpdate, kDestroy };

// One texture of the draw data's list, and the answer to it.
struct OverlayTextureRequest {
  const void* key = nullptr;  // the ImTextureData: one texture of ours for each
  OverlayWant want = OverlayWant::kNone;
  int32_t width = 0, height = 0;
  bool alpha8 = false;            // ImTextureFormat_Alpha8, else RGBA32
  const uint8_t* pixels = nullptr;  // width * height texels
  // The answer. made: the texture is made (again); its id is `id` and its status OK. destroyed: its id is none and
  // its status Destroyed. Neither: nothing changes (a failed upload asks again in the next frame).
  bool made = false, destroyed = false;
  uint64_t id = 0;
};

// One draw command of a list (ImDrawCmd).
struct OverlayCommand {
  float clip[4] = {};  // x1, y1, x2, y2 in display coordinates
  uint64_t texture = 0;  // GetTexID(): 0 (ImTextureID_Invalid) draws with white
  uint32_t vertex_offset = 0, index_offset = 0, element_count = 0;
  bool callback = false;  // a user callback: not drawn
};

// One draw list (ImDrawList): its vertices and 16 bit indices, and its commands.
struct OverlayList {
  const OverlayVertex* vertices = nullptr;
  int32_t vertex_count = 0;
  const uint16_t* indices = nullptr;
  int32_t index_count = 0;
  std::vector<OverlayCommand> commands;
};

// One overlay frame (ImDrawData).
struct OverlayFrame {
  float display_x = 0, display_y = 0;  // DisplayPos
  float display_w = 0, display_h = 0;  // DisplaySize
  int32_t list_count = 0;              // CmdListsCount
  int32_t total_vertices = 0, total_indices = 0;
  std::vector<OverlayList> lists;
  std::vector<OverlayTextureRequest> textures;  // null list: empty
};

class Overlay {
 public:
  Overlay() = default;
  Overlay(const Overlay&) = delete;
  Overlay& operator=(const Overlay&) = delete;
  ~Overlay() { destroy(); }

  bool create(backend::Device& device, backend::Allocator& allocator, Passes& passes, std::string* error);
  // The GPU must be done with every frame.
  void destroy();

  // NativeXRenderer's UpdateTextures: each request of `frame.textures` handled and answered. A texture made is
  // uploaded in `cmd`, outside a render pass. A replaced or destroyed texture is freed once the GPU is done with it.
  void update_textures(VkCommandBuffer cmd, std::vector<OverlayTextureRequest>& textures);
  // The rest of RenderOverlays: the frame's lists drawn over `target` (in VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL),
  // recorded into `cmd` outside a render pass. Each command's texture id must be one this overlay gave (or 0).
  void draw(VkCommandBuffer cmd, const PassTarget& target, const OverlayFrame& frame);
  // The frame that was drawn last, once more, from the buffers it lies in: for a caller whose next frame is not made
  // yet. False, and nothing is drawn, when there is none, when one of the overlay's textures went since or when the
  // target has another size.
  bool draw_again(VkCommandBuffer cmd, const PassTarget& target);
  void forget() { last_.held = false; }  // the last frame is not to be drawn again
  // NativeXRenderer's ReleaseTextures: every texture freed (once the GPU is done); returns their keys, which the caller
  // sets back to no id and WantCreate.
  std::vector<const void*> release_textures();
  // The commands recorded since the last close are in the submit with `point`.
  void close(uint64_t point);

  struct Stats {
    uint64_t frames = 0, rendered = 0, again = 0, draws = 0, textures = 0, texture_failures = 0;
  };
  const Stats& stats() const { return stats_; }

 private:
  // A texture made from texels (RGBA8, `width` x `height`) and uploaded in `cmd`. Null on failure.
  std::unique_ptr<OverlayTexture> make(VkCommandBuffer cmd, uint32_t width, uint32_t height, const uint8_t* rgba);
  bool upload(VkCommandBuffer cmd, OverlayTextureRequest& request);
  void retire(std::unique_ptr<OverlayTexture> texture);
  bool reserve(backend::Buffer& buffer, VkDeviceSize bytes, VkBufferUsageFlags usage);

  backend::Device* device_ = nullptr;
  backend::Allocator* allocator_ = nullptr;
  Passes* passes_ = nullptr;
  std::unordered_map<const void*, std::unique_ptr<OverlayTexture>> textures_;
  std::unique_ptr<OverlayTexture> white_;  // for the draws without a texture, made at the first draw

  // The vertices and indices of a frame: one pair of buffers for each frame in flight and one more.
  struct Slot {
    backend::Buffer vertices, indices;
    uint64_t point = 0;
  };
  Slot slots_[kMaxFramesInFlight + 1];
  uint32_t slot_ = 0;
  bool slot_open_ = false;

  // What `draw` recorded last (draw_again).
  struct Last {
    bool held = false, again = false;  // again: recorded once more since the last close
    uint32_t slot = 0, width = 0, height = 0;
    float scale_offset[4] = {};
    std::vector<OverlayDraw> draws;
  };
  Last last_;

  struct Retired {
    backend::Image image;
    VkImageView view = VK_NULL_HANDLE;
    backend::Buffer buffer;
    uint64_t point = UINT64_MAX;  // set at the close
  };
  std::vector<Retired> retired_;
  Stats stats_;
};

}  // namespace bf::render::present
