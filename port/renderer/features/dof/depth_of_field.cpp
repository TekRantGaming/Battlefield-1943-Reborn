// The depth of field while the player aims (depth_of_field.h). The rules, the numbers and the shaders are
// NativeXRenderer 0.4.8.12's (dof.cpp, MIT, Copyright (c) 2026 Gustavo Garcia: NOTICE); the code is ours.
#include "depth_of_field.h"

#include <algorithm>

namespace bf::render::features::dof {

using motion::ScreenProgram;
using motion::ScreenUse;

namespace {

#include "dof_spirv.inc"

constexpr VkImageUsageFlags kDrawn = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;

constexpr uint32_t half_of(uint32_t size) { return (size + 1) / 2; }

}  // namespace

DepthOfField::Constants DepthOfField::constants(const Inputs& in) {
  const float half_width = float(half_of(in.width)), half_height = float(half_of(in.height));
  const float radius = float(in.height) * 0.011f * in.strength * in.blend;
  return {{float(in.width), float(in.height), float(in.depth_width), float(in.depth_height)},
          // Sharp from 0.7 m on (a front sight), the most blur at 0.15 m and nearer (the back of the gun at the eye).
          {0.7f, 0.15f, radius, float(std::clamp(in.taps, 8, 128))},
          {half_width, half_height, 1.0f / half_width, 1.0f / half_height},
          // None within 26% of the height of the middle, where the sights line up; whole from 40%.
          {0.26f, 0.40f, float(in.show), 0.0f}};
}

bool DepthOfField::create(ScreenPasses& passes, std::string* error) {
  ScreenProgram p;
  p.push_bytes = sizeof(Constants);
  p.name = "depth of field half size";
  p.pixel = kDofHalfPs;
  p.pixel_bytes = sizeof(kDofHalfPs);
  p.textures = 2;
  half_pass_ = passes.add(p, error);
  p.name = "depth of field gather";
  p.pixel = kDofGatherPs;
  p.pixel_bytes = sizeof(kDofGatherPs);
  p.textures = 1;
  p.linear[0] = true;
  gather_ = passes.add(p, error);
  p.name = "depth of field fill";
  p.pixel = kDofFillPs;
  p.pixel_bytes = sizeof(kDofFillPs);
  fill_ = passes.add(p, error);
  p.name = "depth of field over the view";
  p.pixel = kDofCompositePs;
  p.pixel_bytes = sizeof(kDofCompositePs);
  p.textures = 2;
  p.over = true;
  over_ = passes.add(p, error);
  if (half_pass_ < 0 || gather_ < 0 || fill_ < 0 || over_ < 0) return false;
  for (const int pass : {half_pass_, gather_, fill_}) {
    if (passes.prepare(pass, kHalfFormat)) continue;
    if (error) *error = "the depth of field's pipelines could not be made";
    return false;
  }
  passes_ = &passes;
  return true;
}

void DepthOfField::release() {
  if (!passes_) return;
  passes_->retire(half_);
  passes_->retire(blur_);
}

bool DepthOfField::apply(VkCommandBuffer cmd, const Inputs& in) {
  if (!passes_ || !in.color || !in.depth || !in.width || !in.height || !in.depth_width || !in.depth_height ||
      in.blend <= kLeastBlend) {
    return false;
  }
  const uint32_t width = half_of(in.width), height = half_of(in.height);
  if (!passes_->prepare(over_, in.color->format) ||
      !passes_->make(half_, width, height, kHalfFormat, kDrawn, "depth of field half size") ||
      !passes_->make(blur_, width, height, kHalfFormat, kDrawn, "depth of field blur")) {
    return false;
  }
  const Constants k = constants(in);
  // The colour and the radius at half size; the gather into the blur; the fill back into the half size image, whose
  // colour is not needed any more; the result over the view.
  passes_->use(cmd, {{in.color, ScreenUse::kSample}, {in.depth, ScreenUse::kSample}, {&half_, ScreenUse::kDraw}});
  if (!passes_->draw(cmd, half_pass_, half_, width, height, {in.color, in.depth}, &k, false)) return false;
  passes_->use(cmd, {{&half_, ScreenUse::kSample}, {&blur_, ScreenUse::kDraw}});
  if (!passes_->draw(cmd, gather_, blur_, width, height, {&half_}, &k, false)) return false;
  passes_->use(cmd, {{&blur_, ScreenUse::kSample}, {&half_, ScreenUse::kDraw}});
  if (!passes_->draw(cmd, fill_, half_, width, height, {&blur_}, &k, false)) return false;
  passes_->use(cmd, {{&half_, ScreenUse::kSample}, {in.color, ScreenUse::kDraw}});
  return passes_->draw(cmd, over_, *in.color, in.width, in.height, {&half_, in.depth}, &k, true);
}

}  // namespace bf::render::features::dof
