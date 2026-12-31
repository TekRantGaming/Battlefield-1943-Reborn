// See game_sky.h. The rules are NativeXRenderer 0.4.8.12's (draw.cpp; MIT, Copyright (c) 2026 Gustavo Garcia).
#include "game_sky.h"

#include <cstring>

namespace bf::render::weather {

namespace {

// The game's view (NativeXRenderer's Battlefield 1943 profile). The clouds' shaders draw other things into other sizes.
constexpr uint32_t kViewWidth = 1280, kViewHeight = 720;
constexpr size_t kMostShapes = 64;

}  // namespace

bool GameSky::paints_sky(uint64_t ps) {
  switch (ps) {
    case features::kSkyDomePixel:
    case features::kSkyDomeHalfPixel:
    case 0x471C5A0705715DB7ull:  // Wake Island's tint
    case 0x10FA030CD9308DE2ull:  // and its painted clouds
    case 0xE20CB2628975A77Dull:  // painted clouds, and effects
    case 0x1CE8C9384750D860ull:  // the other maps'
    case 0x062964B870D68445ull:
    case 0x1106AB346E573399ull:
      return true;
    default:
      return false;
  }
}

bool GameSky::dome_camera(float m[4][4]) const {
  if (dome_frame_ != frame_) return false;
  std::memcpy(m, dome_, sizeof(dome_));
  return true;
}

bool GameSky::keep(const features::DrawStart& d) {
  if (d.vertex_hash == features::kSkyDomeVertex) {
    if (d.vertex_registers) {
      std::memcpy(dome_, d.vertex_registers, sizeof(dome_));
      dome_frame_ = frame_;
    }
    since_dome_ = 0;
    ++counts_.domes;
  } else if (since_dome_ != kNever) {
    ++since_dome_;
  }
  if (!left_out_ || !d.pixel_shader) return true;

  if (d.pixel_hash == features::kSkyDomePixel || d.pixel_hash == features::kSkyDomeHalfPixel) {
    ++counts_.dome_out;
    return false;
  }
  if (d.color0_width != kViewWidth || d.color0_height != kViewHeight) return true;
  const std::pair<uint64_t, uint32_t> shape{d.vertex_hash, d.vertex_count()};
  const uint32_t name = uint32_t(((shape.first ^ shape.second) * 0x9E3779B97F4A7C15ull) >> 55);
  uint64_t& bits = shape_bits_[name >> 6];
  const uint64_t bit = uint64_t(1) << (name & 63);
  switch (d.pixel_hash) {
    case 0x471C5A0705715DB7ull:
    case 0x10FA030CD9308DE2ull:
    case 0x1106AB346E573399ull:
    case 0x1CE8C9384750D860ull:
    case 0x062964B870D68445ull:
      if (shapes_.size() < kMostShapes) shapes_.insert(shape), bits |= bit;
      ++counts_.shapes_out;
      return false;
    default:
      break;
  }
  // D201, D608: another shader draws one of those shapes after the dome.
  if (since_dome_ == kNever || !(bits & bit) || !shapes_.count(shape)) return true;
  if (since_dome_ > 24 && dome_frame_ != frame_) return true;
  ++counts_.others_out;
  return false;
}

}  // namespace bf::render::weather
