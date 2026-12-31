// The motion blur of the main 3D view (motion_blur.h). The rules and the shaders are NativeXRenderer 0.4.8.12's
// (motion_blur.cpp, MIT, Copyright (c) 2026 Gustavo Garcia: NOTICE); the code is ours.
#include "motion_blur.h"

#include <algorithm>
#include <cmath>

namespace bf::render::features::motion {

namespace {

#include "motion_spirv.inc"

constexpr VkImageUsageFlags kDrawn = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
constexpr VkImageUsageFlags kCopied = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;

bool usable(const MotionBlur::Inputs& in) {
  return in.color && in.depth && in.width && in.height && in.depth_width && in.depth_height && in.strength > 0.0f;
}

}  // namespace

const uint32_t* moved_pixel_shader(size_t& bytes) {
  bytes = sizeof(kMovedPs);
  return kMovedPs;
}

const uint32_t* screen_vertex_shader(size_t& bytes) {
  bytes = sizeof(kScreenVs);
  return kScreenVs;
}

MotionBlur::Constants MotionBlur::constants(const Inputs& in) {
  Constants k{};
  for (int r = 0; r < 4; ++r) {
    for (int c = 0; c < 4; ++c) {
      k.reprojection[r * 4 + c] =
          in.reprojection ? float((*in.reprojection)[size_t(c * 4 + r)]) : (r == c ? 1.0f : 0.0f);
    }
  }
  k.size[0] = float(in.width), k.size[1] = float(in.height);
  k.size[2] = float(in.depth_width), k.size[3] = float(in.depth_height);
  k.depth[0] = in.z_min;
  k.depth[1] = in.z_max != in.z_min ? in.z_max : in.z_min + 1.0f;
  k.depth[2] = in.reprojection ? 1.0f : 0.0f;
  k.depth[3] = in.world ? 1.0f : 0.0f;
  // A frame's motion at an exposure of a sixtieth of a second at full strength.
  const float frame = std::clamp(in.seconds, 1.0f / 1000.0f, 1.0f / 15.0f);
  k.blur[0] = in.strength * (1.0f / 60.0f) / frame;
  k.blur[1] = float(in.height) * 0.06f;
  k.blur[2] = float(std::clamp(in.taps, 4, 32));
  return k;
}

bool MotionBlur::still(const Inputs& in) {
  if (!in.reprojection) return true;
  // The shaders take floats: the identity once rounded moves no point by more than a float's error, far under the
  // three quarters of a pixel that a blur needs.
  for (int r = 0; r < 4; ++r) {
    for (int c = 0; c < 4; ++c) {
      if (std::abs((*in.reprojection)[size_t(r * 4 + c)] - (r == c ? 1.0 : 0.0)) > 1e-9) return false;
    }
  }
  return true;
}

bool MotionBlur::create(ScreenPasses& passes, std::string* error) {
  ScreenProgram p;
  p.textures = 2;
  p.push_bytes = sizeof(Constants);
  p.name = "motion blur velocity";
  p.pixel = kVelocityPs;
  p.pixel_bytes = sizeof(kVelocityPs);
  velocity_ = passes.add(p, error);
  p.name = "motion blur";
  p.pixel = kBlurPs;
  p.pixel_bytes = sizeof(kBlurPs);
  p.linear[0] = true;
  blur_ = passes.add(p, error);
  p = ScreenProgram();
  p.name = "motion blur world depth";
  p.pixel = kDepthCopyPs;
  p.pixel_bytes = sizeof(kDepthCopyPs);
  p.textures = 1;
  copy_ = passes.add(p, error);
  if (velocity_ < 0 || blur_ < 0 || copy_ < 0) return false;
  if (!passes.prepare(velocity_, kVectorFormat) || !passes.prepare(copy_, VK_FORMAT_R32_SFLOAT)) {
    if (error) *error = "the motion blur's pipelines could not be made";
    return false;
  }
  passes_ = &passes;
  return true;
}

void MotionBlur::release() {
  if (!passes_) return;
  passes_->retire(vectors_);
  passes_->retire(source_);
  passes_->retire(world_);
}

bool MotionBlur::copy_depth(VkCommandBuffer cmd, ScreenImage& depth) {
  if (!passes_ ||
      !passes_->make(world_, depth.width, depth.height, VK_FORMAT_R32_SFLOAT, kDrawn, "motion blur world depth")) {
    return false;
  }
  passes_->use(cmd, {{&depth, ScreenUse::kSample}, {&world_, ScreenUse::kDraw}});
  return passes_->draw(cmd, copy_, world_, world_.width, world_.height, {&depth}, nullptr, false);
}

bool MotionBlur::camera(VkCommandBuffer cmd, const Inputs& in) {
  if (!passes_ || !usable(in)) return false;
  if (!passes_->make(vectors_, in.depth->width, in.depth->height, kVectorFormat, kDrawn, "motion blur vectors") ||
      !passes_->make(source_, in.color->width, in.color->height, in.color->format, kCopied, "motion blur source") ||
      !passes_->prepare(blur_, in.color->format)) {
    return false;
  }
  const Constants k = constants(in);
  ScreenImage* world = in.world ? in.world : in.depth;
  if (in.world) {
    passes_->use(cmd, {{in.depth, ScreenUse::kSample}, {in.world, ScreenUse::kSample}, {&vectors_, ScreenUse::kDraw}});
  } else {
    passes_->use(cmd, {{in.depth, ScreenUse::kSample}, {&vectors_, ScreenUse::kDraw}});
  }
  return passes_->draw(cmd, velocity_, vectors_, vectors_.width, vectors_.height, {in.depth, world}, &k, false);
}

bool MotionBlur::blur(VkCommandBuffer cmd, const Inputs& in) {
  if (!passes_ || !usable(in) || !vectors_.image || !source_.image) return false;
  const Constants k = constants(in);
  passes_->use(cmd, {{in.color, ScreenUse::kCopyFrom}, {&source_, ScreenUse::kCopyTo}});
  passes_->copy(cmd, *in.color, source_);
  passes_->use(cmd, {{&source_, ScreenUse::kSample}, {&vectors_, ScreenUse::kSample}, {in.color, ScreenUse::kDraw}});
  return passes_->draw(cmd, blur_, *in.color, in.color->width, in.color->height, {&source_, &vectors_}, &k, false);
}

}  // namespace bf::render::features::motion
