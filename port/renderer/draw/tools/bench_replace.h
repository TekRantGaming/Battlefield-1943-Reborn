// bench --replace: other pictures in place of the game's textures, as two of the program's settings bring them. Half of
// the flat textures are drawn with an image of another size and format in their place, as from an HD pack, and half of
// the rest have other texels written over their own, as the texture patcher does it. An image that stands in has
// a colour of its own at each level, so that a draw that reads the wrong level shows.
#pragma once

#include <algorithm>
#include <cstdio>
#include <iterator>
#include <vector>

#include "../src/session.h"

namespace bf::render::draw {

class Replacer : public TextureLoadHook {
 public:
  // The session must live longer.
  explicit Replacer(HostSession& session) : session_(session) {}
  ~Replacer() override {
    if (HostTextures* const textures = session_.draws().textures()) textures->remove_load_hook(this);
    backend::Queue& queue = session_.command_pool().queue();
    queue.wait(queue.mark());
    for (Picture& p : pictures_) {
      session_.device().fn.vkDestroyImageView(session_.device().handle, p.view, nullptr);
      session_.allocator().destroy(p.image);
    }
  }

  bool create() {
    HostTextures* const textures = session_.draws().textures();
    const VkCommandBuffer cmd = session_.command_pool().begin();
    if (!textures || !cmd) return false;
    pictures_.resize(16);
    for (Picture& p : pictures_) {
      if (!make(cmd, p, uint32_t(&p - pictures_.data()))) return false;
    }
    const uint64_t point = session_.command_pool().submit(cmd);
    if (!point || !session_.command_pool().queue().wait(point)) return false;
    textures->add_load_hook(this);
    return true;
  }

  void load(GuestTextureLoad& load) override {
    const uint32_t which = (load.texture->key.base_page * 0x9E3779B1u) >> 24;
    if (which & 1) {
      if (load.texture->desc.dimension != ViewDimension::k2DArray) return;
      load.view = pictures_[(which >> 1) % pictures_.size()].view;
      ++drawn_;
    } else if (which & 2) {
      for (resources::LoadedLevel& level : *load.levels) {
        for (uint8_t& byte : level.data) byte ^= 0x36;
      }
      ++patched_;
    }
  }

  void tell() const { std::printf("replaced: %u loads with another picture, %u with other texels\n", drawn_, patched_); }

 private:
  struct Picture {
    backend::Image image;
    VkImageView view = VK_NULL_HANDLE;
  };

  bool make(VkCommandBuffer cmd, Picture& p, uint32_t number) {
    const backend::Functions& fn = session_.device().fn;
    const uint32_t levels = 9;
    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.imageType = VK_IMAGE_TYPE_2D;
    ci.format = number & 1 ? VK_FORMAT_R8G8B8A8_UNORM : VK_FORMAT_R16G16B16A16_SFLOAT;
    ci.extent = {256, 256, 1};
    ci.mipLevels = levels;
    ci.arrayLayers = 1;
    ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (!session_.allocator().make_image(ci, backend::MemoryUse::kDevice, p.image)) return false;
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = p.image.handle;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, levels, 0, 1};
    fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                            nullptr, 1, &barrier);
    for (uint32_t level = 0; level < levels; ++level) {
      VkClearColorValue colour{};
      for (uint32_t c = 0; c < 4; ++c) {
        colour.float32[c] = float(((number * 9 + level) * 4 + c + 1) * 0x9E3779B1u >> 24) / 255.0f;
      }
      const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, level, 1, 0, 1};
      fn.vkCmdClearColorImage(cmd, p.image.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &colour, 1, &range);
    }
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT, 0, 0, nullptr, 0,
                            nullptr, 1, &barrier);
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = p.image.handle;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
    vi.format = ci.format;
    vi.subresourceRange = barrier.subresourceRange;
    return fn.vkCreateImageView(session_.device().handle, &vi, nullptr, &p.view) == VK_SUCCESS;
  }

  HostSession& session_;
  std::vector<Picture> pictures_;
  uint32_t drawn_ = 0, patched_ = 0;
};

}  // namespace bf::render::draw
