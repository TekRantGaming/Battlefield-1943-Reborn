// The test of a kept draw drawn again with a feature's own pixel shader (task T-0264: HostDraws::draw_over,
// Pipelines::get_over, over_state, KeptDraws::draw_over), on the GPU with no window.
//
// A round is a run of game draws into a color target and a depth target, through the test's translated shaders
// (shaders/draw_over_test.vert, the game's pixel shader shaders/draw_test.frag), each a rectangle at a depth of its
// own, written, tested LESS (or, one in four, ALWAYS, so a farther depth may cover a nearer one: EQUAL is then told
// from LESS_OR_EQUAL), inside a scissor. Some of them are kept (features::KeptDraws, as a feature asks for
// its class). Then each kept draw is drawn again with draw_over: the feature's fragment shader
// (shaders/draw_over_test.frag), one color attachment of the test's own (R32G32B32A32_SFLOAT, cleared to a mark),
// the game's depth target, a write mask of the kept draw's own, and the feature's set (a uniform buffer and a
// combined image sampler). The attachment is read back and compared, pixel by pixel, with a model:
//
//   - only the pixels whose depth is still the kept draw's are written (EQUAL, no write): the model keeps, for each
//     pixel, the draw that wrote its depth last; the depths of a round are all different, so EQUAL passes for that
//     draw alone, and the pixels of a draw hidden by a nearer one later keep the mark;
//   - red and green are the guest x and y the vertex shader read, interpolated at the pixel's centre: the kept draw's
//     own positions through its own vertex shader, viewport and render scale;
//   - blue and alpha are its interpolator 0 (its own float constant) with the feature's buffer and texture;
//   - the components the write mask leaves out keep the mark.
//
// Also checked: every draw and draw_over result, that draw_over leaves no render pass open, that the pipelines of
// draw_over are cached by state (one for each write mask and topology used, whatever the draw), a DrawOver with no
// set refused, and that drop_over lets go of the framebuffers and pipelines.
//
// The interpolator locations of the game's own shaders (interpolator n at location n) are not checked here: the
// test's shaders are the test's. docs/renderer-feature-frame.md says what was read for the gun's vertex shader.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "other_card.h"
#include "../../device/src/state.h"
#include "../../features/game/kept_draws.h"
#include "../../shaders/modification.h"
#include "../src/host_draw.h"

using namespace bf::render;
using namespace bf::render::draw;
using bf::render::backend::Allocator;
using bf::render::backend::Device;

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
  explicit Rng(uint64_t seed) : s(seed * 0x9E3779B97F4A7C15ull ^ 0xD1B54A32D192ED03ull) { next(); }
  uint64_t next() {
    uint64_t z = (s += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
  }
  uint32_t below(uint32_t n) { return n ? uint32_t(next() % n) : 0; }
};

uint32_t float_bits(float f) {
  uint32_t u;
  std::memcpy(&u, &f, 4);
  return u;
}

std::vector<uint8_t> read_file(const char* path) {
  std::ifstream in(path, std::ios::binary);
  return std::vector<uint8_t>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

constexpr uint32_t kMemoryBytes = 8u << 20;
constexpr uint32_t kWidth = 64, kHeight = 32;  // the surfaces, in guest pixels
constexpr uint32_t kTexture = 0x00100000;     // the game pixel shader's texture
constexpr uint32_t kArena = 0x00200000;       // vertex and index data from here, from the start each round
constexpr uint64_t kVertexHash = 0x7E57000000000011ull, kPixelHash = 0x7E57000000000012ull;
constexpr uint32_t kVertexFloat = 2, kPixelFloat = 5;
constexpr uint32_t kTextureFetch = 1;
constexpr uint32_t kTriangleList = 4, kTriangleStrip = 6;
constexpr uint32_t kProgramControl = 1u | (1u << 8);
constexpr uint32_t kDepthBase = 0x100;  // the depth surface's EDRAM base, past the color's
constexpr float kMark = -7.0f;          // what the feature's attachment is cleared to
constexpr VkFormat kOverFormat = VK_FORMAT_R32G32B32A32_SFLOAT;
const uint8_t kMasks[3] = {0xF, 0x5, 0xB};  // the write masks the kept draws are drawn again with

struct Memory {
  std::vector<uint8_t> bytes = std::vector<uint8_t>(kMemoryBytes);
  void be32(uint32_t address, uint32_t v) {
    bytes[address] = uint8_t(v >> 24), bytes[address + 1] = uint8_t(v >> 16);
    bytes[address + 2] = uint8_t(v >> 8), bytes[address + 3] = uint8_t(v);
  }
  void be16(uint32_t address, uint16_t v) {
    bytes[address] = uint8_t(v >> 8), bytes[address + 1] = uint8_t(v);
  }
};

// A game draw of a round: its rectangle in guest pixels, its depth, its scissor, its interpolator 0.
struct Rect {
  float x0, y0, x1, y1, z;
  uint32_t scissor[4];  // left, top, right, bottom in guest pixels
  float c0[4];
  bool always = false;  // its depth test always passes (it still writes): it may put a farther depth over a nearer
  int32_t kept = -1;    // its place among the round's kept draws
  uint8_t mask = 0xF;   // the write mask it is drawn again with
};

void base_state(bf::device::State& s) {
  s.reset();
  s.programs.mode.value = 4;  // color and depth
  s.targets.surface_info.value = kWidth;
  s.targets.info.value[0] = 0;                 // color 0: EDRAM base 0, k_8_8_8_8
  s.targets.info.value[1] = kDepthBase;        // depth: D24S8
  s.targets.color_mask.value = 0xF;
  s.blend.target0.value = 0x00010001;
  s.depth.control.value = (1u << 1) | (1u << 2) | (1u << 4);  // z on, written, LESS
  s.raster.control.value = 0;
  s.raster.clip_control.value = 1u << 19;
  s.raster.transform_control.value = 0x3F;
  s.raster.vertex_control.value = 1;
  const float transform[6] = {kWidth / 2.0f, kWidth / 2.0f, -(kHeight / 2.0f), kHeight / 2.0f, 1.0f, 0.0f};
  for (uint32_t i = 0; i < 6; ++i) s.view.transform.value[i] = float_bits(transform[i]);
  s.view.screen_scissor.value[0] = 0;
  s.view.screen_scissor.value[1] = 8192u | (8192u << 16);
  s.geometry.maximum_index.value = 0xFFFFFF;
  s.geometry.minimum_index.value = 0;
  s.geometry.restart_index.value = 0xFFFF;
}

bf_shaders::ShaderAnalysis vertex_analysis() {
  bf_shaders::ShaderAnalysis a;
  a.float_bitmap[0] = uint64_t(1) << kVertexFloat;
  a.float_count = 1;
  a.vertex_fetch_bitmap[0] = 1;
  a.writes_interpolators = 3;
  a.register_static_address_bound = 1;
  return a;
}

bf_shaders::ShaderAnalysis pixel_analysis() {
  bf_shaders::ShaderAnalysis a;
  a.float_bitmap[0] = uint64_t(1) << kPixelFloat;
  a.float_count = 1;
  a.writes_color_targets = 1;
  a.register_static_address_bound = 1;
  return a;
}

class Test {
 public:
  Test(Device& device, Allocator& allocator, float scale, uint32_t seed)
      : device_(device), allocator_(allocator), scale_(scale), rng_(seed) {}
  bool setup(const std::vector<uint8_t>& vs, const std::vector<uint8_t>& ps, const std::vector<uint8_t>& over);
  void run(uint32_t rounds);
  void teardown();

 private:
  bool feature_setup(const std::vector<uint8_t>& over);
  void add_translations(uint32_t initiator);
  // Writes a rectangle's geometry (a strip, or a list of 16 bit indices) and gives its one part.
  DrawPart make_geometry(const Rect& r, bool indexed);
  bool check(const std::vector<Rect>& rects, const float* pixels, uint32_t round);
  void barrier(VkCommandBuffer cmd, VkImage image, VkImageAspectFlags aspects, VkImageLayout from, VkImageLayout to,
               VkPipelineStageFlags src_stages, VkAccessFlags src, VkPipelineStageFlags dst_stages, VkAccessFlags dst);

  Device& device_;
  Allocator& allocator_;
  float scale_;
  Rng rng_;
  Memory memory_;
  bf_shaders::PreparedSet set_;
  Pipelines pipelines_;
  Primitives primitives_;
  Geometry geometry_;
  Targets targets_;
  ConstantBuffers constants_;
  HostTextures textures_;
  Samplers samplers_;
  TextureSets sets_;
  TextureBindings bindings_;
  TextureViews views_;
  bf::resources::DirtyRanges dirty_;
  bf::resources::BufferUploads uploads_{dirty_};
  HostDraws draws_;
  backend::CommandPool commands_;
  bf::device::State state_;
  GuestSurface surface_{}, depth_surface_{};
  std::vector<uint8_t> vs_, ps_;
  uint32_t arena_ = kArena;
  features::KeptDraws kept_;
  // The feature's: its module, its set and what it reads, its attachment.
  VkShaderModule fragment_ = VK_NULL_HANDLE;
  VkDescriptorSetLayout set_layout_ = VK_NULL_HANDLE;
  VkDescriptorPool pool_ = VK_NULL_HANDLE;
  VkDescriptorSet feature_set_ = VK_NULL_HANDLE;
  VkSampler sampler_ = VK_NULL_HANDLE;
  backend::Buffer uniforms_;
  backend::Image texture_, color_;
  VkImageView texture_view_ = VK_NULL_HANDLE, color_view_ = VK_NULL_HANDLE;
  float texel_red_ = 0.0f;
  float scale_k_ = 1.0f, add_k_ = 0.0f;  // the buffer's scale.x and add.x this round
  uint64_t results_[uint32_t(DrawResult::kCount)] = {}, over_results_[uint32_t(DrawResult::kCount)] = {};
  uint64_t written_ = 0, hidden_ = 0;  // pixels the model gives to draw_over, kept draws' pixels hidden later
  bool used_[3][2] = {};  // the write masks and topologies (strip, list) of the kept draws drawn again
};

void Test::barrier(VkCommandBuffer cmd, VkImage image, VkImageAspectFlags aspects, VkImageLayout from,
                   VkImageLayout to, VkPipelineStageFlags src_stages, VkAccessFlags src,
                   VkPipelineStageFlags dst_stages, VkAccessFlags dst) {
  VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  b.srcAccessMask = src;
  b.dstAccessMask = dst;
  b.oldLayout = from;
  b.newLayout = to;
  b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.image = image;
  b.subresourceRange = {aspects, 0, 1, 0, 1};
  device_.fn.vkCmdPipelineBarrier(cmd, src_stages, dst_stages, 0, 0, nullptr, 0, nullptr, 1, &b);
}

void Test::add_translations(uint32_t initiator) {
  const bf::device::State& s = state_;
  bf_shaders::DrawInputs in;
  in.regs.sq_program_cntl = kProgramControl;
  in.regs.pa_cl_clip_cntl = s.raster.clip_control.value;
  in.regs.vgt_draw_initiator = initiator;
  in.regs.rb_modecontrol = s.programs.mode.value;
  in.regs.rb_surface_info = s.targets.surface_info.value;
  in.regs.rb_colorcontrol = s.blend.color_control.value;
  in.regs.rb_color_mask = s.targets.color_mask.value;
  in.regs.rb_color_info[0] = s.targets.info.value[0];
  for (uint32_t i = 1; i < 4; ++i) in.regs.rb_color_info[i] = s.targets.info.value[i + 1];
  const bf_shaders::ShaderAnalysis va = vertex_analysis(), pa = pixel_analysis();
  const bf_shaders::DrawModifications m = bf_shaders::ChooseModifications(va, &pa, in);
  set_.Add({0, kVertexHash, m.vertex}, vs_);
  if (m.pixel_shader_used) set_.Add({1, kPixelHash, m.pixel}, ps_);
}

bool Test::feature_setup(const std::vector<uint8_t>& over) {
  const auto& fn = device_.fn;
  const VkDevice d = device_.handle;
  VkShaderModuleCreateInfo module{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
  std::vector<uint32_t> words(over.size() / 4);
  std::memcpy(words.data(), over.data(), words.size() * 4);
  module.codeSize = words.size() * 4;
  module.pCode = words.data();
  if (!expect(fn.vkCreateShaderModule(d, &module, nullptr, &fragment_) == VK_SUCCESS, "the feature's module")) {
    return false;
  }
  VkDescriptorSetLayoutBinding bindings[2]{};
  bindings[0] = {0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
  bindings[1] = {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
  VkDescriptorSetLayoutCreateInfo layout{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
  layout.bindingCount = 2;
  layout.pBindings = bindings;
  if (!expect(fn.vkCreateDescriptorSetLayout(d, &layout, nullptr, &set_layout_) == VK_SUCCESS, "the set layout")) {
    return false;
  }
  const VkDescriptorPoolSize sizes[2] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1},
                                         {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1}};
  VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
  pool.maxSets = 1;
  pool.poolSizeCount = 2;
  pool.pPoolSizes = sizes;
  if (!expect(fn.vkCreateDescriptorPool(d, &pool, nullptr, &pool_) == VK_SUCCESS, "the pool")) return false;
  VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
  allocate.descriptorPool = pool_;
  allocate.descriptorSetCount = 1;
  allocate.pSetLayouts = &set_layout_;
  if (!expect(fn.vkAllocateDescriptorSets(d, &allocate, &feature_set_) == VK_SUCCESS, "the set")) return false;
  VkSamplerCreateInfo sampler{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
  sampler.magFilter = sampler.minFilter = VK_FILTER_LINEAR;
  sampler.addressModeU = sampler.addressModeV = sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
  sampler.maxLod = 0.0f;
  if (!expect(fn.vkCreateSampler(d, &sampler, nullptr, &sampler_) == VK_SUCCESS, "the sampler")) return false;
  if (!expect(allocator_.make_buffer(32, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, backend::MemoryUse::kUpload, uniforms_) &&
                  uniforms_.data(),
              "the uniform buffer")) {
    return false;
  }
  // The texture: 1 by 1 RGBA8, cleared to its color. The attachment: the size of the game's targets.
  const uint32_t w = uint32_t(std::lround(kWidth * scale_)), h = uint32_t(std::lround(kHeight * scale_));
  VkImageCreateInfo image{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  image.imageType = VK_IMAGE_TYPE_2D;
  image.format = VK_FORMAT_R8G8B8A8_UNORM;
  image.extent = {1, 1, 1};
  image.mipLevels = image.arrayLayers = 1;
  image.samples = VK_SAMPLE_COUNT_1_BIT;
  image.tiling = VK_IMAGE_TILING_OPTIMAL;
  image.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  if (!expect(allocator_.make_image(image, backend::MemoryUse::kDevice, texture_), "the texture")) return false;
  image.format = kOverFormat;
  image.extent = {w, h, 1};
  image.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  if (!expect(allocator_.make_image(image, backend::MemoryUse::kDevice, color_), "the attachment")) return false;
  VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
  view.viewType = VK_IMAGE_VIEW_TYPE_2D;
  view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  view.image = texture_.handle;
  view.format = VK_FORMAT_R8G8B8A8_UNORM;
  if (!expect(fn.vkCreateImageView(d, &view, nullptr, &texture_view_) == VK_SUCCESS, "the texture view")) return false;
  view.image = color_.handle;
  view.format = kOverFormat;
  if (!expect(fn.vkCreateImageView(d, &view, nullptr, &color_view_) == VK_SUCCESS, "the attachment view")) {
    return false;
  }
  const uint32_t red = 1 + rng_.below(200);
  texel_red_ = float(red) / 255.0f;
  VkCommandBuffer cmd = commands_.begin();
  barrier(cmd, texture_.handle, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
          VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_TRANSFER_BIT,
          VK_ACCESS_TRANSFER_WRITE_BIT);
  const VkClearColorValue texel{{texel_red_, 0.5f, 0.25f, 1.0f}};
  const VkImageSubresourceRange all{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  fn.vkCmdClearColorImage(cmd, texture_.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &texel, 1, &all);
  barrier(cmd, texture_.handle, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
          VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
          VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
  const uint64_t point = commands_.submit(cmd);
  if (!expect(point && device_.graphics.wait(point), "the texture's submit")) return false;
  const VkDescriptorBufferInfo buffer{uniforms_.handle, 0, 32};
  const VkDescriptorImageInfo picture{sampler_, texture_view_, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
  VkWriteDescriptorSet writes[2]{};
  for (VkWriteDescriptorSet& w : writes) {
    w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w.dstSet = feature_set_;
    w.descriptorCount = 1;
  }
  writes[0].dstBinding = 0;
  writes[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
  writes[0].pBufferInfo = &buffer;
  writes[1].dstBinding = 1;
  writes[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
  writes[1].pImageInfo = &picture;
  fn.vkUpdateDescriptorSets(d, 2, writes, 0, nullptr);
  return true;
}

bool Test::setup(const std::vector<uint8_t>& vs, const std::vector<uint8_t>& ps, const std::vector<uint8_t>& over) {
  vs_ = vs;
  ps_ = ps;
  std::string error;
  set_.AddAnalysis({0, kVertexHash}, vertex_analysis());
  set_.AddAnalysis({1, kPixelHash}, pixel_analysis());
  GeometryConfig gc;
  gc.guest_bytes = kMemoryBytes;
  RenderScale render;
  render.x = render.y = scale_;
  const uint32_t parts = Geometry::memory_parts(device_.properties.limits.maxStorageBufferRange);
  bool ok = expect(pipelines_.create(device_, &error, 0, parts), "Pipelines::create: " + error) &&
            expect(geometry_.create(device_, allocator_, device_.graphics, primitives_, gc, &error),
                   "Geometry::create: " + error) &&
            expect(targets_.create(device_, allocator_, render, &error), "Targets::create: " + error) &&
            expect(constants_.create(device_, allocator_, device_.graphics, pipelines_.constants_layout(), 4u << 20,
                                     &error),
                   "ConstantBuffers::create: " + error) &&
            expect(textures_.create(device_, allocator_, device_.graphics, HostTexturesConfig(), &error),
                   "HostTextures::create: " + error) &&
            expect(samplers_.create(device_, &error), "Samplers::create: " + error) &&
            expect(sets_.create(device_, device_.graphics, &error), "TextureSets::create: " + error) &&
            expect(commands_.create(device_, device_.graphics), "command pool");
  if (!ok) return false;
  bindings_.init(&textures_, device_.features.texture_compression_bc);
  views_.init(&bindings_, nullptr);
  DrawResources r;
  r.device = &device_;
  r.set = &set_;
  r.pipelines = &pipelines_;
  r.primitives = &primitives_;
  r.geometry = &geometry_;
  r.targets = &targets_;
  r.constants = &constants_;
  r.bindings = &bindings_;
  r.views = &views_;
  r.textures = &textures_;
  r.samplers = &samplers_;
  r.sets = &sets_;
  r.dirty = &dirty_;
  r.uploads = &uploads_;
  r.memory = {memory_.bytes.data(), memory_.bytes.size()};
  DrawOptions options;
  options.system.resolution_scaled = scale_ != 1.0f;
  if (!expect(draws_.create(r, options, &error), "HostDraws::create: " + error)) return false;
  base_state(state_);
  const uint32_t size = ((kWidth - 1) << 18) | ((kHeight - 1) << 3);
  surface_ = read_surface(0x1000, false, kWidth, 0, size);
  depth_surface_ = read_surface(0x2000, true, kWidth, kDepthBase, size);
  // The game pixel shader's texture: 2 by 2 k_8_8_8_8, one color.
  uint32_t* t = &state_.sent.fetch[6 * kTextureFetch];
  t[0] = 2u | (1u << 22);
  t[1] = 6u | (2u << 6) | (kTexture & ~0xFFFu);
  t[2] = 1u | (1u << 13);
  t[3] = 0x688u << 1;
  t[4] = 0;
  t[5] = 1u << 9;
  for (uint32_t a = kTexture; a < kTexture + 0x2000; a += 4) memory_.be32(a, 0x80402010u);
  dirty_.announce(kTexture, 0x2000, bf::resources::Source::kTextureUnlock);
  kept_.want(features::kClassWeapon);
  return feature_setup(over);
}

DrawPart Test::make_geometry(const Rect& r, bool indexed) {
  bf::device::State& s = state_;
  auto clip_x = [](float x) { return (x - kWidth / 2.0f) / (kWidth / 2.0f); };
  auto clip_y = [](float y) { return (y - kHeight / 2.0f) / -(kHeight / 2.0f); };
  const float corners[4][2] = {{clip_x(r.x0), clip_y(r.y0)}, {clip_x(r.x1), clip_y(r.y0)},
                               {clip_x(r.x0), clip_y(r.y1)}, {clip_x(r.x1), clip_y(r.y1)}};
  const uint32_t vertices = arena_;
  arena_ += 256;
  for (uint32_t i = 0; i < 4; ++i) {
    const float p[4] = {corners[i][0], corners[i][1], r.z, 1.0f};
    for (uint32_t c = 0; c < 4; ++c) memory_.be32(vertices + 16 * i + 4 * c, float_bits(p[c]));
  }
  dirty_.announce(vertices, 64, bf::resources::Source::kFlushCpuRange);
  s.sent.fetch[0] = vertices | 3u;
  s.sent.fetch[1] = 2u | ((64 / 4) << 2);
  std::vector<DrawPart> parts;
  if (indexed) {
    const uint32_t at = arena_;
    arena_ += 256;
    const uint16_t indices[6] = {0, 1, 2, 2, 1, 3};
    for (uint32_t i = 0; i < 6; ++i) memory_.be16(at + 2 * i, indices[i]);
    dirty_.announce(at, 12, bf::resources::Source::kFlushCpuRange);
    IndexBufferView view;
    view.common = 1u << 29;
    view.address = at;
    expect(split_indexed(kTriangleList, 0, 0, 6, view, parts) == SplitFault::kNone, "split_indexed");
  } else {
    expect(split_vertices(kTriangleStrip, 0, 4, parts) == SplitFault::kNone, "split_vertices");
  }
  expect(parts.size() == 1, "one part");
  return parts.empty() ? DrawPart{} : parts[0];
}

bool Test::check(const std::vector<Rect>& rects, const float* pixels, uint32_t round) {
  const uint32_t w = uint32_t(std::lround(kWidth * scale_)), h = uint32_t(std::lround(kHeight * scale_));
  RenderScale scale;
  scale.x = scale.y = scale_;
  // The draw whose depth each pixel holds (-1: the clear's), in the order they were drawn.
  std::vector<int32_t> owner(size_t(w) * h, -1);
  std::vector<float> depth(size_t(w) * h, 1.0f);
  std::vector<uint8_t> ever(size_t(w) * h * rects.size(), 0);
  for (size_t d = 0; d < rects.size(); ++d) {
    const Rect& r = rects[d];
    const int32_t sl = scale.host_x(r.scissor[0]), st = scale.host_y(r.scissor[1]);
    const int32_t sr = scale.host_x(r.scissor[2]), sb = scale.host_y(r.scissor[3]);
    for (uint32_t y = 0; y < h; ++y) {
      const float cy = (float(y) + 0.5f) / scale_;
      if (!(cy > r.y0 && cy < r.y1) || int32_t(y) < st || int32_t(y) >= sb) continue;
      for (uint32_t x = 0; x < w; ++x) {
        const float cx = (float(x) + 0.5f) / scale_;
        if (!(cx > r.x0 && cx < r.x1) || int32_t(x) < sl || int32_t(x) >= sr) continue;
        const size_t i = size_t(y) * w + x;
        if (!r.always && !(r.z < depth[i])) continue;
        depth[i] = r.z;
        owner[i] = int32_t(d);
        ever[i * rects.size() + d] = 1;
      }
    }
  }
  uint32_t bad = 0;
  for (uint32_t i = 0; i < w * h; ++i) {
    float want[4] = {kMark, kMark, kMark, kMark};
    const int32_t o = owner[i];
    for (size_t d = 0; d < rects.size(); ++d) {
      if (rects[d].kept >= 0 && ever[i * rects.size() + d] && int32_t(d) != o) ++hidden_;
    }
    if (o >= 0 && rects[o].kept >= 0) {
      const Rect& r = rects[o];
      const float gx = (float(i % w) + 0.5f) / scale_, gy = (float(i / w) + 0.5f) / scale_;
      const float value[4] = {(gx - kWidth / 2.0f) / (kWidth / 2.0f), (gy - kHeight / 2.0f) / -(kHeight / 2.0f),
                              r.c0[0] * scale_k_ + add_k_, r.c0[1] + texel_red_};
      for (uint32_t c = 0; c < 4; ++c) {
        if ((r.mask >> c) & 1) want[c] = value[c];
      }
      ++written_;
    }
    for (uint32_t c = 0; c < 4; ++c) {
      const float got = pixels[size_t(i) * 4 + c];
      if (!(std::fabs(got - want[c]) <= 2e-3f)) {
        if (++bad <= 4) {
          expect(false, "round " + std::to_string(round) + " pixel " + std::to_string(i % w) + ", " +
                            std::to_string(i / w) + " component " + std::to_string(c) + ": " + std::to_string(got) +
                            ", the model gives " + std::to_string(want[c]) + " (draw " + std::to_string(o) + ")");
        }
        break;
      }
    }
  }
  return expect(bad == 0, "round " + std::to_string(round) + ": " + std::to_string(bad) + " pixels differ");
}

void Test::run(uint32_t rounds) {
  const auto& fn = device_.fn;
  const uint32_t w = uint32_t(std::lround(kWidth * scale_)), h = uint32_t(std::lround(kHeight * scale_));
  backend::Buffer back;
  if (!expect(allocator_.make_buffer(VkDeviceSize(w) * h * 16, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                     backend::MemoryUse::kReadback, back) &&
                  back.data(),
              "the readback buffer")) {
    return;
  }
  for (uint32_t round = 0; round < rounds; ++round) {
    arena_ = kArena;
    // The feature's buffer this round.
    scale_k_ = float(1 + rng_.below(4)) * 0.25f;
    add_k_ = float(rng_.below(8)) * 0.125f;
    const float k[8] = {scale_k_, 0.0f, 0.0f, 0.0f, add_k_, 0.0f, 0.0f, 0.0f};
    std::memcpy(uniforms_.data(), k, sizeof(k));
    allocator_.flush(uniforms_.memory);

    VkCommandBuffer cmd = commands_.begin();
    Target* color = targets_.get(surface_);
    Target* depth = targets_.get(depth_surface_);
    if (!expect(color && depth && depth->width == w && depth->height == h, "the targets")) break;
    targets_.use(cmd, *color, TargetUse::kTransferDestination);
    targets_.use(cmd, *depth, TargetUse::kTransferDestination);
    const VkClearColorValue zero{};
    const VkImageSubresourceRange color_range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    fn.vkCmdClearColorImage(cmd, color->image.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zero, 1, &color_range);
    const VkClearDepthStencilValue cleared{1.0f, 0};
    const VkImageSubresourceRange depth_range{depth->aspects(), 0, 1, 0, 1};
    fn.vkCmdClearDepthStencilImage(cmd, depth->image.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &cleared, 1,
                                   &depth_range);
    barrier(cmd, color_.handle, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_ACCESS_TRANSFER_WRITE_BIT);
    const VkClearColorValue mark{{kMark, kMark, kMark, kMark}};
    fn.vkCmdClearColorImage(cmd, color_.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &mark, 1, &color_range);
    barrier(cmd, color_.handle, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);

    // The game's draws, each at a depth of its own: some kept.
    const uint32_t count = 2 + rng_.below(5);
    uint32_t order[8] = {0, 1, 2, 3, 4, 5, 6, 7};
    for (uint32_t i = 7; i > 0; --i) std::swap(order[i], order[rng_.below(i + 1)]);
    std::vector<Rect> rects;
    uint32_t kept = 0;
    for (uint32_t d = 0; d < count; ++d) {
      bf::device::State& s = state_;
      auto edge = [&](uint32_t limit) { return float(rng_.below(limit)) + (rng_.below(2) ? 0.3f : 0.7f); };
      Rect r;
      r.x0 = edge(kWidth - 8), r.y0 = edge(kHeight - 6);
      r.x1 = std::min(r.x0 + 4.0f + float(rng_.below(32)), float(kWidth) + 0.3f);
      r.y1 = std::min(r.y0 + 3.0f + float(rng_.below(16)), float(kHeight) + 0.3f);
      r.z = 0.1f * float(1 + order[d]);
      for (float& c : r.c0) c = float(rng_.below(64)) / 64.0f;
      for (uint32_t c = 0; c < 4; ++c) s.sent.constants[4 * kVertexFloat + c] = float_bits(r.c0[c]);
      s.sent.constants[4 * bf::device::kShaderConstants + 4 * kPixelFloat] = float_bits(0.5f);
      uint32_t sc[4] = {0, 0, kWidth, kHeight};
      if (rng_.below(3) == 0) {
        sc[0] = rng_.below(kWidth / 2), sc[1] = rng_.below(kHeight / 2);
        sc[2] = sc[0] + 4 + rng_.below(kWidth / 2), sc[3] = sc[1] + 4 + rng_.below(kHeight / 2);
      }
      for (uint32_t i = 0; i < 4; ++i) r.scissor[i] = sc[i];
      r.always = rng_.below(4) == 0;
      s.depth.control.value = (1u << 1) | (1u << 2) | ((r.always ? 7u : 1u) << 4);  // z on, written, ALWAYS or LESS
      s.view.window_scissor.value[0] = sc[0] | (sc[1] << 16) | (1u << 31);
      s.view.window_scissor.value[1] = sc[2] | (sc[3] << 16);
      const bool indexed = rng_.below(2) != 0;
      const DrawPart part = make_geometry(r, indexed);
      add_translations(part.draw.initiator);
      DrawCall call;
      call.state = &s;
      call.part = part;
      call.program_control = kProgramControl;
      call.vertex_hash = kVertexHash;
      call.pixel_hash = kPixelHash;
      call.pixel_loaded = true;
      call.surfaces[0] = surface_;
      call.surfaces[4] = depth_surface_;
      call.frame = round + 1;
      const DrawResult result = draws_.draw(cmd, call);
      ++results_[uint32_t(result)];
      expect(result == DrawResult::kDrawn, std::string("a game draw: ") + draw_result_name(result));
      if (rng_.below(3) != 0 || (d + 1 == count && !kept)) {
        features::DrawPoints points;
        points.classes = features::kClassWeapon;
        if (expect(kept_.offer(call, points), "the draw is kept")) {
          r.kept = int32_t(kept++);
          const uint32_t m = rng_.below(3);
          r.mask = kMasks[m];
          used_[m][indexed] = true;
        }
      }
      rects.push_back(r);
    }
    draws_.end_pass(cmd);

    // The kept draws again, with the feature's module, attachment, depth test and set. The game's depth: in its
    // attachment layout after its writes (Targets::use puts the barrier).
    targets_.use(cmd, *depth, TargetUse::kAttachment);
    DrawOver over;
    over.fragment = fragment_;
    over.color = color_view_;
    over.color_format = kOverFormat;
    over.depth = depth->attachment;
    over.depth_format = depth->format;
    over.width = depth->width;
    over.height = depth->height;
    over.set_layout = set_layout_;
    over.set = feature_set_;
    if (round == 0) {
      DrawOver none = over;
      none.set = VK_NULL_HANDLE;
      const DrawResult refused =
          features::KeptDraws::draw_over(draws_, cmd, kept_.at(0), round + 1, none);
      expect(refused == DrawResult::kNoTargets, std::string("a DrawOver with no set: ") + draw_result_name(refused));
    }
    const std::vector<const features::KeptDraw*> weapon = kept_.of(features::kClassWeapon);
    expect(weapon.size() == kept, "the kept draws of the class");
    size_t at = 0;
    for (const Rect& r : rects) {
      if (r.kept < 0 || at >= weapon.size()) continue;
      over.write_mask = r.mask;
      const DrawResult result = features::KeptDraws::draw_over(draws_, cmd, *weapon[at++], round + 1, over);
      ++over_results_[uint32_t(result)];
      expect(result == DrawResult::kDrawn, std::string("draw_over: ") + draw_result_name(result));
      expect(!draws_.pass_open() && draws_.last().over, "draw_over leaves no pass open");
    }
    kept_.clear();

    barrier(cmd, color_.handle, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
    VkBufferImageCopy region{};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {w, h, 1};
    fn.vkCmdCopyImageToBuffer(cmd, color_.handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, back.handle, 1, &region);
    const uint64_t point = commands_.submit(cmd);
    if (!expect(point != 0, "submit")) break;
    draws_.submitted(point);
    if (!expect(device_.graphics.wait(point), "the round's submit")) break;
    primitives_.end_frame();
    geometry_.end_frame();
    allocator_.invalidate(back.memory);
    check(rects, reinterpret_cast<const float*>(back.data()), round);
  }
  uint32_t states = 0;
  for (const auto& mask : used_) states += mask[0] + mask[1];
  expect(pipelines_.over_count() == states, "one draw_over pipeline for each write mask and topology used: " +
                                                std::to_string(pipelines_.over_count()) + " for " +
                                                std::to_string(states));
  const HostDraws::Stats& st = draws_.stats();
  std::printf("scale %.0f: %u rounds; draws:", double(scale_), rounds);
  for (uint32_t i = 0; i < uint32_t(DrawResult::kCount); ++i) {
    if (results_[i]) std::printf(" %s %llu", draw_result_name(DrawResult(i)), (unsigned long long)results_[i]);
  }
  std::printf("; draw_over:");
  for (uint32_t i = 0; i < uint32_t(DrawResult::kCount); ++i) {
    if (!over_results_[i]) continue;
    std::printf(" %s %llu", draw_result_name(DrawResult(i)), (unsigned long long)over_results_[i]);
  }
  std::printf("\n  draw_over calls %llu, drawn %llu; pipelines %zu, framebuffers %zu; pixels written %llu, kept "
              "draws' pixels hidden later %llu\n",
              (unsigned long long)st.overs, (unsigned long long)st.overs_drawn, pipelines_.over_count(),
              draws_.over_framebuffers(), (unsigned long long)written_, (unsigned long long)hidden_);
  expect(written_ > 0 && hidden_ > 0, "the rounds drew pixels again and hid some");
  device_.graphics.wait_idle();
  allocator_.destroy(back);
}

void Test::teardown() {
  const auto& fn = device_.fn;
  const VkDevice d = device_.handle;
  device_.graphics.wait_idle();
  // drop_over: the feature lets go of its framebuffers and pipelines before its view, module and set layout.
  draws_.drop_over(color_view_);
  expect(draws_.over_framebuffers() == 0, "drop_over lets go of the framebuffers");
  pipelines_.drop_over(fragment_, set_layout_);
  expect(pipelines_.over_count() == 0, "drop_over lets go of the pipelines");
  if (color_view_) fn.vkDestroyImageView(d, color_view_, nullptr);
  if (texture_view_) fn.vkDestroyImageView(d, texture_view_, nullptr);
  if (color_.handle) allocator_.destroy(color_);
  if (texture_.handle) allocator_.destroy(texture_);
  if (uniforms_.handle) allocator_.destroy(uniforms_);
  if (sampler_) fn.vkDestroySampler(d, sampler_, nullptr);
  if (pool_) fn.vkDestroyDescriptorPool(d, pool_, nullptr);
  if (set_layout_) fn.vkDestroyDescriptorSetLayout(d, set_layout_, nullptr);
  if (fragment_) fn.vkDestroyShaderModule(d, fragment_, nullptr);
  draws_.destroy();
  commands_.destroy();
  sets_.destroy();
  samplers_.destroy();
  textures_.destroy();
  constants_.destroy();
  targets_.destroy();
  geometry_.destroy();
  pipelines_.destroy();
}

}  // namespace

int main(int argc, char** argv) {
  int32_t index = -1;
  uint32_t rounds = 50, seed = 1;
  float scale = 1.0f;
  const char* paths[3] = {};
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--device") && i + 1 < argc) index = int32_t(std::atoi(argv[++i]));
    else if (!std::strcmp(argv[i], "--rounds") && i + 1 < argc) rounds = uint32_t(std::atoi(argv[++i]));
    else if (!std::strcmp(argv[i], "--seed") && i + 1 < argc) seed = uint32_t(std::atoi(argv[++i]));
    else if (!std::strcmp(argv[i], "--scale") && i + 1 < argc) scale = float(std::atof(argv[++i]));
    else if (!std::strcmp(argv[i], "--vs") && i + 1 < argc) paths[0] = argv[++i];
    else if (!std::strcmp(argv[i], "--ps") && i + 1 < argc) paths[1] = argv[++i];
    else if (!std::strcmp(argv[i], "--over") && i + 1 < argc) paths[2] = argv[++i];
  }
  if (!paths[0] || !paths[1] || !paths[2]) {
    std::printf("FAIL give the test shaders with --vs, --ps and --over\n");
    return 2;
  }
  const std::vector<uint8_t> vs = read_file(paths[0]), ps = read_file(paths[1]), over = read_file(paths[2]);
  if (vs.empty() || ps.empty() || over.empty()) {
    std::printf("FAIL the test shaders could not be read\n");
    return 2;
  }
  backend::Instance instance;
  backend::InstanceConfig ic;
  other_card(ic);
  ic.application = "bf draw over test";
  ic.surfaces = false;
  std::string error;
  if (!instance.create(ic, &error)) {
    std::printf("FAIL instance: %s\n", error.c_str());
    return 2;
  }
  Device device;
  backend::DeviceConfig dc;
  dc.index = index;
  if (!device.create(instance, dc, &error)) {
    std::printf("FAIL device: %s\n", error.c_str());
    return 2;
  }
  {
    Allocator allocator;
    expect(allocator.create(device), "allocator");
    std::printf("device: %s, seed %u\n", device.properties.deviceName, seed);
    Test test(device, allocator, scale, seed);
    if (test.setup(vs, ps, over)) test.run(rounds);
    test.teardown();
    allocator.destroy();
  }
  device.destroy();
  instance.destroy();
  std::printf("test_draw_over: %llu checks, %d failures\n", (unsigned long long)g_checks, g_failures);
  return g_failures ? 1 : 0;
}
