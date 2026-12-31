// See night_passes.h. NativeXRenderer 0.4.8.12's (renderer.cpp; MIT, Copyright (c) 2026 Gustavo Garcia).
#include "night_passes.h"

#include <algorithm>
#include <cmath>

#include "../common.h"
#include "extra_lamps.h"

namespace bf::render::weather {

namespace {

constexpr uint32_t kOutputWidth = 1280, kOutputHeight = 720;  // the game's

float smooth(float from, float to, float x) {
  const float t = std::clamp((x - from) / (to - from), 0.0f, 1.0f);
  return t * t * (3.0f - 2.0f * t);
}

// D529: the air that shows the lights: the fog's own, with the weather's mist and rain, times the night's gain.
void night_air(float weather, float fog, float sea, float (&air)[7]) {
  constexpr float kGain = 8.0f;
  weather = std::clamp(weather, 0.0f, 1.0f), fog = std::clamp(fog, 0.0f, 1.0f);
  const float mist = smooth(0.45f, 1.0f, weather), gale = smooth(0.75f, 1.0f, weather);
  const float deep = 28.0f + (60.0f - 28.0f) * mist;
  air[0] = kGain * (fog * fog * 0.0035f + mist * 0.0006f);
  air[1] = 500.0f + (300.0f - 500.0f) * mist * (1.0f - fog);
  air[2] = kGain * (mist * 0.0035f + gale * 0.022f);
  air[3] = 0.3f * (deep + (12.0f - deep) * gale);
  air[4] = sea;
  air[5] = kGain * 0.004f * smooth(0.55f, 0.95f, weather);
  air[6] = 0.5f;
}

}  // namespace

void NightPasses::present(const WeatherSettings& settings, float dark) {
  settings_ = settings;
  dark_ = dark;
  bulbs_ = extra_lamps().wanted && extra_lamps().add && settings.night_lamps > 0.0;
  depth_surface_ = last_target_ = draw::GuestSurface{};
  dome_target_ = before_of_ = nullptr;
  layer_now_ = last_blended_ = false;
  // By day nothing of the lists is looked at but their place in the next night.
  if (dark_ > 0.0f || lamps_.any()) lamps_.present(settings_.wet_unlit_models);
  lamps_.set(dark_ > 0.01f && settings_.night_lamps > 0.0, dark_ > 0.0f);
}

void NightPasses::draw_start(const features::DrawStart& draw) {
  if (!layer_wanted() || !draw.pixel_shader || !draw.surfaces || !draw.surfaces[0] || before_of_) return;
  const bool dome = draw.pixel_hash == features::kSkyDomeHalfPixel;
  if (dome ? draw.surfaces[0].width == kOutputWidth : !dome_target_) return;
  draw::Target* const target = session_.targets().get(draw.surfaces[0]);
  if (dome) dome_target_ = target;
  if (dome || !target || target != dome_target_) return;
  // The first effect after the dome: the layer as it is before it.
  session_.target_read(target);
  const VkCommandBuffer cmd = session_.frame_commands();
  if (!cmd) return;
  context_.begin(cmd);
  if (gfx::ITexture* const from = source_.take(device_, *target, "the effects' layer")) {
    const gfx::TextureDesc& d = from->GetDesc();
    if (!before_ || before_->GetDesc().Width != d.Width || before_->GetDesc().Height != d.Height ||
        before_->GetDesc().Format != d.Format) {
      gfx::TextureDesc desc;
      desc.Name = "the effects' layer before them";
      desc.Type = gfx::RESOURCE_DIM_TEX_2D;
      desc.Width = d.Width, desc.Height = d.Height;
      desc.Format = d.Format;
      desc.BindFlags = gfx::BIND_SHADER_RESOURCE;
      before_.Release();
      device_.CreateTexture(desc, nullptr, &before_);
    }
    if (before_) {
      constexpr auto kTransition = gfx::RESOURCE_STATE_TRANSITION_MODE_TRANSITION;
      context_.CopyTexture(gfx::CopyTextureAttribs{from, kTransition, before_, kTransition});
      before_of_ = target;
    }
  }
  context_.end();
  source_.give_back();
}

bool NightPasses::make_layer(uint32_t width, uint32_t height) {
  if (layer_ && layer_->GetDesc().Width == width && layer_->GetDesc().Height == height) return true;
  gfx::TextureDesc d;
  d.Name = "the effects alone";
  d.Type = gfx::RESOURCE_DIM_TEX_2D;
  d.Width = width, d.Height = height;
  d.MipLevels = 0;
  d.Format = gfx::TEX_FORMAT_RGBA16_FLOAT;
  d.BindFlags = gfx::BIND_SHADER_RESOURCE | gfx::BIND_RENDER_TARGET;
  d.MiscFlags = gfx::MISC_TEXTURE_FLAG_GENERATE_MIPS;
  layer_.Release();
  device_.CreateTexture(d, nullptr, &layer_);
  return layer_ != nullptr;
}

void NightPasses::before_resolve(const features::ResolveOutcome& out, bool world_done) {
  const features::ResolveDestination& to = out.points.destination;
  if (!layer_wanted() || !world_done || !last_blended_ || !last_target_ || out.points.scene_copy || to.cube ||
      to.width * 2 != kOutputWidth || to.height * 2 != kOutputHeight) {
    return;
  }
  // The layer's own Resolve: the last draw went into it, blended as the effects are. Without a dome in it there is
  // nothing to take off; with the dome alone there are no effects.
  draw::Target* const target = session_.targets().get(last_target_);
  const bool alone = target == before_of_;
  if (!target || (!alone && (dome_target_ || last_target_.width * 2 != kOutputWidth))) return;
  session_.target_read(target);
  const VkCommandBuffer cmd = session_.frame_commands();
  if (!cmd) return;
  context_.begin(cmd);
  gfx::ITexture* const from = source_.take(device_, *target, "the effects' layer");
  if (from && make_layer(from->GetDesc().Width, from->GetDesc().Height) &&
      night_.Subtract(&device_, &context_, from->GetDefaultView(gfx::TEXTURE_VIEW_SHADER_RESOURCE),
                      alone ? before_->GetDefaultView(gfx::TEXTURE_VIEW_SHADER_RESOURCE) : nullptr,
                      layer_->GetDefaultView(gfx::TEXTURE_VIEW_RENDER_TARGET))) {
    context_.GenerateMips(layer_->GetDefaultView(gfx::TEXTURE_VIEW_SHADER_RESOURCE));
    layer_now_ = true;
    ++counts_.layers, counts_.layers_alone += alone;
  }
  context_.end();
  source_.give_back();
}

const std::vector<api::NightRoom>& NightPasses::rooms(const Sky::Inputs& view, float& amount) {
  static const std::vector<api::NightRoom> kNone;
  amount = float(std::clamp(settings_.night_rooms, 0.0, 2.0)) * dark_;
  return amount > 0.001f ? lamps_.rooms(view) : kNone;
}

void NightPasses::draw(const features::DrawInfo& composite, const Inputs& in) {
  if (!on() || !composite.surfaces || !composite.surfaces[0]) return;
  NightSettings s;
  s.glow = layer_now_ ? float(std::clamp(settings_.night_glow, 0.0, 8.0)) * dark_ : 0.0f;
  // Fire and flashes light less while the player has them reduced (N08).
  if (const int level = api::FlashLevel()) s.glow *= level == 2 ? 0.35f : 0.6f;
  // With another feature's bulbs lit, the lamps' light is at full strength, and the level's own lamps have the
  // darkness's share of it (D539).
  s.lamps = float(std::clamp(settings_.night_lamps, 0.0, 8.0)) * (bulbs_ ? 1.0f : dark_);
  s.debug = settings_.night_debug;
  s.bloom = settings_.lamp_bloom ? 1.0f : 0.0f;
  // No lens flare while the pass runs for the bulbs alone (D639).
  s.flare = settings_.lens_flare && dark_ > 0.01f ? 1.0f : 0.0f;
  s.scene_gain = 1.0f + 11.0f * dark_;
  if (s.lamps > 0.0f || s.glow > 0.0f) night_air(in.weather, in.fog, in.sea, s.air);
  if (bulbs_) s.air[5] = std::max(s.air[5], extra_lamps().air), s.air[6] = std::min(s.air[6], extra_lamps().reach);

  draw::Target* const picture = session_.targets().get(composite.surfaces[0]);
  if (!picture || !picture->width || !picture->height) return;
  NightView view;
  const float width = float(picture->scale.host_width(kOutputWidth)), height = float(picture->scale.host_height(kOutputHeight));
  view.to_u = float(picture->width) / width, view.to_v = float(picture->height) / height;
  NightFrame f;
  lights_.clear(), sprites_.clear();
  if (in.camera) {
    view.camera = *in.camera;
    view.width = in.view_width, view.height = in.view_height;
    if (night_camera(view, f) && s.lamps > 0.0f && (lamps_.any() || bulbs_)) {
      lamps_.lit(f.eye, lit_);
      if (bulbs_) {
        for (api::NightLamp& l : lit_) {
          for (float& c : l.color) c *= dark_;
        }
      }
      const auto now = Clock::now();
      if (start_.time_since_epoch().count() == 0) start_ = now;
      light_lamps(lit_, std::chrono::duration<float>(now - start_).count(), api::disco());
      // After the show's colours: a bulb keeps its own.
      if (bulbs_) extra_lamps().add(LampsInView(view.camera.wvp), lit_);
      choose_lamps(view, f, lit_, lights_, sprites_);
    }
  }
  // Nothing to add: the picture stays as the game made it.
  if (lights_.empty() && sprites_.empty() && !layer_now_) return;
  f.lights = lights_.data(), f.light_count = uint32_t(lights_.size());
  f.sprites = sprites_.data(), f.sprite_count = uint32_t(sprites_.size());

  draw::Target* const depth = depth_surface_ ? session_.targets().get_world(depth_surface_) : nullptr;
  if (depth) session_.target_read(depth);
  session_.target_write(picture);
  const VkCommandBuffer cmd = session_.frame_commands();
  if (!cmd) return;
  context_.begin(cmd);
  gfx::ITexture* const color = picture_.take(device_, *picture, "the night's picture");
  if (gfx::ITexture* const d = depth ? depth_.take(device_, *depth, "the scene's depth") : nullptr) {
    f.depth = d->GetDefaultView(gfx::TEXTURE_VIEW_SHADER_RESOURCE);
    f.depth_uv[0] = view.to_u * float(depth->scale.host_width(kOutputWidth)) / float(depth->width);
    f.depth_uv[1] = view.to_v * float(depth->scale.host_height(kOutputHeight)) / float(depth->height);
  }
  if (in.world_depth) {
    f.world = in.world_depth->GetDefaultView(gfx::TEXTURE_VIEW_SHADER_RESOURCE);
    f.world_uv[0] = view.to_u * in.world_uv[0], f.world_uv[1] = view.to_v * in.world_uv[1];
  }
  if (layer_now_) {
    f.glow = layer_->GetDefaultView(gfx::TEXTURE_VIEW_SHADER_RESOURCE);
    f.glow_uv[0] = view.to_u, f.glow_uv[1] = view.to_v;
  }
  {
    const features::TimedPart time(in.timer, context_.command_buffer(), features::GpuPart::kNight);
    if (color && night_.Apply(&device_, &context_, color, color->GetDefaultView(gfx::TEXTURE_VIEW_RENDER_TARGET), f, s)) {
      ++counts_.passes;
      counts_.lights += lights_.size(), counts_.shown += sprites_.size();
    }
  }
  context_.end();
  picture_.give_back();
  depth_.give_back();
}

void NightPasses::release() {
  night_.Release();
  picture_.release();
  depth_.release();
  source_.release();
  before_.Release();
  layer_.Release();
  dome_target_ = before_of_ = nullptr;
  layer_now_ = false;
}

}  // namespace bf::render::weather
