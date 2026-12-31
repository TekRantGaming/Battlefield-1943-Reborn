// The test of the textures and sets kept from draw to draw (docs/r2d/core.md, src/draw_textures.h).
//
// Every draw is looked up twice over the same HostTextures and the same resolve registry: by DrawTextures, which
// keeps what it found, with bindings and views of its own, and by the functions it stands for, which look everything
// up at each draw (TextureBindings::request, textures_need_update, texture_constants, packed_sampler_mask and
// stage_objects, proved against NativeXRenderer by test_textures, test_texture_views and test_texture_sets).
//
// Between the draws, at random, everything that can change what a draw finds: new fetch words, announcements over
// guest data, resolves with and without the packed words of a depth resolve, writes and other changes under a resolved
// texture, load hooks added and removed that draw another picture in place of a texture, reloads asked for, the
// anisotropic override, frame ends with textures evicted and resolved textures freed, everything dropped because too
// much was kept, and the pictures a depth target drew for a resolved texture (src/given.h): they take turns with each
// other and with its own image, or its newest slices lie in several of them, which must be told before the draw.
//
// Compared at each draw:
// - which constants have a texture to load, and that nothing is left to load after it;
// - what the system constants get, and that `changed` is true whenever that differs from the draw before;
// - of each stage: the views, samplers, where each view came from, and the resolved textures among them;
// - what the look up marks: the frame each texture was used in, and the resolved textures whose packed words are
//   read; both ways, since the marks of the one are taken back before the other looks up;
// - the counts of the glue's diagnosis;
// - the numbers (serials) of what a set holds: a set given again holds the same images, not later ones that got the
//   same handles.
//
// Usage: test_draw_textures [--device N] [--seed N] [--rounds N]
#include <algorithm>
#include <bit>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "other_card.h"
#include "../../backend/backend.h"
#include "../src/draw_textures.h"

using namespace bf::render;
using namespace bf::render::draw;
namespace resources = bf::resources;

namespace {

int g_failures = 0;
uint64_t g_checks = 0;

bool expect(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    if (g_failures <= 40) std::printf("FAIL %s\n", what.c_str());
  }
  return ok;
}

struct Rng {
  uint64_t s;
  explicit Rng(uint64_t seed) : s(seed * 0x9E3779B97F4A7C15ull ^ 0xA0761D6478BD642Full) { next(); }
  uint64_t next() {
    uint64_t z = (s += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
  }
  uint32_t below(uint32_t n) { return n ? uint32_t(next() % n) : 0; }
  bool one_in(uint32_t n) { return below(n) == 0; }
};

constexpr uint32_t kMemoryBytes = 4u << 20;
constexpr uint32_t kConstants = 12;  // the fetch constants the draws use, 0 to 11
constexpr uint32_t kPages = 14;      // the places textures and resolves share

// Draws a picture of its own in place of some textures, another one or none at each load.
class Hook : public TextureLoadHook {
 public:
  Hook(Rng& rng, const std::vector<VkImageView>& pictures) : rng_(rng), pictures_(pictures) {}
  void load(GuestTextureLoad& load) override {
    ++loads;
    if (load.texture->desc.dimension != ViewDimension::k2DArray || rng_.below(3)) return;
    load.view = rng_.one_in(3) ? VK_NULL_HANDLE : pictures_[rng_.below(uint32_t(pictures_.size()))];
  }
  void released(const resources::TextureKey&, VkImageView, uint64_t) override { ++releases; }
  uint64_t loads = 0, releases = 0;

 private:
  Rng& rng_;
  const std::vector<VkImageView>& pictures_;
};

struct ResolveKey {
  uint32_t address = 0, format = 0, width = 0, height = 0, slices = 1;
  bool cube = false, shadow = false;
};

// A stage's shader as far as its texture set goes.
struct Shader {
  ShaderInfo info;
  VkDescriptorSetLayout layout = VK_NULL_HANDLE;
};

// What the look ups mark in the textures.
struct Marks {
  std::vector<std::pair<HostTexture*, uint64_t>> guest;
  struct Resolved {
    ResolvedTexture* texture;
    uint64_t used;
    bool packed;
    bool operator==(const Resolved&) const = default;
  };
  std::vector<Resolved> resolved;
};

struct Counts {
  uint64_t draws = 0, loads = 0, resolves = 0, announced = 0, writes = 0, frames = 0, evicted = 0, freed = 0;
  uint64_t reloads = 0, kinds[4] = {}, packed = 0, scaled = 0, unchanged = 0, sets_again = 0;
  uint64_t pictured = 0, settled = 0;  // draws that read such a picture, and textures settled before a draw
};

class Test {
 public:
  Test(backend::Device& device, backend::Allocator& allocator, uint32_t seed)
      : device_(device), allocator_(allocator), rng_(seed), seed_(seed) {}
  void run(uint32_t rounds);

 private:
  bool create();
  void destroy();
  bool pictures();
  bool shaders();
  void random_words(uint32_t (&w)[6]);
  void event(const std::string& at);
  void resolve(const std::string& at);
  void show_picture(const std::string& at);
  void free_pictures(bool all);
  void frame_end(const std::string& at);
  void submit();
  VkCommandBuffer commands();
  void draw(const std::string& at);
  Marks marks();
  void set_marks(const Marks& m);
  // The numbers of what the bindings of a stage name now.
  std::vector<uint64_t> serials(const ShaderInfo& info, const StageObjects& objects);

  backend::Device& device_;
  backend::Allocator& allocator_;
  Rng rng_;
  uint32_t seed_;
  std::vector<uint8_t> memory_;
  resources::PhysicalMemory physical_;
  resources::DirtyRanges dirty_;
  HostTextures textures_;
  ResolvedTextures resolved_;
  Samplers samplers_;
  TextureSets sets_;
  backend::CommandPool pool_;
  VkCommandBuffer open_ = VK_NULL_HANDLE;
  TextureBindings old_bindings_, new_bindings_;
  TextureViews old_views_, new_views_;
  DrawTextures kept_;
  std::vector<backend::Image> images_;
  std::vector<VkImageView> image_views_;
  std::unique_ptr<Hook> hooks_[2];
  bool hooked_[2] = {};
  std::vector<Shader> stages_[2];
  std::vector<ResolveKey> keys_;
  uint32_t pages_[kPages] = {};
  std::vector<std::vector<uint32_t>> words_;
  uint32_t fetch_[32][6] = {};
  uint32_t changed_ = ~uint32_t(0);  // the constants written since the draw before
  uint64_t frame_ = 1;
  bool scaled_ = false;
  TextureConstants last_{};
  bool have_last_ = false;
  struct Made {
    std::vector<VkImageView> views;
    std::vector<VkSampler> samplers;
    std::vector<uint64_t> serials;
  };
  std::map<VkDescriptorSet, Made> made_;  // the sets given since everything was dropped last
  std::vector<std::shared_ptr<TargetPicture>> drawn_;  // the pictures of the resolved textures
  uint64_t drops_ = 0;
  Counts c_;
};

bool Test::pictures() {
  for (uint32_t i = 0; i < 4; ++i) {
    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.imageType = VK_IMAGE_TYPE_2D;
    ci.format = VK_FORMAT_R8G8B8A8_UNORM;
    ci.extent = {4, 4, 1};
    ci.mipLevels = ci.arrayLayers = 1;
    ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.usage = VK_IMAGE_USAGE_SAMPLED_BIT;
    backend::Image image;
    if (!allocator_.make_image(ci, backend::MemoryUse::kDevice, image)) return false;
    images_.push_back(image);
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = image.handle;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
    vi.format = ci.format;
    vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkImageView view = VK_NULL_HANDLE;
    if (device_.fn.vkCreateImageView(device_.handle, &vi, nullptr, &view) != VK_SUCCESS) return false;
    image_views_.push_back(view);
  }
  return true;
}

// Shaders of random textures and samplers, some with the same ones, numbered as Pipelines numbers them.
bool Test::shaders() {
  std::map<std::vector<uint32_t>, uint32_t> numbers;
  for (uint32_t stage = 0; stage < 2; ++stage) {
    for (uint32_t i = 0; i < 14; ++i) {
      Shader s;
      if (i && rng_.one_in(4)) {
        s = stages_[stage][rng_.below(i)];
        s.layout = VK_NULL_HANDLE;
      } else {
        s.info.stage = stage ? ShaderStage::kPixel : ShaderStage::kVertex;
        const uint32_t textures = rng_.below(stage ? 7 : 3), samplers = rng_.below(5);
        for (uint32_t t = 0; t < textures; ++t) {
          const uint32_t d = rng_.below(8);
          s.info.textures.push_back({t, rng_.below(kConstants),
                                     d == 0   ? TextureDimension::k3D
                                     : d == 1 ? TextureDimension::kCube
                                              : TextureDimension::k2D,
                                     rng_.one_in(3)});
        }
        for (uint32_t t = 0; t < samplers; ++t) {
          SamplerBinding b;
          b.binding = textures + t;
          // Mostly a constant that is read as a texture too.
          b.fetch_constant = textures && !rng_.one_in(6) ? s.info.textures[rng_.below(textures)].fetch_constant
                                                         : rng_.below(kConstants);
          b.mag_filter = uint8_t(rng_.below(4)), b.min_filter = uint8_t(rng_.below(4));
          b.mip_filter = uint8_t(rng_.below(4)), b.aniso_filter = rng_.one_in(2) ? 7 : uint8_t(rng_.below(6));
          s.info.samplers.push_back(b);
        }
      }
      std::vector<uint32_t> binds{stage};
      s.info.texture_mask = s.info.sampler_mask = 0;
      for (const TextureBinding& t : s.info.textures) {
        s.info.texture_mask |= 1u << t.fetch_constant;
        binds.insert(binds.end(), {t.fetch_constant, uint32_t(t.dimension), uint32_t(t.is_signed)});
      }
      binds.push_back(~0u);
      for (const SamplerBinding& t : s.info.samplers) {
        s.info.sampler_mask |= 1u << t.fetch_constant;
        binds.insert(binds.end(), {t.fetch_constant, uint32_t(t.mag_filter) | uint32_t(t.min_filter) << 8 |
                                                         uint32_t(t.mip_filter) << 16 | uint32_t(t.aniso_filter) << 24});
      }
      s.info.set_number = binds.size() > 2 ? numbers.try_emplace(binds, uint32_t(numbers.size()) + 1).first->second : 0;
      std::vector<VkDescriptorSetLayoutBinding> bindings;
      const uint32_t count = uint32_t(s.info.textures.size() + s.info.samplers.size());
      for (uint32_t b = 0; b < count; ++b) {
        bindings.push_back({b, b < s.info.textures.size() ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE : VK_DESCRIPTOR_TYPE_SAMPLER,
                            1, VkShaderStageFlags(stage ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT),
                            nullptr});
      }
      VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
      li.bindingCount = count;
      li.pBindings = bindings.data();
      if (device_.fn.vkCreateDescriptorSetLayout(device_.handle, &li, nullptr, &s.layout) != VK_SUCCESS) return false;
      stages_[stage].push_back(std::move(s));
    }
  }
  return true;
}

void Test::random_words(uint32_t (&w)[6]) {
  static const uint32_t kFormats[] = {6, 6, 6, 6, 22, 23, 2, 3, 10, 7, 24, 25, 26, 31, 32, 36, 37, 38, 18, 49, 1};
  for (uint32_t& x : w) x = uint32_t(rng_.next());
  const uint32_t type = rng_.below(12) ? 2 : rng_.below(4);
  uint32_t dimension = rng_.below(8) < 6 ? 1 : rng_.below(4);
  uint32_t format = kFormats[rng_.below(sizeof(kFormats) / 4)];
  // One in sixteen past the end of the guest memory: its load fails.
  uint32_t page = rng_.one_in(16) ? (kMemoryBytes >> 12) + 1 + rng_.below(64) : pages_[rng_.below(kPages)];
  if (rng_.one_in(2)) {
    const ResolveKey& k = keys_[rng_.below(uint32_t(keys_.size()))];
    page = k.address >> 12;
    dimension = k.cube ? 3 : 1;
    if (rng_.below(3)) format = (k.format == 22 || k.format == 23) && rng_.below(3) ? 6 : k.format;
  }
  w[0] = (w[0] & ~3u & ~(1u << 31) & ~(0x1FFu << 22)) | type | (1 + rng_.below(3)) << 22 | rng_.below(2) << 31;
  w[1] = (w[1] & 0x3C0u) | format | page << 12;
  if (dimension == 2) {
    w[2] = rng_.below(16) | rng_.below(16) << 11 | rng_.below(4) << 22;
  } else {
    w[2] = rng_.below(16) | rng_.below(16) << 13 | (dimension == 1 ? rng_.below(3) << 26 : 0);
  }
  w[4] = (w[4] & ~(0xFFu << 2)) | rng_.below(2) << 2 | rng_.below(3) << 6;
  w[5] = (w[5] & 0x1FFu) | dimension << 9 | (rng_.one_in(4) ? 1u << 11 : 0) |
         (rng_.below(3) ? 0 : pages_[rng_.below(kPages)]) << 12;
}

bool Test::create() {
  std::string error;
  memory_.resize(kMemoryBytes);
  for (size_t i = 0; i < memory_.size(); i += 8) {
    const uint64_t v = rng_.next();
    std::memcpy(&memory_[i], &v, 8);
  }
  physical_ = {memory_.data(), memory_.size()};
  scaled_ = seed_ % 3 != 0;
  const RenderScale scale = scaled_ ? RenderScale{1.5f, 1.5f} : RenderScale{1.0f, 1.0f};
  if (!expect(textures_.create(device_, allocator_, device_.graphics, HostTexturesConfig(), &error),
              "HostTextures::create: " + error) ||
      !expect(samplers_.create(device_, &error), "Samplers::create: " + error) ||
      !expect(sets_.create(device_, device_.graphics, &error, seed_ % 2 ? 64 : 5), "TextureSets::create: " + error) ||
      !expect(pool_.create(device_, device_.graphics), "the command pool") || !expect(pictures(), "the pictures")) {
    return false;
  }
  resolved_.create(&device_, &allocator_, scale);
  resolved_.watch(memory_.data(), kMemoryBytes, [](uint32_t first, uint32_t last) {
    return first <= last && last < kMemoryBytes;
  });
  const bool bc = device_.features.texture_compression_bc;
  old_bindings_.init(&textures_, bc);
  new_bindings_.init(&textures_, bc);
  old_views_.init(&old_bindings_, &resolved_);
  new_views_.init(&new_bindings_, &resolved_);
  kept_.create({&textures_, &new_bindings_, &new_views_, &resolved_, &samplers_, &sets_, &dirty_});
  // Every fourth seed keeps so little that everything is dropped again and again.
  if (seed_ % 4 == 2) kept_.most_states = 60, kept_.most_sets = 200;
  for (auto& hook : hooks_) hook = std::make_unique<Hook>(rng_, image_views_);

  for (uint32_t& page : pages_) page = 1 + rng_.below((kMemoryBytes >> 12) - 40);
  static const uint32_t kResolveFormats[] = {6, 6, 22, 22, 23, 23, 2, 3, 10, 7, 24, 25, 26, 31, 32, 36, 37, 38};
  for (uint32_t i = 0; i < 16; ++i) {
    ResolveKey k;
    k.address = pages_[rng_.below(kPages / 2)] << 12;
    k.format = kResolveFormats[rng_.below(sizeof(kResolveFormats) / 4)];
    k.width = 1 + rng_.below(40), k.height = 1 + rng_.below(40);
    k.cube = rng_.one_in(6);
    if (k.cube) k.height = k.width;
    k.slices = k.cube ? 6 : 1 + rng_.below(3);
    k.shadow = rng_.one_in(6);
    keys_.push_back(k);
  }
  for (uint32_t i = 0; i < 40; ++i) {
    uint32_t w[6];
    random_words(w);
    words_.emplace_back(w, w + 6);
  }
  for (uint32_t i = 0; i < 32; ++i) std::memcpy(fetch_[i], words_[rng_.below(40)].data(), 24);
  return expect(shaders(), "the shaders' layouts");
}

void Test::destroy() {
  submit();
  device_.graphics.wait_idle();
  pool_.destroy();
  for (uint32_t i = 0; i < 2; ++i) {
    if (hooked_[i]) textures_.remove_load_hook(hooks_[i].get());
  }
  sets_.destroy();
  textures_.destroy();
  resolved_.destroy();
  samplers_.destroy();
  for (auto& stage : stages_) {
    for (Shader& s : stage) {
      if (s.layout) device_.fn.vkDestroyDescriptorSetLayout(device_.handle, s.layout, nullptr);
    }
  }
  free_pictures(true);
  for (VkImageView view : image_views_) device_.fn.vkDestroyImageView(device_.handle, view, nullptr);
  for (backend::Image& image : images_) allocator_.destroy(image);
}

VkCommandBuffer Test::commands() {
  if (open_ == VK_NULL_HANDLE) open_ = pool_.begin();
  return open_;
}

void Test::submit() {
  if (open_ == VK_NULL_HANDLE) return;
  const uint64_t point = pool_.submit(open_);
  open_ = VK_NULL_HANDLE;
  if (!expect(point != 0, "a submit")) return;
  textures_.submitted(point);
  sets_.close(point);
}

// A resolve into a texture: the packed words when a fetch asked for them, then the touch, as HostResolve does.
void Test::resolve(const std::string& at) {
  const ResolveKey& k = keys_[rng_.below(uint32_t(keys_.size()))];
  ResolvedTexture* t = resolved_.get_or_create(k.address, k.format, k.width, k.height, k.slices, k.cube, k.shadow);
  if (!expect(t != nullptr, at + ": get_or_create")) return;
  if ((k.format == 22 || k.format == 23) && t->read_packed && !t->cube && rng_.below(4)) {
    if (resolved_.packed_slice_view(*t, rng_.below(k.slices))) t->packed_written = true;
  }
  resolved_.touch(t, resolve_guest_bytes(1u << 22, 0, k.format, k.width, k.height, k.slices, k.cube));
  ++c_.resolves;
}

// A resolved texture shows a picture, another one or its own image, which may go meanwhile, or its slices lie in
// several of them.
void Test::show_picture(const std::string& at) {
  const ResolveKey& k = keys_[rng_.below(uint32_t(keys_.size()))];
  ResolvedTexture* t = resolved_.find(k.address, k.format, k.width, k.height, k.slices, k.cube, k.shadow);
  if (!t || !t->made || t->cube) return;
  const uint32_t which = rng_.below(4);
  if (which == 3) {
    t->mixed = true;
    resolved_.shows_another();
    return;
  }
  if (which < 2 && !t->pictures[which]) {
    auto p = std::make_shared<TargetPicture>();
    p->format = VK_FORMAT_D32_SFLOAT_S8_UINT;
    p->width = t->width, p->height = t->height;
    p->texture = t;
    p->serial = resolved_.next_serial();
    p->layers.resize(t->slices);
    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.imageType = VK_IMAGE_TYPE_2D;
    ci.format = p->format;
    ci.extent = {t->width, t->height, 1};
    ci.mipLevels = 1, ci.arrayLayers = t->slices;
    ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    if (!expect(allocator_.make_image(ci, backend::MemoryUse::kDevice, p->image), at + ": a picture")) return;
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = p->image.handle;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
    vi.format = ci.format;
    vi.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, t->slices};
    device_.fn.vkCreateImageView(device_.handle, &vi, nullptr, &p->array_view);
    p->bytes = p->image.memory.size;
    drawn_.push_back(p);
    t->pictures[which] = p;
  }
  TargetPicture* const shown = which < 2 ? t->pictures[which].get() : nullptr;
  if (!shown && !expect(resolved_.have_image(*t), at + ": its own image again")) return;
  if (shown != t->shown || t->mixed) resolved_.shows_another();
  t->shown = shown;
  t->mixed = false;
  if (shown && !t->image_gone && rng_.one_in(4)) resolved_.let_image_go(*t, device_.graphics, 0);
}

void Test::free_pictures(bool all) {
  std::erase_if(drawn_, [&](std::shared_ptr<TargetPicture>& p) {
    if (!all && p.use_count() > 1) return false;
    device_.fn.vkDestroyImageView(device_.handle, p->array_view, nullptr);
    allocator_.destroy(p->image);
    return true;
  });
}

void Test::frame_end(const std::string& at) {
  submit();
  const uint32_t frames = rng_.one_in(12) ? 1 + rng_.below(650) : 1;
  for (uint32_t i = 0; i < frames; ++i) {
    static const uint64_t kUnused[] = {0, 1, 3, 600};
    c_.freed += resolved_.end_frame(kUnused[rng_.below(4)], rng_.one_in(3) ? 0 : uint64_t(1) << 16, &device_.graphics,
                                    0).count;
    // As HostSession::end_frame: what holds pointers to an evicted texture forgets them.
    const uint32_t gone = textures_.evict(frame_, rng_.one_in(3) ? 1 : 20);
    if (gone) old_bindings_.reset(), new_bindings_.reset();
    c_.evicted += gone;
    kept_.end_frame();
    free_pictures(false);
    ++frame_;
    ++c_.frames;
  }
  if (kept_.stats().drops != drops_) {
    drops_ = kept_.stats().drops;
    made_.clear();
    expect(kept_.states() == 0 && kept_.sets() == 0, at + ": nothing is kept after a drop");
  }
}

void Test::event(const std::string& at) {
  if (rng_.one_in(8)) return show_picture(at);
  const uint32_t op = rng_.below(100);
  if (op < 40) {
    // New words for a few constants.
    for (uint32_t i = 1 + rng_.below(4); i; --i) {
      const uint32_t slot = rng_.below(kConstants);
      if (rng_.one_in(8)) {
        std::vector<uint32_t>& w = words_[rng_.below(uint32_t(words_.size()))];
        uint32_t fresh[6];
        random_words(fresh);
        w.assign(fresh, fresh + 6);
      }
      std::memcpy(fetch_[slot], words_[rng_.below(uint32_t(words_.size()))].data(), 24);
      changed_ |= 1u << slot;
    }
  } else if (op < 55) {
    resolve(at);
  } else if (op < 68) {
    // The guest's data at one of the places changed, and somebody says so.
    const uint32_t start = (pages_[rng_.below(kPages)] << 12) + rng_.below(4096), size = 1 + rng_.below(9000);
    if (rng_.one_in(2)) {
      for (uint32_t i = 0; i < 8; ++i) memory_[(start + rng_.below(size)) % kMemoryBytes] = uint8_t(rng_.next());
    }
    dirty_.announce(start, size, resources::Source::kTextureUnlock);
    ++c_.announced;
  } else if (op < 78) {
    // A write, or another change, of the memory under the resolved textures.
    const uint32_t start = pages_[rng_.below(kPages)] << 12, size = (1 + rng_.below(3)) << 12;
    const bool write = rng_.one_in(2);
    if (rng_.one_in(2)) memory_[start + rng_.below(size)] ^= 0x55;
    resolved_.note_range(start, size, write);
    ++c_.writes;
  } else if (op < 82) {
    const uint32_t i = rng_.below(2);
    if (hooked_[i]) textures_.remove_load_hook(hooks_[i].get());
    else textures_.add_load_hook(hooks_[i].get());
    hooked_[i] = !hooked_[i];
  } else if (op < 86) {
    const FetchBinding* b = old_bindings_.valid(rng_.below(kConstants));
    if (b && b->texture) {
      textures_.reload(*b->texture);
      ++c_.reloads;
    }
  } else if (op < 88) {
    samplers_.anisotropic_override = int32_t(rng_.below(7)) - 1;
  } else {
    frame_end(at);
  }
}

Marks Test::marks() {
  Marks m;
  for (uint32_t i = 0; i < 32; ++i) {
    const FetchBinding* b = old_bindings_.valid(i);
    if (b && b->texture) m.guest.emplace_back(b->texture, b->texture->used_frame);
  }
  for (const ResolveKey& k : keys_) {
    ResolvedTexture* t = resolved_.find(k.address, k.format, k.width, k.height, k.slices, k.cube, k.shadow);
    if (t) m.resolved.push_back({t, t->last_used, t->read_packed});
  }
  return m;
}

void Test::set_marks(const Marks& m) {
  for (const auto& [texture, frame] : m.guest) texture->used_frame = frame;
  for (const Marks::Resolved& r : m.resolved) r.texture->last_used = r.used, r.texture->read_packed = r.packed;
}

std::vector<uint64_t> Test::serials(const ShaderInfo& info, const StageObjects& objects) {
  std::vector<uint64_t> out;
  for (size_t i = 0; i < info.textures.size(); ++i) {
    const TextureBinding& t = info.textures[i];
    uint64_t serial = 0;
    if (objects.kinds[i] == ViewKind::kGuest) {
      const FetchBinding* b = old_bindings_.valid(t.fetch_constant);
      serial = b && b->texture ? b->texture->serial : 0;
    } else if (objects.kinds[i] == ViewKind::kResolved) {
      const uint32_t address = fetch_lookup(fetch_[t.fetch_constant]).address;
      const ResolvedTexture* r = resolved_.find_newest(address, t.dimension == TextureDimension::kCube);
      serial = r ? r->view_serial() : 0;
    }
    out.push_back(serial);
  }
  return out;
}

void Test::draw(const std::string& at) {
  const Shader* shader[2] = {&stages_[0][rng_.below(uint32_t(stages_[0].size()))], nullptr};
  if (!rng_.one_in(6)) shader[1] = &stages_[1][rng_.below(uint32_t(stages_[1].size()))];
  const uint32_t used = used_texture_mask(shader[0]->info, shader[1] ? &shader[1]->info : nullptr);
  const uint32_t masks = shader[0]->info.texture_mask | (shader[1] ? shader[1]->info.texture_mask : 0);
  if (!expect(used == masks, at + ": texture_mask")) return;
  const uint32_t sampled = shader[0]->info.sampler_mask | (shader[1] ? shader[1]->info.sampler_mask : 0);

  // The words that changed, and at times more than that.
  kept_.words_changed(changed_ | (rng_.one_in(5) ? uint32_t(rng_.next()) : 0));
  changed_ = 0;
  // At times the textures are made by the one look up, at times by the other.
  const bool first = rng_.one_in(2);
  if (first) old_bindings_.request(used | sampled, fetch_);
  const Marks before = marks();
  kept_.look(used, sampled, fetch_, frame_);
  // As HostDraws: a texture whose slices lie in several images is brought into its own first.
  bool settled = false;
  for (uint32_t left = used; left; left &= left - 1) {
    const uint32_t i = uint32_t(std::countr_zero(left));
    ResolvedTexture* const t = resolved_.find_newest(fetch_lookup(fetch_[i]).address, false);
    if (!t || !t->mixed || !new_views_.is_resolved(fetch_[i])) continue;
    expect((kept_.mixed() >> i) & 1, at + ": the texture whose slices are not together is told");
  }
  for (uint32_t left = kept_.mixed(); left; left &= left - 1) {
    const uint32_t i = uint32_t(std::countr_zero(left));
    ResolvedTexture* const t = resolved_.find_newest(fetch_lookup(fetch_[i]).address, false);
    if (!expect(t != nullptr, at + ": a texture that is mixed is there")) continue;
    if (!t->mixed) continue;  // by the constant before
    expect(resolved_.have_image(*t), at + ": its own image again");
    t->mixed = false;
    t->shown = nullptr;
    resolved_.shows_another();
    settled = true;
    ++c_.settled;
  }
  if (settled) kept_.look(used, sampled, fetch_, frame_);
  expect(!kept_.mixed(), at + ": nothing is mixed any more");
  if (!first) old_bindings_.request(used | sampled, fetch_);
  uint32_t want_loads = 0;
  for (uint32_t left = used; left; left &= left - 1) {
    const uint32_t bit = left & (0 - left);
    if (textures_need_update(old_views_, bit, fetch_, dirty_)) want_loads |= bit;
  }
  expect(kept_.loads() == want_loads, at + ": the loads " + std::to_string(kept_.loads()) + ", not " +
                                          std::to_string(want_loads));

  bool changed = false;
  const TextureConstants got = kept_.constants(scaled_, changed);
  TextureConstants want{};
  texture_constants(old_views_, used, fetch_, scaled_, want);
  auto same_constants = [](const TextureConstants& a, const TextureConstants& b) {
    if (a.used != b.used || a.resolution_scaled != b.resolution_scaled) return false;
    for (uint32_t left = a.used; left; left &= left - 1) {
      const uint32_t i = uint32_t(std::countr_zero(left));
      if (a.swizzle[i] != b.swizzle[i] || a.signs[i] != b.signs[i]) return false;
    }
    return true;
  };
  expect(same_constants(got, want), at + ": the system constants' part");
  c_.scaled += want.resolution_scaled != 0;
  if (have_last_) {
    expect(changed || same_constants(got, last_), at + ": a change of the system constants' part is told");
    c_.unchanged += !changed;
  }
  last_ = got;
  have_last_ = true;

  // Both paths ask the texture again when a hook asked for a reload in the middle: none does here.
  if (kept_.loads()) {
    kept_.load(commands(), physical_);
    c_.loads += uint64_t(std::popcount(want_loads));
    expect(!textures_need_update(old_views_, used, fetch_, dirty_), at + ": nothing is left to load");
  }
  const DrawTextures::Set* set[2] = {};
  for (uint32_t s = 0; s < 2; ++s) {
    if (!shader[s] || !shader[s]->info.set_number) continue;
    DrawTextures::Missing missing;
    set[s] = kept_.set(s, shader[s]->info, shader[s]->layout, missing);
    expect(set[s] && set[s]->given.set && missing == DrawTextures::Missing::kNone, at + ": a set is given");
  }
  const TextureViews::Stats counted = new_views_.take_stats();
  const Marks after = marks();

  // The same draw looked up anew.
  set_marks(before);
  old_bindings_.request(used | sampled, fetch_);
  old_bindings_.mark_used(used | sampled, frame_);
  for (uint32_t s = 0; s < 2; ++s) {
    if (!shader[s] || !shader[s]->info.set_number) continue;
    const ShaderInfo& info = shader[s]->info;
    const std::string what = at + " stage " + std::to_string(s);
    old_views_.forget_viewed();
    StageObjects objects;
    const uint32_t packed = packed_sampler_mask(old_views_, info, fetch_);
    if (!expect(stage_objects(info, old_views_, samplers_, fetch_, 0.0f, packed, frame_, objects),
                what + ": stage_objects") ||
        !set[s]) {
      continue;
    }
    StageObjects ours;
    DrawTextures::objects(*set[s], ours);
    expect(ours.views == objects.views && ours.kinds == objects.kinds, what + ": the views");
    expect(ours.samplers == objects.samplers, what + ": the samplers");
    const auto& viewed = old_views_.viewed();
    bool same = viewed.size() == set[s]->sampled_count;
    for (size_t i = 0; same && i < viewed.size(); ++i) {
      same = viewed[i].texture == set[s]->sampled[i].texture && viewed[i].packed == set[s]->sampled[i].packed;
      c_.packed += viewed[i].packed;
    }
    expect(same, what + ": the resolved textures it samples");
    for (ViewKind kind : objects.kinds) ++c_.kinds[uint32_t(kind)];
    for (const auto& v : viewed) c_.pictured += v.texture->shown && !v.packed;
    // A set is written once: what it was given for the first time is what it still must hold.
    Made now{objects.views, objects.samplers, serials(info, objects)};
    const auto [it, first] = made_.try_emplace(set[s]->given.set, now);
    if (!first) {
      ++c_.sets_again;
      expect(it->second.views == now.views && it->second.samplers == now.samplers && it->second.serials == now.serials,
             what + ": a set given again holds what it held");
    }
  }
  old_views_.forget_viewed();
  const Marks anew = marks();
  bool same_guest = anew.guest.size() == after.guest.size();
  for (size_t i = 0; same_guest && i < anew.guest.size(); ++i) same_guest = anew.guest[i] == after.guest[i];
  expect(same_guest, at + ": the frames the guest textures were used in");
  expect(anew.resolved == after.resolved, at + ": the marks of the resolved textures");
  const TextureViews::Stats counts = old_views_.take_stats();
  if (!expect(counts.resolved == counted.resolved && counts.guest == counted.guest &&
                  counts.placeholders == counted.placeholders && counts.other_dimension == counted.other_dimension,
              at + ": the counts of the views") &&
      g_failures <= 40) {
    std::printf("  anew %u %u %u %u, kept %u %u %u %u\n", counts.resolved, counts.guest, counts.placeholders,
                counts.other_dimension, counted.resolved, counted.guest, counted.placeholders,
                counted.other_dimension);
  }
  if (expect(new_views_.viewed().empty(), at + ": no list of views is left behind")) ++c_.draws;
}

void Test::run(uint32_t rounds) {
  if (create()) {
    for (uint32_t n = 0; n < rounds; ++n) {
      const std::string at = "seed " + std::to_string(seed_) + " round " + std::to_string(n);
      // Long runs of draws with nothing between them, and times with much.
      if (rng_.one_in(n / 512 % 2 ? 6 : 2)) {
        for (uint32_t i = 1 + rng_.below(3); i; --i) event(at);
      }
      draw(at);
      if (rng_.one_in(40)) submit();
    }
    const DrawTextures::Stats& s = kept_.stats();
    std::printf("seed %u: %llu draws, views: %llu resolved (%llu packed), %llu guest, %llu placeholders, %llu of "
                "another dimension; %llu resolves, %llu announcements, %llu writes, %llu loads, %llu reloads asked, "
                "%llu frames, %llu evicted, %llu freed; %llu hooked loads, %llu views of hooks released; states: %llu "
                "made, %llu looked at again; sets: %llu made, %llu found, %llu still there; %llu drops; constants "
                "unchanged %llu, scaled %llu; %llu views of a target's own picture, %llu textures settled\n",
                seed_, (unsigned long long)c_.draws, (unsigned long long)c_.kinds[0], (unsigned long long)c_.packed,
                (unsigned long long)c_.kinds[1], (unsigned long long)c_.kinds[2], (unsigned long long)c_.kinds[3],
                (unsigned long long)c_.resolves, (unsigned long long)c_.announced, (unsigned long long)c_.writes,
                (unsigned long long)c_.loads, (unsigned long long)c_.reloads, (unsigned long long)c_.frames,
                (unsigned long long)c_.evicted, (unsigned long long)c_.freed,
                (unsigned long long)(hooks_[0]->loads + hooks_[1]->loads),
                (unsigned long long)(hooks_[0]->releases + hooks_[1]->releases), (unsigned long long)s.states,
                (unsigned long long)s.refreshed, (unsigned long long)s.sets, (unsigned long long)s.found,
                (unsigned long long)s.kept, (unsigned long long)s.drops, (unsigned long long)c_.unchanged,
                (unsigned long long)c_.scaled, (unsigned long long)c_.pictured, (unsigned long long)c_.settled);
    if (rounds >= 2000) {
      expect(c_.pictured && c_.settled, "pictures of targets are read and settled");
      expect(c_.kinds[0] && c_.kinds[1] && c_.kinds[2] && c_.kinds[3] && c_.packed, "every kind of view is met");
      expect(s.sets && s.found && s.kept && c_.sets_again, "sets are made, found again and still there");
      expect(c_.loads && c_.evicted && c_.freed && c_.reloads && hooks_[0]->releases + hooks_[1]->releases,
             "textures are loaded, evicted, freed and drawn by the hooks' views");
      expect(seed_ % 4 != 2 || s.drops, "everything is dropped at times");
      expect(c_.unchanged && (!scaled_ || c_.scaled), "the system constants' part stays the same at times");
    }
  }
  destroy();
}

}  // namespace

int main(int argc, char** argv) {
  std::vector<uint32_t> seeds;
  uint32_t rounds = 5000;
  int32_t index = -1;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--seed") && i + 1 < argc) seeds.push_back(uint32_t(std::atoi(argv[++i])));
    else if (!std::strcmp(argv[i], "--rounds") && i + 1 < argc) rounds = uint32_t(std::atoi(argv[++i]));
    else if (!std::strcmp(argv[i], "--device") && i + 1 < argc) index = int32_t(std::atoi(argv[++i]));
  }
  if (seeds.empty()) seeds = {1};
  backend::Instance instance;
  backend::InstanceConfig ic;
  other_card(ic);
  ic.application = "bf draw textures test";
  ic.surfaces = false;
  std::string error;
  if (!instance.create(ic, &error)) {
    std::printf("FAIL instance: %s\n", error.c_str());
    return 2;
  }
  backend::Device device;
  backend::DeviceConfig dc;
  dc.index = index;
  if (!device.create(instance, dc, &error)) {
    std::printf("FAIL device: %s\n", error.c_str());
    return 2;
  }
  std::printf("device: %s\n", device.properties.deviceName);
  backend::Allocator allocator;
  expect(allocator.create(device), "allocator");
  for (uint32_t seed : seeds) Test(device, allocator, seed).run(rounds);
  allocator.destroy();
  device.destroy();
  instance.destroy();
  std::printf("test_draw_textures: %llu checks, %d failures\n", (unsigned long long)g_checks, g_failures);
  return g_failures ? 1 : 0;
}
