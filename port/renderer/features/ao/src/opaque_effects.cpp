// See opaque_effects.h (task T-0212).
#include "opaque_effects.h"

#include <algorithm>
#include <cmath>

namespace bf::render::features::ao {

namespace {

constexpr uint32_t kOutputWidth = 1280, kOutputHeight = 720;  // Battlefield 1943's profile (frame_points.h)

}  // namespace

bool OpaqueEffects::create(backend::Device& device, draw::HostDraws* draws, std::string* error) {
  destroy();
  // The largest block is the GI's (336 bytes). A frame writes four: the AO's, and the GI's for each of its blur steps.
  if (!work_.create(device, uint32_t(std::max(sizeof(Gtao::Constants), sizeof(Ssgi::Constants))), 4, error)) {
    return false;
  }
  if (!gtao_.create(work_, error) || !ssgi_.create(work_, error) ||
      (draws && !keep_out_.create(work_, *draws, error))) {
    destroy();
    return false;
  }
  has_draws_ = draws != nullptr;
  ready_ = true;
  configure(ao_settings_, gi_settings_);
  return true;
}

void OpaqueEffects::rehearse(backend::Device& device, const Passes& passes) {
  OpaqueEffects trial;
  if (!trial.create(device, nullptr, nullptr)) return;
  trial.gtao_.prepare(passes.single, 1);
  trial.gtao_.prepare(passes.twin, passes.twin_samples);
  trial.ssgi_.prepare(passes.in_place, passes.beside);
}

void OpaqueEffects::configure(const GtaoSettings& ao, const SsgiSettings& gi) {
  ao_settings_ = ao;
  gi_settings_ = gi;
  keep_out_.set_on(ready_ && has_draws_ && ao.mode > 0 && ao.keep_out);
}

void OpaqueEffects::destroy(draw::Pipelines* pipelines) {
  if (queries_ && work_.ready()) {
    work_.device().wait_idle();
    work_.device().fn.vkDestroyQueryPool(work_.device().handle, queries_, nullptr);
  }
  queries_ = VK_NULL_HANDLE;
  keep_out_.destroy(pipelines);
  gtao_.destroy();
  ssgi_.destroy();
  work_.destroy();
  ready_ = has_draws_ = false;
}

void OpaqueEffects::draw(const DrawInfo& info, const DrawPoints& points, bool view_before,
                         const draw::GuestSurface& color0, const draw::GuestSurface& depth) {
  if (!ready_) return;
  const bool output_sized = info.sized_width == kOutputWidth && info.sized_height == kOutputHeight;
  // renderer.cpp ExecuteDraw: SetProjectionVote((g_gtao_on || g_ssgi_on) && g_scene_view && !g_gtao_done), set before the
  // draw (so the draw that starts the view does not offer). DrawPath::Draw: of the output's size, writing depth, with
  // float constants, at most 64 kept.
  const bool wanted = ao_settings_.mode > 0 || gi_settings_.mode > 0;
  if (wanted && view_before && !done_ && output_sized && info.depth_write && !vote_.full() &&
      vote_.offer(info.vertex_hash, info.vertex_registers, info.vertex_float_bitmap, info.z_min, info.z_max)) {
    ++counts_.votes;
  }
  // ExecuteDraw: the draw that starts the view drops the targets of before; in the view, a draw whose
  // first colour target has the output's size names the scene's colour, and its depth when it has one.
  const bool scene = view_before || points.view_start;
  if (points.view_start) have_color_ = have_depth_ = false;
  if (scene && color0 && color0.width == kOutputWidth && color0.height == kOutputHeight) {
    color_ = color0;
    have_color_ = true;
    if (depth) {
      depth_ = depth;
      have_depth_ = true;
    }
  }
}

bool OpaqueEffects::resolve_is_point(bool ao_point, bool view) {
  // renderer.cpp, the Resolve: once a frame, in the main view.
  if (!ready_ || !ao_point || !view || done_) return false;
  done_ = true;
  return true;
}

bool OpaqueEffects::run(VkCommandBuffer cmd, draw::Targets& targets, const FrameInputs& caller) {
  ++counts_.points;
  GtaoSettings ao = ao_settings_;
  SsgiSettings gi = gi_settings_;
  ao.temporal_upscaler = gi.temporal_upscaler = caller.temporal_upscaler;
  const bool ao_on = ao.mode > 0, gi_on = gi.mode > 0;
  gtao_.configure(ao);
  ssgi_.configure(gi);
  if (!ao_on && !gi_on) return false;
  // The projection most of the view's draws agree on (the first draw is the weapon's own camera in Battlefield 1943).
  Projection projection;
  float z_min = 0.0f, z_max = 1.0f;
  if (!vote_.take(projection, z_min, z_max)) {
    ++counts_.no_projection;
    return false;
  }
  draw::Target* color = have_color_ ? targets.get(color_) : nullptr;
  draw::Target* depth = have_depth_ ? targets.get(depth_) : nullptr;
  if (!color || !depth) {
    ++counts_.no_targets;
    return false;
  }
  if (!work_.begin(cmd)) return false;
  // A new depth target (the render size changed, or it was let go and made again): no history from the last one
  // (NativeXRenderer's ForgetTargets at a target's retirement).
  if (depth->image.serial != last_depth_) {
    gtao_.forget_targets();
    ssgi_.forget_targets();
    last_depth_ = depth->image.serial;
  }
  // The GPU time: three timestamps in a slot of four, the slot read when it comes round again. Each is written when
  // the work before it is done (BOTTOM_OF_PIPE), so a span holds only its effect.
  backend::Device& device = work_.device();
  const auto& fn = device.fn;
  bool timed = false;
  if (gpu_time_ && !queries_failed_) {
    if (!queries_) {
      VkQueryPoolCreateInfo info{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
      info.queryType = VK_QUERY_TYPE_TIMESTAMP;
      info.queryCount = kQuerySlots * 3;
      if (!device.features.timestamps || device.graphics.timestamp_bits == 0 ||
          fn.vkCreateQueryPool(device.handle, &info, nullptr, &queries_) != VK_SUCCESS) {
        queries_ = VK_NULL_HANDLE;
        queries_failed_ = true;
      }
    }
    if (queries_) {
      query_slot_ = (query_slot_ + 1) % kQuerySlots;
      if (query_pending_[query_slot_]) read_queries(query_slot_);
      fn.vkCmdResetQueryPool(cmd, queries_, query_slot_ * 3, 3);
      fn.vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, queries_, query_slot_ * 3);
      timed = true;
    }
  }
  const uint32_t width = color->scale.host_width(kOutputWidth);
  const uint32_t height = color->scale.host_height(kOutputHeight);
  const bool voted = !caller.temporal_upscaler && caller.reprojection;
  bool applied = false;
  // Host MSAA (above): the depth's one sample image is read; the colour's twin takes the AO when the AO is alone.
  targets.msaa_read(cmd, depth);
  const bool twin = ao_on && !gi_on && color->msaa;
  if (twin) {
    targets.msaa_up(cmd, color);
    ++counts_.twins;
  } else {
    targets.msaa_write(cmd, color);
  }
  if (ao_on) {
    const TimedPart part(work_.parts(), cmd, GpuPart::kOcclusion);
    Gtao::Inputs in;
    in.projection = projection;
    in.depth = depth;
    in.color = color;
    in.targets = &targets;
    in.width = width;
    in.height = height;
    in.scale = color->scale;
    in.display_scale = caller.display_scale;
    in.twin = twin;
    in.z_min = z_min;
    in.z_max = z_max;
    // The radius in near plane distances from the depth curve's own near plane, where the stored depth reaches 1
    // (ApplyOpaqueEffects: Battlefield 1943's world projection says 21.34 while its depth is 0.1 / distance).
    if (ao.radius <= 0.0f) {
      const Projection& p = in.projection;
      const float zs = z_max - z_min;
      const float d = zs != 0.0f ? (1.0f - z_min) / zs - p.a : 0.0f;
      const float near_plane = d != 0.0f ? p.b / d : 0.0f;
      if (near_plane > 0.0f && std::isfinite(near_plane) && near_plane < p.near_plane()) {
        GtaoSettings s = ao;
        s.radius = Gtao::radius_in_near_planes(s.strength) * near_plane * std::max(s.radius_scale, 0.01f);
        gtao_.configure(s);
        ++counts_.radius_from_curve;
      }
    }
    in.frame = frames_;
    in.always_filter = caller.always_filter;
    if (voted) {
      in.reprojection = caller.reprojection;
      in.votes = caller.votes;
      in.offers = caller.offers;
    }
    // D432: where the undergrowth is the nearest thing, no occlusion is multiplied in.
    if (has_draws_) in.keep_out = keep_out_.mask(cmd, targets, *depth, frames_);
    const bool done = gtao_.apply(cmd, in);
    ++(done ? counts_.ao_applied : counts_.ao_refused);
    applied = done || applied;
  }
  if (timed) fn.vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, queries_, query_slot_ * 3 + 1);
  if (gi_on) {
    const TimedPart part(work_.parts(), cmd, GpuPart::kLight);
    Ssgi::Inputs in;
    in.projection = projection;
    in.depth = depth;
    in.color = color;
    in.targets = &targets;
    in.width = width;
    in.height = height;
    in.scale = color->scale;
    in.display_scale = caller.display_scale;
    in.z_min = z_min;
    in.z_max = z_max;
    in.frame = frames_;
    in.always_filter = caller.always_filter;
    if (voted) {
      in.reprojection = caller.reprojection;
      in.votes = caller.votes;
      in.offers = caller.offers;
    }
    in.ao_on = ao_on;  // KK's rule: with the AO on, the GI only adds light
    const bool done = ssgi_.apply(cmd, in);
    ++(done ? counts_.gi_applied : counts_.gi_refused);
    applied = done || applied;
  }
  if (timed) {
    fn.vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, queries_, query_slot_ * 3 + 2);
    query_pending_[query_slot_] = true;
  }
  return applied;
}

void OpaqueEffects::read_queries(uint32_t slot) {
  query_pending_[slot] = false;
  backend::Device& device = work_.device();
  uint64_t t[3] = {};
  if (device.fn.vkGetQueryPoolResults(device.handle, queries_, slot * 3, 3, sizeof(t), t, sizeof(uint64_t),
                                      VK_QUERY_RESULT_64_BIT) != VK_SUCCESS) {
    ++gpu_.late;
    return;
  }
  const uint32_t bits = device.graphics.timestamp_bits;
  const uint64_t mask = bits >= 64 ? ~0ull : (1ull << bits) - 1;
  const double period = double(device.properties.limits.timestampPeriod) * 1e-6;  // ms a tick
  const double ao = double((t[1] - t[0]) & mask) * period, gi = double((t[2] - t[1]) & mask) * period;
  gpu_.ao_ms += ao;
  gpu_.gi_ms += gi;
  gpu_.ao_max_ms = std::max(gpu_.ao_max_ms, ao);
  gpu_.gi_max_ms = std::max(gpu_.gi_max_ms, gi);
  gpu_.ao_min_ms = std::min(gpu_.ao_min_ms, ao);
  gpu_.gi_min_ms = std::min(gpu_.gi_min_ms, gi);
  ++gpu_.frames;
}

void OpaqueEffects::present() {
  // ExecutePresent: g_gtao_done = false. The scene's targets are kept until the next view's first draw drops them, as
  // g_scene_color is.
  done_ = false;
  keep_out_.present();
  ++frames_;
}

}  // namespace bf::render::features::ao
