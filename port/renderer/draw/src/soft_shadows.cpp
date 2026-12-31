// The sun's soft shadows on the native draw (soft_shadows.h).
#include "soft_shadows.h"

#include <cmath>
#include <cstring>

namespace bf::render::draw {

SoftShadowMode soft_shadow_mode(const char* setting) {
  if (!setting) return SoftShadowMode::kOff;
  if (std::strcmp(setting, "soft") == 0) return SoftShadowMode::kSoft;
  if (std::strcmp(setting, "softer") == 0) return SoftShadowMode::kSofter;
  return SoftShadowMode::kOff;
}

const char* soft_shadow_mode_name(SoftShadowMode mode) {
  switch (mode) {
    case SoftShadowMode::kSoft:
      return "soft";
    case SoftShadowMode::kSofter:
      return "softer";
    default:
      return "off";
  }
}

void SoftShadows::listed(const LightShader& row, uint32_t stage, const uint32_t* constants,
                         const uint64_t (&bitmap)[4], uint64_t frame) {
  auto used = [&](uint32_t reg) { return reg < 255 && (bitmap[reg >> 6] & (uint64_t(1) << (reg & 63))); };
  auto at = [&](uint32_t reg) { return constants + 4 * size_t(reg); };
  const LightShader* const r = &row;
  // The cascades and the camera's place from one draw: its pixel shader tells the camera of the transforms its vertex
  // shader got. Once a frame, from a draw of the world's (its camera not at 0).
  if (stage && used(r->camera) && draw_shadow_valid_) {
    float camera[3];
    std::memcpy(camera, at(r->camera), sizeof(camera));
    if (map_frame_ != frame && std::abs(camera[0]) + std::abs(camera[1]) + std::abs(camera[2]) > 1.0f) {
      pending_ = true;
      ++stats_.taken;
      // In a frame that never binds a shadow map (a night under closed clouds) every draw comes here with the same ones.
      if (made_ && taken_ == draw_shadow_number_ && made_mode_ == mode_ && made_fetch_ == fetch_constant_) {
        stats_.updates += values_[0][3] != 0.0f;
        return;
      }
      std::memcpy(cascades_, draw_shadow_, sizeof(cascades_));
      float before[4][4];
      std::memcpy(before, values_, sizeof(before));
      update();
      changes_ += std::memcmp(before, values_, sizeof(before)) != 0;
      made_ = true, made_mode_ = mode_, made_fetch_ = fetch_constant_, taken_ = draw_shadow_number_;
    }
  }
  // What receives shadows: the three cascades' transforms, three rows each, at the constant, +4 and +8.
  if (!stage && r->shadow < 245 && used(r->shadow) && used(r->shadow + 4u) && used(r->shadow + 8u)) {
    // Most draws of a frame have the same ones. They are compared with what stands here and written only when they are
    // others: written at every draw and read again at once, in pieces of another size, the processor had to wait until
    // all that was written before was out, the draw's constants for the card too (0.2 ms of a frame at night).
    bool other = false;
    for (uint32_t i = 0; i < 3; ++i) other |= std::memcmp(draw_shadow_[i], at(r->shadow + 4 * i), sizeof(draw_shadow_[i])) != 0;
    if (other) {
      for (uint32_t i = 0; i < 3; ++i) std::memcpy(draw_shadow_[i], at(r->shadow + 4 * i), sizeof(draw_shadow_[i]));
      ++draw_shadow_number_;
    }
    draw_shadow_valid_ = true;
  }
}

void SoftShadows::bound(uint32_t stage, uint32_t fetch_constant, uint64_t frame) {
  if (!pending_ || stage != 1 || fetch_constant != 0) return;
  pending_ = false;
  map_frame_ = frame;
  ++stats_.noted;
}

// Per cascade, depth units per uv unit and per metre, from the rows' lengths: the cascades are orthographic, so a row's
// length is its units per metre. In NativeXRenderer's order of operations, in floats.
void SoftShadows::update() {
  std::memset(values_, 0, sizeof(values_));
  if (fetch_constant_ == UINT32_MAX) return;
  const float penumbra = mode_ == SoftShadowMode::kSoft     ? kSoftPenumbra
                         : mode_ == SoftShadowMode::kSofter ? kSofterPenumbra
                                                            : 0.0f;
  if (!(penumbra > 0.0f)) return;
  float depth_per_uv[3], depth_per_metre[3];
  for (int i = 0; i < 3; ++i) {
    const float(*rows)[4] = cascades_[i];
    const float uv = std::sqrt(rows[0][0] * rows[0][0] + rows[0][1] * rows[0][1] + rows[0][2] * rows[0][2]);
    const float depth = std::sqrt(rows[2][0] * rows[2][0] + rows[2][1] * rows[2][1] + rows[2][2] * rows[2][2]);
    if (!(uv > 1e-7f) || !(depth > 1e-9f) || !std::isfinite(uv + depth)) return;  // no cascades yet: the game's edge
    depth_per_uv[i] = depth / uv, depth_per_metre[i] = depth;
  }
  for (int i = 0; i < 3; ++i) values_[0][i] = depth_per_uv[i], values_[1][i] = depth_per_metre[i];
  values_[0][3] = 1.0f;
  values_[1][3] = penumbra;
  values_[2][0] = kSoftFarthest, values_[2][1] = kSoftSlope, values_[2][2] = kSoftSmallestTexels,
  values_[2][3] = kSoftLargestTexels;
  ++stats_.updates;
}

}  // namespace bf::render::draw
