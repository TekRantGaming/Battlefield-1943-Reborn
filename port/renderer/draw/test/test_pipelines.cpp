// The test of the pipelines (task T-0041, item 3): our Pipelines on the real Vulkan backend.
//
// 1. The game's shaders: every translation of a prepared set of T-0043 becomes a shader module, each pixel shader is
//    paired with a vertex shader of the same interpolators whose outputs hold its inputs, and a pipeline is made for
//    each pair with a random fixed state, random targets (from Targets, so the render passes are the real ones) and
//    a random topology; each vertex shader also gets a pipeline with no pixel shader into a depth target. Every one
//    must be made, the cache must give the same pipeline again, and the layouts must hold the shaders' bindings.
// 2. The fixed state on the GPU: shaders assembled here in the translator's layout (the guest memory at set 0
//    binding 0) draw triangles that cover the whole target with random states into random targets (RGBA16F, RG32F,
//    R32F, either depth format), inside random scissors, and a model of Vulkan's depth, stencil, culling, blending and
//    write masks says what each texel must hold. The values are chosen so that every result is exact in the formats.
//    Two random draws follow a reset of every texel, then the targets are read back and compared. Into D32F some have a
//    depth bias.
// 3. A list of pipelines made ahead (prepare): each is made once and a draw gets it whatever the values of its depth
//    bias, a draw's own go ahead of the rest, what the list lacks is kept once, the driver's results make them again,
//    and a stop cancels the rest.
// 4. The SPIR-V of the shaders: it goes once nobody needs it, and pipelines, a pipeline with another fragment module and a
//    feature's variant are made of what the source makes again. Without a source it stays. Threads that take it while it
//    goes always have all of it. A source that fails is no refusal of the driver's.
// 5. The workers' turns (Turn): their order, what is made for the driver's store alone and taken by a draw after all,
//    other work and its end, and how many workers a match leaves to it.
//
// With worker threads (--threads), part 1 asks for every pipeline first, then waits for the workers.
//
// Usage: test_pipelines [--set <file.bfps>] [--rounds N] [--seed N] [--threads N] [--device N]. Exit code 0 when
// every check passed.
#include "other_card.h"
#include "../src/pipelines.h"
#include "../src/targets.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <random>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#ifdef _WIN32
#include <windows.h>
#endif

using namespace bf::render;
using namespace bf::render::draw;
using backend::Allocator;
using backend::Buffer;
using backend::CommandPool;
using backend::Device;

namespace {

int g_failures = 0;
uint64_t g_checks = 0;

void expect(bool ok, const char* what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    if (g_failures <= 40) std::printf("FAIL %s\n", what);
  }
}

std::mt19937 g_rng;
uint32_t rnd(uint32_t n) { return n ? uint32_t(g_rng() % n) : 0; }

uint32_t size_word(uint32_t width, uint32_t height) { return (width - 1) << 18 | (height - 1) << 3; }
GuestSurface surface(uint32_t object, bool depth, uint32_t base, uint32_t format, uint32_t width, uint32_t height) {
  return read_surface(object, depth, width, base | format << 16, size_word(width, height));
}

// A random fixed state with valid Vulkan values. `colors`: the color slots drawn (bit i), `depth`: a depth target.
FixedState random_state(uint32_t colors, bool depth, const backend::Features& features, bool for_draws) {
  FixedState s;
  std::memset(&s, 0, sizeof(s));
  uint32_t last = 0;
  for (uint32_t i = 0; i < 4; ++i) {
    if (colors & (1u << i)) last = i + 1;
  }
  s.color_targets = uint8_t(last);
  s.depth_target = depth;
  s.cull_mode = uint8_t(rnd(for_draws ? 4 : 3));
  s.front_face = uint8_t(rnd(2));
  s.polygon_mode = !for_draws && features.fill_mode_non_solid && !rnd(4) ? VK_POLYGON_MODE_LINE : VK_POLYGON_MODE_FILL;
  s.depth_clamp = !for_draws && features.depth_clamp && rnd(2);
  if (depth) {
    s.depth_test = uint8_t(rnd(4) != 0);
    s.depth_write = uint8_t(rnd(2));
    s.depth_compare = uint8_t(rnd(8));
    s.stencil_test = uint8_t(rnd(2));
    for (StencilFace* f : {&s.front, &s.back}) {
      f->fail = uint8_t(rnd(8));
      f->pass = uint8_t(rnd(8));
      f->depth_fail = uint8_t(rnd(8));
      f->compare = uint8_t(rnd(8));
    }
    s.stencil_compare_mask = uint8_t(rnd(256));
    s.stencil_write_mask = uint8_t(rnd(256));
    if (!for_draws) {
      s.depth_bias_constant = rnd(3) ? 0 : int32_t(rnd(2001)) - 1000;
      s.depth_bias_slope = rnd(3) ? 0.0f : float(int32_t(rnd(65)) - 32) * 0.25f;
    }
  } else {
    s.depth_compare = VK_COMPARE_OP_ALWAYS;
  }
  for (uint32_t i = 0; i < last; ++i) {
    BlendTarget& t = s.targets[i];
    if (!(colors & (1u << i))) continue;
    t.enable = uint8_t(rnd(3) != 0);
    t.src = uint8_t(rnd(15));  // ZERO to SRC_ALPHA_SATURATE; the dual source factors need a feature
    t.dst = uint8_t(rnd(15));
    t.op = uint8_t(rnd(5));
    t.src_alpha = uint8_t(rnd(15));
    t.dst_alpha = uint8_t(rnd(15));
    t.op_alpha = uint8_t(rnd(5));
    t.write_mask = uint8_t(rnd(16));
  }
  return s;
}

// ---------------------------------------------------------------------------------------------------------------
// Part 1: the game's shaders.

// Who makes the pipeline layouts: NVIDIA's driver lets that call wait while it writes to the disk, so with workers the
// thread that asks for a pipeline makes none.
PFN_vkCreatePipelineLayout g_make_layout = nullptr;
std::thread::id g_asker;
std::atomic<uint32_t> g_layouts_here{0}, g_layouts_elsewhere{0};
VKAPI_ATTR VkResult VKAPI_CALL counted_layout(VkDevice device, const VkPipelineLayoutCreateInfo* info,
                                              const VkAllocationCallbacks* callbacks, VkPipelineLayout* out) {
  ++(std::this_thread::get_id() == g_asker ? g_layouts_here : g_layouts_elsewhere);
  return g_make_layout(device, info, callbacks, out);
}

void test_game_shaders(Device& device, Targets& targets, Pipelines& pipelines, const bf_shaders::PreparedSet& set,
                       uint32_t threads) {
  g_make_layout = std::exchange(device.fn.vkCreatePipelineLayout, counted_layout);
  g_asker = std::this_thread::get_id();
  const auto start = std::chrono::steady_clock::now();
  std::vector<const Pipelines::Shader*> vertex, pixel;
  for (const auto& [key, bytes] : set.records()) {
    std::string error;
    const Pipelines::Shader* s = pipelines.shader(key, bytes.data(), bytes.size(), &error);
    expect(s != nullptr, "a shader module of the set");
    if (!s) {
      std::printf("   %016llX: %s\n", (unsigned long long)key.hash, error.c_str());
      continue;
    }
    expect(pipelines.shader(key, bytes.data(), bytes.size()) == s, "a shader is made once");
    (s->info.stage == ShaderStage::kVertex ? vertex : pixel).push_back(s);
  }
  // By the interpolator mask in the low 16 bits of the modification (the SDK's Modification), so a pair is one the
  // game could draw.
  std::multimap<uint32_t, const Pipelines::Shader*> by_mask;
  for (const Pipelines::Shader* v : vertex) by_mask.emplace(uint32_t(v->key.modification & 0xFFFF), v);

  // Targets of each format: the slots get different EDRAM bases.
  const uint32_t color_formats[] = {0, 1, 2, 3, 4, 5, 6, 7, 10, 12, 14, 15};
  uint32_t made = 0, unpaired = 0, depth_only = 0, layouts_checked = 0;
  struct Asked {
    FixedState state;
    VkFormat formats[5];
    VkPrimitiveTopology topology;
    const Pipelines::Shader* v;
    const Pipelines::Shader* p;
    VkRenderPass pass;
  };
  std::vector<Asked> asked;
  auto make = [&](const Pipelines::Shader& v, const Pipelines::Shader* p, uint32_t colors, bool depth) {
    Target* slots[4] = {};
    for (uint32_t i = 0; i < 4; ++i) {
      if (!(colors & (1u << i))) continue;
      const uint32_t format = color_formats[rnd(12)];
      slots[i] = targets.get(surface(0x1000 + i, false, 100 * i + format, format, 16, 16));
    }
    Target* z = depth ? targets.get(surface(0x2000, true, 1000 + rnd(2), rnd(2), 16, 16)) : nullptr;
    Asked a;
    for (uint32_t i = 0; i < 4; ++i) a.formats[i] = slots[i] ? slots[i]->format : VK_FORMAT_UNDEFINED;
    a.formats[4] = z ? z->format : VK_FORMAT_UNDEFINED;
    a.pass = targets.pass(slots, z).pass;
    expect(a.pass != VK_NULL_HANDLE, "a render pass");
    a.state = random_state(colors, depth, device.features, false);
    static const VkPrimitiveTopology kTopologies[] = {
        VK_PRIMITIVE_TOPOLOGY_POINT_LIST, VK_PRIMITIVE_TOPOLOGY_LINE_LIST, VK_PRIMITIVE_TOPOLOGY_LINE_STRIP,
        VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP};
    a.topology = kTopologies[rnd(5)];
    a.v = &v;
    a.p = p;
    // The first call starts it: with workers it is not there yet.
    Pipelines::Refusal refusal = Pipelines::Refusal::kNone;
    const Pipelines::Pipeline* first = pipelines.get(a.state, a.formats, a.topology, v, p, a.pass, &refusal);
    expect(threads ? !first && refusal == Pipelines::Refusal::kCompiling : first != nullptr,
           "a new pipeline is made now without workers, later with them");
    asked.push_back(a);
  };
  for (const Pipelines::Shader* p : pixel) {
    const uint32_t mask = uint32_t(p->key.modification & 0xFFFF);
    const Pipelines::Shader* v = nullptr;
    auto [first, last] = by_mask.equal_range(mask);
    for (auto it = first; it != last && !v; ++it) {
      if ((it->second->info.outputs & p->info.inputs) == p->info.inputs) v = it->second;
    }
    if (!v) {
      for (const Pipelines::Shader* any : vertex) {
        if ((any->info.outputs & p->info.inputs) == p->info.inputs) {
          v = any;
          break;
        }
      }
    }
    if (!v) {
      ++unpaired;
      continue;
    }
    const uint32_t colors = p->info.outputs & 0xF;
    make(*v, p, colors, !colors || rnd(2));
  }
  for (const Pipelines::Shader* v : vertex) {
    make(*v, nullptr, 0, true);
    ++depth_only;
  }
  pipelines.wait_idle();
  const double seconds =
      std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
  for (const Asked& a : asked) {
    Pipelines::Refusal refusal = Pipelines::Refusal::kNone;
    const Pipelines::Pipeline* pipeline = pipelines.get(a.state, a.formats, a.topology, *a.v, a.p, a.pass, &refusal);
    expect(pipeline && pipeline->pipeline && refusal == Pipelines::Refusal::kNone, "a pipeline of the game's shaders");
    if (!pipeline) {
      std::printf("   refused %d: vertex %016llX, pixel %016llX\n", int(refusal), (unsigned long long)a.v->key.hash,
                  (unsigned long long)(a.p ? a.p->key.hash : 0));
      continue;
    }
    ++made;
    expect(pipelines.get(a.state, a.formats, a.topology, *a.v, a.p, a.pass) == pipeline, "the cache gives it again");
    expect(pipeline->restart == (a.topology == VK_PRIMITIVE_TOPOLOGY_LINE_STRIP ||
                                 a.topology == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP),
           "restart on for strips only");
    const Pipelines::Layout& l = *pipeline->layout;
    expect(l.textures_vertex == a.v->info.textures.size() && l.samplers_vertex == a.v->info.samplers.size() &&
               l.textures_pixel == (a.p ? a.p->info.textures.size() : 0) &&
               l.samplers_pixel == (a.p ? a.p->info.samplers.size() : 0),
           "the layout holds the shaders' textures and samplers");
    ++layouts_checked;
  }
  std::printf("game shaders: %zu vertex and %zu pixel modules, %u pipelines made (%u with no pixel shader), %u pixel "
              "shaders with no vertex shader for their inputs, %zu pipeline layouts, %u worker threads, %.1f s (%.1f s "
              "creating pipelines, all threads)\n",
              vertex.size(), pixel.size(), made, depth_only, unpaired, pipelines.layout_count(), threads, seconds,
              double(pipelines.create_ns()) * 1e-9);
  expect(layouts_checked == made, "every layout checked");
  device.fn.vkCreatePipelineLayout = g_make_layout;
  expect((threads ? g_layouts_here : g_layouts_elsewhere) == 0, "a worker makes the layout, never the one who asks");
  expect(g_layouts_here + g_layouts_elsewhere == pipelines.layout_count(), "each layout is made once");

  // N14 (task T-0245): stop at the quit cancels the compiles still queued, lets the one running finish and ends the
  // workers. The same pipelines asked again of new Pipelines with one worker, then stopped at once.
  if (threads && !asked.empty()) {
    Pipelines quit;
    std::string error;
    expect(quit.create(device, &error, 1), "pipelines with one worker");
    auto again = [&](const Pipelines::Shader* s) -> const Pipelines::Shader* {
      if (!s) return nullptr;
      const std::vector<uint8_t>& bytes = set.records().at(s->key);
      return quit.shader(s->key, bytes.data(), bytes.size());
    };
    std::vector<const Pipelines::Pipeline*> queued;
    for (const Asked& a : asked) {
      const Pipelines::Shader* v = again(a.v);
      const Pipelines::Shader* p = again(a.p);
      expect(v && (p || !a.p), "the shaders again");
      if (!v || (a.p && !p)) continue;
      quit.get(a.state, a.formats, a.topology, *v, p, a.pass);
    }
    quit.stop();
    uint32_t ready = 0, cancelled = 0, other = 0;
    for (const Asked& a : asked) {
      Pipelines::Refusal refusal = Pipelines::Refusal::kNone;
      const Pipelines::Pipeline* pipeline = quit.get(a.state, a.formats, a.topology, *again(a.v), again(a.p), a.pass,
                                                     &refusal);
      if (pipeline) ++ready;
      else if (refusal == Pipelines::Refusal::kCreate) ++cancelled;
      else ++other;
    }
    expect(quit.threads() == 0, "stop ends the workers");
    expect(other == 0, "after stop no pipeline waits for a worker");
    expect(quit.cancelled() == cancelled && cancelled > 0, "stop cancels the queued compiles, and only those");
    std::printf("stop: %u of %zu pipelines made before it, %u cancelled\n", ready, asked.size(), cancelled);
    quit.destroy();
  }
}

// ---------------------------------------------------------------------------------------------------------------
// Part 2: the fixed state on the GPU.

std::vector<uint32_t> assemble(std::initializer_list<std::pair<uint32_t, std::vector<uint32_t>>> ops, uint32_t bound) {
  std::vector<uint32_t> w = {0x07230203, 0x00010000, 0, bound, 0};
  for (const auto& [code, args] : ops) {
    w.push_back(uint32_t(args.size() + 1) << 16 | code);
    w.insert(w.end(), args.begin(), args.end());
  }
  return w;
}

// The vertex shader: eight floats of guest memory a vertex, at gl_VertexIndex * 8: the position, then a color passed
// to location 0. Guest memory is a read only BufferBlock at set 0, binding 0, as the translator binds it.
std::vector<uint32_t> vertex_shader() {
  std::vector<std::pair<uint32_t, std::vector<uint32_t>>> ops = {
      {17, {1}},                                      // OpCapability Shader
      {14, {0, 1}},                                   // OpMemoryModel Logical GLSL450
      {15, {0, 30, 0x6E69616D, 0, 12, 14, 16}},       // OpEntryPoint Vertex %30 "main" %12 %14 %16
      {71, {12, 11, 42}},                             // %12 BuiltIn VertexIndex
      {71, {14, 11, 0}},                              // %14 BuiltIn Position
      {71, {16, 30, 0}},                              // %16 Location 0
      {71, {7, 6, 4}},                                // %7 ArrayStride 4
      {72, {8, 0, 35, 0}},                            // %8 member 0 Offset 0
      {72, {8, 0, 24}},                               // %8 member 0 NonWritable
      {71, {8, 3}},                                   // %8 BufferBlock
      {71, {10, 34, 0}},                              // %10 DescriptorSet 0
      {71, {10, 33, 0}},                              // %10 Binding 0
      {19, {1}},                                      // %1 void
      {33, {2, 1}},                                   // %2 function void
      {21, {4, 32, 1}},                               // %4 int
      {22, {5, 32}},                                  // %5 float
      {23, {6, 5, 4}},                                // %6 vec4
      {29, {7, 5}},                                   // %7 float[]
      {30, {8, 7}},                                   // %8 struct { float[] }
      {32, {9, 2, 8}},                                // %9 pointer Uniform %8
      {59, {9, 10, 2}},                               // %10 variable Uniform
      {32, {11, 1, 4}},                               // %11 pointer Input int
      {59, {11, 12, 1}},                              // %12 VertexIndex
      {32, {13, 3, 6}},                               // %13 pointer Output vec4
      {59, {13, 14, 3}},                              // %14 Position
      {59, {13, 16, 3}},                              // %16 the color
      {32, {17, 2, 5}},                               // %17 pointer Uniform float
      {43, {4, 18, 0}},                               // %18 int 0
      {43, {4, 19, 8}},                               // %19 int 8
  };
  for (uint32_t k = 0; k < 8; ++k) ops.push_back({43, {4, 20 + k, k}});  // %20 to %27: int k
  ops.push_back({54, {1, 30, 0, 2}});   // %30 function main
  ops.push_back({248, {31}});           // label
  ops.push_back({61, {4, 32, 12}});     // %32 = VertexIndex
  ops.push_back({132, {4, 33, 32, 19}});  // %33 = %32 * 8 (OpIMul)
  for (uint32_t k = 0; k < 8; ++k) {
    ops.push_back({128, {4, 40 + k, 33, 20 + k}});       // %40+k = %33 + k (OpIAdd)
    ops.push_back({65, {17, 50 + k, 10, 18, 40 + k}});   // %50+k = &data[%40+k]
    ops.push_back({61, {5, 60 + k, 50 + k}});            // %60+k = load
  }
  ops.push_back({80, {6, 70, 60, 61, 62, 63}});  // %70 = vec4 position
  ops.push_back({80, {6, 71, 64, 65, 66, 67}});  // %71 = vec4 color
  ops.push_back({62, {14, 70}});
  ops.push_back({62, {16, 71}});
  ops.push_back({253, {}});  // return
  ops.push_back({56, {}});   // function end
  std::vector<uint32_t> w = {0x07230203, 0x00010000, 0, 80, 0};
  for (const auto& [code, args] : ops) {
    w.push_back(uint32_t(args.size() + 1) << 16 | code);
    w.insert(w.end(), args.begin(), args.end());
  }
  return w;
}

// The pixel shader: the flat color of location 0 to the four color outputs.
std::vector<uint32_t> pixel_shader() {
  return assemble({{17, {1}},                                     // OpCapability Shader
                   {14, {0, 1}},                                  // OpMemoryModel Logical GLSL450
                   {15, {4, 20, 0x6E69616D, 0, 10, 11, 12, 13, 14}},  // OpEntryPoint Fragment %20 "main" ...
                   {16, {20, 7}},                                 // OpExecutionMode OriginUpperLeft
                   {71, {10, 30, 0}},                             // %10 Location 0
                   {71, {10, 14}},                                // %10 Flat
                   {71, {11, 30, 0}},                             // outputs at locations 0 to 3
                   {71, {12, 30, 1}},
                   {71, {13, 30, 2}},
                   {71, {14, 30, 3}},
                   {19, {1}},                                     // %1 void
                   {33, {2, 1}},                                  // %2 function void
                   {22, {3, 32}},                                 // %3 float
                   {23, {4, 3, 4}},                               // %4 vec4
                   {32, {5, 1, 4}},                               // %5 pointer Input vec4
                   {32, {6, 3, 4}},                               // %6 pointer Output vec4
                   {59, {5, 10, 1}},                              // %10 input
                   {59, {6, 11, 3}},
                   {59, {6, 12, 3}},
                   {59, {6, 13, 3}},
                   {59, {6, 14, 3}},
                   {54, {1, 20, 0, 2}},                           // %20 function main
                   {248, {21}},
                   {61, {4, 22, 10}},                             // %22 = load input
                   {62, {11, 22}},
                   {62, {12, 22}},
                   {62, {13, 22}},
                   {62, {14, 22}},
                   {253, {}},
                   {56, {}}},
                  30);
}

// What a texel holds in the model.
struct Texel {
  float color[4][4];
  float depth;
  uint8_t stencil;
};

// The random draw of a round.
struct Draw {
  FixedState state;
  float color[4];
  float z;
  bool clockwise;  // the order of the vertices: true for a negative area in framebuffer coordinates
  uint8_t reference;
  float constants[4];
  VkRect2D scissor;
  // The depth of its pixels: a triangle of one depth with a bias. Vulkan's rule for a floating point depth buffer: the
  // constant counts units of the last bit of the triangle's largest depth, and the slope factor has no slope here.
  float depth() const {
    return state.depth_bias_constant ? z + std::ldexp(float(state.depth_bias_constant), std::ilogb(z) - 23) : z;
  }
};

bool compare(uint32_t op, float a, float b) {  // VkCompareOp: a is the new value, b the stored one
  switch (op) {
    case 0: return false;
    case 1: return a < b;
    case 2: return a == b;
    case 3: return a <= b;
    case 4: return a > b;
    case 5: return a != b;
    case 6: return a >= b;
    default: return true;
  }
}

uint8_t stencil_op(uint32_t op, uint8_t s, uint8_t reference) {
  switch (op) {
    case 0: return s;
    case 1: return 0;
    case 2: return reference;
    case 3: return s == 255 ? 255 : uint8_t(s + 1);
    case 4: return s == 0 ? 0 : uint8_t(s - 1);
    case 5: return uint8_t(~s);
    case 6: return uint8_t(s + 1);
    default: return uint8_t(s - 1);
  }
}

// VkBlendFactor for one component k (3 is alpha).
float factor(uint32_t f, const float src[4], const float dst[4], const float constants[4], int k) {
  switch (f) {
    case 0: return 0.0f;
    case 1: return 1.0f;
    case 2: return src[k];
    case 3: return 1.0f - src[k];
    case 4: return dst[k];
    case 5: return 1.0f - dst[k];
    case 6: return src[3];
    case 7: return 1.0f - src[3];
    case 8: return dst[3];
    case 9: return 1.0f - dst[3];
    case 10: return constants[k];
    case 11: return 1.0f - constants[k];
    case 12: return constants[3];
    case 13: return 1.0f - constants[3];
    default: return k == 3 ? 1.0f : std::min(src[3], 1.0f - dst[3]);  // SRC_ALPHA_SATURATE
  }
}

float blend_op(uint32_t op, float s, float sf, float d, float df) {
  switch (op) {
    case 0: return s * sf + d * df;
    case 1: return s * sf - d * df;
    case 2: return d * df - s * sf;
    case 3: return std::min(s, d);
    default: return std::max(s, d);
  }
}

void model_draw(const Draw& d, const uint32_t components[4], bool has_depth, uint32_t width, uint32_t height,
                std::vector<Texel>& texels) {
  const FixedState& s = d.state;
  const float z = d.depth();
  // The triangle's area in framebuffer coordinates is negative for the clockwise order (see draw_triangle).
  const bool ccw = !d.clockwise;
  const bool front = ccw == (s.front_face == VK_FRONT_FACE_COUNTER_CLOCKWISE);
  if ((s.cull_mode & VK_CULL_MODE_FRONT_BIT) && front) return;
  if ((s.cull_mode & VK_CULL_MODE_BACK_BIT) && !front) return;
  const StencilFace& face = front ? s.front : s.back;
  for (uint32_t y = 0; y < height; ++y) {
    for (uint32_t x = 0; x < width; ++x) {
      if (int32_t(x) < d.scissor.offset.x || x >= d.scissor.offset.x + d.scissor.extent.width ||
          int32_t(y) < d.scissor.offset.y || y >= d.scissor.offset.y + d.scissor.extent.height) {
        continue;
      }
      Texel& t = texels[size_t(y) * width + x];
      if (has_depth) {
        auto write_stencil = [&](uint32_t op) {
          const uint8_t value = stencil_op(op, t.stencil, d.reference);
          t.stencil = uint8_t((t.stencil & ~s.stencil_write_mask) | (value & s.stencil_write_mask));
        };
        if (s.stencil_test &&
            !compare(face.compare, float(d.reference & s.stencil_compare_mask),
                     float(t.stencil & s.stencil_compare_mask))) {
          write_stencil(face.fail);
          continue;
        }
        if (s.depth_test && !compare(s.depth_compare, z, t.depth)) {
          if (s.stencil_test) write_stencil(face.depth_fail);
          continue;
        }
        if (s.stencil_test) write_stencil(face.pass);
        if (s.depth_test && s.depth_write) t.depth = z;
      }
      for (uint32_t i = 0; i < s.color_targets; ++i) {
        if (!components[i]) continue;
        const BlendTarget& b = s.targets[i];
        float dst[4] = {0.0f, 0.0f, 0.0f, 1.0f};
        for (uint32_t k = 0; k < components[i]; ++k) dst[k] = t.color[i][k];
        float out[4];
        for (int k = 0; k < 4; ++k) {
          if (!b.enable) {
            out[k] = d.color[k];
            continue;
          }
          const bool alpha = k == 3;
          const uint32_t sf = alpha ? b.src_alpha : b.src, df = alpha ? b.dst_alpha : b.dst;
          out[k] = blend_op(alpha ? b.op_alpha : b.op, d.color[k], factor(sf, d.color, dst, d.constants, k), dst[k],
                            factor(df, d.color, dst, d.constants, k));
        }
        for (uint32_t k = 0; k < components[i]; ++k) {
          if (b.write_mask & (1u << k)) t.color[i][k] = out[k];
        }
      }
    }
  }
}

float coarse() { return float(rnd(5)) * 0.25f; }

float from_half(uint16_t h) {
  const uint32_t sign = h >> 15, exponent = (h >> 10) & 0x1F, mantissa = h & 0x3FF;
  float v;
  if (!exponent) {
    v = std::ldexp(float(mantissa), -24);
  } else if (exponent == 31) {
    v = mantissa ? NAN : INFINITY;
  } else {
    v = std::ldexp(float(mantissa | 0x400), int(exponent) - 25);
  }
  return sign ? -v : v;
}

void test_fixed_state(Device& device, Allocator& allocator, Targets& targets, Pipelines& pipelines, uint32_t rounds) {
  const auto& fn = device.fn;
  const std::vector<uint32_t> vs_words = vertex_shader(), ps_words = pixel_shader();
  const Pipelines::Shader* vs = pipelines.shader({0, 0x7E57000000000001ull, 0},
                                                 reinterpret_cast<const uint8_t*>(vs_words.data()), vs_words.size() * 4);
  const Pipelines::Shader* ps = pipelines.shader({1, 0x7E57000000000002ull, 0},
                                                 reinterpret_cast<const uint8_t*>(ps_words.data()), ps_words.size() * 4);
  expect(vs && ps, "the test's shaders");
  if (!vs || !ps) return;
  expect(vs->info.shared_memory && !vs->info.shared_memory_writable && vs->info.outputs == 1, "the test vertex shader");
  expect(ps->info.inputs == 1 && ps->info.outputs == 0xF, "the test pixel shader");

  // Vertex data: 3 vertices a draw, up to 8 draws a round.
  Buffer data;
  const VkDeviceSize data_bytes = 8 * 3 * 8 * sizeof(float);
  expect(allocator.make_buffer(data_bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, backend::MemoryUse::kUpload, data),
         "vertex data buffer");
  VkDescriptorPoolSize pool_size{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1};
  VkDescriptorPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
  pool_info.maxSets = 1;
  pool_info.poolSizeCount = 1;
  pool_info.pPoolSizes = &pool_size;
  VkDescriptorPool descriptor_pool = VK_NULL_HANDLE;
  expect(fn.vkCreateDescriptorPool(device.handle, &pool_info, nullptr, &descriptor_pool) == VK_SUCCESS,
         "descriptor pool");
  VkDescriptorSetLayout set_layout = pipelines.shared_memory_layout();
  VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
  alloc.descriptorPool = descriptor_pool;
  alloc.descriptorSetCount = 1;
  alloc.pSetLayouts = &set_layout;
  VkDescriptorSet descriptor = VK_NULL_HANDLE;
  expect(fn.vkAllocateDescriptorSets(device.handle, &alloc, &descriptor) == VK_SUCCESS, "descriptor set");
  VkDescriptorBufferInfo buffer_info{data.handle, 0, VK_WHOLE_SIZE};
  VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
  write.dstSet = descriptor;
  write.descriptorCount = 1;
  write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
  write.pBufferInfo = &buffer_info;
  fn.vkUpdateDescriptorSets(device.handle, 1, &write, 0, nullptr);

  CommandPool pool;
  expect(pool.create(device, device.graphics), "command pool");
  const uint32_t width = 13, height = 9;
  // The color formats with exact results here (guest formats 7, 15, 14) and their components.
  const uint32_t guest_formats[3] = {7, 15, 14};
  const uint32_t format_components[3] = {4, 2, 1};
  uint64_t draws = 0, culled = 0, blended = 0, stencil_draws = 0, compared = 0, biased = 0;
  const size_t pipelines_before = pipelines.pipeline_count();
  for (uint32_t round = 0; round < rounds; ++round) {
    // The targets of the round.
    uint32_t colors = rnd(16);
    bool has_depth = rnd(3) != 0;
    if (!colors && !has_depth) colors = 1;
    Target* slots[4] = {};
    uint32_t components[4] = {};
    for (uint32_t i = 0; i < 4; ++i) {
      if (!(colors & (1u << i))) continue;
      const uint32_t f = rnd(3);
      slots[i] = targets.get(surface(0x100 + i, false, 64 * i + guest_formats[f], guest_formats[f], width, height));
      components[i] = format_components[f];
    }
    Target* depth = has_depth ? targets.get(surface(0x200, true, 900, rnd(2), width, height)) : nullptr;
    VkFormat formats[5];
    for (uint32_t i = 0; i < 4; ++i) formats[i] = slots[i] ? slots[i]->format : VK_FORMAT_UNDEFINED;
    formats[4] = depth ? depth->format : VK_FORMAT_UNDEFINED;
    const bool depth_exact = depth && depth->format == VK_FORMAT_D32_SFLOAT_S8_UINT;

    // A reset of every texel (one draw over all, three in random scissors), then two random draws.
    std::vector<Draw> list;
    for (int r = 0; r < 4; ++r) {
      Draw d{};
      std::memset(&d.state, 0, sizeof(d.state));
      FixedState& s = d.state;
      uint32_t last = 0;
      for (uint32_t i = 0; i < 4; ++i) {
        if (colors & (1u << i)) {
          last = i + 1;
          s.targets[i].write_mask = 0xF;
        }
      }
      s.color_targets = uint8_t(last);
      s.depth_target = has_depth;
      s.polygon_mode = VK_POLYGON_MODE_FILL;
      s.depth_compare = VK_COMPARE_OP_ALWAYS;
      if (has_depth) {
        s.depth_test = s.depth_write = s.stencil_test = 1;
        s.front = s.back = {VK_STENCIL_OP_KEEP, VK_STENCIL_OP_REPLACE, VK_STENCIL_OP_KEEP, VK_COMPARE_OP_ALWAYS};
        s.stencil_compare_mask = s.stencil_write_mask = 0xFF;
      }
      for (float& c : d.color) c = coarse();
      d.z = float(rnd(9)) * 0.125f;
      d.clockwise = rnd(2);
      d.reference = uint8_t(rnd(256));
      if (!r) {
        d.scissor = {{0, 0}, {width, height}};
      } else {
        const uint32_t x = rnd(width), y = rnd(height);
        d.scissor = {{int32_t(x), int32_t(y)}, {1 + rnd(width - x), 1 + rnd(height - y)}};
      }
      list.push_back(d);
    }
    for (int r = 0; r < 2; ++r) {
      Draw d{};
      d.state = random_state(colors, has_depth, device.features, true);
      for (float& c : d.color) c = coarse();
      for (float& c : d.constants) c = coarse();
      d.z = float(rnd(9)) * 0.125f;
      if (depth_exact && d.z > 0.0f && d.z < 1.0f && rnd(2)) {
        d.state.depth_bias_constant = int32_t(rnd(2001)) - 1000;
        d.state.depth_bias_slope = float(int32_t(rnd(65)) - 32) * 0.25f;
        ++biased;
      }
      d.clockwise = rnd(2);
      d.reference = uint8_t(rnd(256));
      const uint32_t x = rnd(width), y = rnd(height);
      d.scissor = {{int32_t(x), int32_t(y)}, {1 + rnd(width - x), 1 + rnd(height - y)}};
      list.push_back(d);
    }

    // The vertices: a triangle over the whole target, (-1, -1), (3, -1), (-1, 3) in that order or the other.
    float* v = reinterpret_cast<float*>(data.data());
    for (size_t i = 0; i < list.size(); ++i) {
      const float xy[3][2] = {{-1, -1}, {3, -1}, {-1, 3}};
      for (int k = 0; k < 3; ++k) {
        const int corner = list[i].clockwise ? k : (k == 0 ? 0 : 3 - k);
        float* out = v + (i * 3 + k) * 8;
        out[0] = xy[corner][0];
        out[1] = xy[corner][1];
        out[2] = list[i].z;
        out[3] = 1.0f;
        std::memcpy(out + 4, list[i].color, sizeof(list[i].color));
      }
    }
    allocator.flush(data.memory);

    VkCommandBuffer cmd = pool.begin();
    for (Target* t : slots) {
      if (t) targets.use(cmd, *t, TargetUse::kAttachment);
    }
    if (depth) targets.use(cmd, *depth, TargetUse::kAttachment);
    const Targets::Pass pass = targets.pass(slots, depth);
    VkRenderPassBeginInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    rp.renderPass = pass.pass;
    rp.framebuffer = pass.framebuffer;
    rp.renderArea.extent = {pass.width, pass.height};
    fn.vkCmdBeginRenderPass(cmd, &rp, VK_SUBPASS_CONTENTS_INLINE);
    const VkViewport viewport{0.0f, 0.0f, float(width), float(height), 0.0f, 1.0f};
    fn.vkCmdSetViewport(cmd, 0, 1, &viewport);
    bool ok = true;
    for (size_t i = 0; i < list.size(); ++i) {
      const Draw& d = list[i];
      Pipelines::Refusal refusal;
      const Pipelines::Pipeline* p =
          pipelines.get(d.state, formats, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, *vs, ps, pass.pass, &refusal);
      if (!p && refusal == Pipelines::Refusal::kCompiling) {
        pipelines.wait_idle();
        p = pipelines.get(d.state, formats, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, *vs, ps, pass.pass, &refusal);
      }
      if (!p) {
        expect(false, "a pipeline of the test's draws");
        ok = false;
        break;
      }
      fn.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p->pipeline);
      fn.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p->layout->layout, kSetSharedMemory, 1,
                                 &descriptor, 0, nullptr);
      fn.vkCmdSetScissor(cmd, 0, 1, &d.scissor);
      fn.vkCmdSetBlendConstants(cmd, d.constants);
      fn.vkCmdSetStencilReference(cmd, VK_STENCIL_FACE_FRONT_AND_BACK, d.reference);
      const bool bias = d.state.depth_bias_constant || d.state.depth_bias_slope != 0.0f;
      expect(p->depth_bias == bias, "a pipeline takes a depth bias when the draw has one");
      if (bias) fn.vkCmdSetDepthBias(cmd, float(d.state.depth_bias_constant), 0.0f, d.state.depth_bias_slope);
      fn.vkCmdDraw(cmd, 3, 1, uint32_t(i * 3), 0);
    }
    fn.vkCmdEndRenderPass(cmd);

    // Read back.
    Buffer back[6];
    Target* sources[6] = {slots[0], slots[1], slots[2], slots[3], depth, depth};
    for (uint32_t i = 0; i < 6; ++i) {
      if (!sources[i]) continue;
      if (i != 5) targets.use(cmd, *sources[i], TargetUse::kTransferSource);
      expect(allocator.make_buffer(VkDeviceSize(width) * height * 16, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                   backend::MemoryUse::kReadback, back[i]),
             "readback buffer");
      VkBufferImageCopy region{};
      region.imageSubresource = {i < 4 ? VkImageAspectFlags(VK_IMAGE_ASPECT_COLOR_BIT)
                                 : i == 4 ? VkImageAspectFlags(VK_IMAGE_ASPECT_DEPTH_BIT)
                                          : VkImageAspectFlags(VK_IMAGE_ASPECT_STENCIL_BIT),
                                 0, 0, 1};
      region.imageExtent = {width, height, 1};
      fn.vkCmdCopyImageToBuffer(cmd, sources[i]->image.handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, back[i].handle,
                                1, &region);
    }
    VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0, nullptr,
                            0, nullptr);
    const uint64_t point = pool.submit(cmd);
    expect(point && device.graphics.wait(point), "submit and wait");

    if (ok) {
      // The model, from the first reset (which writes every texel).
      std::vector<Texel> texels(size_t(width) * height);
      for (const Draw& d : list) {
        model_draw(d, components, has_depth, width, height, texels);
        const FixedState& s = d.state;
        ++draws;
        culled += s.cull_mode != 0;
        stencil_draws += s.stencil_test;
        for (uint32_t i = 0; i < s.color_targets; ++i) blended += s.targets[i].enable;
      }
      for (uint32_t i = 0; i < 6; ++i) {
        if (back[i].handle) allocator.invalidate(back[i].memory);
      }
      uint32_t bad = 0;
      for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
          const Texel& t = texels[size_t(y) * width + x];
          const size_t n = size_t(y) * width + x;
          for (uint32_t i = 0; i < 4; ++i) {
            if (!slots[i]) continue;
            for (uint32_t k = 0; k < components[i]; ++k) {
              float got;
              if (components[i] == 4) {
                uint16_t h;
                std::memcpy(&h, back[i].data() + n * 8 + k * 2, 2);
                got = from_half(h);
              } else {
                std::memcpy(&got, back[i].data() + n * 4 * components[i] + k * 4, 4);
              }
              bad += !(got == t.color[i][k]);
              if (!(got == t.color[i][k]) && g_failures + bad <= 12) {
                std::printf("   round %u texel %u,%u slot %u component %u: %g, the model %g\n", round, x, y, i, k,
                            double(got), double(t.color[i][k]));
              }
              ++compared;
            }
          }
          if (has_depth) {
            if (depth_exact) {
              float got;
              std::memcpy(&got, back[4].data() + n * 4, 4);
              bad += !(got == t.depth);
              ++compared;
            }
            const uint8_t got = back[5].data()[n];
            bad += got != t.stencil;
            if (got != t.stencil && g_failures + bad <= 12) {
              std::printf("   round %u texel %u,%u stencil: %u, the model %u\n", round, x, y, got, t.stencil);
            }
            ++compared;
          }
        }
      }
      char what[64];
      std::snprintf(what, sizeof(what), "round %u: the targets hold the model's values", round);
      expect(!bad, what);
    }
    for (Buffer& b : back) {
      if (b.handle) allocator.destroy(b);
    }
  }
  std::printf("fixed state: %u rounds, %llu draws (%llu with culling, %llu with stencil, %llu with a depth bias, %llu "
              "blended targets), %zu pipelines, %llu values compared\n",
              rounds, (unsigned long long)draws, (unsigned long long)culled, (unsigned long long)stencil_draws,
              (unsigned long long)biased, (unsigned long long)blended, pipelines.pipeline_count() - pipelines_before,
              (unsigned long long)compared);
  pool.destroy();
  fn.vkDestroyDescriptorPool(device.handle, descriptor_pool, nullptr);
  allocator.destroy(data);
}

// ---------------------------------------------------------------------------------------------------------------
// Part 3: the pipelines of a list, made before a draw asks for them, and the driver's results kept for the next start.

void test_prepared(Device& device, Targets& targets, uint32_t threads) {
  const std::vector<uint32_t> vs_words = vertex_shader(), ps_words = pixel_shader();
  const bf_shaders::TranslationKey vs_key{0, 0x7E57000000000001ull, 0}, ps_key{1, 0x7E57000000000002ull, 0};
  auto shaders = [&](Pipelines& pipelines, const Pipelines::Shader*& vs, const Pipelines::Shader*& ps) {
    bool known = true;
    expect(!pipelines.find_shader(vs_key, &known) && !known, "a shader nobody asked for is not known");
    vs = pipelines.shader(vs_key, reinterpret_cast<const uint8_t*>(vs_words.data()), vs_words.size() * 4);
    ps = pipelines.shader(ps_key, reinterpret_cast<const uint8_t*>(ps_words.data()), ps_words.size() * 4);
    expect(vs && ps && pipelines.find_shader(vs_key, &known) == vs && known, "the shaders, found again by their keys");
    return vs && ps;
  };
  auto biased = [](const FixedState& s) { return s.depth_bias_constant || s.depth_bias_slope != 0.0f; };

  // Different pipelines: the values of a depth bias are no part of one, whether there is one is.
  struct Wanted {
    FixedState state;
    VkFormat formats[5];
    VkRenderPass pass;
  };
  constexpr uint32_t kCount = 160;
  const uint32_t guest_formats[3] = {7, 15, 14};
  std::vector<Wanted> list;
  std::set<std::string> seen;
  while (list.size() < kCount) {
    uint32_t colors = rnd(16);
    const bool has_depth = rnd(3) != 0;
    if (!colors && !has_depth) colors = 1;
    Target* slots[4] = {};
    for (uint32_t i = 0; i < 4; ++i) {
      if (!(colors & (1u << i))) continue;
      const uint32_t f = guest_formats[rnd(3)];
      slots[i] = targets.get(surface(0x100 + i, false, 64 * i + f, f, 13, 9));
    }
    Target* depth = has_depth ? targets.get(surface(0x200, true, 900, rnd(2), 13, 9)) : nullptr;
    Wanted w;
    for (uint32_t i = 0; i < 4; ++i) w.formats[i] = slots[i] ? slots[i]->format : VK_FORMAT_UNDEFINED;
    w.formats[4] = depth ? depth->format : VK_FORMAT_UNDEFINED;
    w.pass = targets.render_pass(w.formats);
    expect(w.pass && w.pass == targets.pass(slots, depth).pass, "the render pass by its formats is the targets'");
    w.state = random_state(colors, has_depth, device.features, true);
    if (has_depth && rnd(3) == 0) w.state.depth_bias_constant = 1 + int32_t(rnd(100));
    if (has_depth && rnd(3) == 0) w.state.depth_bias_slope = 0.25f * float(1 + rnd(8));
    FixedState plain = w.state;
    plain.depth_bias_constant = biased(w.state);
    plain.depth_bias_slope = 0.0f;
    std::string key(reinterpret_cast<const char*>(&plain), sizeof(plain));
    key.append(reinterpret_cast<const char*>(w.formats), sizeof(w.formats));
    if (seen.insert(key).second) list.push_back(w);
  }

  std::string error;
  std::vector<uint8_t> cache;
  constexpr VkPrimitiveTopology kList = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  double first_ms = 0;
  {
    Pipelines first;
    expect(first.create(device, &error, threads), "pipelines for a list");
    const Pipelines::Shader *vs = nullptr, *ps = nullptr;
    if (!shaders(first, vs, ps)) return;
    first.set_keep_new(true);
    std::vector<const Pipelines::Pipeline*> made;
    for (const Wanted& w : list) made.push_back(first.prepare(w.state, w.formats, kList, *vs, ps, w.pass));
    expect(std::count(made.begin(), made.end(), nullptr) == 0, "a pipeline of the list is taken");
    expect(!first.prepare(list[3].state, list[3].formats, kList, *vs, ps, list[3].pass), "one is taken once");
    FixedState wrong = list[0].state;
    wrong.color_targets ^= 1;
    expect(!first.prepare(wrong, list[0].formats, kList, *vs, ps, list[0].pass) && first.prepared().asked == kCount,
           "a state that does not fit its targets is not taken");
    first.wait_idle(true);
    const Pipelines::Prepared p = first.prepared();
    expect(p.asked == kCount && p.made == kCount && !p.failed && p.finished(), "every pipeline of the list is made");
    first_ms = double(first.create_ns()) * 1e-6;

    // The draws have them, whatever the values of their depth bias.
    for (size_t i = 0; i < list.size(); ++i) {
      FixedState s = list[i].state;
      if (biased(s)) {
        s.depth_bias_constant = int32_t(rnd(50)) - 25;
        s.depth_bias_slope = 0.5f * float(1 + rnd(3));
      }
      expect(first.get(s, list[i].formats, kList, *vs, ps, list[i].pass) == made[i], "a draw has the list's pipeline");
      expect(made[i]->depth_bias == biased(s), "it takes a depth bias when the draw has one");
    }
    expect(!first.new_count() && !first.has_new(), "none of them is new");

    // What the list lacks is kept for the next one, as the draw asked for it.
    FixedState state = list[1].state;
    if (state.depth_target) state.depth_bias_constant = 77;
    first.get(state, list[1].formats, VK_PRIMITIVE_TOPOLOGY_LINE_LIST, *vs, ps, list[1].pass);
    first.wait_idle();
    expect(first.get(state, list[1].formats, VK_PRIMITIVE_TOPOLOGY_LINE_LIST, *vs, ps, list[1].pass) != nullptr,
           "a pipeline of a draw's own");
    const uint32_t vertex_only[1] = {0};
    expect(!first.add_variant(*vs, 7, vertex_only, 1) && first.new_count() == 1, "one new pipeline");
    std::vector<Pipelines::Asked> added, failed;
    first.take_new(added, failed);
    expect(added.size() == 1 && failed.empty() && !first.has_new(), "it is given once");
    if (added.size() == 1) {
      const Pipelines::Asked& a = added[0];
      expect(!std::memcmp(&a.state, &state, sizeof(state)) && !std::memcmp(a.formats, list[1].formats, sizeof(a.formats)) &&
                 a.topology == VK_PRIMITIVE_TOPOLOGY_LINE_LIST && a.samples == 1 && a.vertex == vs_key &&
                 a.pixel == ps_key,
             "with the draw's state, its depth bias too, and the shaders' keys");
    }
    first.take_new(added, failed);
    expect(added.size() == 1, "and not again");

    cache = first.cache_data();
    expect(!cache.empty(), "the driver gives its results");
    first.release_cache();
    expect(first.cache_data().size() < cache.size(), "after the release they are gone");
    first.get(state, list[1].formats, VK_PRIMITIVE_TOPOLOGY_POINT_LIST, *vs, ps, list[1].pass);
    first.wait_idle();
    expect(first.get(state, list[1].formats, VK_PRIMITIVE_TOPOLOGY_POINT_LIST, *vs, ps, list[1].pass) != nullptr,
           "a pipeline after the release");
    const size_t head = first.cache_data().size();
    first.release_cache(true);
    expect(first.cache_data().size() >= 32 && first.cache_data().size() <= head, "without a cache its head is still known");
    first.release_cache(true);
    first.release_cache();
    expect(first.cache_data().size() >= 32, "a second time does nothing");
    first.get(state, list[1].formats, VK_PRIMITIVE_TOPOLOGY_LINE_STRIP, *vs, ps, list[1].pass);
    first.wait_idle();
    expect(first.get(state, list[1].formats, VK_PRIMITIVE_TOPOLOGY_LINE_STRIP, *vs, ps, list[1].pass) != nullptr,
           "a pipeline without a cache");
    first.destroy();
  }
  {
    Pipelines second;
    expect(second.create(device, &error, threads), "pipelines with the driver's results of before");
    const Pipelines::Shader *vs = nullptr, *ps = nullptr;
    expect(!second.load_cache({}), "no results are none");
    expect(second.load_cache(cache), "the driver takes its results back");
    if (!shaders(second, vs, ps)) return;
    second.set_low_priority(true);
    for (const Wanted& w : list) {
      expect(second.prepare(w.state, w.formats, kList, *vs, ps, w.pass) != nullptr, "a pipeline of the list, again");
    }
    // A draw's own go ahead of the list's, and are made at once.
    uint32_t waited = 0;
    double longest = 0;
    for (size_t i = list.size(); i-- > list.size() - 8;) {
      const Wanted& w = list[i];
      Pipelines::Refusal refusal;
      const Pipelines::Pipeline* const own = second.look(w.state, w.formats, kList, *vs, ps, w.pass, &refusal);
      expect(own && refusal == Pipelines::Refusal::kNone, "a look gives a pipeline whether it is made or not");
      const Pipelines::Pipeline* p = second.get(w.state, w.formats, kList, *vs, ps, w.pass, &refusal);
      if (!p) {
        expect(refusal == Pipelines::Refusal::kCompiling, "a pipeline of the list that is not made yet");
        double ms = 0;
        p = second.wait_for(*own, 60000.0, &refusal, &ms);
        ++waited;
        longest = std::max(longest, ms);
      }
      expect(p != nullptr && p == own, "a draw waits for a pipeline of the list");
    }
    const uint32_t before = second.prepared().made;
    second.wait_idle(true);
    const Pipelines::Prepared p = second.prepared();
    expect(p.finished() && !p.failed && !second.new_count() && p.asked + waited >= kCount && p.asked <= kCount,
           "the rest of the list is made too");
    expect(!p.hits_known || p.cached == p.made, "all from the driver's results");
    expect(!second.load_cache(cache), "no results are taken once a pipeline is made");
    std::printf("a list: %u pipelines in %.1f ms of the threads, %.1f ms with the driver's %zu bytes (%u from them); 8 "
                "draws waited %u times for their own, the longest %.2f ms, with %u of the list made\n",
                kCount, first_ms, double(second.create_ns()) * 1e-6, cache.size(), p.cached, waited, longest, before);
    second.destroy();
  }
  if (threads) {
    // At the quit nobody waits for the list.
    Pipelines third;
    expect(third.create(device, &error, 1), "pipelines with one worker");
    const Pipelines::Shader *vs = nullptr, *ps = nullptr;
    if (!shaders(third, vs, ps)) return;
    std::vector<const Pipelines::Pipeline*> made;
    for (const Wanted& w : list) made.push_back(third.prepare(w.state, w.formats, kList, *vs, ps, w.pass));
    third.stop();
    const Pipelines::Prepared p = third.prepared();
    uint32_t ready = 0, cancelled = 0;
    for (const Pipelines::Pipeline* pipeline : made) {
      if (pipeline && pipeline->status.load() == 1) ++ready;
      if (pipeline && pipeline->status.load() == 2 && !Pipelines::refused_by_driver(*pipeline)) ++cancelled;
    }
    expect(p.finished() && ready == p.made && cancelled == p.failed && cancelled == third.cancelled() &&
               ready + cancelled == kCount,
           "stop cancels the rest of the list, and says that the driver did not refuse it");
    std::printf("stop: %u of the list made before it, %u cancelled\n", ready, cancelled);
    third.destroy();
  }
}

// ---------------------------------------------------------------------------------------------------------------
// Part 4: the SPIR-V of the shaders is there while somebody needs it.

void test_words(Device& device, Targets& targets, uint32_t threads) {
  auto bytes_of = [](const std::vector<uint32_t>& words) {
    const uint8_t* const at = reinterpret_cast<const uint8_t*>(words.data());
    return std::vector<uint8_t>(at, at + 4 * words.size());
  };
  const std::vector<uint8_t> spirv[2] = {bytes_of(vertex_shader()), bytes_of(pixel_shader())};
  const uint64_t both = spirv[0].size() + spirv[1].size();
  const bf_shaders::TranslationKey keys[2] = {{0, 0x7E57000000000003ull, 0}, {1, 0x7E57000000000004ull, 0}};
  constexpr VkPrimitiveTopology kList = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  Target* const slots[4] = {targets.get(surface(0x300, false, 0, 7, 13, 9))};
  const VkFormat formats[5] = {slots[0]->format};
  const VkRenderPass pass = targets.render_pass(formats);
  uint32_t made = 0;
  auto a_state = [&] {  // another one each time
    FixedState s;
    std::memset(&s, 0, sizeof(s));
    s.color_targets = 1;
    s.polygon_mode = VK_POLYGON_MODE_FILL;
    s.depth_compare = VK_COMPARE_OP_ALWAYS;
    s.targets[0].write_mask = uint8_t(1 + made % 15);
    s.cull_mode = uint8_t(made++ / 15 % 3);
    return s;
  };
  std::string error;
  auto pipeline_of = [&](Pipelines& pipelines, const Pipelines::Shader& vs, const Pipelines::Shader& ps) {
    const FixedState s = a_state();
    const Pipelines::Pipeline* const p = pipelines.look(s, formats, kList, vs, &ps, pass);
    pipelines.wait_idle();
    return p;
  };

  {  // Nothing makes them again: they stay.
    Pipelines pipelines;
    expect(pipelines.create(device, &error, threads), "pipelines without a source");
    const Pipelines::Shader* const vs = pipelines.shader(keys[0], spirv[0].data(), spirv[0].size());
    const Pipelines::Shader* const ps = pipelines.shader(keys[1], std::vector<uint8_t>(spirv[1]));
    if (!vs || !ps) return expect(false, "the shaders");
    pipelines.drop_words(0.0);
    expect(pipelines.words_held().shaders == 2 && pipelines.words_held().bytes == both, "without a source the words stay");
    const Pipelines::Words words = pipelines.words(*vs);
    expect(words && words->bytes == spirv[0] && words->size() * 4 == spirv[0].size(), "and are the ones that were given");
    const Pipelines::Pipeline* const p = pipeline_of(pipelines, *vs, *ps);
    expect(p && p->made(), "a pipeline of them");
    const bf_shaders::TranslationKey short_key{0, 0x7E57000000000005ull, 0};
    expect(!pipelines.shader(short_key, nullptr, 0, &error) && !pipelines.shader(short_key, spirv[0].data(), 24),
           "a shader without words fails, and stays failed");
    pipelines.destroy();
  }
  {
    Pipelines pipelines;
    expect(pipelines.create(device, &error, threads), "pipelines with a source");
    std::atomic<uint32_t> asked{0};
    std::atomic<bool> fails{false};
    pipelines.set_words_source([&](const bf_shaders::TranslationKey& key, std::vector<uint8_t>& out) {
      ++asked;
      if (fails || key.hash != keys[key.type & 1].hash) return false;
      out = spirv[key.type & 1];
      return true;
    });
    const Pipelines::Shader* const vs = pipelines.shader(keys[0], std::vector<uint8_t>(spirv[0]));
    const Pipelines::Shader* const ps = pipelines.shader(keys[1], std::vector<uint8_t>(spirv[1]));
    if (!vs || !ps) return expect(false, "the shaders");
    const Pipelines::Words kept = pipelines.words(*ps);
    pipelines.drop_words(3600.0);
    expect(pipelines.words_held().bytes == both, "words that were asked for lately stay");
    pipelines.drop_words(0.0);
    expect(!pipelines.words_held().shaders && !pipelines.words_held().bytes, "the others go");
    expect(kept && kept->bytes == spirv[1], "but not from who has them");
    expect(!asked, "nobody made any yet");
    const Pipelines::Pipeline* p = pipeline_of(pipelines, *vs, *ps);
    expect(p && p->made() && asked == 2 && pipelines.words_held().again == 2, "a pipeline of words that were made again");
    p = pipeline_of(pipelines, *vs, *ps);
    expect(p && p->made() && asked == 2, "which stay for the next one");

    // Another fragment module, a variant, and a pipeline of the variant.
    pipelines.drop_words(0.0);
    VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    info.codeSize = spirv[1].size();
    info.pCode = reinterpret_cast<const uint32_t*>(spirv[1].data());
    VkShaderModule module = VK_NULL_HANDLE;
    expect(device.fn.vkCreateShaderModule(device.handle, &info, nullptr, &module) == VK_SUCCESS, "a module");
    const VkPipeline like = p ? pipelines.make_like(*p, module) : VK_NULL_HANDLE;
    device.fn.vkDestroyShaderModule(device.handle, module, nullptr);
    expect(like != VK_NULL_HANDLE && asked == 3, "the same pipeline with another fragment module");
    if (like) device.fn.vkDestroyPipeline(device.handle, like, nullptr);
    const Pipelines::Words again = pipelines.words(*ps);
    expect(again && again->bytes == spirv[1] && asked == 4, "words for a variant");
    const Pipelines::Shader* const variant = again ? pipelines.add_variant(*ps, 77, again->data(), again->size()) : nullptr;
    if (!variant) return expect(false, "a variant");
    pipelines.drop_words(0.0);
    expect(pipelines.words_held().shaders == 1 && pipelines.words(*variant) && asked == 4, "a variant's words stay");
    p = pipeline_of(pipelines, *vs, *variant);
    expect(p && p->made() && p->pixel == variant && asked == 5, "a pipeline of the variant");

    // Many at once, while they go.
    std::atomic<uint32_t> wrong{0};
    std::vector<std::thread> takers;
    for (uint32_t t = 0; t < 4; ++t) {
      takers.emplace_back([&, t] {
        for (uint32_t i = 0; i < 3000; ++i) {
          const uint32_t which = (t + i) & 1;
          const Pipelines::Words words = pipelines.words(which ? *ps : *vs);
          if (!words || words->bytes != spirv[which]) ++wrong;
        }
      });
    }
    for (uint32_t i = 0; i < 3000; ++i) pipelines.drop_words(0.0);
    for (std::thread& taker : takers) taker.join();
    expect(!wrong, "threads that take the words while they go have all of them");
    pipelines.drop_words(0.0);
    expect(pipelines.words_held().shaders == 1 && pipelines.words_held().bytes == spirv[1].size(), "and the count holds");

    // It cannot make them any more: the pipeline fails, and no later run is told that the driver refused it.
    fails = true;
    p = pipeline_of(pipelines, *vs, *ps);
    expect(p && p->status.load() == 2 && !Pipelines::refused_by_driver(*p), "a source that fails is no refusal");
    pipelines.destroy();
  }
  std::printf("the words of the shaders: %u pipelines made of them\n", made);
}

// Part 5: the turns.

void test_turns(Device& device, Targets& targets, uint32_t threads) {
  const std::vector<uint32_t> vs_words = vertex_shader(), ps_words = pixel_shader();
  constexpr VkPrimitiveTopology kList = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  Target* const color = targets.get(surface(0x140, false, 77, 7, 13, 9));
  if (!color) return expect(false, "a target for the turns");
  const VkFormat formats[5] = {color->format};
  const VkRenderPass pass = targets.render_pass(formats);
  struct Workers : Pipelines {
    const Shader *vs = nullptr, *ps = nullptr;
    uint32_t next = 0;
    std::vector<FixedState> states;
  };
  const auto begin = [&](Workers& w, uint32_t count) {
    std::string error;
    expect(w.create(device, &error, count), "pipelines with turns");
    w.vs = w.shader({0, 1, 0}, reinterpret_cast<const uint8_t*>(vs_words.data()), vs_words.size() * 4);
    w.ps = w.shader({1, 2, 0}, reinterpret_cast<const uint8_t*>(ps_words.data()), ps_words.size() * 4);
    expect(w.vs && w.ps, "their shaders");
  };
  // So many more that differ from all before.
  const auto prepare = [&](Workers& w, uint32_t count, Turn turn) {
    std::vector<const Pipelines::Pipeline*> out;
    for (; count; --count) {
      FixedState s;
      std::memset(&s, 0, sizeof(s));
      const uint32_t i = w.next++;
      s.color_targets = 1;
      s.depth_compare = VK_COMPARE_OP_ALWAYS;
      s.cull_mode = uint8_t(i % 3);
      s.targets[0].enable = 1;
      s.targets[0].src = s.targets[0].src_alpha = VK_BLEND_FACTOR_ONE;
      s.targets[0].dst = s.targets[0].dst_alpha = uint8_t(i / 3 % 10);
      s.targets[0].write_mask = uint8_t(1 + i / 30);
      w.states.push_back(s);
      out.push_back(w.prepare(s, formats, kList, *w.vs, w.ps, pass, 1, turn));
      expect(out.back() != nullptr, "one of a turn");
    }
    return out;
  };
  const auto made = [](const std::vector<const Pipelines::Pipeline*>& all) {
    return uint32_t(std::count_if(all.begin(), all.end(), [](const auto* p) { return p && p->made(); }));
  };
  const int me = 0, other = 0;
  if (!threads) {
    Workers w;
    begin(w, 0);
    const auto page = prepare(w, 3, Turn::kPage), level = prepare(w, 3, Turn::kLevel), driver = prepare(w, 3, Turn::kDriver),
               asked = prepare(w, 3, Turn::kAsked);
    expect(made(page) == 3 && made(level) == 3 && !made(driver) && !made(asked), "without workers the two that are waited for");
    expect(w.prepared().finished() && w.prepared(Turn::kLevel).made == 3 && w.through(Turn::kDriver), "and they are done");
    bool done = false;
    w.add(Turn::kDriver, &me, [&] { done = true; });
    w.drop(&me);
    expect(done, "other work is done at once");
    Pipelines::Refusal why;
    expect(w.get(w.states[7], formats, kList, *w.vs, w.ps, pass, &why) == driver[1] && made(driver) == 1,
           "a draw makes what it needs");
    return w.destroy();
  }
  for (const bool keeps : {true, false}) {
    // One worker, which stands at first: then the order is that of the turns.
    Workers w;
    begin(w, 1);
    w.set_driver_keeps(keeps);
    std::mutex gate;
    gate.lock();
    w.add(Turn::kPage, &me, [&] { std::lock_guard<std::mutex> wait(gate); });
    std::string order;
    const auto note = [&](char what) { return [&order, what] { order += what; }; };
    // The maps' stay too, as long as their map is the next one.
    w.set_map(1);
    const auto driver = prepare(w, 5, Turn::kDriver);
    w.add(Turn::kDriver, &me, note('d'));
    const auto level = prepare(w, 5, Turn::kAsked);
    for (const auto* one : level) w.give_turn(*one, Turn::kLevel, {1});
    w.add(Turn::kLevel, &me, note('l'), false, {1});
    const auto page = prepare(w, 5, Turn::kPage), asked = prepare(w, 5, Turn::kAsked);
    w.add(Turn::kPage, &me, note('p'));
    w.add(Turn::kDriver, &me, note('n'), true);
    w.give_turn(*asked[0], Turn::kLevel, {1});
    w.give_turn(*level[0], Turn::kPage), w.give_turn(*page[0], Turn::kDriver);
    expect(!w.through(Turn::kPage) && !w.prepared().finished() && w.prepared().asked == 6 &&
               w.prepared(Turn::kLevel).asked == 5 && w.prepared(Turn::kDriver).asked == 5,
           "a turn can become a sooner one, and no later one");
    gate.unlock();
    w.wait_idle(true);
    expect(order == "npld", "what a draw waits for, the menu's, the maps', the driver's");
    expect(w.through(Turn::kPage) && w.through(Turn::kLevel) && w.through(Turn::kDriver), "all turns are through");
    for (const Turn turn : {Turn::kPage, Turn::kLevel, Turn::kDriver}) {
      const Pipelines::Prepared p = w.prepared(turn);
      expect(p.finished() && p.made == p.asked && !p.failed, "every one of a turn was made");
    }
    expect(made(page) == 5 && made(level) == 5 && made(asked) == 1, "the menu's and the maps' stay");
    expect(made(driver) == (keeps ? 0u : 5u), "the driver's stay when the driver keeps none itself");
    const uint64_t calls = w.made().quick + w.made().slow;
    expect(calls == 16, "each was made once");
    Pipelines::Refusal why = Pipelines::Refusal::kNone;
    for (const auto* one : {driver[2], asked[3]}) {
      const Pipelines::Pipeline* const p = w.look(one->key->state, formats, kList, *w.vs, w.ps, pass, &why);
      w.hurry(*p);
      double ms = 0;
      expect(p == one && w.wait_for(*p, 60000.0, &why, &ms) == one && one->made(), "a draw has it after all");
    }
    expect(!w.new_count(), "and none of them is new");
    w.destroy();
  }
  {
    // The map that is loaded next goes ahead of the others, whenever that is known. Here nothing rests.
    Workers w;
    begin(w, 1);
    w.set_driver_keeps(false);
    std::mutex gate;
    std::string order;
    const auto note = [&](char what) { return [&order, what] { order += what; }; };
    const auto stand = [&] {
      gate.lock();
      w.add(Turn::kPage, &me, [&] { std::lock_guard<std::mutex> wait(gate); });
    };
    stand();
    w.add(Turn::kLevel, &me, note('a'), false, {1}), w.add(Turn::kLevel, &me, note('b'), false, {2});
    w.add(Turn::kLevel, &me, note('c')), w.add(Turn::kLevel, &me, note('d'), false, {6});
    expect(w.map_left_ms() == 0.0 && !w.first_left(), "no map is next");
    w.set_map(2);
    expect(w.map_left_ms() > 0.0 && !w.first_left() && !w.through(Turn::kLevel), "two of it are left");
    w.add(Turn::kLevel, &me, note('e'), false, {1}), w.add(Turn::kLevel, &me, note('f'), false, {0xFF});
    w.add(Turn::kLevel, &me, note('g'), false, {6, 2}), w.add(Turn::kLevel, &me, note('h'), false, {6, 4});
    w.add(Turn::kPage, &me, note('p'), false, {1});
    expect(w.first_left() == 1, "one is of its first pictures");
    gate.unlock();
    w.wait_idle(true);
    expect(order == "pgbdfhace", "the menu's, the map's with its first pictures' ahead, the others'");
    expect(w.map_left_ms() == 0.0 && !w.first_left() && w.through(Turn::kLevel), "and nothing is left");
    order.clear();
    stand();
    for (uint32_t i = 0; i < 4; ++i) {
      w.add(Turn::kLevel, i ? &me : &other, note(char('a' + i)), false, {uint8_t(1 << i), uint8_t(i & 1 ? 1 << i : 0)});
    }
    w.set_map(4), w.set_map(1), w.set_map(8);
    w.drop(&other);
    const uint32_t asked = 4;
    const auto level = prepare(w, asked, Turn::kAsked);
    for (uint32_t i = 0; i < asked; ++i) w.give_turn(*level[i], Turn::kLevel, {uint8_t(i & 1 ? 8 : 1)});
    w.set_map(0), w.set_map(8);
    gate.unlock();
    w.wait_idle(true);
    expect(order == "dcb" && made(level) == asked, "the last word counts, and no piece is lost");
    stand();
    for (uint32_t i = 0; i < 8; ++i) w.add(Turn::kLevel, &me, note('x'), false, {8, uint8_t(i > 4 ? 8 : 0)});
    prepare(w, 8, Turn::kLevel);
    const auto theirs = prepare(w, 8, Turn::kAsked);
    for (const auto* one : theirs) w.give_turn(*one, Turn::kLevel, {8, uint8_t(one == theirs[5] ? 8 : 0)});
    std::thread open([&] {
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
      gate.unlock();
    });
    w.stop();
    open.join();
    expect(w.prepared(Turn::kLevel).finished(), "a stop leaves nothing of the map open");
    w.destroy();
  }
  {
    // What only other maps need rests in the driver's store. It is made when its map comes, and what a map had made for it
    // goes when another one comes.
    Workers w;
    begin(w, 1);
    w.set_driver_keeps(true);
    std::string order, gone;  // the worker's and, of what is let go, this thread's
    const auto note = [&](char what) {
      return [&, what](Pipelines::Make how) {
        if (how == Pipelines::Make::kLetGo) return void(gone += what);
        order += what, order += how == Pipelines::Make::kKeep ? '+' : '.';
      };
    };
    const auto comes = [&](uint8_t map) {
      order.clear(), gone.clear();
      w.set_map(map);
      w.wait_idle(true);
      return gone + "/" + order;
    };
    w.add_of_map(&me, note('a'), {1, 0, false}), w.add_of_map(&me, note('b'), {2, 0, false});
    w.add_of_map(&other, note('c'), {3, 2, false}), w.add_of_map(&me, note('d'), {1, 1, true});
    const auto level = prepare(w, 3, Turn::kAsked);
    w.give_turn(*level[0], Turn::kLevel, {1}), w.give_turn(*level[1], Turn::kLevel, {2});
    w.give_turn(*level[2], Turn::kLevel, {2, 0, true});
    w.wait_idle(true);
    expect(order == "a.b.c.", "without a map to come everything is made for the driver, but for what it has");
    expect(w.resting() == 7 && !made(level) && w.stored(*level[0]) && w.stored(*level[2]), "and rests");
    expect(w.prepared(Turn::kLevel).asked == 2 && w.prepared(Turn::kLevel).finished() && w.through(Turn::kLevel),
           "nobody waits for what the driver had");
    expect(comes(1) == "/d+a+c+" && w.resting() == 3 && level[0]->made() && made(level) == 1, "the map's, its first pictures' ahead");
    expect(comes(2) == "da/b+" && w.resting() == 2 && made(level) == 3,
           "another map: what only the last one needed is let go of, and what both need stays");
    expect(comes(0) == "/" && w.resting() == 2, "nobody knows the next one: all stays as it is");
    expect(comes(2) == "/" && comes(4) == "cb/" && w.resting() == 4 && made(level) == 3, "a map that needs none of them");
    w.store_is_new();
    order.clear();
    w.wait_idle(true);
    expect(order == "d.a.c.b." && w.resting() == 4, "another store: they are made for that one too");
    w.set_driver_keeps(false);
    w.add_of_map(&me, note('e'), {8, 0, true});
    w.wait_idle(true);
    expect(order == "d.a.c.b.e+", "a driver that keeps nothing itself: it is made and stays");
    w.set_driver_keeps(true), w.set_maps_rest(false);
    w.add_of_map(&me, note('f'), {8, 0, true});
    w.wait_idle(true);
    expect(order == "d.a.c.b.e+f+", "and so it is when no map's may rest");
    w.set_maps_rest(true);
    w.drop(&me);
    expect(w.resting() == 1 && comes(3) == "/c+", "whoever takes its work back has none that rests");
    w.destroy();
  }
  {
    // One map after the other while the workers are at it.
    Workers w;
    begin(w, threads);
    w.set_driver_keeps(true);
    struct One {
      std::atomic<bool> there{false}, in_hand{false};
    };
    std::vector<One> all(300);
    std::atomic<uint32_t> wrong{0}, calls{0};
    const auto maps_of = [](size_t i) { return uint8_t(1 + i % 15); };
    for (size_t i = 0; i < all.size(); ++i) {
      w.add_of_map(&me, [&, i](Pipelines::Make how) {
        One& one = all[i];
        wrong += one.in_hand.exchange(true);  // never two at once
        ++calls;
        if (how != Pipelines::Make::kLetGo && i % 4 == 0) std::this_thread::sleep_for(std::chrono::microseconds(200));
        // Made for the store when it is not there, let go of when it is.
        if (one.there.exchange(how == Pipelines::Make::kKeep) != (how == Pipelines::Make::kLetGo)) ++wrong;
        wrong += !one.in_hand.exchange(false);
      }, {maps_of(i), uint8_t(i % 7 ? 0 : maps_of(i)), i % 5 == 0});
    }
    std::mt19937 dice(1943);
    for (int i = 0; i < 400; ++i) {
      w.set_map(uint8_t(1 << dice() % 4));
      if (i % 3 == 0) std::this_thread::sleep_for(std::chrono::microseconds(dice() % 3000));
      if (i % 90 == 89) w.store_is_new();
    }
    // What a worker had in hand when its map went stays until the next one comes.
    for (const uint8_t map : {uint8_t(1), uint8_t(2), uint8_t(4)}) w.wait_idle(true), w.set_map(map);
    w.wait_idle(true);
    uint32_t there = 0, needed = 0;
    for (size_t i = 0; i < all.size(); ++i) {
      const bool needs = maps_of(i) & 4;
      there += all[i].there, needed += needs;
      wrong += all[i].there != needs;
    }
    expect(!wrong && there == needed && w.resting() == all.size() - needed, "at the end there is what the last map needs, no more");
    std::printf("turns: %u maps asked %u times for what they need of 300\n", 403, calls.load());
    w.destroy();
  }
  {
    // Draws that ask for them while the workers make them for the driver.
    Workers w;
    begin(w, threads);
    const bool has_store = w.driver_keeps();
    w.set_driver_keeps(true);
    const auto driver = prepare(w, 200, Turn::kDriver);
    for (size_t i = driver.size(); i--;) w.hurry(*driver[i]);
    w.wait_idle(true);
    const Pipelines::Prepared p = w.prepared(Turn::kDriver);
    expect(p.finished() && p.made <= 200, "those that were through before");
    for (const auto* one : driver) w.hurry(*one);
    w.wait_idle();
    expect(made(driver) == 200, "a draw keeps each of them");
    const uint64_t calls = w.made().quick + w.made().slow;
    expect(calls == 200 + p.made && !w.made().failed, "none is made twice but for those that were given back");
    expect(!has_store || w.made().found >= p.made, "and these the driver had");
    std::printf("turns: draws took %u of 200 before their turn was over\n", 200 - p.made);
    w.destroy();
  }
  {
    // What only a feature draws comes after the rest of its map, and no join waits for it.
    Workers w;
    begin(w, 1);
    std::mutex gate, second;
    gate.lock(), second.lock();
    std::string order;
    std::atomic<bool> begun{false};
    w.set_map(1);
    w.add(Turn::kPage, &me, [&] { std::lock_guard<std::mutex> wait(gate); });
    w.add_of_map(&me, [&](Pipelines::Make) { begun = true; std::lock_guard<std::mutex> wait(second); order += 'l'; }, {1, 1, false, true});
    w.add_of_map(&me, [&](Pipelines::Make) { order += 'a'; }, {1, 0, false});
    w.add_of_map(&me, [&](Pipelines::Make) { order += 'f'; }, {1, 1, false});
    expect(w.first_left() == 1 && w.map_left_ms() > 0.0, "it is not one of the first pictures'");
    gate.unlock();
    while (!begun) std::this_thread::yield();
    expect(w.first_left() == 0 && w.map_left_ms() == 0.0 && !w.through(Turn::kLevel), "the map has all it needs, and it is still to come");
    second.unlock();
    w.wait_idle(true);
    expect(order == "fal" && w.through(Turn::kLevel), "the first pictures', the map's, a feature's");
    w.destroy();
  }
  {
    // What stands: asked for and without a worker, in a worker's hands, and nothing once all is made.
    Workers w;
    begin(w, 1);
    std::mutex gate;
    gate.lock();
    w.add(Turn::kPage, &me, [&] { std::lock_guard<std::mutex> wait(gate); });
    const auto driver = prepare(w, 60, Turn::kDriver);
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    expect(w.standing(1.0).empty(), "what nobody asked for does not stand");
    w.hurry(*driver[0]);
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    auto stands = w.standing(1.0);
    expect(stands.size() == 1 && stands[0].vertex == driver[0]->vertex->key.hash && stands[0].asked_ms > 1.0 &&
               stands[0].held_ms < 0.0 && !stands[0].in_driver,
           "one that waits for a worker");
    expect(w.standing(60000.0).empty(), "and not for a minute");
    gate.unlock();
    uint32_t held = 0, in_driver = 0;
    while (!w.through(Turn::kDriver)) {
      for (const Pipelines::Standing& one : w.standing(0.0)) {
        if (one.held_ms < 0.0) continue;
        ++held, in_driver += one.in_driver;
        expect(one.ran_ms < 0.0 || one.ran_ms <= one.held_ms + 20.0, "no more of a processor than there was time");
      }
    }
    expect(held && in_driver, "those that the worker makes, in the driver at times");
    w.wait_idle(true);
    expect(w.standing(0.0).empty(), "nothing stands at the end");
    w.destroy();
  }
#ifdef _WIN32
  {
    // One processor, which another thread wants all of: how long a pipeline takes that nobody waits for, with help_late
    // and without.
    DWORD_PTR all = 0, system = 0;
    GetProcessAffinityMask(GetCurrentProcess(), &all, &system);
    double longest[2] = {};
    for (const bool help : {true, false}) {  // what the driver finds in its store is the second's gain
      Workers w;
      begin(w, 1);
      w.set_low_priority(true);
      w.set_scene(Pipelines::Scene::kPlay);
      const auto each = prepare(w, 3, Turn::kDriver);
      std::atomic<bool> through{false};
      SetProcessAffinityMask(GetCurrentProcess(), all & (~all + 1));
      std::thread other([&] {
        while (!through) {
        }
      });
      for (const auto* one : each) {
        w.hurry(*one);
        const auto start = std::chrono::steady_clock::now();
        const auto ms = [&] { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count(); };
        while (!one->made() && ms() < 4000.0) {
          std::this_thread::sleep_for(std::chrono::milliseconds(16));
          if (help) w.help_late();
        }
        longest[help] = std::max(longest[help], ms());
      }
      through = true;
      other.join();
      SetProcessAffinityMask(GetCurrentProcess(), all);
      w.wait_idle();
      expect(made(each) == 3 && (!help || longest[help] < 4000.0), "with help a full processor keeps none back");
      w.destroy();
    }
    std::printf("late: on a full processor the longest of 3 took %.0f ms (4000: it was not there), with help %.0f ms\n", longest[0], longest[1]);
  }
#endif
  {
    // The workers that a load and a match leave.
    Workers w;
    begin(w, threads);
    const uint32_t processors = this_machine(device).processors;
    std::atomic<uint32_t> now{0}, most{0}, done{0};
    const auto work = [&] {
      const uint32_t here = ++now;
      for (uint32_t before = most; before < here && !most.compare_exchange_weak(before, here);) {
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(3));
      --now, ++done;
    };
    const uint32_t quarter = std::max(1u, processors / 4);
    using Scene = Pipelines::Scene;
    w.set_map(1);
    struct Part {
      Scene scene;
      Turn turn;
      uint8_t map;
      uint32_t limit;
    };
    for (const Part& part : {Part{Scene::kPlay, Turn::kLevel, 1, quarter}, Part{Scene::kPlay, Turn::kLevel, 2, quarter},
                             Part{Scene::kPlay, Turn::kDriver, 0, 0}, Part{Scene::kLoading, Turn::kLevel, 1, threads},
                             Part{Scene::kLoading, Turn::kLevel, 2, quarter}, Part{Scene::kLoading, Turn::kDriver, 0, 0}}) {
      w.set_scene(part.scene);
      most = done = 0;
      for (int i = 0; i < 40; ++i) w.add(part.turn, &me, work, false, {part.map});
      std::this_thread::sleep_for(std::chrono::milliseconds(60));
      expect(most <= part.limit && (done != 0) == (part.limit != 0), "no more than its part of the processors");
      w.set_scene(Scene::kMenu);
      w.wait_idle(true);
      expect(done == 40 && most <= threads, "the rest in the menu");
    }
    w.set_map(0);
    // One that stands, and what of its owner is taken back meanwhile. The other's stays.
    std::atomic<bool> begun{false}, ended{false};
    std::atomic<uint32_t> mine{0}, theirs{0};
    for (uint32_t i = 0; i < threads; ++i) {
      w.add(Turn::kPage, i ? &other : &me, [&, i] {
        if (!i) begun = true;
        std::this_thread::sleep_for(std::chrono::milliseconds(40));
        if (!i) ended = true;
      });
    }
    while (!begun) std::this_thread::yield();
    for (int i = 0; i < 10; ++i) w.add(Turn::kLevel, &me, [&] { ++mine; }), w.add(Turn::kLevel, &other, [&] { ++theirs; });
    w.drop(&me);
    const uint32_t before = mine;
    expect(ended, "whoever takes its work back waits for the end of what runs");
    w.wait_idle(true);
    expect(mine == before && theirs == 10, "nothing of it comes later, and the other's all does");
    prepare(w, 60, Turn::kLevel), prepare(w, 60, Turn::kDriver);
    for (int i = 0; i < 100; ++i) w.add(Turn::kLevel, &me, [] { std::this_thread::sleep_for(std::chrono::milliseconds(5)); });
    w.stop();  // with work left
    expect(w.prepared(Turn::kLevel).finished() && w.prepared(Turn::kDriver).finished(), "a stop leaves nothing open");
    w.destroy();
  }
}

}  // namespace

int main(int argc, char** argv) {
  int32_t index = -1;
  uint32_t rounds = 2000, seed = 1, threads = 0;
  const char* set_path = nullptr;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--device") && i + 1 < argc) index = int32_t(std::atoi(argv[++i]));
    else if (!std::strcmp(argv[i], "--rounds") && i + 1 < argc) rounds = uint32_t(std::atoi(argv[++i]));
    else if (!std::strcmp(argv[i], "--seed") && i + 1 < argc) seed = uint32_t(std::atoi(argv[++i]));
    else if (!std::strcmp(argv[i], "--set") && i + 1 < argc) set_path = argv[++i];
    else if (!std::strcmp(argv[i], "--threads") && i + 1 < argc) threads = uint32_t(std::atoi(argv[++i]));
  }
  g_rng.seed(seed);
  bf_shaders::PreparedSet set;
  std::string error;
  if (set_path && !set.Read(set_path, &error)) {
    std::printf("FAIL the set: %s\n", error.c_str());
    return 2;
  }
  backend::Instance instance;
  backend::InstanceConfig ic;
  other_card(ic);
  ic.application = "bf pipelines test";
  ic.surfaces = false;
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
    Targets targets;
    expect(targets.create(device, allocator, RenderScale(), &error), "targets");
    Pipelines pipelines;
    expect(pipelines.create(device, &error, threads), "pipelines");
    std::printf("device: %s, seed %u, %u worker threads\n", device.properties.deviceName, seed, threads);
    if (set_path) test_game_shaders(device, targets, pipelines, set, threads);
    test_fixed_state(device, allocator, targets, pipelines, rounds);
    device.graphics.wait_idle();
    test_prepared(device, targets, threads);
    test_words(device, targets, threads);
    test_turns(device, targets, threads);
    pipelines.destroy();
    targets.destroy();
    allocator.destroy();
  }
  device.destroy();
  instance.destroy();
  std::printf("test_pipelines: %llu checks, %d failures\n", (unsigned long long)g_checks, g_failures);
  return g_failures ? 1 : 0;
}
