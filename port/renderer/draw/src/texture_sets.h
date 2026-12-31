// Sets 2 and 3 of a draw (task T-0041, item 4 of docs/renderer-draw.md "What is left"): the textures and samplers of
// each stage of the translated shaders, as NativeXRenderer binds them today (DrawPath::DrawInternal in draw.cpp, with
// its binding sets of D111, and Textures::View and Textures::Sampler in textures.cpp).
//
// For a draw:
// 1. `used_texture_mask`: the fetch constants its shaders sample as textures (the SDK's
//    GetUsedTextureMaskAfterTranslation of both stages; samplers do not count). TextureBindings::request takes it.
// 2. `update_textures`: the texture of each used binding is loaded when it needs it (HostTextures::update), recorded
//    outside the render pass. One whose binding samples a resolved texture is not: nothing reads its data
//    (NativeXRenderer's GuestTextures::TryLoadTextureDataFromResolveCache).
// 3. `stage_objects`: for each texture binding of a stage, in binding order, the view (TextureViews::view: the newest
//    resolved texture at the fetch's address when it may read one, else the guest texture of the binding's dimension,
//    else the placeholder of the dimension); then for each sampler binding the sampler (Samplers::get with the fetch
//    constant's words, the draw's LOD bias, and point filtering for a fetch that reads a depth resolve's packed words,
//    `packed_sampler_mask`). A guest texture that was never loaded gives the placeholder too.
// 4. `TextureSets::get`: a descriptor set of the stage's layout (Pipelines: the images at bindings 0 to T minus 1, the
//    samplers after them) holding those objects. A set is written once. A draw whose objects equal those of an
//    earlier draw since the last close, for the same layout, gets that set again: NativeXRenderer's binding sets do
//    the same across frames (D111). Only the time differs.
//
// The sets live in descriptor pools. `close(point)`: the sets given since the last close are read by the submit with
// that point on the queue given to create. A full pool is set aside and reset once the queue has passed its last
// point; then it is used again.
//
// The draws themselves take steps 2 to 4 from draw_textures.h, which does them only where something changed since the
// draw, or the frame, before, and keeps its sets (`make_kept`) until it drops them all (`drop_kept`). What a set holds
// is still made by the functions here.
//
// Host C++20 with the Vulkan headers. Nothing of ReXGlue, NativeXRenderer or DiligentCore. Threads: one thread at a
// time.
#pragma once
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "../../backend/backend.h"
#include "../../resources/src/load.h"
#include "../../resources/src/ranges.h"
#include "samplers.h"
#include "shader_info.h"
#include "texture_bindings.h"
#include "texture_views.h"

namespace bf::render::draw {

// The fetch constants the shaders of a draw sample as textures. `pixel` may be null.
uint32_t used_texture_mask(const ShaderInfo& vertex, const ShaderInfo* pixel);

// The view dimension a texture binding of the translator samples: 1D and 2D bindings 2D arrays, 3D and stacked ones
// 3D images, cube ones cubes.
ViewDimension view_dimension(TextureDimension dimension);

// Loads the guest texture of each binding of `used_mask` that has one, needs it (HostTextures::needs_update) and
// samples it (TextureViews::takes_resolve), recorded into `cmd` outside a render pass. `fetch`: the 32 fetch constants
// the bindings were requested with. Returns how many loads failed; such a texture keeps its old data, or gives the
// placeholder when it was never loaded.
uint32_t update_textures(VkCommandBuffer cmd, TextureViews& views, HostTextures& textures, uint32_t used_mask,
                         const uint32_t (&fetch)[32][6], const resources::DirtyRanges& dirty,
                         const resources::PhysicalMemory& memory);

// Whether update_textures would record anything for these bindings now.
bool textures_need_update(TextureViews& views, uint32_t used_mask, const uint32_t (&fetch)[32][6],
                          const resources::DirtyRanges& dirty);

// What the texture set of one stage holds, in binding order.
struct StageObjects {
  std::vector<VkImageView> views;  // binding i
  std::vector<VkSampler> samplers;  // binding T + i
  std::vector<ViewKind> kinds;     // where each view came from
};

// The fetch constants of a stage's sampler bindings that read a depth resolve's packed words (TextureViews::
// reads_packed): their samplers take the nearest texel (D64, D113).
uint32_t packed_sampler_mask(TextureViews& views, const ShaderInfo& info, const uint32_t (&fetch)[32][6]);

// The objects of a stage's set. `fetch`: the 32 fetch constants (as TextureBindings::request takes them).
// `lod_bias`: the samplers' bias (NativeXRenderer's reduced scale, D49; 0 otherwise). `packed_mask`: the fetch
// constants whose samplers are point samplers (packed_sampler_mask). Marks each texture used (the guest ones in
// `frame`). False when a view or a sampler is missing (no placeholders, or a sampler Vulkan did not make): the draw
// cannot bind its set.
bool stage_objects(const ShaderInfo& info, TextureViews& views, Samplers& samplers, const uint32_t (&fetch)[32][6],
                   float lod_bias, uint32_t packed_mask, uint64_t frame, StageObjects& out);

class TextureSets {
 public:
  TextureSets() = default;
  TextureSets(const TextureSets&) = delete;
  TextureSets& operator=(const TextureSets&) = delete;
  ~TextureSets() { destroy(); }

  // `sets_per_pool`: the sets of one pool; each pool holds eight images and eight samplers a set.
  bool create(backend::Device& device, backend::Queue& queue, std::string* error, uint32_t sets_per_pool = 1024);
  // The GPU must be done with every set.
  void destroy();

  // A set given out, and the pool it lives in (for keep).
  struct Given {
    VkDescriptorSet set = VK_NULL_HANDLE;
    uint32_t pool = 0;
    uint64_t resets = 0;  // how often that pool was reset before
  };
  // The set of `layout` holding `objects`: its views at bindings 0 to T minus 1, its samplers after them, as the
  // layout has them. Views are read in the shader read only layout. VK_NULL_HANDLE when Vulkan fails.
  VkDescriptorSet get(VkDescriptorSetLayout layout, const StageObjects& objects, Given* given = nullptr);
  // A new set that `get` never gives again and that stays, over any number of submits, until the next drop_kept. Who
  // asks for it knows when a view in it is no longer the right one, and then binds it no more. A null set when Vulkan
  // fails.
  Given make_kept(VkDescriptorSetLayout layout, const StageObjects& objects);
  // Every set of make_kept so far is bound no more by what is recorded from now on. Their pools are used again once the
  // queue passed the submit of the next close.
  void drop_kept();
  // Whether a set given earlier is still one; it then lives until the submit of the next close has passed. For a draw
  // drawn again later in the frame (HostDraws::replay). What the set names must live as long.
  bool keep(const Given& given);
  // The sets given since the last close are read by the submit with this point.
  void close(uint64_t point);

  struct Stats {
    uint64_t gets = 0;
    uint64_t written = 0;   // sets allocated and written
    uint64_t reused = 0;    // sets given again
    uint64_t pools = 0;     // pools made
    uint64_t resets = 0;    // pools reset to be used again
    uint64_t kept = 0;      // sets of make_kept
  };
  const Stats& stats() const { return stats_; }
  size_t pool_count() const { return pools_.size(); }

 private:
  struct Pool {
    VkDescriptorPool pool = VK_NULL_HANDLE;
    uint64_t point = 0;   // the last submit that reads one of its sets
    bool open = false;    // it gave sets since the last close
    bool full = false;    // set aside until the queue passed `point`
    bool kept = false;    // of make_kept: its sets are read by any submit until drop_kept
    uint64_t resets = 0;
  };
  // A pool that can give sets, put into `current` (the one before is full): a full one the queue passed (reset), or a
  // new one.
  bool next_pool(size_t& current, std::string* error);
  VkDescriptorSet allocate(size_t& current, bool kept, VkDescriptorSetLayout layout);
  void write(VkDescriptorSet set, const StageObjects& objects);
  struct KeyHash {
    size_t operator()(const std::vector<uint64_t>& key) const;
  };

  backend::Device* device_ = nullptr;
  backend::Queue* queue_ = nullptr;
  uint32_t sets_per_pool_ = 1024;
  std::vector<Pool> pools_;
  size_t current_ = SIZE_MAX, current_kept_ = SIZE_MAX;
  std::unordered_map<std::vector<uint64_t>, Given, KeyHash> open_sets_;  // given since the last close
  std::vector<uint64_t> key_;
  std::vector<VkDescriptorImageInfo> infos_;
  std::vector<VkWriteDescriptorSet> writes_;
  Stats stats_;
};

}  // namespace bf::render::draw
