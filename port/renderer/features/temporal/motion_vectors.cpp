// The motion vectors and the depth of a temporal upscaler (motion_vectors.h).
#include "motion_vectors.h"

namespace bf::render::features::temporal {

namespace {
#include "temporal_spirv.inc"
constexpr VkImageUsageFlags kDrawn = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
}  // namespace

const uint32_t* moved_pixel_shader(size_t& bytes) {
  bytes = sizeof(kMovedPs);
  return kMovedPs;
}

using motion::ScreenImage;
using motion::ScreenUse;

struct MotionVectors::Constants {  // shaders/view_constants.glsl
  float reprojection[16];          // by columns
  float size[4];
  float slice[4];
};

bool MotionVectors::create(motion::ScreenPasses& passes, std::string* error) {
  motion::ScreenProgram p;
  p.textures = 1;
  p.push_bytes = sizeof(Constants);
  p.second = kDepth;
  p.name = "motion vectors of the camera";
  p.pixel = kViewPs, p.pixel_bytes = sizeof(kViewPs);
  world_ = passes.add(p, error);
  p.name = "motion vectors of the weapon";
  p.push_bytes = 0;
  p.pixel = kWeaponPs, p.pixel_bytes = sizeof(kWeaponPs);
  weapon_ = passes.add(p, error);
  p = motion::ScreenProgram();
  p.name = "motion vectors shown";
  p.textures = 1;
  p.push_bytes = 16;
  p.pixel = kShowPs, p.pixel_bytes = sizeof(kShowPs);
  show_ = passes.add(p, error);
  if (world_ < 0 || weapon_ < 0 || show_ < 0) return false;
  if (!passes.prepare(world_, kMotion) || !passes.prepare(weapon_, kMotion)) {
    if (error) *error = "the pipelines of the motion vectors could not be made";
    return false;
  }
  passes_ = &passes;
  return true;
}

void MotionVectors::release() {
  if (!passes_) return;
  passes_->retire(motion_);
  passes_->retire(depth_);
}

bool MotionVectors::world(VkCommandBuffer cmd, ScreenImage& depth, const Moving::View& view, const Mat4d* reprojection,
                          const float (&jitter)[2]) {
  if (!passes_ || !passes_->make(motion_, depth.width, depth.height, kMotion, kDrawn, "motion vectors") ||
      !passes_->make(depth_, depth.width, depth.height, kDepth, kDrawn, "upscaler depth")) {
    return false;
  }
  Constants k{};
  for (int r = 0; r < 4 && reprojection; ++r) {
    for (int c = 0; c < 4; ++c) k.reprojection[c * 4 + r] = float((*reprojection)[size_t(r * 4 + c)]);
  }
  k.size[0] = float(depth.width), k.size[1] = float(depth.height), k.size[2] = reprojection ? 1.0f : 0.0f;
  k.slice[0] = view.z_min;
  k.slice[1] = view.z_max != view.z_min ? view.z_max : view.z_min + 1.0f;
  k.slice[2] = jitter[0], k.slice[3] = jitter[1];
  passes_->use(cmd, {{&depth, ScreenUse::kSample}, {&motion_, ScreenUse::kDraw}, {&depth_, ScreenUse::kDraw}});
  return passes_->draw(cmd, world_, motion_, depth.width, depth.height, {&depth}, &k, false, &depth_);
}

bool MotionVectors::weapon(VkCommandBuffer cmd, ScreenImage& depth) {
  if (!passes_ || !motion_.image || motion_.width != depth.width || motion_.height != depth.height) return false;
  passes_->use(cmd, {{&depth, ScreenUse::kSample}, {&motion_, ScreenUse::kDraw}, {&depth_, ScreenUse::kDraw}});
  return passes_->draw(cmd, weapon_, motion_, depth.width, depth.height, {&depth}, nullptr, true, &depth_);
}

bool MotionVectors::show(VkCommandBuffer cmd, ScreenImage& target) {
  if (!passes_ || !motion_.image) return false;
  const float k[4] = {float(motion_.width) / float(target.width), float(motion_.height) / float(target.height), 0, 0};
  passes_->use(cmd, {{&motion_, ScreenUse::kSample}, {&target, ScreenUse::kDraw}});
  return passes_->draw(cmd, show_, target, target.width, target.height, {&motion_}, k, false);
}

}  // namespace bf::render::features::temporal
