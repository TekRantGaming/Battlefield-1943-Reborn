// The reactive mask of a temporal upscaler (reactive_mask.h).
#include "reactive_mask.h"

namespace bf::render::features::temporal {

namespace {
#include "reactive_spirv.inc"
}  // namespace

using motion::ScreenImage;
using motion::ScreenUse;

bool ReactiveMask::create(motion::ScreenPasses& passes, std::string* error) {
  motion::ScreenProgram p;
  p.name = "reactive mask";
  p.textures = 4;
  p.push_bytes = 32;
  p.pixel = kReactivePs, p.pixel_bytes = sizeof(kReactivePs);
  program_ = passes.add(p, error);
  p = motion::ScreenProgram();
  p.name = "reactive mask shown";
  p.textures = 1;
  p.linear[0] = true;
  p.push_bytes = 16;
  p.pixel = kReactiveShowPs, p.pixel_bytes = sizeof(kReactiveShowPs);
  show_ = passes.add(p, error);
  if (program_ < 0 || show_ < 0) return false;
  if (!passes.prepare(program_, kFormat)) {
    if (error) *error = "the pipeline of the reactive mask could not be made";
    return false;
  }
  passes_ = &passes;
  return true;
}

void ReactiveMask::release() {
  if (!passes_) return;
  passes_->retire(before_);
  passes_->retire(mask_);
}

bool ReactiveMask::keep(VkCommandBuffer cmd, ScreenImage& color) {
  if (!passes_ || !passes_->make(before_, color.width, color.height, color.format,
                                 VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, "before the effects")) {
    return false;
  }
  passes_->use(cmd, {{&color, ScreenUse::kCopyFrom}, {&before_, ScreenUse::kCopyTo}});
  passes_->copy(cmd, color, before_);
  return true;
}

bool ReactiveMask::make(VkCommandBuffer cmd, ScreenImage& color, bool with_kept, ScreenImage* weapon,
                        const ScreenImage* sea, const Amounts& amounts) {
  if (!passes_ || !passes_->make(mask_, color.width, color.height, kFormat,
                                 VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, "reactive mask")) {
    return false;
  }
  const auto fits = [&](const ScreenImage* i) { return i && i->sampled && i->width == color.width && i->height == color.height; };
  const bool kept = with_kept && fits(&before_) && before_.format == color.format;
  if (!fits(weapon)) weapon = nullptr;
  if (!fits(sea)) sea = nullptr;
  passes_->use(cmd, {{&color, ScreenUse::kSample}, {&mask_, ScreenUse::kDraw}});
  if (kept) passes_->use(cmd, {{&before_, ScreenUse::kSample}});
  if (weapon) passes_->use(cmd, {{weapon, ScreenUse::kSample}});
  const float k[8] = {amounts.scale, amounts.most, amounts.sea, 0.0f, float(kept), float(weapon != nullptr), float(sea != nullptr), 0.0f};
  // (What there is none of is not read: the picture stands in, so that every binding is set.)
  return passes_->draw(cmd, program_, mask_, color.width, color.height,
                       {&color, kept ? &before_ : &color, weapon ? weapon : &color, sea ? sea : &color}, k, false);
}

bool ReactiveMask::show(VkCommandBuffer cmd, ScreenImage& target) {
  if (!passes_ || !mask_.image) return false;
  const float k[4] = {1.0f / float(target.width), 1.0f / float(target.height), 0.0f, 0.0f};
  passes_->use(cmd, {{&mask_, ScreenUse::kSample}, {&target, ScreenUse::kDraw}});
  return passes_->draw(cmd, show_, target, target.width, target.height, {&mask_}, k, false);
}

}  // namespace bf::render::features::temporal
