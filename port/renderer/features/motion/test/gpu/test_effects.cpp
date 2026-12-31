// The motion blur and the depth of field against NativeXRenderer 0.4.8.12's own motion_blur.cpp and dof.cpp: the same
// pictures and settings through both on the GPU, and the results compared bit for bit.
//
// Usage: bf_motion_gpu_test --glslang PROGRAM --out FOLDER [--rounds N] [--seed N] [--times] [--no-validation]
//        [--device N]
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <random>

#include <dof.h>  // NativeXRenderer's
#include <glsl.h>
#include <motion_blur.h>

#include "../../../dof/depth_of_field.h"
#include "../../../weather/test/harness.h"
#include "../../motion_blur.h"

namespace m = bf::render::features::motion;
namespace d = bf::render::features::dof;
namespace g = bf::render::gfx;
namespace nx = native_x_renderer;
using bf::render::weather::test::expect;
using bf::render::weather::test::Gpu;
using bf::render::weather::test::Picture;
using g::RefCntAutoPtr;

int g_reference_errors = 0;
extern std::string native_x_renderer_ads_dof_strength;  // dof.cpp's setting

namespace {

std::string g_glslang, g_out;

}  // namespace

// NativeXRenderer's glsl.cpp has glslang in it; here the same text goes through its program.
std::vector<uint32_t> nx::CompileGlsl(GlslStage stage, std::string_view source, const char* name) {
  static int count = 0;
  const std::string base = g_out + "/reference_" + std::to_string(count++) +
                           (stage == GlslStage::kVertex ? ".vert" : stage == GlslStage::kPixel ? ".frag" : ".comp");
  std::ofstream(base, std::ios::binary).write(source.data(), std::streamsize(source.size()));
  const std::string command = "\"\"" + g_glslang + "\" -V --target-env vulkan1.1 --quiet -o \"" + base + ".spv\" \"" + base + "\"\"";
  if (std::system(command.c_str()) != 0) {
    std::printf("FAIL %s did not compile\n", name);
    return {};
  }
  std::ifstream in(base + ".spv", std::ios::binary | std::ios::ate);
  std::vector<uint32_t> words(size_t(in.tellg()) / 4);
  in.seekg(0);
  in.read(reinterpret_cast<char*>(words.data()), std::streamsize(words.size() * 4));
  return words;
}

namespace {

using Matrix = std::array<double, 16>;  // m[row * 4 + column]

Matrix multiply(const Matrix& a, const Matrix& b) {
  Matrix out{};
  for (int r = 0; r < 4; ++r)
    for (int c = 0; c < 4; ++c)
      for (int i = 0; i < 4; ++i) out[size_t(r * 4 + c)] += a[size_t(r * 4 + i)] * b[size_t(i * 4 + c)];
  return out;
}

bool invert(const Matrix& in, Matrix& out) {
  double a[4][8] = {};
  for (int r = 0; r < 4; ++r) {
    for (int c = 0; c < 4; ++c) a[r][c] = in[size_t(r * 4 + c)];
    a[r][4 + r] = 1.0;
  }
  for (int i = 0; i < 4; ++i) {
    int p = i;
    for (int r = i + 1; r < 4; ++r) p = std::abs(a[r][i]) > std::abs(a[p][i]) ? r : p;
    if (a[p][i] == 0.0) return false;
    std::swap(a[i], a[p]);
    const double by = 1.0 / a[i][i];
    for (double& v : a[i]) v *= by;
    for (int r = 0; r < 4; ++r) {
      if (r == i) continue;
      const double f = a[r][i];
      for (int c = 0; c < 8; ++c) a[r][c] -= f * a[i][c];
    }
  }
  for (int r = 0; r < 4; ++r)
    for (int c = 0; c < 4; ++c) out[size_t(r * 4 + c)] = a[r][4 + c];
  return true;
}

uint16_t to_half(float v) {
  uint32_t bits;
  std::memcpy(&bits, &v, 4);
  const uint32_t sign = (bits >> 16) & 0x8000u;
  const int32_t exponent = int32_t((bits >> 23) & 255u) - 112;
  if (exponent <= 0) return uint16_t(sign);
  if (exponent >= 31) return uint16_t(sign | 0x7BFFu);
  return uint16_t(sign | uint32_t(exponent) << 10 | ((bits >> 13) & 1023u));
}

struct Random {
  std::mt19937_64 engine;
  double real(double low, double high) { return std::uniform_real_distribution<double>(low, high)(engine); }
  int whole(int low, int high) { return std::uniform_int_distribution<int>(low, high)(engine); }
  bool one_in(int n) { return whole(1, n) == 1; }
};

// What moved on its own: discs of motion, the same shader for both sides.
const char* const kDiscs = R"(#version 450
layout(location = 0) out vec2 out_motion;
void main() {
  const vec2 at = mod(gl_FragCoord.xy, vec2(300.0)) - 150.0;
  if (dot(at, at) > 8100.0) discard;
  out_motion = vec2(at.y, -at.x) * 0.4 + vec2(11.0, -5.0);
}
)";

struct Scene {
  uint32_t width = 0, height = 0, depth_width = 0, depth_height = 0;
  RefCntAutoPtr<g::ITexture> ours, theirs, depth, world;
};

RefCntAutoPtr<g::ITexture> picture(Gpu& gpu, const char* name, uint32_t width, uint32_t height, g::TEXTURE_FORMAT format,
                                   const void* data, uint32_t texel, g::BIND_FLAGS bind) {
  g::TextureDesc desc;
  desc.Name = name;
  desc.Type = g::RESOURCE_DIM_TEX_2D;
  desc.Width = width, desc.Height = height;
  desc.Format = format;
  desc.BindFlags = bind;
  const g::TextureSubResData level(data, uint64_t(width) * texel);
  const g::TextureData all(&level, 1);
  RefCntAutoPtr<g::ITexture> out;
  gpu.gfx.CreateTexture(desc, &all, &out);
  return out;
}

// A busy colour picture and a depth as the game stores it (0.1 / metres): ground, sky, things, and the held weapon.
Scene scene(Gpu& gpu, Random& random, uint32_t width, uint32_t height, uint32_t depth_width, uint32_t depth_height,
            g::TEXTURE_FORMAT format) {
  Scene s;
  s.width = width, s.height = height, s.depth_width = depth_width, s.depth_height = depth_height;
  const size_t count = size_t(width) * height;
  const g::BIND_FLAGS target = g::BIND_SHADER_RESOURCE | g::BIND_RENDER_TARGET;
  if (format == g::TEX_FORMAT_RGBA16_FLOAT) {
    std::vector<uint16_t> texels(count * 4);
    const float block = float(random.real(5.0, 60.0));
    for (size_t i = 0; i < count; ++i) {
      const float x = float(i % width), y = float(i / width);
      const float checks = float((int(x / block) + int(y / block)) & 1);
      for (int c = 0; c < 4; ++c) {
        const float noise = float(random.engine() & 0xFFFF) / 65535.0f;
        const float v = c == 3 ? noise : checks * (0.4f + 0.3f * float(c)) + noise * noise * 3.0f - 0.1f;
        texels[i * 4 + size_t(c)] = to_half(v);
      }
    }
    s.ours = picture(gpu, "ours", width, height, format, texels.data(), 8, target);
    s.theirs = picture(gpu, "theirs", width, height, format, texels.data(), 8, target);
  } else {
    std::vector<uint32_t> texels(count);
    for (uint32_t& t : texels) t = uint32_t(random.engine());
    s.ours = picture(gpu, "ours", width, height, format, texels.data(), 4, target);
    s.theirs = picture(gpu, "theirs", width, height, format, texels.data(), 4, target);
  }
  std::vector<float> view(size_t(depth_width) * depth_height), world(view.size());
  struct Thing {
    double x, y, size, metres;
  };
  std::vector<Thing> things(size_t(random.whole(3, 30)));
  for (Thing& t : things) {
    t = {random.real(0.0, 1.0), random.real(0.0, 1.0), random.real(0.01, 0.2), std::exp(random.real(std::log(1.0), std::log(400.0)))};
  }
  const bool on_foot = random.one_in(2), weapon = !random.one_in(4);
  for (uint32_t y = 0; y < depth_height; ++y) {
    for (uint32_t x = 0; x < depth_width; ++x) {
      const double u = (x + 0.5) / depth_width, v = (y + 0.5) / depth_height;
      double metres = v < 0.4 ? 5000.0 : 1.7 / (v - 0.39);
      for (const Thing& t : things) {
        if (std::abs(u - t.x) < t.size && std::abs(v - t.y) < t.size) metres = std::min(metres, t.metres);
      }
      const size_t i = size_t(y) * depth_width + x;
      world[i] = v < 0.4 && metres > 4000.0 ? 0.0f : float(0.1 / metres);
      // The weapon from the lower right to the middle, nearer toward the eye.
      const double along = (u - 0.5) + (v - 0.45);
      const bool held = weapon && along > 0.0 && std::abs((u - 0.5) - (v - 0.45)) < 0.06 + 0.1 * along;
      view[i] = held ? float(0.1 / std::max(0.75 - 0.7 * along, 0.1)) : on_foot ? 0.0f : world[i];
    }
  }
  s.depth = picture(gpu, "depth", depth_width, depth_height, g::TEX_FORMAT_R32_FLOAT, view.data(), 4, target);
  s.world = picture(gpu, "world", depth_width, depth_height, g::TEX_FORMAT_R32_FLOAT, world.data(), 4, target);
  gpu.frame([&](g::IDeviceContext& c) {
    for (g::ITexture* t : {s.ours.RawPtr(), s.theirs.RawPtr(), s.depth.RawPtr(), s.world.RawPtr()}) {
      c.use(t, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
    }
  });
  return s;
}

// The camera's move from this frame's clip space to the last frame's, columns first as the vote gives it.
bf::render::features::Mat4d reprojection(Random& random, float& z_min, float& z_max) {
  const double py = random.real(0.8, 2.5), px = py * 9.0 / 16.0, near = 0.1, far = random.real(200.0, 5000.0);
  // z 0 at `near` and 1 at `far`; the range below brings it to the stored 0.1 / metres when it is the game's.
  const Matrix projection{px, 0, 0, 0, 0, py, 0, 0, 0, 0, far / (far - near), -near * far / (far - near), 0, 0, 1, 0};
  auto view = [&](double yaw, double pitch, double x, double y, double z) {
    const double cy = std::cos(yaw), sy = std::sin(yaw), cp = std::cos(pitch), sp = std::sin(pitch);
    return multiply(Matrix{1, 0, 0, 0, 0, cp, -sp, 0, 0, sp, cp, 0, 0, 0, 0, 1},
                    multiply(Matrix{cy, 0, sy, 0, 0, 1, 0, 0, -sy, 0, cy, 0, 0, 0, 0, 1}, Matrix{1, 0, 0, x, 0, 1, 0, y, 0, 0, 1, z, 0, 0, 0, 1}));
  };
  const double yaw = random.real(-3.0, 3.0), pitch = random.real(-0.5, 0.5);
  const double turn = random.one_in(4) ? 0.3 : 0.02, step = random.one_in(4) ? 3.0 : 0.15;
  const Matrix now = multiply(projection, view(yaw, pitch, 3.0, -1.7, 8.0));
  const Matrix last = multiply(projection, view(yaw + random.real(-turn, turn), pitch + random.real(-turn, turn),
                                                3.0 + random.real(-step, step), -1.7 + random.real(-step, step) * 0.2,
                                                8.0 + random.real(-step, step)));
  Matrix back{}, r{};
  if (invert(now, back)) r = multiply(last, back);
  if (random.one_in(8)) {
    for (double& v : r) v += random.real(-0.5, 0.5);
  }
  bf::render::features::Mat4d out{};
  for (size_t row = 0; row < 4; ++row)
    for (size_t column = 0; column < 4; ++column) out[row * 4 + column] = r[row * 4 + column];
  switch (random.whole(0, 3)) {
    case 0: z_min = 1.0f, z_max = 0.0f; break;
    case 1: z_min = 0.0f, z_max = 1.0f; break;
    case 2: z_min = z_max = float(random.real(0.0, 1.0)); break;
    default: z_min = float(random.real(0.01, 0.3)), z_max = float(random.real(0.0, 0.005)); break;
  }
  return out;
}

m::ScreenImage wrap(const RefCntAutoPtr<g::ITexture>& texture) {
  m::ScreenImage out;
  const g::TextureDesc& desc = texture->GetDesc();
  out.image = texture->image();
  if (auto* v = texture->GetDefaultView(g::TEXTURE_VIEW_RENDER_TARGET)) out.attachment = v->handle();
  if (auto* v = texture->GetDefaultView(g::TEXTURE_VIEW_SHADER_RESOURCE)) out.sampled = v->handle();
  out.format = VkFormat(desc.Format);
  out.width = desc.Width, out.height = desc.Height;
  out.layout = texture->usage().layout;
  out.stages = texture->usage().stages;
  out.access = texture->usage().access;
  return out;
}

void give_back(const RefCntAutoPtr<g::ITexture>& texture, const m::ScreenImage& image) {
  g::Usage usage = texture->usage();
  usage.layout = image.layout, usage.stages = image.stages, usage.access = image.access;
  texture->set_usage(usage);
}

bool same(Gpu& gpu, g::ITexture* a, g::ITexture* b, const std::string& what, Picture* kept = nullptr) {
  Picture x, y;
  const bool ok = read(gpu, a, x) && read(gpu, b, y) && x.texels.size() == y.texels.size() &&
                  std::memcmp(x.texels.data(), y.texels.data(), x.texels.size() * 4) == 0;
  if (!ok) {
    const auto by = compare(x, y, 4, 0.0f);
    std::printf("  %llu of %llu texels differ, worst %g at %u %u\n", (unsigned long long)by.over,
                (unsigned long long)by.texels, by.worst, by.worst_x, by.worst_y);
  }
  expect(ok, what);
  if (kept) *kept = std::move(x);
  return ok;
}

double changed(const Picture& a, const Picture& b) {
  uint64_t n = 0;
  for (size_t i = 0; i < a.texels.size(); i += 4) n += std::memcmp(&a.texels[i], &b.texels[i], 16) != 0;
  return a.texels.empty() ? 0.0 : 100.0 * double(n) / double(a.texels.size() / 4);
}

struct Sides {
  nx::MotionBlur their_blur;
  nx::DepthOfField their_dof;
  m::ScreenPasses passes;
  m::MotionBlur blur;
  d::DepthOfField dof;
  int discs = -1;                             // ours
  RefCntAutoPtr<g::IPipelineState> pipeline;  // theirs
  RefCntAutoPtr<g::IShaderResourceBinding> binding;
  std::vector<uint32_t> disc_words;
};

bool set_up(Gpu& gpu, Sides& s) {
  std::string error;
  size_t bytes = 0;
  const uint32_t* vertex = m::screen_vertex_shader(bytes);
  if (!s.passes.create(*gpu.device, gpu.allocator, vertex, bytes, &error) || !s.blur.create(s.passes, &error) ||
      !s.dof.create(s.passes, &error)) {
    std::printf("FAIL ours: %s\n", error.c_str());
    return false;
  }
  if (!s.their_blur.Load(&gpu.gfx) || !s.their_dof.Load(&gpu.gfx)) {
    std::printf("FAIL NativeXRenderer's passes could not be set up\n");
    return false;
  }
  s.disc_words = nx::CompileGlsl(nx::GlslStage::kPixel, kDiscs, "discs");
  if (s.disc_words.empty()) return false;
  m::ScreenProgram p;
  p.name = "discs";
  p.pixel = s.disc_words.data();
  p.pixel_bytes = s.disc_words.size() * 4;
  s.discs = s.passes.add(p, &error);
  RefCntAutoPtr<g::IShader> vs, ps;
  g::ShaderCreateInfo info;
  info.Desc.Name = "discs VS";
  info.Desc.ShaderType = g::SHADER_TYPE_VERTEX;
  info.ByteCode = vertex, info.ByteCodeSize = bytes;
  gpu.gfx.CreateShader(info, &vs);
  info.Desc.Name = "discs PS";
  info.Desc.ShaderType = g::SHADER_TYPE_PIXEL;
  info.ByteCode = s.disc_words.data(), info.ByteCodeSize = s.disc_words.size() * 4;
  gpu.gfx.CreateShader(info, &ps);
  g::GraphicsPipelineStateCreateInfo state;
  state.PSODesc.Name = "discs";
  state.PSODesc.PipelineType = g::PIPELINE_TYPE_GRAPHICS;
  state.GraphicsPipeline.NumRenderTargets = 1;
  state.GraphicsPipeline.RTVFormats[0] = g::TEX_FORMAT_RG16_FLOAT;
  state.GraphicsPipeline.PrimitiveTopology = g::PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  state.GraphicsPipeline.RasterizerDesc.CullMode = g::CULL_MODE_NONE;
  state.GraphicsPipeline.DepthStencilDesc.DepthEnable = false;
  state.pVS = vs, state.pPS = ps;
  gpu.gfx.CreateGraphicsPipelineState(state, &s.pipeline);
  if (s.pipeline) s.pipeline->CreateShaderResourceBinding(&s.binding, true);
  return s.discs >= 0 && s.binding;
}

constexpr g::TEXTURE_FORMAT kFormats[] = {g::TEX_FORMAT_RGBA16_FLOAT, g::TEX_FORMAT_RGBA16_FLOAT, g::TEX_FORMAT_RGBA8_UNORM,
                                          g::TEX_FORMAT_RGB10A2_UNORM};

struct Totals {
  int still = 0, changed = 0, blur = 0, dof = 0, dof_changed = 0;
};

void size_of(Random& random, uint32_t& width, uint32_t& height) {
  switch (random.whole(0, 3)) {
    case 0: width = 1280, height = 720; break;
    case 1: width = 1920, height = 1080; break;
    case 2: width = uint32_t(random.whole(65, 1500)), height = uint32_t(random.whole(65, 900)); break;
    default: width = 641, height = 361; break;
  }
}

void test_blur(Gpu& gpu, Sides& sides, Random& random, int round, Totals& totals) {
  uint32_t w, h;
  size_of(random, w, h);
  const bool smaller = random.one_in(3);
  const uint32_t dw = smaller ? std::max(w * 2 / 3, 1u) : w, dh = smaller ? std::max(h * 2 / 3, 1u) : h;
  Scene s = scene(gpu, random, w, h, dw, dh, kFormats[random.whole(0, 3)]);
  Picture before;
  read(gpu, s.ours, before);
  float z_min = 0.0f, z_max = 1.0f;
  bf::render::features::Mat4d r = reprojection(random, z_min, z_max);
  const int camera = random.whole(0, 9);  // 0: none, 1: one that stands still, else a move
  if (camera == 1) {
    r = {};
    for (size_t i = 0; i < 4; ++i) r[i * 5] = 1.0 + (i == 2 ? 3e-10 : 0.0);
  }
  const bool things = random.one_in(2), use_world = random.one_in(2), copied = random.one_in(2);
  // A part of the target only, as a view smaller than its target.
  const bool part = random.one_in(4);
  const uint32_t vw = part ? w * 3 / 4 : w, vh = part ? h * 3 / 4 : h;
  const uint32_t vdw = part ? dw * 3 / 4 : dw, vdh = part ? dh * 3 / 4 : dh;
  const float strength = float(random.whole(1, 100)) / 100.0f, seconds = float(random.real(0.0005, 0.12));
  const int taps = random.whole(0, 3) == 0 ? random.whole(2, 40) : std::array<int, 3>{6, 10, 16}[size_t(random.whole(0, 2))];

  nx::MotionBlur::Inputs in;
  in.color = s.theirs, in.depth = s.depth;
  in.depth_srv = s.depth->GetDefaultView(g::TEXTURE_VIEW_SHADER_RESOURCE);
  in.width = vw, in.height = vh, in.depth_width = vdw, in.depth_height = vdh;
  in.reprojection = camera ? &r : nullptr;
  in.z_min = z_min, in.z_max = z_max;
  if (use_world) in.world_srv = s.world->GetDefaultView(g::TEXTURE_VIEW_SHADER_RESOURCE);
  in.strength = strength, in.samples = taps, in.frame_seconds = seconds;
  bool ok = false;
  gpu.frame([&](g::IDeviceContext& c) {
    if (things) {
      in.object_motion = [&](g::ITextureView*) {
        c.SetPipelineState(sides.pipeline);
        c.CommitShaderResources(sides.binding, g::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
        g::DrawAttribs draw;
        draw.NumVertices = 3;
        c.Draw(draw);
      };
    }
    ok = sides.their_blur.Apply(&c, in);
  });
  const std::string name = "blur " + std::to_string(round) + " (" + std::to_string(w) + "x" + std::to_string(h) + ")";
  expect(ok, name + ": NativeXRenderer's ran");

  m::ScreenImage color = wrap(s.ours), depth = wrap(s.depth), world = wrap(s.world);
  m::MotionBlur::Inputs our;
  our.color = &color, our.depth = &depth;
  our.width = vw, our.height = vh, our.depth_width = vdw, our.depth_height = vdh;
  our.reprojection = camera ? &r : nullptr;
  our.z_min = z_min, our.z_max = z_max, our.strength = strength, our.taps = taps, our.seconds = seconds;
  const bool still = !things && m::MotionBlur::still(our);
  gpu.frame([&](g::IDeviceContext& c) {
    const VkCommandBuffer cmd = c.command_buffer();
    sides.passes.begin();
    ok = true;
    if (use_world) {
      our.world = &world;
      if (copied) ok = sides.blur.copy_depth(cmd, world), our.world = &sides.blur.world();
    }
    ok = ok && sides.blur.camera(cmd, our);
    if (things) {
      sides.passes.use(cmd, {{&sides.blur.vectors(), m::ScreenUse::kDraw}});
      ok = ok && sides.passes.draw(cmd, sides.discs, sides.blur.vectors(), dw, dh, {}, nullptr, true);
    }
    ok = ok && sides.blur.blur(cmd, our);
  });
  give_back(s.ours, color), give_back(s.depth, depth), give_back(s.world, world);
  expect(ok, name + ": ours ran");
  Picture after;
  same(gpu, s.ours, s.theirs, name + ": the same picture", &after);
  const double share = changed(before, after);
  ++totals.blur;
  totals.changed += share > 0.0;
  if (still) {
    ++totals.still;
    expect(share == 0.0, name + ": nothing changes when nothing moves, so it may be left out");
  }
}

void test_dof(Gpu& gpu, Sides& sides, Random& random, int round, Totals& totals) {
  uint32_t w, h;
  size_of(random, w, h);
  const bool smaller = random.one_in(3);
  const uint32_t dw = smaller ? std::max(w * 2 / 3, 1u) : w, dh = smaller ? std::max(h * 2 / 3, 1u) : h;
  Scene s = scene(gpu, random, w, h, dw, dh, kFormats[random.whole(0, 3)]);
  Picture before;
  read(gpu, s.ours, before);
  const int strength = random.whole(0, 2);
  native_x_renderer_ads_dof_strength = std::array<const char*, 3>{"low", "default", "strong"}[size_t(strength)];
  const float blend = random.one_in(8) ? 0.01f : float(random.real(0.0, 1.0));
  const int taps = std::array<int, 5>{24, 48, 80, 2, 200}[size_t(random.whole(0, 4))];
  nx::DepthOfField::Inputs in;
  in.color = s.theirs, in.depth = s.depth;
  in.depth_srv = s.depth->GetDefaultView(g::TEXTURE_VIEW_SHADER_RESOURCE);
  in.width = w, in.height = h, in.depth_width = dw, in.depth_height = dh, in.blend = blend, in.taps = taps;
  bool theirs = false, ours = false;
  gpu.frame([&](g::IDeviceContext& c) { theirs = sides.their_dof.Apply(&c, in); });
  m::ScreenImage color = wrap(s.ours), depth = wrap(s.depth);
  d::DepthOfField::Inputs our;
  our.color = &color, our.depth = &depth;
  our.width = w, our.height = h, our.depth_width = dw, our.depth_height = dh, our.blend = blend, our.taps = taps;
  our.strength = std::array<float, 3>{0.6f, 1.0f, 1.6f}[size_t(strength)];
  gpu.frame([&](g::IDeviceContext& c) {
    sides.passes.begin();
    ours = sides.dof.apply(c.command_buffer(), our);
  });
  give_back(s.ours, color), give_back(s.depth, depth);
  const std::string name = "depth of field " + std::to_string(round) + " (" + std::to_string(w) + "x" + std::to_string(h) + ")";
  expect(theirs == ours, name + ": both ran or neither");
  Picture after;
  same(gpu, s.ours, s.theirs, name + ": the same picture", &after);
  ++totals.dof;
  totals.dof_changed += changed(before, after) > 0.0;
}

// The GPU's time of each side, in turns on the same pictures.
void times(Gpu& gpu, Sides& sides, Random& random) {
  struct Size {
    uint32_t w, h;
  };
  for (const Size size : {Size{1280, 720}, Size{2560, 1440}, Size{3840, 2160}}) {
    Scene s = scene(gpu, random, size.w, size.h, size.w, size.h, g::TEX_FORMAT_RGBA16_FLOAT);
    float z_min = 0.0f, z_max = 1.0f;
    const bf::render::features::Mat4d r = reprojection(random, z_min, z_max);
    z_min = 0.1f, z_max = 0.0f;
    std::vector<double> gpu_ms[4], cpu_us[4];
    RefCntAutoPtr<g::IQuery> query;
    g::QueryDesc desc;
    gpu.gfx.CreateQuery(desc, &query);
    native_x_renderer_ads_dof_strength = "default";
    for (int turn = 0; turn < 4 * 40; ++turn) {
      const int what = turn & 3;  // 0 and 1 the blur, theirs and ours; 2 and 3 the depth of field
      double us = 0.0;
      gpu.frame([&](g::IDeviceContext& c) {
        c.BeginQuery(query);
        const auto start = std::chrono::steady_clock::now();
        if (what == 0) {
          nx::MotionBlur::Inputs in;
          in.color = s.theirs, in.depth = s.depth;
          in.depth_srv = s.depth->GetDefaultView(g::TEXTURE_VIEW_SHADER_RESOURCE);
          in.world_srv = s.world->GetDefaultView(g::TEXTURE_VIEW_SHADER_RESOURCE);
          in.width = in.depth_width = size.w, in.height = in.depth_height = size.h;
          in.reprojection = &r, in.z_min = z_min, in.z_max = z_max;
          sides.their_blur.Apply(&c, in);
        } else if (what == 2) {
          nx::DepthOfField::Inputs in;
          in.color = s.theirs, in.depth = s.depth;
          in.depth_srv = s.depth->GetDefaultView(g::TEXTURE_VIEW_SHADER_RESOURCE);
          in.width = in.depth_width = size.w, in.height = in.depth_height = size.h;
          in.blend = 1.0f, in.taps = 48;
          sides.their_dof.Apply(&c, in);
        } else {
          m::ScreenImage color = wrap(s.ours), depth = wrap(s.depth), world = wrap(s.world);
          sides.passes.begin();
          if (what == 1) {
            m::MotionBlur::Inputs in;
            in.color = &color, in.depth = &depth, in.world = &world;
            in.width = in.depth_width = size.w, in.height = in.depth_height = size.h;
            in.reprojection = &r, in.z_min = z_min, in.z_max = z_max;
            sides.blur.camera(c.command_buffer(), in);
            sides.blur.blur(c.command_buffer(), in);
          } else {
            d::DepthOfField::Inputs in;
            in.color = &color, in.depth = &depth;
            in.width = in.depth_width = size.w, in.height = in.depth_height = size.h;
            in.blend = 1.0f, in.taps = 48;
            sides.dof.apply(c.command_buffer(), in);
          }
          give_back(s.ours, color), give_back(s.depth, depth), give_back(s.world, world);
        }
        us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count();
        c.EndQuery(query);
      });
      g::QueryDataDuration measured;
      if (query->GetData(&measured, sizeof(measured)) && measured.Frequency && turn >= 16) {
        gpu_ms[what].push_back(double(measured.Duration) * 1000.0 / double(measured.Frequency));
        cpu_us[what].push_back(us);
      }
    }
    auto middle = [](std::vector<double>& v) {
      std::sort(v.begin(), v.end());
      return v.empty() ? 0.0 : v[v.size() / 2];
    };
    std::printf("times %ux%u, medians: blur %.3f ms (NativeXRenderer's %.3f), recorded in %.1f us (%.1f); depth of field "
                "%.3f ms (%.3f), recorded in %.1f us (%.1f)\n",
                size.w, size.h, middle(gpu_ms[1]), middle(gpu_ms[0]), middle(cpu_us[1]), middle(cpu_us[0]),
                middle(gpu_ms[3]), middle(gpu_ms[2]), middle(cpu_us[3]), middle(cpu_us[2]));
  }
}

}  // namespace

int main(int argc, char** argv) {
  auto options = bf::render::weather::test::options(argc, argv);
  int rounds = 40;
  uint64_t seed = 1;
  bool timed = false;
  for (size_t i = 0; i < options.rest.size(); ++i) {
    const std::string& a = options.rest[i];
    const bool more = i + 1 < options.rest.size();
    if (a == "--glslang" && more) g_glslang = options.rest[++i];
    else if (a == "--out" && more) g_out = options.rest[++i];
    else if (a == "--rounds" && more) rounds = std::atoi(options.rest[++i].c_str());
    else if (a == "--seed" && more) seed = uint64_t(std::atoll(options.rest[++i].c_str()));
    else if (a == "--times") timed = true;
  }
  Gpu gpu;
  if (!gpu.create(options)) return 2;
  int result = 1;
  {
    Sides sides;
    if (!set_up(gpu, sides)) return 2;
    Random random{std::mt19937_64(seed)};
    Totals totals;
    for (int i = 0; i < rounds; ++i) {
      test_blur(gpu, sides, random, i, totals);
      test_dof(gpu, sides, random, i, totals);
    }
    expect(g_reference_errors == 0, "NativeXRenderer said no error");
    // What is let go is freed once the GPU passed it, and nothing else holds on.
    sides.blur.release(), sides.dof.release();
    gpu.wait();
    bool drained = false;
    for (int i = 0; i < 3 && !drained; ++i) {
      gpu.frame([](g::IDeviceContext&) {});
      drained = sides.passes.drained();
    }
    expect(drained, "everything is let go when the effects are off");
    std::printf("seed %llu: %d blurs (%d changed the picture, %d could be left out), %d depths of field (%d changed it)\n",
                (unsigned long long)seed, totals.blur, totals.changed, totals.still, totals.dof, totals.dof_changed);
    if (timed) times(gpu, sides, random);
    gpu.wait();
    sides.blur.release(), sides.dof.release();
    sides.passes.destroy();
    result = 0;
  }
  const int finish = gpu.finish();
  return result ? result : finish;
}
