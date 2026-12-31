// The test of the GPU layer of the sky and the weather (features/weather/gfx): small passes with results worked out by
// hand, read back. It finds a barrier left out, a set or a uniform buffer's piece used again too early, a picture upside
// down, a level or a layer missed, and a thing destroyed while the GPU still uses it.
//
// Usage: bf_weather_gfx_test [--no-validation] [--device N]
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <thread>

#include "harness.h"

using namespace bf::render;
using namespace bf::render::gfx;
using namespace bf::render::weather::test;

namespace {

bool close_to(float a, float b, float by = 1e-3f) { return std::fabs(a - b) <= by; }

RefCntAutoPtr<IBuffer> uniform(IRenderDevice& d, uint32_t size) {
  BufferDesc desc;
  desc.Name = "test constants";
  desc.Size = size;
  desc.Usage = USAGE_DYNAMIC;
  desc.BindFlags = BIND_UNIFORM_BUFFER;
  desc.CPUAccessFlags = CPU_ACCESS_WRITE;
  RefCntAutoPtr<IBuffer> out;
  d.CreateBuffer(desc, nullptr, &out);
  return out;
}

void put(IDeviceContext& c, IBuffer* buffer, const void* data, size_t size) {
  void* p = nullptr;
  c.MapBuffer(buffer, MAP_WRITE, MAP_FLAG_DISCARD, p);
  expect(p != nullptr, "a dynamic buffer maps");
  if (p) std::memcpy(p, data, size);
  c.UnmapBuffer(buffer, MAP_WRITE);
}

RefCntAutoPtr<ITexture> texture(IRenderDevice& d, uint32_t w, uint32_t h, TEXTURE_FORMAT format, BIND_FLAGS bind,
                                uint32_t mips = 1, RESOURCE_DIMENSION type = RESOURCE_DIM_TEX_2D, uint32_t layers = 1) {
  TextureDesc desc;
  desc.Name = "test texture";
  desc.Type = type;
  desc.Width = w, desc.Height = h, desc.ArraySize = layers;
  desc.Format = format;
  desc.MipLevels = mips;
  desc.BindFlags = bind;
  if (mips != 1) desc.MiscFlags = MISC_TEXTURE_FLAG_GENERATE_MIPS;
  RefCntAutoPtr<ITexture> out;
  d.CreateTexture(desc, nullptr, &out);
  expect(out != nullptr, "a texture is made");
  return out;
}

RefCntAutoPtr<IPipelineState> compute(IRenderDevice& d, const char* name, bool twice = false) {
  RefCntAutoPtr<IShader> cs = shader(d, weather::extra_shaders(), name);
  ComputePipelineStateCreateInfo info;
  info.PSODesc.Name = name;
  info.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC;
  info.pCS = cs;
  const SpecializationConstant special[] = {{"SC_TWICE", twice}, {"SC_NOT_THERE", 1}};
  info.pSpecializationConstants = special, info.NumSpecializationConstants = 2;
  RefCntAutoPtr<IPipelineState> out;
  d.CreateComputePipelineState(info, &out);
  expect(out != nullptr, std::string("pipeline ") + name);
  return out;
}

void set(IShaderResourceBinding* srb, SHADER_TYPE type, const char* name, IDeviceObject* object) {
  IShaderResourceVariable* v = srb->GetVariableByName(type, name);
  expect(v != nullptr, std::string("variable ") + name);
  if (v) v->Set(object);
}

const auto kMode = RESOURCE_STATE_TRANSITION_MODE_TRANSITION;

void test_fill(Gpu& g) {
  auto target = texture(g.gfx, 70, 33, TEX_FORMAT_RGBA16_FLOAT, BIND_SHADER_RESOURCE | BIND_UNORDERED_ACCESS);
  auto constants = uniform(g.gfx, 32);
  for (int twice = 0; twice < 2; ++twice) {
    auto pso = compute(g.gfx, "gfx_fill", twice);
    RefCntAutoPtr<IShaderResourceBinding> srb;
    pso->CreateShaderResourceBinding(&srb, true);
    set(srb, SHADER_TYPE_COMPUTE, "FillConstants", constants);
    set(srb, SHADER_TYPE_COMPUTE, "g_out", target->GetDefaultView(TEXTURE_VIEW_UNORDERED_ACCESS));
    expect(srb->GetVariableByName(SHADER_TYPE_COMPUTE, "g_not_there") == nullptr, "an unused name gives no variable");
    const float k[8] = {1.0f, 2.0f, 3.0f, 4.0f, 0.25f, 0.0f, 0.0f, 0.0f};
    g.frame([&](IDeviceContext& c) {
      put(c, constants, k, sizeof(k));
      c.SetPipelineState(pso);
      c.CommitShaderResources(srb, kMode);
      c.DispatchCompute(DispatchComputeAttribs(9, 5, 1));
    });
    Picture p;
    expect(read(g, target, p), "the filled image is read");
    bool right = p.width == 70 && p.height == 33;
    const float by = twice ? 2.0f : 1.0f;
    for (uint32_t y = 0; right && y < p.height; ++y)
      for (uint32_t x = 0; x < p.width; ++x)
        right &= close_to(p.at(x, y)[0], (1.0f + 0.25f * float(x + 100 * y)) * by, 1.0f) && close_to(p.at(x, y)[3], 4.0f * by);
    expect(right, twice ? "the fill with its constant on" : "the fill");
  }
}

// Forty dispatches that each read what the last one wrote, with their uniform buffer mapped forty times.
void test_barriers(Gpu& g) {
  constexpr uint32_t kCount = 4096, kTurns = 40;
  BufferDesc desc;
  desc.Name = "test counts";
  desc.Size = kCount * 4;
  desc.BindFlags = BIND_UNORDERED_ACCESS | BIND_SHADER_RESOURCE;
  desc.Mode = BUFFER_MODE_RAW;
  std::vector<uint32_t> first(kCount);
  for (uint32_t i = 0; i < kCount; ++i) first[i] = i;
  RefCntAutoPtr<IBuffer> a, b, staging;
  const BufferData data(first.data(), first.size() * 4);
  g.gfx.CreateBuffer(desc, &data, &a);
  g.gfx.CreateBuffer(desc, nullptr, &b);
  desc.Usage = USAGE_STAGING, desc.CPUAccessFlags = CPU_ACCESS_READ, desc.BindFlags = BIND_NONE;
  g.gfx.CreateBuffer(desc, nullptr, &staging);
  auto constants = uniform(g.gfx, 16);
  auto pso = compute(g.gfx, "gfx_count");
  RefCntAutoPtr<IShaderResourceBinding> srb;
  pso->CreateShaderResourceBinding(&srb, true);
  set(srb, SHADER_TYPE_COMPUTE, "CountConstants", constants);
  set(srb, SHADER_TYPE_COMPUTE, "Counts", a->GetDefaultView(BUFFER_VIEW_UNORDERED_ACCESS));
  set(srb, SHADER_TYPE_COMPUTE, "Turned", b->GetDefaultView(BUFFER_VIEW_UNORDERED_ACCESS));
  uint32_t shift = 0;
  for (uint32_t frame = 0; frame < 2; ++frame) {
    const auto before = g.gfx.stats;
    g.frame([&](IDeviceContext& c) {
      c.SetPipelineState(pso);
      for (uint32_t turn = 0; turn < kTurns; ++turn) {
        const uint32_t k[4] = {turn & 1u, turn * 3u + 1u, 0, 0};
        shift += k[1];
        put(c, constants, k, sizeof(k));
        c.CommitShaderResources(srb, kMode);
        c.DispatchCompute(DispatchComputeAttribs(kCount / 64, 1, 1));
      }
      c.CopyBuffer(a, 0, kMode, staging, 0, kCount * 4, kMode);
    });
    if (frame) expect(g.gfx.stats.sets_written == before.sets_written, "the second frame writes no descriptor set");
    expect(g.gfx.stats.barrier_calls - before.barrier_calls <= kTurns + 2, "one barrier call a dispatch at most");
  }
  bool right = false;
  g.frame([&](IDeviceContext& c) {
    const uint32_t* p = nullptr;
    void* raw = nullptr;
    c.MapBuffer(staging, MAP_READ, MAP_FLAG_DO_NOT_WAIT, raw);
    p = static_cast<const uint32_t*>(raw);
    right = p != nullptr;
    for (uint32_t i = 0; right && i < kCount; ++i) right &= p[i] == (i + shift) % kCount + 2 * kTurns;
    if (p) c.UnmapBuffer(staging, MAP_READ);
  });
  expect(right, "eighty dispatches in a chain count right");
}

struct Paint {
  RefCntAutoPtr<IPipelineState> pso;
  RefCntAutoPtr<IShaderResourceBinding> srb;
  RefCntAutoPtr<IBuffer> constants;
};

Paint make_paint(Gpu& g, TEXTURE_FORMAT format, bool blend) {
  Paint p;
  RefCntAutoPtr<IShader> vs = shader(g.gfx, weather::extra_shaders(), "gfx_full");
  RefCntAutoPtr<IShader> ps = shader(g.gfx, weather::extra_shaders(), "gfx_paint");
  GraphicsPipelineStateCreateInfo info;
  info.PSODesc.Name = "test paint";
  info.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE;
  ImmutableSamplerDesc samplers[3];
  const char* names[] = {"g_flat", "g_volume", "g_cube"};
  for (int i = 0; i < 3; ++i) {
    samplers[i].ShaderStages = SHADER_TYPE_PIXEL, samplers[i].SamplerOrTextureName = names[i];
    samplers[i].Desc.MinFilter = samplers[i].Desc.MagFilter = samplers[i].Desc.MipFilter =
        i ? FILTER_TYPE_LINEAR : FILTER_TYPE_POINT;
  }
  info.PSODesc.ResourceLayout.ImmutableSamplers = samplers, info.PSODesc.ResourceLayout.NumImmutableSamplers = 3;
  info.pVS = vs, info.pPS = ps;
  info.GraphicsPipeline.NumRenderTargets = 1, info.GraphicsPipeline.RTVFormats[0] = format;
  info.GraphicsPipeline.RasterizerDesc.CullMode = CULL_MODE_NONE;
  info.GraphicsPipeline.DepthStencilDesc.DepthEnable = False;
  if (blend) {
    RenderTargetBlendDesc& b = info.GraphicsPipeline.BlendDesc.RenderTargets[0];
    b.BlendEnable = True, b.SrcBlend = BLEND_FACTOR_ONE, b.DestBlend = BLEND_FACTOR_ONE;
    b.RenderTargetWriteMask = COLOR_MASK_RGB;
  }
  g.gfx.CreateGraphicsPipelineState(info, &p.pso);
  expect(p.pso != nullptr, "pipeline paint");
  p.pso->CreateShaderResourceBinding(&p.srb, true);
  p.constants = uniform(g.gfx, 32);
  set(p.srb, SHADER_TYPE_PIXEL, "PaintConstants", p.constants);
  return p;
}

void paint(IDeviceContext& c, Paint& p, ITextureView* target, uint32_t w, uint32_t h, const float (&k)[8]) {
  put(c, p.constants, k, sizeof(k));
  c.SetRenderTargets(1, &target, nullptr, kMode);
  const Viewport v(0, 0, float(w), float(h));
  c.SetViewports(1, &v, w, h);
  c.SetPipelineState(p.pso);
  c.CommitShaderResources(p.srb, kMode);
  c.Draw(DrawAttribs(3, DRAW_FLAG_NONE));
}

void test_paint(Gpu& g) {
  // A 4 x 4 picture whose texels are told apart, with contents given when it is made, and its second level.
  float texels[4 * 4 * 4], second[2 * 2 * 4];
  for (int i = 0; i < 16; ++i) texels[i * 4] = float(i % 4), texels[i * 4 + 1] = float(i / 4), texels[i * 4 + 2] = 5, texels[i * 4 + 3] = 1;
  for (int i = 0; i < 4; ++i) second[i * 4] = 100.0f + float(i), second[i * 4 + 1] = second[i * 4 + 2] = second[i * 4 + 3] = 0;
  TextureDesc desc;
  desc.Name = "test picture";
  desc.Type = RESOURCE_DIM_TEX_2D;
  desc.Width = desc.Height = 4, desc.MipLevels = 2;
  desc.Format = TEX_FORMAT_RGBA32_FLOAT;
  desc.Usage = USAGE_IMMUTABLE;
  desc.BindFlags = BIND_SHADER_RESOURCE;
  const TextureSubResData levels[] = {{texels, 64}, {second, 32}};
  const TextureData data(levels, 2);
  RefCntAutoPtr<ITexture> picture;
  g.gfx.CreateTexture(desc, &data, &picture);

  auto volume = texture(g.gfx, 8, 8, TEX_FORMAT_R16_FLOAT, BIND_SHADER_RESOURCE | BIND_UNORDERED_ACCESS, 1, RESOURCE_DIM_TEX_3D, 8);
  auto cube = texture(g.gfx, 16, 16, TEX_FORMAT_RGBA16_FLOAT, BIND_SHADER_RESOURCE | BIND_RENDER_TARGET, 1, RESOURCE_DIM_TEX_CUBE, 6);
  auto target = texture(g.gfx, 8, 8, TEX_FORMAT_RGBA16_FLOAT, BIND_SHADER_RESOURCE | BIND_RENDER_TARGET);
  auto fill = compute(g.gfx, "gfx_volume");
  RefCntAutoPtr<IShaderResourceBinding> fill_srb;
  fill->CreateShaderResourceBinding(&fill_srb, true);
  set(fill_srb, SHADER_TYPE_COMPUTE, "g_volume", volume->GetDefaultView(TEXTURE_VIEW_UNORDERED_ACCESS));

  Paint p = make_paint(g, TEX_FORMAT_RGBA16_FLOAT, false), add = make_paint(g, TEX_FORMAT_RGBA16_FLOAT, true);
  for (Paint* one : {&p, &add}) {
    set(one->srb, SHADER_TYPE_PIXEL, "g_flat", picture->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
    set(one->srb, SHADER_TYPE_PIXEL, "g_volume", volume->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
    set(one->srb, SHADER_TYPE_PIXEL, "g_cube", cube->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  }
  ITextureView* rtv = target->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET);
  Picture out;
  g.frame([&](IDeviceContext& c) { paint(c, p, rtv, 8, 8, {0, 0, 0, 0, 0, 0, 0, 0}); });
  read(g, target, out);
  bool right = true;
  for (uint32_t y = 0; y < 8; ++y)
    for (uint32_t x = 0; x < 8; ++x) right &= close_to(out.at(x, y)[0], float(x / 2)) && close_to(out.at(x, y)[1], float(y / 2));
  expect(right, "a full screen draw: the first row is the top one");

  // Two draws in a frame with the same buffer mapped twice, the second one added; the alpha is not written.
  g.frame([&](IDeviceContext& c) {
    const float black[4] = {0, 0, 0, 7};
    c.SetRenderTargets(1, &rtv, nullptr, kMode);
    c.ClearRenderTarget(rtv, black, kMode);
    paint(c, add, rtv, 8, 8, {1, 0, 0, 50, 1, 0, 0, 0});
    paint(c, add, rtv, 8, 8, {0, 30, 0, 50, 1, 0, 0, 0});
  });
  read(g, target, out);
  expect(close_to(out.at(0, 0)[0], 201.0f, 0.2f) && close_to(out.at(7, 7)[0], 207.0f, 0.2f) && close_to(out.at(3, 3)[1], 30.0f) &&
             close_to(out.at(3, 3)[3], 7.0f),
         "a clear, two added draws, the second level, a mask");

  // The volume, the cube with a colour a face, and a texture that was not bound.
  g.frame([&](IDeviceContext& c) {
    c.SetPipelineState(fill);
    c.CommitShaderResources(fill_srb, kMode);
    c.DispatchCompute(DispatchComputeAttribs(2, 2, 2));
    paint(c, p, rtv, 8, 8, {0, 0, 0, 0, 0, 1, 0, 0});
  });
  read(g, target, out);
  expect(close_to(out.at(0, 0)[0], 45.0f, 0.1f) && close_to(out.at(7, 0)[0], 52.0f, 0.1f), "a volume written, then sampled between two slices");
  g.frame([&](IDeviceContext& c) {
    for (uint32_t face = 0; face < 6; ++face) {
      TextureViewDesc v;
      v.ViewType = TEXTURE_VIEW_RENDER_TARGET, v.TextureDim = RESOURCE_DIM_TEX_2D_ARRAY;
      v.FirstArraySlice = face, v.NumArraySlices = 1;
      RefCntAutoPtr<ITextureView> view;
      cube->CreateView(v, &view);
      const float colour[4] = {float(face) + 0.5f, 0, 0, 1};
      ITextureView* raw = view;
      c.SetRenderTargets(1, &raw, nullptr, kMode);
      c.ClearRenderTarget(raw, colour, kMode);
    }
    paint(c, p, rtv, 8, 8, {0, 0, 0, 0, 0, 0, 1, 0});
  });
  read(g, target, out);
  expect(close_to(out.at(4, 4)[0], 1.5f), "a cube's faces cleared through views that are gone, then sampled");
  g.frame([&](IDeviceContext& c) { paint(c, p, rtv, 8, 8, {0.25f, 0, 0, 0, 0, 0, 0, 1}); });
  read(g, target, out);
  expect(close_to(out.at(4, 4)[0], 0.25f), "a texture that was not bound reads as nothing");
}

void test_mips(Gpu& g) {
  auto target = texture(g.gfx, 64, 32, TEX_FORMAT_RGBA16_FLOAT, BIND_SHADER_RESOURCE | BIND_UNORDERED_ACCESS | BIND_RENDER_TARGET, 0);
  expect(target->GetDesc().MipLevels == 7, "a whole chain has 7 levels");
  auto constants = uniform(g.gfx, 32);
  auto pso = compute(g.gfx, "gfx_fill");
  RefCntAutoPtr<IShaderResourceBinding> srb;
  pso->CreateShaderResourceBinding(&srb, true);
  set(srb, SHADER_TYPE_COMPUTE, "FillConstants", constants);
  TextureViewDesc v;
  v.ViewType = TEXTURE_VIEW_UNORDERED_ACCESS, v.NumMipLevels = 1;
  RefCntAutoPtr<ITextureView> first;
  target->CreateView(v, &first);
  set(srb, SHADER_TYPE_COMPUTE, "g_out", first);
  g.frame([&](IDeviceContext& c) {
    const float k[8] = {0, 1, 0, 1, 1, 0, 0, 0};
    put(c, constants, k, sizeof(k));
    c.SetPipelineState(pso);
    c.CommitShaderResources(srb, kMode);
    c.DispatchCompute(DispatchComputeAttribs(8, 4, 1));
    c.GenerateMips(target->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  });
  Picture p;
  read(g, target, p, 1);
  // The mean of (x + 100 y) over two by two texels.
  expect(p.width == 32 && close_to(p.at(3, 2)[0], 6.5f + 450.0f, 0.5f), "the second level is the mean of four texels");
  read(g, target, p, 6);
  expect(p.width == 1 && p.height == 1 && close_to(p.at(0, 0)[1], 1.0f, 0.01f) && close_to(p.at(0, 0)[0], 31.5f + 1550.0f, 4.0f),
         "the last level is the mean of all");
  // Of images of other sizes at once, one without smaller levels among them: each as if it had been made alone.
  auto larger = texture(g.gfx, 256, 128, TEX_FORMAT_RGBA16_FLOAT, BIND_SHADER_RESOURCE | BIND_UNORDERED_ACCESS | BIND_RENDER_TARGET, 0);
  auto again = texture(g.gfx, 256, 128, TEX_FORMAT_RGBA16_FLOAT, BIND_SHADER_RESOURCE | BIND_UNORDERED_ACCESS | BIND_RENDER_TARGET, 0);
  auto single = texture(g.gfx, 16, 16, TEX_FORMAT_RGBA16_FLOAT, BIND_SHADER_RESOURCE | BIND_RENDER_TARGET, 1);
  RefCntAutoPtr<ITextureView> views[2];
  larger->CreateView(v, &views[0]), again->CreateView(v, &views[1]);
  g.frame([&](IDeviceContext& c) {
    const float k[8] = {0, 1, 0, 1, 1, 0, 0, 0};
    put(c, constants, k, sizeof(k));
    c.SetPipelineState(pso);
    for (ITextureView* into : {first.RawPtr(), views[0].RawPtr(), views[1].RawPtr()}) {
      set(srb, SHADER_TYPE_COMPUTE, "g_out", into);
      c.CommitShaderResources(srb, kMode);
      c.DispatchCompute(DispatchComputeAttribs(32, 16, 1));
    }
    ITextureView* const several[] = {target->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE), nullptr,
                                     single->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE), larger->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE)};
    c.GenerateMips(several, 4);
    c.GenerateMips(again->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
    c.GenerateMips(several, 0);
  });
  bool same = larger->GetDesc().MipLevels == 9;
  for (uint32_t level = 0; level < 9; ++level) {
    Picture a, b;
    read(g, larger, a, level), read(g, again, b, level);
    same &= !a.texels.empty() && a.texels == b.texels;
  }
  read(g, target, p, 6);
  expect(same && close_to(p.at(0, 0)[0], 31.5f + 1550.0f, 4.0f), "the levels of several images at once are those of each alone");
}

void test_readback(Gpu& g) {
  auto target = texture(g.gfx, 4, 4, TEX_FORMAT_R32_FLOAT, BIND_SHADER_RESOURCE | BIND_RENDER_TARGET);
  TextureDesc desc;
  desc.Name = "test staging";
  desc.Type = RESOURCE_DIM_TEX_2D;
  desc.Width = desc.Height = 4;
  desc.Format = TEX_FORMAT_R32_FLOAT;
  desc.Usage = USAGE_STAGING, desc.CPUAccessFlags = CPU_ACCESS_READ;
  RefCntAutoPtr<ITexture> staging;
  g.gfx.CreateTexture(desc, nullptr, &staging);
  ITextureView* rtv = target->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET);
  float seen = -1.0f, value = 0.0f;
  int answers = 0;
  bool order = true;
  auto turn = [&] {
    g.submit([&](IDeviceContext& c) {
      MappedTextureSubresource m;
      c.MapTextureSubresource(staging, 0, 0, MAP_READ, MAP_FLAG_DO_NOT_WAIT, nullptr, m);
      if (m.pData) {
        const float now = *static_cast<const float*>(m.pData);
        order &= now >= seen && now < value;
        seen = now, ++answers;
        c.UnmapTextureSubresource(staging, 0, 0);
      }
      const float colour[4] = {value, 0, 0, 0};
      c.SetRenderTargets(1, &rtv, nullptr, kMode);
      c.ClearRenderTarget(rtv, colour, kMode);
      c.CopyTexture(CopyTextureAttribs(target, kMode, staging, kMode));
      value += 1.0f;
    });
  };
  // Far more frames in flight than there are copies: a map never waits and never goes back in time.
  for (int i = 0; i < 40; ++i) turn();
  g.wait();
  // Three in flight, as a game has: every copy is made and each map has one of the last frames'.
  uint64_t points[3] = {};
  bool fresh = true;
  answers = 0;
  for (int i = 0; i < 40; ++i) {
    if (points[i % 3]) g.pool.queue().wait(points[i % 3]);
    turn();
    points[i % 3] = g.pool.queue().mark();
    if (i > 3) fresh &= seen >= value - 5.0f;
  }
  expect(answers == 40 && fresh, "with three frames in flight a map gives a copy of the last four frames");
  g.wait();
  expect(order, "a map gives the newest finished copy, never an older one than before");
  g.frame([&](IDeviceContext& c) {
    MappedTextureSubresource m;
    c.MapTextureSubresource(staging, 0, 0, MAP_READ, MAP_FLAG_DO_NOT_WAIT, nullptr, m);
    seen = m.pData ? *static_cast<const float*>(m.pData) : -1.0f;
    if (m.pData) c.UnmapTextureSubresource(staging, 0, 0);
  });
  expect(seen == 79.0f, "after a wait the map gives the last copy");
}

void test_lifetime(Gpu& g) {
  // Things made, used and let go in the same frame, sixty frames in flight.
  for (int i = 0; i < 60; ++i) {
    g.submit([&](IDeviceContext& c) {
      auto target = texture(g.gfx, 64, 64, TEX_FORMAT_RGBA16_FLOAT, BIND_SHADER_RESOURCE | BIND_UNORDERED_ACCESS);
      auto constants = uniform(g.gfx, 32);
      auto pso = compute(g.gfx, "gfx_fill");
      RefCntAutoPtr<IShaderResourceBinding> srb;
      pso->CreateShaderResourceBinding(&srb, true);
      set(srb, SHADER_TYPE_COMPUTE, "FillConstants", constants);
      set(srb, SHADER_TYPE_COMPUTE, "g_out", target->GetDefaultView(TEXTURE_VIEW_UNORDERED_ACCESS));
      const float k[8] = {};
      put(c, constants, k, sizeof(k));
      c.SetPipelineState(pso);
      c.CommitShaderResources(srb, kMode);
      c.DispatchCompute(DispatchComputeAttribs(8, 8, 1));
    });
  }
  g.wait();
  g.gfx.collect();
  const auto used = g.allocator.stats().used_bytes;
  g.frame([](IDeviceContext&) {});
  g.gfx.collect();
  std::printf("memory after the short lived things: %.1f MiB in use\n", double(used) / 1048576.0);
  expect(!g.device->lost(), "things let go while the GPU used them");
}

void test_time(Gpu& g) {
  if (g.gfx.GetDeviceInfo().Features.DurationQueries != DEVICE_FEATURE_STATE_ENABLED) return;
  auto target = texture(g.gfx, 2048, 2048, TEX_FORMAT_RGBA16_FLOAT, BIND_SHADER_RESOURCE | BIND_UNORDERED_ACCESS);
  auto constants = uniform(g.gfx, 32);
  auto pso = compute(g.gfx, "gfx_fill");
  RefCntAutoPtr<IShaderResourceBinding> srb;
  pso->CreateShaderResourceBinding(&srb, true);
  set(srb, SHADER_TYPE_COMPUTE, "FillConstants", constants);
  set(srb, SHADER_TYPE_COMPUTE, "g_out", target->GetDefaultView(TEXTURE_VIEW_UNORDERED_ACCESS));
  RefCntAutoPtr<IQuery> query;
  g.gfx.CreateQuery(QueryDesc{}, &query);
  QueryDataDuration d;
  expect(!query->GetData(&d, sizeof(d)), "no time before a measure");
  g.frame([&](IDeviceContext& c) {
    const float k[8] = {};
    put(c, constants, k, sizeof(k));
    c.BeginQuery(query);
    c.SetPipelineState(pso);
    c.CommitShaderResources(srb, kMode);
    c.DispatchCompute(DispatchComputeAttribs(256, 256, 1));
    c.EndQuery(query);
  });
  const bool got = query->GetData(&d, sizeof(d));
  const double ms = got && d.Frequency ? 1000.0 * double(d.Duration) / double(d.Frequency) : -1.0;
  std::printf("a fill of 2048 x 2048: %.3f ms\n", ms);
  expect(got && ms > 0.0 && ms < 100.0, "a pass has a time");
}

// Pipelines made ahead: the workers make them in two turns, and the frame's code gets those.
void test_ahead(Gpu& g) {
  using Turn = backend::Pool::Turn;
  backend::Pool& pool = *g.device->pool;
  pool.set_workers({[] {}, [](bool) {}});  // the test works itself
  int programs = 0;
  const auto program = [&](const char* name) { return ++programs, shader(g.gfx, weather::extra_shaders(), name); };
  const std::vector<std::string> recipes = {"1 gfx_fill 0 2 SC_TWICE 0 SC_NOT_THERE 1",
                                            "1 gfx_count 0 2 SC_TWICE 0 SC_NOT_THERE 1"};  // as compute() asks
  g.gfx.make_ahead(recipes, 1, program);
  expect(!g.gfx.ahead_there(true) && !programs, "ahead: nothing is made before a worker comes");
  while (pool.work(Turn::kNext)) {
  }
  expect(g.gfx.ahead_there(true) && !g.gfx.ahead_there() && pool.stats().kept == 1, "ahead: the first ones are there first");
  while (pool.work(Turn::kBehind)) {
  }
  expect(g.gfx.ahead_there() && pool.stats().by_workers == 2, "ahead: then the others");
  expect(g.gfx.asked().empty(), "ahead: a worker's are not among those that were asked for");
  expect(compute(g.gfx, "gfx_fill") && compute(g.gfx, "gfx_count"), "ahead: the frame's code asks for them");
  expect(pool.stats().kept == 2 && g.gfx.asked() == recipes, "ahead: and gets them");
  expect(g.gfx.more_there(), "ahead: nothing more was asked for");
  g.gfx.make_more_ahead({"1 gfx_fill 0 1 SC_TWICE 1"}, program);
  g.gfx.make_more_ahead({"1 gfx_volume 0 0", "1 gfx_count 0 1 SC_TWICE 1"}, program);  // no such switch in it: it is there
  expect(!g.gfx.more_there() && g.gfx.ahead_there(), "ahead: some more later on");
  while (pool.work(Turn::kNext)) {
  }
  expect(g.gfx.more_there() && pool.stats().by_workers == 4, "ahead: and they are there");
  programs = 0;
  g.gfx.make_ahead({"1 gfx_fill 0 1 kNone 7"}, 1, program);
  g.gfx.make_ahead({}, 0, program);
  while (pool.work(Turn::kNext) || pool.work(Turn::kBehind)) {
  }
  expect(!programs && g.gfx.ahead_there(), "ahead: another list takes the place of one that nobody has begun");
  pool.end_workers();
}

}  // namespace

int main(int argc, char** argv) {
  const Options o = options(argc, argv);
  Gpu g;
  if (!g.create(o)) return 2;
  test_ahead(g);  // before the others, whose pipelines stay
  test_fill(g);
  test_barriers(g);
  test_paint(g);
  test_mips(g);
  test_readback(g);
  test_lifetime(g);
  test_time(g);
  return g.finish();
}
