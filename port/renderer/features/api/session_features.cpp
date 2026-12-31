// The features on a session (session_features.h).
#include "session_features.h"

#include <cstring>
#include <type_traits>
#include <vector>

#include "../../device/src/state.h"
#include "../../draw/src/host_textures.h"
#include "../../draw/src/shader_info.h"
#include "../../draw/src/texture_bindings.h"
#include "api.h"

namespace bf::render::features {

using draw::DrawCall;
using draw::DrawHookInfo;
using draw::DrawResult;
using draw::GuestSurface;

uint32_t SessionFeatures::attach(draw::HostSession& session) {
  if (session_) return features_;
  session_ = &session;
  api::set_renders(true);
  // First of the hooks: it is told a draw before a hook that a feature adds.
  session.draws().add_hook(this);
  session.draws().set_classifier(this);
  session.set_hook(this);
  FeatureHost host;
  host.frame = &frame_;
  host.kept = &kept_;
  host.session = &session;
  host.timer = &sections_;
  sections_.attach(session);
  for (GameFeature* f = game_features(); f; f = f->next) {
    if (f->attach) f->attach(host);
    ++features_;
  }
  follow_wants();
  return features_;
}

void SessionFeatures::detach() {
  if (!session_) return;
  session_->set_hook(nullptr);
  session_->draws().set_classifier(nullptr);
  session_->draws().remove_hook(this);
  sections_.detach();
  session_ = nullptr;
  tells_draws_ = true;
}

// Told of the draws, or not, from the next one on. It stays the first of the hooks either way.
void SessionFeatures::follow_wants() {
  const bool draws = frame_.wants_draws() || kept_.wanted() || session_->draws().calls_beside(this);
  if (draws == tells_draws_) return;
  tells_draws_ = draws;
  session_->draws().hooks_changed();
  session_->set_hook(draws ? this : nullptr);
}

void SessionFeatures::set_hud_hidden(bool on) {
  frame_.set_hud_hidden(on);
  // Shown again, the draws are told to the end of the frame that runs.
  if (on && session_) follow_wants();
}

bool SessionFeatures::draw_start(const DrawCall& call) {
  ++started_;
  filled_ = false;  // a draw that was refused after `classes` was not told
  const bf::device::State& state = *call.state;
  DrawStart& d = start_;
  d.vertex_hash = call.vertex_hash;
  d.pixel_hash = call.pixel_hash;
  d.pixel_shader = call.pixel_loaded;
  d.initiator = call.part.draw.initiator;
  d.color_info = state.targets.info.value[0];
  d.depth_info = state.targets.info.value[1];
  d.depth_control = state.depth.control.value;
  d.blend_control = state.blend.target0.value;
  d.first_width = d.first_height = 0;
  for (const GuestSurface& s : call.surfaces) {
    if (!s.object) continue;
    d.first_width = s.width, d.first_height = s.height;
    break;
  }
  d.color0_width = call.surfaces[0].object ? call.surfaces[0].width : 0;
  d.color0_height = call.surfaces[0].object ? call.surfaces[0].height : 0;
  d.vertex_registers = reinterpret_cast<const float*>(state.sent.constants.data());
  d.pixel_registers = d.vertex_registers + 4 * bf::device::kShaderConstants;
  d.surfaces = call.surfaces;
  d.call = &call;
  return frame_.draw_start(d);
}

void SessionFeatures::depth_clear(draw::Target& target, bool resolve) {
  const bool scene = scene_depth_ && session_->targets().get_world(scene_depth_) == &target;
  frame_.depth_clear(scene, resolve);
}

// What the frame is told of a draw, from what the draw decided.
void SessionFeatures::fill(const DrawHookInfo& draw) {
  const DrawCall& call = *draw.call;
  const draw::HostDraws::Last& last = *draw.last;
  DrawInfo& d = info_;
  call_ = &call;
  d.vertex_hash = call.vertex_hash;
  d.pixel_hash = call.pixel_hash;
  d.pixel_shader = last.pixel_shader;
  // The first colour target bound gives the size; else depth (DrawInternal's `sized`).
  d.color0_width = d.color0_height = d.color_count = 0;
  for (uint32_t i = 0; i < 4; ++i) {
    if (!call.surfaces[i].object) continue;
    if (!d.color_count++) d.color0_width = call.surfaces[i].width, d.color0_height = call.surfaces[i].height;
  }
  d.depth_bound = call.surfaces[4].object != 0;
  const bool by_depth = !d.color0_width && d.depth_bound;
  d.sized_width = by_depth ? call.surfaces[4].width : d.color0_width;
  d.sized_height = by_depth ? call.surfaces[4].height : d.color0_height;
  d.depth_enable = last.fixed.state.depth_test != 0;
  d.depth_write = last.fixed.state.depth_write != 0;
  d.z_min = last.viewport.z_min;
  d.z_max = last.viewport.z_max;
  d.indexed = ((call.part.draw.initiator >> 6) & 3) == 0;
  d.index_count = call.part.draw.initiator >> 16;
  d.vertex_registers = nullptr;
  if (draw.vertex_analysis) {
    d.vertex_registers = reinterpret_cast<const float*>(call.state->sent.constants.data());
    std::memcpy(d.vertex_float_bitmap, draw.vertex_analysis->float_bitmap, sizeof(d.vertex_float_bitmap));
  }
  static_assert(sizeof(call.state->sent.fetch) == sizeof(uint32_t[32][6]));
  d.fetch = draw.fetch;
  d.vertex_textures.clear();  // its memory stays
  if (draw.stages[0]) {
    for (const draw::TextureBinding& t : draw.stages[0]->textures) {
      d.vertex_textures.push_back(vertex_texture(t.fetch_constant, uint8_t(t.dimension), t.is_signed));
    }
  }
  d.vertex_view = &SessionFeatures::vertex_view;
  d.vertex_view_context = this;
  d.host_viewport = {last.host_viewport.x,      last.host_viewport.y,        last.host_viewport.width,
                     last.host_viewport.height, last.host_viewport.minDepth, last.host_viewport.maxDepth};
  d.host_scissor = {last.host_scissor.offset.x, last.host_scissor.offset.y, last.host_scissor.extent.width,
                    last.host_scissor.extent.height};
  for (uint32_t i = 0; i < 3; ++i) {
    d.ndc_scale[i] = last.viewport.ndc_scale[i];
    d.ndc_offset[i] = last.viewport.ndc_offset[i];
  }
  d.depth_compare = last.fixed.state.depth_compare;
  d.depth_clamp = last.fixed.state.depth_clamp != 0;
  // NativeXRenderer's gate of CaptureTerrain, as it stood before this draw.
  d.main_view = frame_.scene_view();
  d.ao_done = frame_.ao_done();
  d.surfaces = call.surfaces;
}

bool SessionFeatures::classes(const DrawHookInfo& draw, uint32_t& classes) {
  if (!session_ || !session_->draws().calls_beside(this)) return false;  // nobody but this asks
  ++classes_asked_;
  fill(draw);
  filled_ = true;
  classes = frame_.preview(info_).classes;
  return true;
}

void SessionFeatures::after(VkCommandBuffer cmd, const DrawHookInfo& draw, DrawResult result) {
  const bool filled = filled_;
  filled_ = false;
  if (result != DrawResult::kDrawn && result != DrawResult::kUploads) return;
  if (filled) {  // the hooks may have cut the scissor and moved the viewport since
    const draw::HostDraws::Last& last = *draw.last;
    if (last.viewport_changed) info_.host_viewport = {last.host_viewport.x,      last.host_viewport.y,        last.host_viewport.width,
                           last.host_viewport.height, last.host_viewport.minDepth, last.host_viewport.maxDepth};
    if (last.scissor_changed) info_.host_scissor = {last.host_scissor.offset.x, last.host_scissor.offset.y, last.host_scissor.extent.width,
                          last.host_scissor.extent.height};
  } else {
    fill(draw);
  }
  ++told_;
  const DrawPoints points = frame_.draw(info_, filled);
  if (points.view_start) sections_.begin(cmd, GpuPart::kMainView);  // behind its first draw
  if (points.scene_depth) scene_depth_ = draw.call->surfaces[4];
  if (points.classes & ~uint32_t(kClassOutputSized)) ++classed_;
  if (kept_.wanted()) kept_.offer(*draw.call, points);
}

// DrawInfo::view_of: the look up of the draw's texture set (texture_sets.cpp stage_objects), TextureViews::view with
// the binding's fetch constant, its words, its dimension, its sign and the draw's frame; a guest texture that was never
// loaded gives the placeholder. The format and the layout: a resolved texture's own (its packed copy RGBA8) and its
// `use`; a guest texture's view format (the signed one for a signed binding that has it); a placeholder RGBA8.
bool SessionFeatures::vertex_view(void* self, uint32_t binding, VertexTextureView& out) {
  SessionFeatures& f = *static_cast<SessionFeatures*>(self);
  if (!f.session_ || !f.call_ || binding >= f.info_.vertex_textures.size() || !f.info_.fetch) return false;
  draw::TextureViews& views = f.session_->views();
  const VertexTexture& t = f.info_.vertex_textures[binding];
  const uint32_t constant = t.fetch_constant & 31;
  const draw::ViewDimension dimension = draw::view_dimension(draw::TextureDimension(t.dimension));
  // The draw took what its own look ups noted; what is noted now is this look up's.
  views.take_viewed();
  draw::ViewKind kind = draw::ViewKind::kPlaceholder;
  VkImageView view = views.view(constant, f.info_.fetch[constant], dimension, t.is_signed, f.call_->frame, &kind);
  VkFormat format = VK_FORMAT_R8G8B8A8_UNORM;
  VkImageLayout layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  uint64_t image = 0;  // (a placeholder is made once)
  if (kind == draw::ViewKind::kResolved) {
    const std::vector<draw::TextureViews::Viewed> viewed = views.take_viewed();
    if (!viewed.empty() && viewed.front().texture && !viewed.front().packed) {
      format = viewed.front().texture->format;
      layout = viewed.front().texture->view_use().layout;
      image = viewed.front().texture->image.serial;
    } else if (!viewed.empty() && viewed.front().texture) {
      layout = viewed.front().texture->packed_use.layout;
      image = viewed.front().texture->packed.serial;
    }
  } else if (kind == draw::ViewKind::kGuest) {
    const draw::TextureBindings* bindings = views.bindings();
    const draw::FetchBinding* b = bindings ? bindings->valid(constant) : nullptr;
    if (b && b->texture && !b->texture->loaded) {
      view = bindings->placeholder(dimension);
      kind = draw::ViewKind::kPlaceholder;
    } else if (b && b->texture) {
      const draw::HostTexture& h = *b->texture;
      format = t.is_signed && h.own_signed_view ? h.desc.signed_view_format : h.desc.view_format;
      image = h.image.serial;
    }
  }
  static_assert(sizeof(VkImageView) <= sizeof(out.view));
  out = VertexTextureView();
  std::memcpy(&out.view, &view, sizeof(view));
  out.image = image;
  out.format = uint32_t(format);
  out.layout = uint32_t(layout);
  out.kind = uint8_t(kind);
  return view != VK_NULL_HANDLE;
}

void SessionFeatures::resolve_before(const ResolveCall& call) {
  if (!session_) return;
  resolve_ = call;
  // The view's draws are over before what is made of its picture.
  if (sections_.on() && frame_.scene_view() && classify_resolve(bf1943_profile(), call).upscale_point) {
    sections_.end(session_->frame_commands(), GpuPart::kMainView);
  }
  outcome_ = frame_.resolve_before(resolve_);
  if (outcome_.view_end) scene_depth_ = GuestSurface();
  resolving_ = true;
}

const ResolveOutcome& SessionFeatures::resolve_after(uint8_t* physical, uint64_t size) {
  if (!resolving_) {
    outcome_ = ResolveOutcome();
    return outcome_;
  }
  resolving_ = false;
  frame_.resolve_after(outcome_, resolve_, physical, size);
  return outcome_;
}

void SessionFeatures::present(uint64_t number) {
  if (!session_) return;
  frame_.present();
  sections_.end_frame(number);
  benchmark_.frame(*session_);
  kept_.clear();
  scene_depth_ = GuestSurface();
  api::clear_game_aspect_box();
  // The index counts of the models with lamps (kClassModel), when Reborn gave others.
  if (const uint32_t version = api::set_versions().night_models; version != models_version_) {
    models_version_ = version;
    std::vector<uint32_t> counts;
    for (const auto& m : api::night_models().models) counts.push_back(m.index_count);
    frame_.set_model_counts(std::move(counts));
  }
  untold_ += !tells_draws_;
  follow_wants();
}

void SessionFeatures::report(FILE* out) const {
  const Frame::Counts& c = frame_.counts();
  auto line = [&](const char* name, uint64_t value) {
    std::fprintf(out, "features\t%s\t%llu\n", name, (unsigned long long)value);
  };
  line("frames", frame_.frames());
  line("attached", features_);
  line("frames told no draw", untold_);
  line("draws before", started_);
  line("draws after", told_);
  line("draws with a class", classed_);
  line("classes asked before a draw", classes_asked_);
  line("draws left out", c.draws_left_out);
  line("view starts", c.view_starts);
  line("AO points", c.ao_points);
  line("AO points of the main view", c.ao_main);
  line("scene copies", c.scene_copies);
  line("upscale points", c.upscale_points);
  line("composites", c.composites);
  line("HUD draws", c.hud_draws);
  line("depth clears of the scene", c.depth_clears);
  line("zeroed Resolves", c.zeroed_resolves);
  for (uint32_t i = 0; i < uint32_t(Stage::kCount); ++i) {
    std::fprintf(out, "features\tstage %s\t%llu\n", stage_name(Stage(i)), (unsigned long long)c.stages[i]);
  }
  for (GameFeature* f = game_features(); f; f = f->next) {
    if (f->report) f->report(out);
  }
}

}  // namespace bf::render::features
