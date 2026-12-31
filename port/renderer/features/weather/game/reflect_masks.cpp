// See reflect_masks.h. The rules are NativeXRenderer 0.4.8.12's (draw.cpp and renderer.cpp; MIT, Copyright (c) 2026
// Gustavo Garcia).
#include "reflect_masks.h"

#include "../../api/feature_switch.h"

namespace bf::render::weather {

namespace {
constexpr size_t kMostDraws = 4096;  // a frame, for each of the two
// Steps of the depth toward the eye: far off, the depth of a draw drawn again misses what is kept by a rounding.
constexpr int32_t kSeaBias = 8;

// What a draw's blending leaves of what lies under it, as the factor of its first target; false for one that covers nothing
// (light added) or all (then its depth says so).
bool leaves(const draw::BlendTarget& blend) {
  return blend.enable && blend.op == VK_BLEND_OP_ADD &&
         (blend.dst == VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA || blend.dst == VK_BLEND_FACTOR_SRC_ALPHA);
}
// Whether a draw reads the picture itself: the hot air over a fire draws what is behind it once more, a little bent. It covers
// nothing. Counted as smoke it laid the game's bare water over the finished one. (Smoke reads the depth, at most.)
bool bends(const draw::RecordedDraw& draw) {
  for (uint32_t i = 0; i < draw.sampled_count; ++i) {
    const draw::ResolvedTexture* read = draw.sampled[i].texture;
    if (!read || draw.sampled[i].packed || read->shadow || read->data || read->cube) continue;
    const VkFormat format = read->view_format();
    const bool depth = (format >= VK_FORMAT_D16_UNORM && format <= VK_FORMAT_D32_SFLOAT_S8_UINT) || format == VK_FORMAT_R32_SFLOAT;
    if (!depth && read->guest_width * 2 >= draw.guest_width && read->guest_height * 2 >= draw.guest_height) return true;
  }
  return false;
}
}  // namespace

void ReflectMasks::drawn(draw::HostDraws& draws, const features::DrawInfo& info, uint32_t classes) {
  if (sea_done_ && sea_.on && !(classes & (features::kClassSea | features::kClassWeapon | features::kClassHud)) &&
      (classes & features::kClassOutputSized)) {
    // (0: the mirror gives way to whatever was drawn over the sea, as the original's.)
    static const bool keeps = features::feature_on("BF_FEATURES_SEA_SMOKE");
    draw::RecordedDraw over;
    if (keeps && draws.recorded(over) && over.pixel && !over.state.depth_write && leaves(over.state.targets[0])) {
      if (over_sea_.size() >= kMostDraws) over_whole_ = false;
      else if (!bends(over)) over_sea_.push_back(over);
    }
  }
  Mask* const mask = sea_.on && (classes & features::kClassSea)       ? &sea_
                     : glass_.on && (classes & features::kClassGlass) ? &glass_
                                                                       : nullptr;
  if (!mask || !(classes & features::kClassOutputSized) || !info.vertex_textures.empty()) return;
  draw::RecordedDraw draw;
  if (mask->kept.size() < kMostDraws && draws.recorded(draw)) mask->kept.push_back(draw);
}

// Each draw as the game drew it, with its own shader and textures, but only what it leaves of what is under it is kept. Its
// depth is compared as the game did.
bool ReflectMasks::draw_cover(VkCommandBuffer cmd, draw::HostDraws& draws, draw::DrawOver over) {
  bool whole = over_whole_;
  over.who = "what lies over the sea";
  over.fragment = VK_NULL_HANDLE, over.set_layout = VK_NULL_HANDLE, over.set = VK_NULL_HANDLE;
  over.own_pixel = true;
  over.write_mask = VK_COLOR_COMPONENT_G_BIT;
  over.depth_compare = draw::DrawOver::kKeep;
  over.change_bias = false;
  for (const draw::RecordedDraw& each : over_sea_) {
    draw::BlendTarget left{};
    left.enable = 1;
    left.src = left.src_alpha = VK_BLEND_FACTOR_ZERO;
    left.dst = left.dst_alpha = each.state.targets[0].dst;
    left.op = left.op_alpha = VK_BLEND_OP_ADD;
    left.write_mask = VK_COLOR_COMPONENT_G_BIT;
    over.blend = &left;
    const draw::DrawResult result = draws.replay(cmd, each, over);
    whole &= was_drawn(result) || result == draw::DrawResult::kEmptyViewport || result == draw::DrawResult::kEmptyScissor;
    sea_.counts.waiting += result == draw::DrawResult::kCompiling;
  }
  return whole;
}

gfx::ITextureView* ReflectMasks::draw(Mask& mask, const char* name, gfx::IRenderDevice& device,
                                      gfx::IDeviceContext& context, draw::HostDraws& draws, uint32_t width,
                                      uint32_t height, gfx::ITexture* depth, const draw::Target* target) {
  const VkCommandBuffer cmd = context.command_buffer();
  gfx::TextureDesc desc;
  desc.Name = name;
  desc.Type = gfx::RESOURCE_DIM_TEX_2D;
  desc.Width = width, desc.Height = height;
  desc.Format = target ? gfx::TEX_FORMAT_RG32_FLOAT : gfx::TEX_FORMAT_R32_FLOAT;
  desc.BindFlags = gfx::BIND_RENDER_TARGET | gfx::BIND_SHADER_RESOURCE;
  draw::DrawOver over;
  over.who = name;
  uint32_t drawn = 0;
  if (!mask.kept.empty() && program_.make(device, "depth_mask_ps") &&
      mask.target.begin(device, context, draws, desc, depth, target, over)) {
    program_.into(over);
    // The nearest stays: the depth grows toward the eye.
    draw::BlendTarget nearest{};
    nearest.enable = 1;
    nearest.src = nearest.dst = nearest.src_alpha = nearest.dst_alpha = VK_BLEND_FACTOR_ONE;
    nearest.op = nearest.op_alpha = VK_BLEND_OP_MAX;
    nearest.write_mask = VK_COLOR_COMPONENT_R_BIT;
    over.blend = &nearest;
    over.write_mask = VK_COLOR_COMPONENT_R_BIT;
    over.depth_compare = VK_COMPARE_OP_GREATER_OR_EQUAL;
    over.change_bias = target != nullptr;
    over.bias_constant = kSeaBias;
    for (const draw::RecordedDraw& each : mask.kept) {
      const draw::DrawResult result = draws.replay(cmd, each, over);
      drawn += was_drawn(result);
      mask.counts.waiting += result == draw::DrawResult::kCompiling;
    }
    if (target && drawn) covered_ = draw_cover(cmd, draws, over);
    mask.target.end(context, draws);
  }
  mask.kept.clear();
  if (!drawn) return nullptr;
  mask.counts.drawn += drawn;
  ++mask.counts.masks;
  return mask.target.read();
}

gfx::ITextureView* ReflectMasks::sea(gfx::IRenderDevice& device, gfx::IDeviceContext& context, draw::HostDraws& draws,
                                     gfx::ITexture* depth, const draw::Target& target) {
  covered_ = false;
  if (!depth || target.msaa) {
    sea_.kept.clear();
    return nullptr;
  }
  return draw(sea_, "the sea's mask", device, context, draws, target.width, target.height, depth, &target);
}

gfx::ITextureView* ReflectMasks::glass(gfx::IRenderDevice& device, gfx::IDeviceContext& context, draw::HostDraws& draws,
                                       uint32_t width, uint32_t height) {
  return draw(glass_, "the glass's mask", device, context, draws, width, height, nullptr, nullptr);
}

void ReflectMasks::take_after_sea(gfx::IRenderDevice& device, gfx::IDeviceContext& context, gfx::ITexture* color,
                                  uint64_t frame) {
  const gfx::TextureDesc& now = color->GetDesc();
  if (!after_ || after_->GetDesc().Width != now.Width || after_->GetDesc().Height != now.Height ||
      after_->GetDesc().Format != now.Format) {
    gfx::TextureDesc desc;
    desc.Name = "the picture after the sea";
    desc.Type = gfx::RESOURCE_DIM_TEX_2D;
    desc.Width = now.Width, desc.Height = now.Height;
    desc.Format = now.Format;
    desc.BindFlags = gfx::BIND_SHADER_RESOURCE;
    after_.Release();
    device.CreateTexture(desc, nullptr, &after_);
    if (!after_) return;
  }
  constexpr auto kTransition = gfx::RESOURCE_STATE_TRANSITION_MODE_TRANSITION;
  context.SetRenderTargets(0, nullptr, nullptr, kTransition);
  context.CopyTexture(gfx::CopyTextureAttribs(color, kTransition, after_, kTransition));
  after_frame_ = frame;
  // What was drawn over it before is in that picture.
  over_sea_.clear();
  sea_done_ = over_whole_ = true;
  ++sea_.counts.after;
}

void ReflectMasks::release(draw::HostDraws* draws) {
  present();
  sea_.target.release(draws);
  glass_.target.release(draws);
  program_.release(draws);
  after_.Release();
  after_frame_ = ~0ull;
}

}  // namespace bf::render::weather
