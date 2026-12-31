// See wet_copy_set.h. The rules are NativeXRenderer 0.4.8.14's (MIT, Copyright (c) 2026 Gustavo Garcia).
#include "wet_copy_set.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "../common.h"

namespace bf::render::weather {

using namespace gfx;

namespace {

constexpr size_t kMost = 64;             // copies at a time
constexpr uint64_t kKeepFrames = 300;    // a copy nobody drew with for so long goes
constexpr double kStep = 0.0165;         // seconds between two of a copy's pictures: 60 a second
// Ours: from how many metres a pixel a vehicle's drops are smaller than it and their runs are only seen as a sheen, and
// how often its copies are made then: 15 times a second, and 4 times.
constexpr float kFar = 0.012f, kFarther = 0.05f;
constexpr double kFarStep = 0.0655, kFartherStep = 0.249;
constexpr float kShowSteps = 256.0f;  // Ours: from dry to wet: a step moves no colour by more than one level
constexpr double kShowRests = 0.5;    // and so many seconds after the last new number it is the number told
constexpr uint64_t kReliefFrames = 120;  // a relief that is not back after so long does not come

}  // namespace

// In steps each copy is half a step off at the most, and no two have their steps in the same frame.
float WetCopySet::show_for(uint64_t id) const {
  const double turn = 0.6180339887 * double(id);
  const float phase = float(turn - std::floor(turn));
  if (!switches_.in_steps || now_ - show_since_ >= kShowRests * (1.0 + phase)) return show_;
  return std::clamp((std::floor(show_ * kShowSteps + phase) + 0.5f - phase) / kShowSteps, 0.0f, 1.0f);
}

void WetCopySet::present(float count, float show, bool on, const Switches& switches, double now) {
  ++frame_;
  now_ = now;
  if (show != show_) show_since_ = now;
  count_ = count, show_ = show;
  if (switches.surface_model != switches_.surface_model || switches.beads_metric != switches_.beads_metric ||
      switches.beads_3d != switches_.beads_3d || switches.plain != switches_.plain) {
    for (const std::unique_ptr<Copy>& c : copies_) c->anew(false);
  }
  switches_ = switches;
  due_ = false;
  for (auto it = copies_.begin(); it != copies_.end();) {
    Copy& c = **it;
    if (c.used + kKeepFrames < frame_) {
      bake_.forget(c.id);
      it = copies_.erase(it);
      continue;
    }
    // Its texture is there for sure only while draws bind it.
    if (c.asked && c.used + 1 != frame_) c.asked = false;
    due_ |= on && c.asked;
    ++it;
  }
}

WetCopySet::Given WetCopySet::ask(const Asked& a) {
  Copy* copy = nullptr;
  for (const std::unique_ptr<Copy>& c : copies_) {
    if (c->texture == a.texture) copy = c.get();
  }
  if (!copy) {
    if (copies_.size() >= kMost) return {};
    copy = copies_.emplace_back(std::make_unique<Copy>()).get();
    copy->id = next_id_++;
    copy->texture = a.texture;
  }
  if (!copy->told) copy->told = true, copy->skin = a.skin, copy->vehicle = a.vehicle, copy->relief_map = a.relief_map;
  copy->used = frame_;
  if (!copy->picture.same(a.picture)) copy->picture = a.picture, copy->failed = 0, copy->anew(true);
  if (a.skin && !copy->skin) copy->skin = true, copy->anew(false);
  const VkImageView view = copy->copy.view();
  // One whose picture is the same at any time waits for another wetness, down to the last bit of it. (While that
  // builds or dries NativeXRenderer makes it in every frame, here it keeps to the others' 60 a second.)
  const double step = !switches_.far_slower || !a.vehicle || a.pixel < kFar ? kStep : a.pixel < kFarther ? kFarStep : kFartherStep;
  const bool later = std::abs(now_ - copy->seconds) > step;
  const float show = show_for(copy->id);
  const bool changed = copy->timeless == 1
                           ? later && (copy->count != count_ || copy->show != show)
                           : later || std::abs(copy->count - count_) > 0.02f || std::abs(copy->show - show) > 0.03f;
  copy->asked |= copy->failed < 3 && (!view || changed);
  return {view, copy->id};
}

void WetCopySet::load(const draw::HostTexture* texture, VkImage image, bool another) {
  for (const std::unique_ptr<Copy>& c : copies_) {
    // A new image can have the handle of one that is gone.
    c->copy.forget(image);
    if (c->texture != texture) continue;
    c->anew(true);
    // Another picture at the place of the old one, as in the next map of a match: another model may show it.
    if (another) {
      bake_.forget(c->id);
      c->id = next_id_++;
      c->told = false;
    }
  }
}

// The relief that was asked for, once the GPU is past it.
void WetCopySet::read_relief(Copy& c, IDeviceContext& context) {
  Relief& r = c.relief;
  if (r.state != Relief::kAsked || frame_ < r.asked + 2) return;
  MappedTextureSubresource mapped;
  context.MapTextureSubresource(r.staging, 0, 0, MAP_READ, MAP_FLAG_DO_NOT_WAIT, nullptr, mapped);
  if (mapped.pData) {
    std::memcpy(r.rgb, mapped.pData, sizeof(r.rgb));
    r.state = Relief::kKnown;
  } else if (frame_ > r.asked + kReliefFrames) {
    r.state = Relief::kNone;
  }
  context.UnmapTextureSubresource(r.staging, 0, 0);
  if (r.state != Relief::kAsked) r.staging.Release();
}

void WetCopySet::make(Sky& sky, IRenderDevice& device, IDeviceContext& context) {
  due_ = false;
  std::vector<ITextureView*> levels;
  std::vector<Copy*> drawn;
  // In turns: they come due together, and the frame after makes none. Then half of their pixels waits for that one, once,
  // and from then on they are due in different frames by themselves.
  const auto pixels = [](const Copy& c) { return uint64_t(c.picture.width) * c.picture.height * (c.vehicle ? 4 : 1); };
  uint64_t half = ~uint64_t(0), taken = 0;
  if (switches_.in_turns && last_make_ + 1 < frame_) {
    half = 0;
    for (const std::unique_ptr<Copy>& c : copies_) half += c->asked ? pixels(*c) : 0;
    half = (half + 1) / 2;
  }
  last_make_ = frame_;
  for (const std::unique_ptr<Copy>& entry : copies_) {
    Copy& c = *entry;
    if (!c.asked) continue;
    if (taken >= half && c.copy.view() && !c.waited) {
      c.waited = true;
      continue;
    }
    taken += pixels(c);
    c.asked = c.waited = false;
    // A feature's picture can have gone since the draw.
    Picture now_there;
    if (c.picture.number && (!pictures_(c.picture.view, now_there) || !now_there.same(c.picture))) continue;
    const uint32_t more = c.vehicle ? 2 : 1;  // a vehicle's drops are small in its large picture
    ITextureView* const from = c.copy.source(device, c.picture);
    ITexture* const to =
        from ? c.copy.target(device, c.picture.width * more, c.picture.height * more,
                             c.picture.skin ? TEX_FORMAT_RGBA16_FLOAT : TEX_FORMAT_RGBA8_UNORM, "a wet texture")
             : nullptr;
    if (!to) {
      ++c.failed;
      continue;
    }
    if (!c.copy.view()) c.kept = {};  // another image, with nothing in it yet
    const float show = show_for(c.id);
    const bool surfaces = switches_.surface_model || switches_.beads_metric;
    Sky::WetSurface surface;
    if (surfaces) {
      WetBake::Baked baked;
      if (bake_.get(device, c.id, baked)) {
        surface.a = baked.place, surface.b = baked.facing;
        std::copy(std::begin(baked.down), std::end(baked.down), surface.down);
        surface.uv_per_metre = baked.uv_per_metre, surface.version = baked.version;
      }
      surface.eye[3] = switches_.controls_clear && c.vehicle ? 1.0f : 0.0f;
      surface.weapon = !c.vehicle;
      surface.layers[0] = count_;
      surface.mode = !switches_.surface_model ? 3 : switches_.beads_3d ? 2 : 1;
    }
    read_relief(c, context);
    Relief& r = c.relief;
    int timeless = 0;
    if (!sky.WetCopy(&context, from, to, count_, show, false, now_, c.skin, c.vehicle, c.relief_map,
                     surfaces ? &surface : nullptr, r.state == Relief::kKnown ? r.rgb : nullptr, &timeless, &c.kept, &levels)) {
      if (++c.failed == 3) warn("wet: a texture's wet copy cannot be made");
      continue;
    }
    if (timeless < 0) {
      if (r.state == Relief::kNotAsked && sky.WetRelief(&context, from, r.staging)) {
        r.state = Relief::kAsked, r.asked = frame_;
      } else if (r.state == Relief::kNone) {
        timeless = 0;
      }
    }
    drawn.push_back(&c);
    c.count = count_, c.show = show, c.seconds = now_, c.timeless = timeless;
    ++made_;
    still_ += timeless == 1;
  }
  // The smaller levels of all of them side by side: the card waits after each level once, not once for each copy.
  context.GenerateMips(levels.data(), levels.size());
  for (Copy* c : drawn) c->copy.finish(context);
}

ITexture* WetCopySet::made_for(const draw::HostTexture* texture) const {
  for (const std::unique_ptr<Copy>& c : copies_) {
    if (c->texture == texture) return c->copy.made();
  }
  return nullptr;
}

void WetCopySet::release() {
  copies_.clear();
  bake_.release();
  due_ = false;
}

}  // namespace bf::render::weather
