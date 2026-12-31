// SPDX-License-Identifier: MIT OR Apache-2.0
// See palms.h. From NativeXRenderer (MIT, LICENSE-NativeXRenderer beside this file).
#include "palms.h"

#include <chrono>
#include <cmath>

#include "../../draw/src/targets.h"

namespace bf::render::event {

namespace {
// The palms' two vertex shaders (far and near); each gives the bark texture's place in another interpolator.
constexpr uint64_t kPalmFar = 0x7F9C4510A49E9322ull, kPalmNear = 0x0964981094716FD4ull;
constexpr size_t kMostDraws = 512, kMostTrunks = 256;

float clock_seconds() {
  static const auto start = std::chrono::steady_clock::now();
  return float(std::fmod(std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count(), 3600.0));
}
}  // namespace

void Palms::keep(const draw::HostDraws& draws, const features::DrawInfo& info, Part part) {
  if (part == kNone || (info.vertex_hash != kPalmFar && info.vertex_hash != kPalmNear) || !info.main_view || !info.depth_write ||
      !info.color_count || !info.vertex_registers) {
    return;
  }
  // Its world matrix is in c16 to c18: the foot, and the axis it stands along. The same palm drawn again (another
  // depth partition): once.
  if (part == kTrunk && places_.size() < 6 * kMostTrunks) {
    const float* const c = info.vertex_registers;
    const float p[6] = {c[16 * 4 + 3], c[17 * 4 + 3], c[18 * 4 + 3], c[16 * 4 + 1], c[17 * 4 + 1], c[18 * 4 + 1]};
    bool again = false;
    for (size_t i = 0; i + 5 < places_.size() && !again; i += 6)
      again = std::abs(places_[i] - p[0]) < 0.3f && std::abs(places_[i + 2] - p[2]) < 0.3f;
    if (!again) places_.insert(places_.end(), p, p + 6);
  }
  Kept kept{{}, part, info.vertex_hash == kPalmNear};
  if (kept_.size() < kMostDraws && draws.recorded(kept.draw)) kept_.push_back(kept), ++counts_.kept;
}

uint32_t Palms::draw(gfx::IRenderDevice& device, gfx::IDeviceContext& context, draw::HostDraws& draws,
                     const draw::Target& color, const draw::Target& depth) {
  uint32_t drawn = 0;
  const VkCommandBuffer cmd = context.command_buffer();
  // With host MSAA the palms' draws went into the targets' twins, so theirs again does (the caller brought them up to
  // date): else into the images.
  const bool twins = color.msaa && depth.msaa && color.msaa_samples > 1 && color.msaa_samples == depth.msaa_samples;
  if (cmd && !kept_.empty() && far_.make(device, "xmas_palm_ps") && near_.make(device, "xmas_palm_near_ps")) {
    draw::DrawOver over;
    over.who = "the palms' bulbs";
    over.color = twins ? color.msaa.attachment : color.attachment, over.color_format = color.format;
    over.depth = twins ? depth.msaa.attachment : depth.attachment, over.depth_format = depth.format;
    over.samples = twins ? color.msaa_samples : 1;
    over.width = color.width, over.height = color.height;
    over.write_mask = 0x7;
    over.keep_open = true;
    draw::BlendTarget add{};
    add.enable = 1;
    add.src = add.dst = add.dst_alpha = VK_BLEND_FACTOR_ONE;
    add.src_alpha = VK_BLEND_FACTOR_ZERO;
    add.op = add.op_alpha = VK_BLEND_OP_ADD;
    add.write_mask = 0x7;
    over.blend = &add;
    float push[12] = {};
    push[0] = clock_seconds();
    push[1] = 2.0f;  // (the game lights its world about twice as bright as the sky's measure)
    push[10] = 0.35f;
    over.push = push, over.push_size = sizeof(push);
    for (const Kept& k : kept_) {
      // The trunk's: 3 strings, one turn a unit of v, 6 bulbs a unit. The crown's: two rings of bulbs.
      const bool crown = k.part == kCrown;
      (k.near ? near_ : far_).into(over);
      push[4] = crown ? 2.0f : 3.0f, push[5] = crown ? 0.0f : 1.0f, push[6] = crown ? 8.0f : 6.0f;
      push[8] = crown ? 0.09f : 0.10f, push[9] = crown ? 0.11f : 0.13f;
      const draw::DrawResult result = draws.replay(cmd, k.draw, over);
      drawn += weather::was_drawn(result);
      counts_.waiting += result == draw::DrawResult::kCompiling;
    }
    draws.end_pass(cmd);
  }
  kept_.clear();
  counts_.drawn += drawn;
  return drawn;
}

}  // namespace bf::render::event
