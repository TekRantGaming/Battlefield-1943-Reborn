// The texels of a resolve written into the guest buffer on the GPU, for the draws that read them as vertices
// (NativeXRenderer's D140, vertex_resolves.h): one compute pass (../shaders/vertex_write.comp) that lays them out as
// the guest's resolve writes them, one thread a guest texel. Nothing is waited for and nothing is read back.
//
// Bytes no texel covers keep what the guest buffer holds.
//
// And the same texels as a picture in the order of their bytes (../shaders/vertex_rows.comp), for the draws that read a
// tiled resolve as a texture that is not tiled (vertex_resolves.h, "The light of the frame before").
//
// Host C++20 with the Vulkan headers. Nothing of ReXGlue, NativeXRenderer or DiligentCore. Threads: one at a time.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "../../backend/backend.h"
#include "resolved_textures.h"

namespace bf::render::draw {

class VertexWriter {
 public:
  VertexWriter() = default;
  VertexWriter(const VertexWriter&) = delete;
  VertexWriter& operator=(const VertexWriter&) = delete;
  ~VertexWriter() { destroy(); }

  // `queue`: the queue the passes are submitted on.
  bool create(backend::Device& device, backend::Queue& queue, std::string* error);
  // The GPU must be done with every pass.
  void destroy();

  // Records the pass into `cmd`, outside a render pass. `source`: the sampled 2D view of the resolve's texels, in
  // VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL and readable by a compute shader. `guest`: the guest buffer, whose
  // earlier reads and writes are behind a barrier for a compute shader's writes (Geometry::before_gpu_write).
  // `reach`: vertex_resolve_bytes(layout). False when nothing was recorded.
  bool write(VkCommandBuffer cmd, VkImageView source, VkBuffer guest, VkDeviceSize guest_bytes,
             const ResolvedTexture::GuestLayout& layout, uint32_t reach);
  // The same for the rows: `rows` is a storage view in VK_IMAGE_LAYOUT_GENERAL, of the layout's size, which is as wide as
  // its pitch, tiled, and in k_32_32_32_32_FLOAT.
  bool write_rows(VkCommandBuffer cmd, VkImageView source, VkImageView rows, const ResolvedTexture::GuestLayout& layout);
  // The passes recorded since the last close are in the submit with `point` on the queue.
  void close(uint64_t point);

 private:
  static constexpr uint32_t kSetsPerPool = 32;
  // The two shaders: the words into the guest buffer, the rows into a picture.
  struct Pass {
    VkShaderModule module = VK_NULL_HANDLE;
    VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
  };
  bool make(Pass& pass, const uint32_t* code, size_t bytes, VkDescriptorType written, const char* name, std::string* error);
  VkDescriptorSet allocate_set(const Pass& pass);
  // Binds the set, whose second binding is `written`, and runs the pass over the layout's texels.
  void run(VkCommandBuffer cmd, const Pass& pass, VkDescriptorSet set, VkImageView source, VkWriteDescriptorSet written,
           const ResolvedTexture::GuestLayout& layout, uint32_t first_word);

  backend::Device* device_ = nullptr;
  backend::Queue* queue_ = nullptr;
  VkSampler point_ = VK_NULL_HANDLE;
  Pass words_, rows_;
  struct Pool {
    VkDescriptorPool pool = VK_NULL_HANDLE;
    uint32_t used = 0;
    bool open = false;   // it gave sets since the last close
    uint64_t point = 0;  // the last submit that reads its sets
  };
  std::vector<Pool> pools_;
  size_t current_ = 0;
};

}  // namespace bf::render::draw
