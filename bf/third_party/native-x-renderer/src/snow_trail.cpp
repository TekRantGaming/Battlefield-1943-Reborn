// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™): the MIT License or Apache-2.0 (LICENSE-WeatherSphere.md).
//
// NativeXRenderer - the snow's trail field (D501): see snow_trail.h.
#include "snow_trail.h"

#include <rex/logging.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

using namespace Diligent;

namespace native_x_renderer {

namespace {
constexpr int kCaps = 16;  // capsules a stamp dispatch (TRAIL_CAPS in kSnowTrailCS)
constexpr float kMargin = 12.5f;  // m off the middle before the field moves (measured: jumps of about 13 m)
}  // namespace

struct SnowTrail::Params {
  float mode[4] = {};
  float area[4] = {};
  float field[4] = {};
  float count[4] = {};
  float cap[kCaps * 3][4] = {};
};

bool SnowTrail::Init(IRenderDevice* device, IShader* cs) {
  if (failed_) return false;
  if (pso_) return true;
  device_ = device;
  cs_ = cs;
  if (!device_ || !cs_) {
    failed_ = true;
    return false;
  }
  for (int i = 0; i < 2; ++i) {
    TextureDesc d;
    d.Name = "NativeXRenderer snow trail field";
    d.Type = RESOURCE_DIM_TEX_2D;
    d.Width = d.Height = kSize;
    d.Format = TEX_FORMAT_R8_UNORM;
    d.BindFlags = BIND_SHADER_RESOURCE | BIND_UNORDERED_ACCESS;
    device_->CreateTexture(d, nullptr, &field_[i]);
  }
  BufferDesc b;
  b.Name = "NativeXRenderer snow trail params";
  b.Size = sizeof(Params);
  b.Usage = USAGE_DYNAMIC;
  b.BindFlags = BIND_UNIFORM_BUFFER;
  b.CPUAccessFlags = CPU_ACCESS_WRITE;
  device_->CreateBuffer(b, nullptr, &params_);
  ComputePipelineStateCreateInfo info;
  info.PSODesc.Name = "NativeXRenderer snow trail field";
  info.PSODesc.PipelineType = PIPELINE_TYPE_COMPUTE;
  info.pCS = cs_;
  SamplerDesc point;
  point.MinFilter = point.MagFilter = point.MipFilter = FILTER_TYPE_POINT;
  point.AddressU = point.AddressV = point.AddressW = TEXTURE_ADDRESS_CLAMP;
  ImmutableSamplerDesc samplers[] = {{SHADER_TYPE_COMPUTE, "fieldIn", point}};
  info.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC;
  info.PSODesc.ResourceLayout.ImmutableSamplers = samplers;
  info.PSODesc.ResourceLayout.NumImmutableSamplers = 1;
  if (field_[0] && field_[1] && params_) device_->CreateComputePipelineState(info, &pso_);
  if (pso_) pso_->CreateShaderResourceBinding(&srb_, true);
  if (!srb_) {
    REXLOG_ERROR("[native_x_renderer] D501: no snow trail field");
    failed_ = true;
    Release();
    return false;
  }
  REXLOG_INFO("[native_x_renderer] D501: the snow's trail field: {}x{} texels of {:.1f} cm (R8), resting {:.3f}", kSize,
              kSize, kCell * 100.0f, kResting);
  return true;
}

void SnowTrail::Release() {
  srb_.Release(), pso_.Release(), params_.Release();
  field_[0].Release(), field_[1].Release();
  made_ = false, touched_ = false;
}

ITextureView* SnowTrail::View() const {
  return made_ && field_[now_] ? field_[now_]->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE) : nullptr;
}

std::array<float, 4> SnowTrail::Place() const {
  if (!made_) return {0.0f, 0.0f, kCell, 0.0f};
  return {float(corner_[0]), float(corner_[1]), kCell, float(kSize)};
}

// Reads field_[now_], writes the other over the area; `whole` (the area is all of it): the other becomes the field.
// Otherwise the area is copied back so field_[now_] stays the whole field.
void SnowTrail::Dispatch(IDeviceContext* context, const Params& p, int x0, int y0, int w, int h, bool whole) {
  if (w <= 0 || h <= 0) return;
  {
    void* data = nullptr;
    context->MapBuffer(params_, MAP_WRITE, MAP_FLAG_DISCARD, data);
    if (!data) return;
    std::memcpy(data, &p, sizeof(p));
    context->UnmapBuffer(params_, MAP_WRITE);
  }
  const int next = 1 - now_;
  auto set = [&](const char* name, IDeviceObject* object) {
    if (auto* v = srb_->GetVariableByName(SHADER_TYPE_COMPUTE, name)) v->Set(object);
  };
  set("TrailParams", params_);
  set("fieldIn", field_[now_]->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  set("fieldOut", field_[next]->GetDefaultView(TEXTURE_VIEW_UNORDERED_ACCESS));
  context->SetPipelineState(pso_);
  context->CommitShaderResources(srb_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  context->DispatchCompute(DispatchComputeAttribs((w + 7) / 8, (h + 7) / 8, 1));
  if (whole) {
    now_ = next;
    return;
  }
  CopyTextureAttribs copy(field_[next], RESOURCE_STATE_TRANSITION_MODE_TRANSITION, field_[now_],
                          RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  Box box(uint32_t(x0), uint32_t(x0 + w), uint32_t(y0), uint32_t(y0 + h));
  copy.pSrcBox = &box;
  copy.DstX = uint32_t(x0), copy.DstY = uint32_t(y0);
  context->CopyTexture(copy);
}

void SnowTrail::Update(IDeviceContext* context, const float eye[3], float falling, bool cover) {
  if (!pso_ || !context) return;
  const auto now = std::chrono::steady_clock::now();
  if (first_.time_since_epoch().count() == 0) first_ = now;
  const float ex = eye[0] / kCell, ez = eye[2] / kCell;
  if (!std::isfinite(ex) || !std::isfinite(ez) || std::abs(ex) > 1e7f || std::abs(ez) > 1e7f) return;
  const int half = int(kSize / 2);
  Params p;
  p.mode[1] = kResting;
  p.field[0] = float(kSize), p.field[1] = kCell;
  auto whole = [&](int job) {
    p.mode[0] = float(job);
    p.area[0] = 0, p.area[1] = 0, p.area[2] = float(kSize), p.area[3] = float(kSize);
    p.field[2] = float(corner_[0]), p.field[3] = float(corner_[1]);
    Dispatch(context, p, 0, 0, int(kSize), int(kSize), true);
  };
  if (!made_) {
    corner_[0] = int(std::floor(ex)) - half, corner_[1] = int(std::floor(ez)) - half;
    whole(3), whole(3);
    made_ = true, touched_ = false;
  }
  // (Moved by whole texels once the eye is 12.5 m off the middle: the old texel at new + shift.)
  const float margin = kMargin / kCell;
  if (std::abs(ex - float(corner_[0] + half)) > margin || std::abs(ez - float(corner_[1] + half)) > margin) {
    const int nx = int(std::floor(ex)) - half, nz = int(std::floor(ez)) - half;
    p.mode[2] = float(nx - corner_[0]), p.mode[3] = float(nz - corner_[1]);
    corner_[0] = nx, corner_[1] = nz;
    if (touched_) whole(0);
    p.mode[2] = p.mode[3] = 0.0f;
  }
  // NXR_TRAIL_TEST=<seconds> (a developer's, D501's check while nothing else stamps it): at that many seconds after the
  // field was made, a set of prints round the eye: in each of four ways 3 to 9 m out, a pair of tyre ruts 1.6 m apart
  // and a line of a walker's steps beside them.
  static const double test_at = [] {
    const char* v = std::getenv("NXR_TRAIL_TEST");
    return v ? std::atof(v) : -1.0;
  }();
  if (test_at >= 0.0 && !test_done_ && std::chrono::duration<double>(now - first_).count() >= test_at && cover) {
    test_done_ = true;
    for (int way = 0; way < 4; ++way) {
      const float a = 0.785398f + 1.570796f * float(way);
      const float fx = std::cos(a), fz = std::sin(a), sx = -fz, sz = fx;
      for (int side = -1; side <= 1; side += 2) {  // the tyres: 1.6 m apart, 0.3 m wide, 6 m long
        Capsule c;
        const float o = 0.8f * float(side);
        c.from[0] = eye[0] + fx * 3.0f + sx * o, c.from[1] = eye[2] + fz * 3.0f + sz * o;
        c.to[0] = eye[0] + fx * 9.0f + sx * o, c.to[1] = eye[2] + fz * 9.0f + sz * o;
        c.width = 0.3f, c.noise_offset = 0.13f * float(way * 2 + side + 1);
        Stamp(c);
      }
      for (int step = 0; step < 8; ++step) {  // the walker: a foot every 0.75 m, the two 0.38 m apart, 2.2 m to the side
        Capsule c;
        const float d = 3.0f + 0.75f * float(step), o = 2.2f + (step % 2 ? 0.19f : -0.19f);
        c.from[0] = eye[0] + fx * d + sx * o, c.from[1] = eye[2] + fz * d + sz * o;
        c.to[0] = eye[0] + fx * (d + 0.12f) + sx * o, c.to[1] = eye[2] + fz * (d + 0.12f) + sz * o;
        // (The kit's foot: 0.18 m x U(0.5, 1) of 1.25 x 1.87.)
        c.width = 0.18f * 1.25f * 1.87f * (0.75f + 0.25f * float((step * 7 + way) % 3) / 2.0f);
        c.piling = 0.5f + 0.5f * float((step * 5 + way) % 4) / 3.0f;
        c.noise_offset = 0.37f * float(step + 8 * way);
        Stamp(c);
      }
    }
    REXLOG_INFO("[native_x_renderer] D501: NXR_TRAIL_TEST: {} test prints stamped round {:.1f} {:.1f}", queued_.size(),
                eye[0], eye[2]);
  }
  // The stamps, sixteen capsules a dispatch over their box.
  if (!queued_.empty()) {
    for (size_t i = 0; i < queued_.size(); i += kCaps) {
      const size_t n = std::min<size_t>(kCaps, queued_.size() - i);
      float lo[2] = {1e9f, 1e9f}, hi[2] = {-1e9f, -1e9f};
      Params s = p;
      s.mode[0] = 1.0f;
      s.count[0] = float(n);
      s.field[2] = float(corner_[0]), s.field[3] = float(corner_[1]);
      for (size_t j = 0; j < n; ++j) {
        const Capsule& c = queued_[i + j];
        const float ax = c.from[0] / kCell - float(corner_[0]), az = c.from[1] / kCell - float(corner_[1]);
        const float bx = c.to[0] / kCell - float(corner_[0]), bz = c.to[1] / kCell - float(corner_[1]);
        const float w = c.width / kCell;
        const float r = (w + std::hypot(bx - ax, bz - az)) * c.quad_scale * 0.75f + 2.0f;
        lo[0] = std::min({lo[0], ax - r, bx - r}), lo[1] = std::min({lo[1], az - r, bz - r});
        hi[0] = std::max({hi[0], ax + r, bx + r}), hi[1] = std::max({hi[1], az + r, bz + r});
        float* q = s.cap[j * 3];
        q[0] = ax, q[1] = az, q[2] = bx, q[3] = bz;
        q = s.cap[j * 3 + 1];
        q[0] = w, q[1] = c.quad_scale, q[2] = c.curve, q[3] = c.noise;
        q = s.cap[j * 3 + 2];
        q[0] = c.piling, q[1] = c.smooth, q[2] = c.fraction, q[3] = c.noise_offset;
      }
      const int x0 = std::clamp(int(std::floor(lo[0])), 0, int(kSize)), y0 = std::clamp(int(std::floor(lo[1])), 0, int(kSize));
      const int x1 = std::clamp(int(std::ceil(hi[0])), 0, int(kSize)), y1 = std::clamp(int(std::ceil(hi[1])), 0, int(kSize));
      s.area[0] = float(x0), s.area[1] = float(y0), s.area[2] = float(x1 - x0), s.area[3] = float(y1 - y0);
      Dispatch(context, s, x0, y0, x1 - x0, y1 - y0, false);
    }
    queued_.clear();
    touched_ = true;
    ticks_since_stamp_ = 0;
    last_tick_ = now;
  }
  if (!touched_) return;
  // The timed fade (one pass every 15 s / speed, speed 1 to 5 by the snowfall cubed, for 45 ticks after the last
  // stamp); with no cover left, the tick clears the field instead.
  const float fall = std::clamp(falling, 0.0f, 1.0f);
  const float speed = 1.0f + 4.0f * fall * fall * fall;
  if (std::chrono::duration<float>(now - last_tick_).count() >= 15.0f / speed) {
    last_tick_ = now;
    if (!cover) {
      whole(3);
      touched_ = false;
    } else if (ticks_since_stamp_ < 45) {
      ++ticks_since_stamp_;
      p.count[1] = 3.75e-5f * float(kSize);  // (the kit's radii: 1 to 4 x 3.75e-5 of the field)
      whole(2);
      if (ticks_since_stamp_ >= 45) touched_ = true;  // (what is left stays, as in the original)
    }
  }
}

}  // namespace native_x_renderer
