// The test of the 0.4.8.7 weapon skin's mesh pass on our layer (task T-0214, mesh.h: SkinMesh, skin_mesh_takes,
// skin_mesh_rows, skin_mesh_constants), on the GPU with no window.
//
// Host checks first: KeepSkinDraw's gate, its look at the gun's bones (the step's bounds, the rounding, the rows past
// c254) and DrawSkinOver's constants, each against NativeXRenderer 0.4.8.7's rule written out here.
//
// Then rounds on the GPU, as the draw path's own test of draw_over (port/renderer/draw/test/test_draw_over.cpp): a run
// of game draws into a color target and a depth target through the gun's vertex shader in the translator's layout
// (shaders/mesh_test.vert: interpolators 0 to 7, interpolator 3 a place in the world, interpolator 7 a place on the
// texture) and a game pixel shader (port/renderer/draw/test/shaders/draw_test.frag), each a rectangle at a depth of
// its own, tested LESS or ALWAYS, inside a scissor. Some are given to SkinMesh::keep with one of two plain views of
// different sizes (random texels; the skin's alpha is how much is wood). Then SkinMesh::draw draws the pass into its
// own target (RGBA16F), which is read back and compared, pixel by pixel, with a reference:
//
//   - the reference draws each kept draw alone with kOverPS (SkinMesh's own module and set layout, a set of the
//     test's own) through a pipeline of the test's own with shaders/mesh_ref.vert (the same corners and the same
//     interpolators 3 and 7 from a vertex buffer), no draw path, no depth, with DrawSkinOver's constants worked out
//     by the test (k[0..3] zero, then SkinStorm::over_constants for the kept draw's plain view's size);
//   - a model keeps, for each pixel, the draw that wrote its depth last (all depths of a round differ, so EQUAL
//     passes for that draw alone): where that draw was kept, the pass's pixel is the reference's of that draw;
//     everywhere else it is the clear's 0, alpha included.
//
// The storm's state changes between rounds: the clock, a shot's heat, the light (NXR_SKIN_LIGHT), and a new
// magazine told through the kept draws' bones (out of its rest, then back: the charge of sk3 runs from then on).
// Also checked: the 64 draws a frame (a 65th refused, 64 drawn), a draw with no plain view not kept, a depth of
// another size than the target (the target only cleared), no target (nothing drawn, the frame's draws gone), the
// gun's frame told only for a step between 0.5 and 8.5, the pass's pipelines cached by state, the framebuffers of a
// target view no longer drawn into let go at end_frame, and destroy letting go of every framebuffer and pipeline.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "../../../draw/test/other_card.h"
#include "../../../device/src/state.h"
#include "../../../draw/src/host_draw.h"
#include "../../../shaders/modification.h"
#include "../mesh.h"

using namespace bf::render;
using namespace bf::render::draw;
using bf::render::backend::Allocator;
using bf::render::backend::Device;
using bf::render::features::extras::SkinMesh;
using bf::render::features::extras::SkinMeshGate;
using bf::render::features::extras::SkinMeshTarget;
using bf::render::features::extras::SkinStorm;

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

float half_to_float(uint16_t h) {
  const uint32_t sign = uint32_t(h >> 15) << 31, exponent = (h >> 10) & 0x1F, mantissa = h & 0x3FF;
  uint32_t bits;
  if (exponent == 0) {
    if (!mantissa) {
      bits = sign;
    } else {
      float f = std::ldexp(float(mantissa), -24);
      std::memcpy(&bits, &f, 4);
      bits |= sign;
    }
  } else if (exponent == 31) {
    bits = sign | 0x7F800000u | (mantissa << 13);
  } else {
    bits = sign | ((exponent + 112) << 23) | (mantissa << 13);
  }
  float f;
  std::memcpy(&f, &bits, 4);
  return f;
}

std::vector<uint8_t> read_file(const char* path) {
  std::ifstream in(path, std::ios::binary);
  return std::vector<uint8_t>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

// ---- Host checks ----

void host_checks() {
  using namespace bf::render::features::extras;
  // KeepSkinDraw's gate: skin_tex_now_ && output_sized && depth_enable && samples <= 1 && vertex constants.
  for (uint32_t bits = 0; bits < 64; ++bits) {
    SkinMeshGate g;
    g.skinned = bits & 1, g.output_sized = bits & 2, g.depth_test = bits & 4, g.vertex_constants = bits & 8;
    g.samples = (bits & 16) ? 4 : (bits & 32) ? 2 : 1;
    const bool want = (bits & 15) == 15 && g.samples <= 1;
    expect(skin_mesh_takes(g) == want, "the gate for " + std::to_string(bits));
  }
  // The rows: step c255.x, rows at 17 + lround(step * bone), both rows' last vector below c255.
  std::vector<float> c(256 * 4, 0.0f);
  struct Case {
    float step;
    int body, mag;
    bool ok;
    int first, second;
  };
  const Case cases[] = {
      {3.0f, 0, 4, true, 17, 29},    {3.0f, 3, 2, true, 26, 23},     {0.5f, 0, 4, false, 0, 0},
      {0.5001f, 0, 4, true, 17, 19}, {8.5f, 0, 4, false, 0, 0},      {8.499f, 0, 4, true, 17, 51},
      {2.5f, 1, 3, true, 20, 25},    {2.5f, 3, 1, true, 25, 20},     {8.4f, 28, 0, true, 252, 17},
      {8.4f, 29, 0, false, 0, 0},    {8.4f, 0, 29, false, 0, 0},     {3.0f, 78, 0, true, 251, 17},
      {3.0f, 79, 0, false, 0, 0},    {1.0f, 235, 0, true, 252, 17},  {1.0f, 236, 0, false, 0, 0},
      {-3.0f, 0, 4, false, 0, 0},    {1.25f, 2, 6, true, 20, 25},
  };

  for (const Case& k : cases) {
    c[255 * 4] = k.step;
    const float *body = nullptr, *mag = nullptr, *vp = nullptr;
    const bool ok = skin_mesh_rows(c.data(), k.body, k.mag, body, mag, vp);
    const std::string what = "rows for step " + std::to_string(k.step) + " bones " + std::to_string(k.body) + ", " +
                             std::to_string(k.mag);
    expect(ok == k.ok, what);
    if (ok && k.ok) {
      expect(body == c.data() + k.first * 4 && mag == c.data() + k.second * 4 && vp == c.data() + 48,
             what + ": where the rows are");
    }
  }
  c[255 * 4] = std::nanf("");
  const float *body = nullptr, *mag = nullptr, *vp = nullptr;
  expect(!skin_mesh_rows(c.data(), 0, 4, body, mag, vp), "rows for a step that is not a number");
  // The constants: k[0..3] zero, k[4..15] WeaponSkinOverConstants for the size.
  SkinStorm storm;
  storm.shot(5.0e6);
  float k[16];
  for (float& v : k) v = 99.0f;
  skin_mesh_constants(k, storm, 256.0f, 128.0f, 7.25, 5.5e6, 0.75f, -1.0f);
  float over[12];
  storm.over_constants(over, 256.0f, 128.0f, 7.25, 5.5e6, 0.75f, -1.0f);
  bool same = k[0] == 0.0f && k[1] == 0.0f && k[2] == 0.0f && k[3] == 0.0f;
  for (int i = 0; i < 12; ++i) same = same && float_bits(k[4 + i]) == float_bits(over[i]);
  expect(same, "the constants: ndc_to_pixels zero, then sk, sk2 and sk3");
  expect(k[4] != 0.0f || k[5] != 0.0f, "the constants hold the storm");
  expect(k[6] == 256.0f && k[7] == 128.0f, "sk.zw is the copy's size");
}

// ---- The GPU rounds ----

constexpr uint32_t kMemoryBytes = 8u << 20;
constexpr uint32_t kWidth = 64, kHeight = 32;  // the surfaces, in guest pixels
constexpr uint32_t kTexture = 0x00100000;     // the game pixel shader's texture
constexpr uint32_t kArena = 0x00200000;       // vertex and index data from here, from the start each round
constexpr uint64_t kVertexHash = 0x7E57000000000021ull, kPixelHash = 0x7E57000000000022ull;
constexpr uint32_t kVertexFloat = 2, kPixelFloat = 5;
constexpr uint32_t kTextureFetch = 1;
constexpr uint32_t kTriangleList = 4, kTriangleStrip = 6;
constexpr uint32_t kProgramControl = 1u | (1u << 8);
constexpr uint32_t kDepthBase = 0x100;  // the depth surface's EDRAM base, past the color's
constexpr uint32_t kRefSlots = 8;       // reference draws a round, each in its own band of the reference image
constexpr uint32_t kStepAt = 255 * 4;   // c255.x
constexpr float kStep = 3.0f;           // the step between bones (the gun's vertex shader's 3)
const uint32_t kPlainSize[2][2] = {{16, 16}, {32, 8}};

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

struct Rect {
  float x0, y0, x1, y1, z;
  uint32_t scissor[4];
  float c0[4];
  bool always = false;
  int32_t kept = -1;  // its place among the round's kept draws
  uint32_t plain = 0;
};

void base_state(bf::device::State& s) {
  s.reset();
  s.programs.mode.value = 4;
  s.targets.surface_info.value = kWidth;
  s.targets.info.value[0] = 0;
  s.targets.info.value[1] = kDepthBase;
  s.targets.color_mask.value = 0xF;
  s.blend.target0.value = 0x00010001;
  s.depth.control.value = (1u << 1) | (1u << 2) | (1u << 4);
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
  a.writes_interpolators = 0xFF;  // the gun's vertex shader's mask 00FF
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
  bool setup(const std::vector<uint8_t>& vs, const std::vector<uint8_t>& ps, const std::vector<uint8_t>& ref);
  void run(uint32_t rounds);
  void teardown();

 private:
  bool feature_setup(const std::vector<uint8_t>& ref);
  bool make_target(uint32_t which);
  void add_translations(uint32_t initiator);
  DrawPart make_geometry(const Rect& r, bool indexed);
  // The gun's bones in the draw's vertex constants: the body at its place, the magazine out of its rest by `out`.
  void set_bones(float step, float out);
  void reference(VkCommandBuffer cmd, const std::vector<Rect>& rects, const float (&k)[2][16]);
  bool check(const std::vector<Rect>& rects, const uint16_t* pass, const uint16_t* ref, uint32_t round);
  void one_round(uint32_t round, uint32_t count, uint32_t mode);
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
  uint32_t w_ = 0, h_ = 0;  // the host size of the targets

  // The pass, the storm and what the test gives them.
  SkinMesh mesh_;
  SkinStorm storm_;
  backend::Image plain_[2], target_[2], ref_;
  VkImageView plain_view_[2] = {}, target_view_[2] = {}, ref_view_ = VK_NULL_HANDLE;
  uint32_t target_now_ = 0;
  double clock_ = 10.0, micros_ = 10.0e6;
  float light_ = 1.0f;
  // The reference: its pipeline, its sets and constants, its vertices.
  VkDescriptorSetLayout empty_layout_ = VK_NULL_HANDLE;
  VkPipelineLayout ref_layout_ = VK_NULL_HANDLE;
  VkPipeline ref_pipeline_ = VK_NULL_HANDLE;
  VkShaderModule ref_vs_ = VK_NULL_HANDLE;
  VkSampler ref_sampler_ = VK_NULL_HANDLE;
  VkDescriptorPool ref_pool_ = VK_NULL_HANDLE;
  backend::Buffer ref_constants_, ref_vertices_, back_pass_, back_ref_;
  VkDeviceSize ref_slot_ = 256;
  // What happened.
  uint64_t written_ = 0, hidden_ = 0, exact_ = 0, near_ = 0, compared_ = 0, charged_ = 0, lit_ = 0, moved_ = 0;
  float worst_ = 0.0f;
  uint64_t keep_results_[4] = {};
  bool used_[2] = {};  // the topologies (strip, list) of the kept draws drawn again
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
  b.subresourceRange = {aspects, 0, VK_REMAINING_MIP_LEVELS, 0, 1};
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

bool Test::make_target(uint32_t which) {
  VkImageCreateInfo image{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  image.imageType = VK_IMAGE_TYPE_2D;
  image.format = bf::render::features::extras::kMeshFormat;
  image.extent = {w_, h_, 1};
  image.mipLevels = image.arrayLayers = 1;
  image.samples = VK_SAMPLE_COUNT_1_BIT;
  image.tiling = VK_IMAGE_TILING_OPTIMAL;
  image.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  if (!expect(allocator_.make_image(image, backend::MemoryUse::kDevice, target_[which]), "the pass's target")) {
    return false;
  }
  VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
  view.viewType = VK_IMAGE_VIEW_TYPE_2D;
  view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  view.image = target_[which].handle;
  view.format = image.format;
  return expect(device_.fn.vkCreateImageView(device_.handle, &view, nullptr, &target_view_[which]) == VK_SUCCESS,
                "the target's view");
}

bool Test::feature_setup(const std::vector<uint8_t>& ref) {
  const auto& fn = device_.fn;
  const VkDevice d = device_.handle;
  std::string error;
  if (!expect(mesh_.create(device_, allocator_, &error), "SkinMesh::create: " + error)) return false;
  // The plain views: RGBA8 of random texels, one level (kOverPS reads level 0 only).
  VkCommandBuffer cmd = commands_.begin();
  backend::Buffer staging;
  if (!expect(allocator_.make_buffer(16 * 16 * 4 + 32 * 8 * 4, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                     backend::MemoryUse::kUpload, staging) &&
                  staging.data(),
              "the staging buffer")) {
    return false;
  }
  VkDeviceSize at = 0;
  for (uint32_t p = 0; p < 2; ++p) {
    const uint32_t pw = kPlainSize[p][0], ph = kPlainSize[p][1];
    VkImageCreateInfo image{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    image.imageType = VK_IMAGE_TYPE_2D;
    image.format = VK_FORMAT_R8G8B8A8_UNORM;
    image.extent = {pw, ph, 1};
    image.mipLevels = image.arrayLayers = 1;
    image.samples = VK_SAMPLE_COUNT_1_BIT;
    image.tiling = VK_IMAGE_TILING_OPTIMAL;
    image.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (!expect(allocator_.make_image(image, backend::MemoryUse::kDevice, plain_[p]), "a plain view's image")) {
      return false;
    }
    VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    view.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    view.image = plain_[p].handle;
    view.format = image.format;
    if (!expect(fn.vkCreateImageView(d, &view, nullptr, &plain_view_[p]) == VK_SUCCESS, "a plain view")) return false;
    uint8_t* bytes = staging.data() + at;
    for (uint32_t i = 0; i < pw * ph * 4; ++i) bytes[i] = uint8_t(rng_.below(256));
    barrier(cmd, plain_[p].handle, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_ACCESS_TRANSFER_WRITE_BIT);
    VkBufferImageCopy region{};
    region.bufferOffset = at;
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {pw, ph, 1};
    fn.vkCmdCopyBufferToImage(cmd, staging.handle, plain_[p].handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    barrier(cmd, plain_[p].handle, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
    at += pw * ph * 4;
  }
  allocator_.flush(staging.memory);
  const uint64_t point = commands_.submit(cmd);
  const bool sent = expect(point && device_.graphics.wait(point), "the plain views' submit");
  allocator_.destroy(staging);
  if (!sent) return false;
  if (!make_target(0) || !make_target(1)) return false;
  // The reference: an image of kRefSlots bands of the targets' size.
  VkImageCreateInfo image{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  image.imageType = VK_IMAGE_TYPE_2D;
  image.format = bf::render::features::extras::kMeshFormat;
  image.extent = {w_, h_ * kRefSlots, 1};
  image.mipLevels = image.arrayLayers = 1;
  image.samples = VK_SAMPLE_COUNT_1_BIT;
  image.tiling = VK_IMAGE_TILING_OPTIMAL;
  image.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  if (!expect(allocator_.make_image(image, backend::MemoryUse::kDevice, ref_), "the reference's image")) return false;
  VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
  view.viewType = VK_IMAGE_VIEW_TYPE_2D;
  view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  view.image = ref_.handle;
  view.format = image.format;
  if (!expect(fn.vkCreateImageView(d, &view, nullptr, &ref_view_) == VK_SUCCESS, "the reference's view")) return false;
  // Its pipeline: mesh_ref.vert and SkinMesh's own kOverPS module, its set layout at set 3 (sets 0 to 2 empty).
  VkShaderModuleCreateInfo module{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
  std::vector<uint32_t> words(ref.size() / 4);
  std::memcpy(words.data(), ref.data(), words.size() * 4);
  module.codeSize = words.size() * 4;
  module.pCode = words.data();
  if (!expect(fn.vkCreateShaderModule(d, &module, nullptr, &ref_vs_) == VK_SUCCESS, "the reference's module")) {
    return false;
  }
  VkDescriptorSetLayoutCreateInfo empty{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
  if (!expect(fn.vkCreateDescriptorSetLayout(d, &empty, nullptr, &empty_layout_) == VK_SUCCESS, "an empty layout")) {
    return false;
  }
  const VkDescriptorSetLayout layouts[4] = {empty_layout_, empty_layout_, empty_layout_, mesh_.set_layout()};
  const VkPushConstantRange push{VK_SHADER_STAGE_VERTEX_BIT, 0, 48};
  VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
  pl.setLayoutCount = 4;
  pl.pSetLayouts = layouts;
  pl.pushConstantRangeCount = 1;
  pl.pPushConstantRanges = &push;
  if (!expect(fn.vkCreatePipelineLayout(d, &pl, nullptr, &ref_layout_) == VK_SUCCESS, "the reference's layout")) {
    return false;
  }
  VkPipelineShaderStageCreateInfo stages[2] = {{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO},
                                               {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}};
  stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
  stages[0].module = ref_vs_;
  stages[0].pName = "main";
  stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
  stages[1].module = mesh_.fragment();
  stages[1].pName = "main";
  const VkVertexInputBindingDescription binding{0, 16, VK_VERTEX_INPUT_RATE_VERTEX};
  const VkVertexInputAttributeDescription attribute{0, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 0};
  VkPipelineVertexInputStateCreateInfo vertex{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
  vertex.vertexBindingDescriptionCount = 1;
  vertex.pVertexBindingDescriptions = &binding;
  vertex.vertexAttributeDescriptionCount = 1;
  vertex.pVertexAttributeDescriptions = &attribute;
  VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
  assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
  VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
  viewport.viewportCount = viewport.scissorCount = 1;
  VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
  raster.polygonMode = VK_POLYGON_MODE_FILL;
  raster.cullMode = VK_CULL_MODE_NONE;
  raster.lineWidth = 1.0f;
  VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
  multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
  VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
  VkPipelineColorBlendAttachmentState blend{};
  blend.colorWriteMask = 0xF;
  VkPipelineColorBlendStateCreateInfo blending{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
  blending.attachmentCount = 1;
  blending.pAttachments = &blend;
  const VkDynamicState dynamic_states[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
  VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
  dynamic.dynamicStateCount = 2;
  dynamic.pDynamicStates = dynamic_states;
  const VkFormat format = bf::render::features::extras::kMeshFormat;
  VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
  rendering.colorAttachmentCount = 1;
  rendering.pColorAttachmentFormats = &format;
  VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
  info.pNext = &rendering;
  info.stageCount = 2;
  info.pStages = stages;
  info.pVertexInputState = &vertex;
  info.pInputAssemblyState = &assembly;
  info.pViewportState = &viewport;
  info.pRasterizationState = &raster;
  info.pMultisampleState = &multisample;
  info.pDepthStencilState = &ds;
  info.pColorBlendState = &blending;
  info.pDynamicState = &dynamic;
  info.layout = ref_layout_;
  if (!expect(fn.vkCreateGraphicsPipelines(d, VK_NULL_HANDLE, 1, &info, nullptr, &ref_pipeline_) == VK_SUCCESS,
              "the reference's pipeline")) {
    return false;
  }
  VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
  si.magFilter = si.minFilter = VK_FILTER_LINEAR;
  si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
  si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
  si.maxLod = 1000.0f;
  if (!expect(fn.vkCreateSampler(d, &si, nullptr, &ref_sampler_) == VK_SUCCESS, "the reference's sampler")) {
    return false;
  }
  const VkDescriptorPoolSize sizes[2] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, kRefSlots},
                                         {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kRefSlots}};
  VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
  pool.maxSets = kRefSlots;
  pool.poolSizeCount = 2;
  pool.pPoolSizes = sizes;
  if (!expect(fn.vkCreateDescriptorPool(d, &pool, nullptr, &ref_pool_) == VK_SUCCESS, "the reference's pool")) {
    return false;
  }
  const VkDeviceSize align = std::max<VkDeviceSize>(device_.properties.limits.minUniformBufferOffsetAlignment, 64);
  ref_slot_ = (64 + align - 1) / align * align;
  return expect(allocator_.make_buffer(ref_slot_ * kRefSlots, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                                       backend::MemoryUse::kUpload, ref_constants_) &&
                    ref_constants_.data(),
                "the reference's constants") &&
         expect(allocator_.make_buffer(kRefSlots * 64, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, backend::MemoryUse::kUpload,
                                       ref_vertices_) &&
                    ref_vertices_.data(),
                "the reference's vertices") &&
         expect(allocator_.make_buffer(VkDeviceSize(w_) * h_ * 8, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                       backend::MemoryUse::kReadback, back_pass_) &&
                    back_pass_.data(),
                "the pass's readback") &&
         expect(allocator_.make_buffer(VkDeviceSize(w_) * h_ * 8 * kRefSlots, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                       backend::MemoryUse::kReadback, back_ref_) &&
                    back_ref_.data(),
                "the reference's readback");
}

bool Test::setup(const std::vector<uint8_t>& vs, const std::vector<uint8_t>& ps, const std::vector<uint8_t>& ref) {
  vs_ = vs;
  ps_ = ps;
  w_ = uint32_t(std::lround(kWidth * scale_)), h_ = uint32_t(std::lround(kHeight * scale_));
  std::string error;
  set_.AddAnalysis({0, kVertexHash}, vertex_analysis());
  set_.AddAnalysis({1, kPixelHash}, pixel_analysis());
  GeometryConfig gc;
  gc.guest_bytes = kMemoryBytes;
  RenderScale render;
  render.x = render.y = scale_;
  bool ok = expect(pipelines_.create(device_, &error), "Pipelines::create: " + error) &&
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
  uint32_t* t = &state_.sent.fetch[6 * kTextureFetch];
  t[0] = 2u | (1u << 22);
  t[1] = 6u | (2u << 6) | (kTexture & ~0xFFFu);
  t[2] = 1u | (1u << 13);
  t[3] = 0x688u << 1;
  t[4] = 0;
  t[5] = 1u << 9;
  for (uint32_t a = kTexture; a < kTexture + 0x2000; a += 4) memory_.be32(a, 0x80402010u);
  dirty_.announce(kTexture, 0x2000, bf::resources::Source::kTextureUnlock);
  return feature_setup(ref);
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

void Test::set_bones(float step, float out) {
  // The body's rows: a turn of none and a place; the magazine's: the body's place plus the Thompson's rest, moved
  // along x by `out` metres (WeaponSkinGunFrame tells it out past 4 cm, and in again under 8 mm).
  uint32_t* c = state_.sent.constants.data();
  const auto& model = bf::render::features::extras::kSkinGuns[storm_.gun()];
  const int first = 17 + int(std::lround(kStep * float(storm_.body_bone())));
  const int mag = 17 + int(std::lround(kStep * float(storm_.magazine_bone())));
  const float place[3] = {0.05f, -0.1f, 0.3f};
  for (int row = 0; row < 3; ++row) {
    for (int col = 0; col < 4; ++col) {
      const float turn = row == col ? 1.0f : 0.0f;
      const float body = col == 3 ? place[row] : turn;
      const float magazine = col == 3 ? place[row] + model.mag_rest[row] + (row == 0 ? out : 0.0f) : turn;
      c[(first + row) * 4 + col] = float_bits(body);
      c[(mag + row) * 4 + col] = float_bits(magazine);
    }
  }
  // c12 to c15, the weapon's view projection: none.
  for (int row = 0; row < 4; ++row) {
    for (int col = 0; col < 4; ++col) c[(12 + row) * 4 + col] = float_bits(row == col ? 1.0f : 0.0f);
  }
  c[kStepAt] = float_bits(step);
}

void Test::reference(VkCommandBuffer cmd, const std::vector<Rect>& rects, const float (&k)[2][16]) {
  // Each kept draw alone into its band, with the constants the test works out for its plain view's size.
  const auto& fn = device_.fn;
  fn.vkResetDescriptorPool(device_.handle, ref_pool_, 0);
  for (uint32_t p = 0; p < 2; ++p) std::memcpy(ref_constants_.data() + ref_slot_ * p, k[p], 64);
  allocator_.flush(ref_constants_.memory);
  VkDescriptorSet sets[2] = {};
  for (uint32_t p = 0; p < 2; ++p) {
    VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    ai.descriptorPool = ref_pool_;
    ai.descriptorSetCount = 1;
    const VkDescriptorSetLayout layout = mesh_.set_layout();
    ai.pSetLayouts = &layout;
    expect(fn.vkAllocateDescriptorSets(device_.handle, &ai, &sets[p]) == VK_SUCCESS, "a reference set");
    const VkDescriptorBufferInfo buffer{ref_constants_.handle, ref_slot_ * p, 64};
    const VkDescriptorImageInfo image{ref_sampler_, plain_view_[p], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet w[2] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}, {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}};
    w[0].dstSet = w[1].dstSet = sets[p];
    w[0].dstBinding = 0, w[1].dstBinding = 1;
    w[0].descriptorCount = w[1].descriptorCount = 1;
    w[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    w[0].pBufferInfo = &buffer;
    w[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    w[1].pImageInfo = &image;
    fn.vkUpdateDescriptorSets(device_.handle, 2, w, 0, nullptr);
  }
  barrier(cmd, ref_.handle, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
          VK_PIPELINE_STAGE_TRANSFER_BIT, 0, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
  const VkClearColorValue zero{};
  const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  fn.vkCmdClearColorImage(cmd, ref_.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zero, 1, &range);
  barrier(cmd, ref_.handle, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
          VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
          VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
          VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
  float* vertices = reinterpret_cast<float*>(ref_vertices_.data());
  VkRenderingAttachmentInfo ca{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
  ca.imageView = ref_view_;
  ca.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  ca.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
  ca.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  VkRenderingInfo ri{VK_STRUCTURE_TYPE_RENDERING_INFO};
  ri.renderArea = {{0, 0}, {w_, h_ * kRefSlots}};
  ri.layerCount = 1;
  ri.colorAttachmentCount = 1;
  ri.pColorAttachments = &ca;
  fn.vkCmdBeginRendering(cmd, &ri);
  fn.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, ref_pipeline_);
  for (const Rect& r : rects) {
    if (r.kept < 0 || uint32_t(r.kept) >= kRefSlots) continue;
    auto clip_x = [](float x) { return (x - kWidth / 2.0f) / (kWidth / 2.0f); };
    auto clip_y = [](float y) { return (y - kHeight / 2.0f) / -(kHeight / 2.0f); };
    const float corners[4][2] = {{clip_x(r.x0), clip_y(r.y0)}, {clip_x(r.x1), clip_y(r.y0)},
                                 {clip_x(r.x0), clip_y(r.y1)}, {clip_x(r.x1), clip_y(r.y1)}};
    float* v = vertices + 16 * r.kept;
    for (uint32_t i = 0; i < 4; ++i) {
      v[4 * i] = corners[i][0], v[4 * i + 1] = corners[i][1], v[4 * i + 2] = r.z, v[4 * i + 3] = 1.0f;
    }
    // Clip y +1 at the band's top row (the game's surfaces have row 0 at y +1).
    const uint32_t top = uint32_t(r.kept) * h_;
    const VkViewport vp{0.0f, float(top + h_), float(w_), -float(h_), 0.0f, 1.0f};
    const VkRect2D scissor{{0, int32_t(top)}, {w_, h_}};
    fn.vkCmdSetViewport(cmd, 0, 1, &vp);
    fn.vkCmdSetScissor(cmd, 0, 1, &scissor);
    const float push[12] = {1.0f, 1.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, r.c0[0], r.c0[1], r.c0[2], r.c0[3]};
    fn.vkCmdPushConstants(cmd, ref_layout_, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(push), push);
    fn.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, ref_layout_, 3, 1, &sets[r.plain], 0, nullptr);
    const VkDeviceSize offset = VkDeviceSize(r.kept) * 64;
    fn.vkCmdBindVertexBuffers(cmd, 0, 1, &ref_vertices_.handle, &offset);
    fn.vkCmdDraw(cmd, 4, 1, 0, 0);
  }
  fn.vkCmdEndRendering(cmd);
  allocator_.flush(ref_vertices_.memory);
  barrier(cmd, ref_.handle, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
          VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
          VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
  VkBufferImageCopy region{};
  region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  region.imageExtent = {w_, h_ * kRefSlots, 1};
  fn.vkCmdCopyImageToBuffer(cmd, ref_.handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, back_ref_.handle, 1, &region);
}

bool Test::check(const std::vector<Rect>& rects, const uint16_t* pass, const uint16_t* ref, uint32_t round) {
  RenderScale scale;
  scale.x = scale.y = scale_;
  const uint32_t w = w_, h = h_;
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
    const int32_t o = owner[i];
    for (size_t d = 0; d < rects.size(); ++d) {
      if (rects[d].kept >= 0 && ever[i * rects.size() + d] && int32_t(d) != o) ++hidden_;
    }
    float want[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    const bool drawn = o >= 0 && rects[o].kept >= 0;
    if (drawn) {
      const uint32_t band = std::min<uint32_t>(uint32_t(rects[o].kept), kRefSlots - 1);
      const uint16_t* r = ref + (size_t(band) * w * h + i) * 4;
      for (uint32_t c = 0; c < 4; ++c) want[c] = half_to_float(r[c]);
      ++written_;
      lit_ += want[0] > 0.0f || want[1] > 0.0f || want[2] > 0.0f;
    }
    bool same = true, close = true;
    for (uint32_t c = 0; c < 4; ++c) {
      const float got = half_to_float(pass[size_t(i) * 4 + c]);
      const float diff = std::fabs(got - want[c]);
      if (drawn) worst_ = std::max(worst_, diff);
      if (float_bits(got) != float_bits(want[c]) && !(got == 0.0f && want[c] == 0.0f)) same = false;
      // Exact where nothing was drawn (the clear). Where drawn: the same half, or within 1/512 of the value's
      // size or 1/1024 (the reference's interpolation may round otherwise than the draw path's by an ulp).
      if (!drawn ? !(got == 0.0f) : !(diff <= std::max(std::fabs(want[c]) / 512.0f, 1.0f / 1024.0f))) close = false;
    }
    if (drawn) {
      ++compared_;
      exact_ += same;
      near_ += !same && close;
    }
    if (!close && ++bad <= 4) {
      std::string got, model;
      for (uint32_t c = 0; c < 4; ++c) {
        got += " " + std::to_string(half_to_float(pass[size_t(i) * 4 + c]));
        model += " " + std::to_string(want[c]);
      }
      expect(false, "round " + std::to_string(round) + " pixel " + std::to_string(i % w) + ", " +
                        std::to_string(i / w) + ":" + got + "; the reference gives" + model + " (draw " +
                        std::to_string(o) + ")");
    }
  }
  return expect(bad == 0, "round " + std::to_string(round) + ": " + std::to_string(bad) + " pixels differ");
}

// mode 0: a plain round. 1: the depth of another size (the target only cleared). 2: no target. 3: 65 keeps of one
// draw (64 kept and drawn). 4: a step out of bounds (kept, the gun's frame not told) and a draw with no plain view.
void Test::one_round(uint32_t round, uint32_t count, uint32_t mode) {
  const auto& fn = device_.fn;
  arena_ = kArena;
  clock_ += 0.05;
  micros_ += 0.05e6;
  if (rng_.below(4) == 0) storm_.shot(micros_);
  light_ = float(2 + rng_.below(7)) * 0.25f;
  // The magazine: out in round 2, in again in round 3 (a new magazine: the charge from then on).
  const float out = round == 2 ? 0.1f : 0.0f;
  set_bones(mode == 4 ? 9.0f : kStep, out);
  const uint64_t told_before = mesh_.stats().frames_told;

  VkCommandBuffer cmd = commands_.begin();
  Target* color = targets_.get(surface_);
  Target* depth = targets_.get(depth_surface_);
  if (!expect(color && depth && depth->width == w_ && depth->height == h_, "the targets")) return;
  targets_.use(cmd, *color, TargetUse::kTransferDestination);
  targets_.use(cmd, *depth, TargetUse::kTransferDestination);
  const VkClearColorValue zero{};
  const VkImageSubresourceRange color_range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  fn.vkCmdClearColorImage(cmd, color->image.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zero, 1, &color_range);
  const VkClearDepthStencilValue cleared{1.0f, 0};
  const VkImageSubresourceRange depth_range{depth->aspects(), 0, 1, 0, 1};
  fn.vkCmdClearDepthStencilImage(cmd, depth->image.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &cleared, 1,
                                 &depth_range);
  // The pass's target is given something other than zero first, so that its clear is seen.
  const uint32_t which = target_now_;
  barrier(cmd, target_[which].handle, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
          VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, VK_PIPELINE_STAGE_TRANSFER_BIT,
          VK_ACCESS_TRANSFER_WRITE_BIT);
  const VkClearColorValue mark{{-7.0f, 3.0f, -5.0f, 2.0f}};
  fn.vkCmdClearColorImage(cmd, target_[which].handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &mark, 1, &color_range);
  barrier(cmd, target_[which].handle, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
          VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
          VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);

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
    // Interpolator 3's place in the world near the magazine's well (0.05, 1.1, 0.75 here), so the charge passes.
    r.c0[0] = 0.05f + float(rng_.below(16)) / 64.0f - 0.125f;
    r.c0[1] = 1.1f + float(rng_.below(16)) / 64.0f - 0.125f;
    r.c0[2] = 0.75f + float(rng_.below(16)) / 64.0f - 0.125f;
    r.c0[3] = float(rng_.below(64)) / 64.0f;
    for (uint32_t c = 0; c < 4; ++c) s.sent.constants[4 * kVertexFloat + c] = float_bits(r.c0[c]);
    s.sent.constants[4 * bf::device::kShaderConstants + 4 * kPixelFloat] = float_bits(0.5f);
    uint32_t sc[4] = {0, 0, kWidth, kHeight};
    if (rng_.below(3) == 0) {
      sc[0] = rng_.below(kWidth / 2), sc[1] = rng_.below(kHeight / 2);
      sc[2] = sc[0] + 4 + rng_.below(kWidth / 2), sc[3] = sc[1] + 4 + rng_.below(kHeight / 2);
    }
    for (uint32_t i = 0; i < 4; ++i) r.scissor[i] = sc[i];
    r.always = rng_.below(4) == 0;
    s.depth.control.value = (1u << 1) | (1u << 2) | ((r.always ? 7u : 1u) << 4);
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
    expect(result == DrawResult::kDrawn, std::string("a game draw: ") + draw_result_name(result));
    const uint32_t keeps = mode == 3 ? 65 : (rng_.below(3) != 0 || (d + 1 == count && !kept)) ? 1 : 0;
    // A draw that was moved in the view: the game's registers hold another constant 0 than it was drawn with, and what
    // it was drawn with is told with the keep.
    bf::render::features::motion::MovedDraw moved;
    if (rng_.below(3) == 0) {
      moved.camera = uint8_t(kVertexFloat);
      std::copy(std::begin(r.c0), std::end(r.c0), moved.camera_rows);
      for (uint32_t c = 0; c < 4; ++c) s.sent.constants[4 * kVertexFloat + c] = float_bits(r.c0[c] + 0.4f);
      moved_ += keeps;
    }
    for (uint32_t k = 0; k < keeps; ++k) {
      r.plain = mode == 3 ? 0 : rng_.below(2);
      const SkinMesh::Keep got = mesh_.keep(call, plain_view_[r.plain], kPlainSize[r.plain][0],
                                            kPlainSize[r.plain][1], storm_, 1.0f, 1.0f, nullptr, clock_, micros_,
                                            moved.moved() ? &moved : nullptr);
      ++keep_results_[uint32_t(got)];
      if (mode == 3 && k == 64) {
        expect(got == SkinMesh::Keep::kFull, "the 65th draw of a frame is refused");
      } else if (expect(got == SkinMesh::Keep::kKept, "the draw is kept")) {
        if (r.kept < 0) r.kept = int32_t(kept);
        ++kept;
        used_[indexed] = true;
      }
    }
    if (mode == 4 && d == 0) {
      const SkinMesh::Keep got =
          mesh_.keep(call, VK_NULL_HANDLE, 16, 16, storm_, 1.0f, 1.0f, nullptr, clock_, micros_);
      ++keep_results_[uint32_t(got)];
      expect(got == SkinMesh::Keep::kNoPlain, "a draw with no plain view is not kept");
    }
    rects.push_back(r);
  }
  expect(mesh_.kept() == kept, "the frame's kept draws");
  if (mode == 4) {
    expect(mesh_.stats().frames_told == told_before, "the gun's frame not told for a step of 9");
  } else {
    expect(mesh_.stats().frames_told == told_before + kept, "the gun's frame told at each keep");
  }
  if (round == 3) {
    expect(storm_.charge_age(clock_) >= 0.0f && storm_.charge_age(clock_) < 0.06f,
           "a new magazine: the charge from round 3, " + std::to_string(storm_.charge_age(clock_)));
  }
  if (storm_.charge_age(clock_) >= 0.0f) ++charged_;

  // The pass: the depth in its attachment layout after the game's writes, as the game feature puts it.
  draws_.end_pass(cmd);
  targets_.use(cmd, *depth, TargetUse::kAttachment);
  SkinMeshTarget target;
  target.image = target_[which].handle;
  target.view = target_view_[which];
  target.width = w_;
  target.height = h_;
  target.depth = depth->attachment;
  target.depth_format = depth->format;
  target.depth_width = depth->width + (mode == 1 ? 1 : 0);
  target.depth_height = depth->height;
  if (mode == 2) target.image = VK_NULL_HANDLE;
  const uint64_t untested = mesh_.stats().untested;
  const uint32_t drawn = mesh_.draw(cmd, draws_, round + 1, target, storm_, clock_, micros_, light_);
  expect(mesh_.kept() == 0 && !draws_.pass_open(), "the frame's kept draws go, no pass left open");
  const uint32_t want = mode == 1 || mode == 2 ? 0 : kept;
  expect(drawn == want, "drawn " + std::to_string(drawn) + " of " + std::to_string(want));
  if (mode == 1) expect(mesh_.stats().untested == untested + 1, "a depth of another size: the target only cleared");
  // The constants the test works out for each plain view's size.
  float k[2][16];
  for (uint32_t p = 0; p < 2; ++p) {
    std::fill(std::begin(k[p]), std::end(k[p]), 0.0f);
    float over[12];
    storm_.over_constants(over, float(kPlainSize[p][0]), float(kPlainSize[p][1]), clock_, micros_, light_, -1.0f);
    std::copy(std::begin(over), std::end(over), k[p] + 4);
  }
  if (mode == 1 || mode == 2) {
    for (Rect& r : rects) r.kept = -1;  // nothing drawn: the clear's 0 (mode 2: the mark stays, checked below)
  }
  reference(cmd, rects, k);
  barrier(cmd, target_[which].handle, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
          VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
          VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
  VkBufferImageCopy region{};
  region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  region.imageExtent = {w_, h_, 1};
  fn.vkCmdCopyImageToBuffer(cmd, target_[which].handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, back_pass_.handle, 1,
                            &region);
  const uint64_t point = commands_.submit(cmd);
  if (!expect(point != 0, "submit")) return;
  draws_.submitted(point);
  if (!expect(device_.graphics.wait(point), "the round's submit")) return;
  primitives_.end_frame();
  geometry_.end_frame();
  mesh_.end_frame(draws_);
  allocator_.invalidate(back_pass_.memory);
  allocator_.invalidate(back_ref_.memory);
  const uint16_t* pass = reinterpret_cast<const uint16_t*>(back_pass_.data());
  if (mode == 2) {
    // No target: nothing recorded into it, so the mark stays.
    bool marked = true;
    for (uint32_t i = 0; i < w_ * h_; ++i) marked = marked && half_to_float(pass[size_t(i) * 4]) == -7.0f;
    expect(marked, "no target: nothing drawn");
    return;
  }
  check(rects, pass, reinterpret_cast<const uint16_t*>(back_ref_.data()), round);
}

void Test::run(uint32_t rounds) {
  for (uint32_t round = 0; round < rounds; ++round) {
    // From the middle on, the pass draws into another target (the first one's framebuffers go at end_frame).
    if (round == rounds / 2) target_now_ = 1;
    uint32_t mode = 0;
    if (round == 5) mode = 1;
    else if (round == 7) mode = 2;
    else if (round == 9) mode = 3;
    else if (round % 11 == 10) mode = 4;
    one_round(round, mode == 3 ? 1 : 2 + rng_.below(5), mode);
  }
  // Three more frame ends with nothing drawn: what was let go is freed.
  for (int i = 0; i < 3; ++i) {
    VkCommandBuffer cmd = commands_.begin();
    const uint64_t point = commands_.submit(cmd);
    draws_.submitted(point);
    device_.graphics.wait(point);
    mesh_.end_frame(draws_);
  }
  expect(draws_.over_framebuffers() == 1, "the old target's framebuffers let go, the new one's kept: " +
                                              std::to_string(draws_.over_framebuffers()));
  const uint32_t states = uint32_t(used_[0]) + uint32_t(used_[1]);
  expect(pipelines_.over_count() == states, "one pass pipeline for each topology used: " +
                                                std::to_string(pipelines_.over_count()) + " for " +
                                                std::to_string(states));
  const SkinMesh::Stats& st = mesh_.stats();
  std::printf("scale %.0f: %u rounds; keep: kept %llu full %llu no plain %llu; gun frames told %llu; passes %llu, "
              "only cleared %llu, drawn %llu, compiling %llu, failed %llu\n",
              double(scale_), rounds, (unsigned long long)st.kept, (unsigned long long)st.full,
              (unsigned long long)st.no_plain, (unsigned long long)st.frames_told, (unsigned long long)st.passes,
              (unsigned long long)st.untested, (unsigned long long)st.drawn, (unsigned long long)st.compiling,
              (unsigned long long)st.failed);
  std::printf("  pixels drawn %llu (exact %llu, within the bound %llu, worst %g), kept draws' pixels hidden later "
              "%llu, rounds charged %llu, pixels lit %llu, keeps of a moved draw %llu\n",
              (unsigned long long)compared_, (unsigned long long)exact_, (unsigned long long)near_, double(worst_),
              (unsigned long long)hidden_, (unsigned long long)charged_, (unsigned long long)lit_,
              (unsigned long long)moved_);
  expect(st.full == 1 && st.no_plain > 0 && st.compiling == 0 && st.failed == 0, "the keep's and the pass's counts");
  expect(written_ > 0 && hidden_ > 0 && charged_ > 0 && lit_ * 4 > written_ && moved_ > 0,
         "the rounds drew pixels, lit most of them, hid some, moved some, and ran the charge");
}

void Test::teardown() {
  const auto& fn = device_.fn;
  const VkDevice d = device_.handle;
  device_.graphics.wait_idle();
  mesh_.destroy(&draws_, &pipelines_);
  expect(draws_.over_framebuffers() == 0, "destroy lets go of the framebuffers");
  expect(pipelines_.over_count() == 0, "destroy lets go of the pipelines");
  for (backend::Buffer* b : {&ref_constants_, &ref_vertices_, &back_pass_, &back_ref_}) {
    if (b->handle) allocator_.destroy(*b);
  }
  if (ref_pipeline_) fn.vkDestroyPipeline(d, ref_pipeline_, nullptr);
  if (ref_layout_) fn.vkDestroyPipelineLayout(d, ref_layout_, nullptr);
  if (empty_layout_) fn.vkDestroyDescriptorSetLayout(d, empty_layout_, nullptr);
  if (ref_vs_) fn.vkDestroyShaderModule(d, ref_vs_, nullptr);
  if (ref_sampler_) fn.vkDestroySampler(d, ref_sampler_, nullptr);
  if (ref_pool_) fn.vkDestroyDescriptorPool(d, ref_pool_, nullptr);
  if (ref_view_) fn.vkDestroyImageView(d, ref_view_, nullptr);
  if (ref_.handle) allocator_.destroy(ref_);
  for (uint32_t i = 0; i < 2; ++i) {
    if (plain_view_[i]) fn.vkDestroyImageView(d, plain_view_[i], nullptr);
    if (plain_[i].handle) allocator_.destroy(plain_[i]);
    if (target_view_[i]) fn.vkDestroyImageView(d, target_view_[i], nullptr);
    if (target_[i].handle) allocator_.destroy(target_[i]);
  }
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
  uint32_t rounds = 40, seed = 1;
  float scale = 1.0f;
  const char* paths[3] = {};
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--device") && i + 1 < argc) index = int32_t(std::atoi(argv[++i]));
    else if (!std::strcmp(argv[i], "--rounds") && i + 1 < argc) rounds = uint32_t(std::atoi(argv[++i]));
    else if (!std::strcmp(argv[i], "--seed") && i + 1 < argc) seed = uint32_t(std::atoi(argv[++i]));
    else if (!std::strcmp(argv[i], "--scale") && i + 1 < argc) scale = float(std::atof(argv[++i]));
    else if (!std::strcmp(argv[i], "--vs") && i + 1 < argc) paths[0] = argv[++i];
    else if (!std::strcmp(argv[i], "--ps") && i + 1 < argc) paths[1] = argv[++i];
    else if (!std::strcmp(argv[i], "--ref") && i + 1 < argc) paths[2] = argv[++i];
  }
  host_checks();
  if (!paths[0] || !paths[1] || !paths[2]) {
    std::printf("FAIL give the test shaders with --vs, --ps and --ref\n");
    return 2;
  }
  const std::vector<uint8_t> vs = read_file(paths[0]), ps = read_file(paths[1]), ref = read_file(paths[2]);
  if (vs.empty() || ps.empty() || ref.empty()) {
    std::printf("FAIL the test shaders could not be read\n");
    return 2;
  }
  if (rounds < 12) rounds = 12;  // the special rounds are 5, 7, 9 and 10
  backend::Instance instance;
  backend::InstanceConfig ic;
  other_card(ic);
  ic.application = "bf skin mesh test";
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
    if (test.setup(vs, ps, ref)) test.run(rounds);
    test.teardown();
    allocator.destroy();
  }
  device.destroy();
  instance.destroy();
  std::printf("test_mesh: %llu checks, %d failures\n", (unsigned long long)g_checks, g_failures);
  return g_failures ? 1 : 0;
}
