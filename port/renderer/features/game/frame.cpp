// The features' frame (task T-0209): frame.h. Each rule names the place of NativeXRenderer (Reborn 96ff0b1f) it follows.
#include "frame.h"

#include "matrices.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>

namespace bf::render::features {

namespace {

double dot3(const double* a, const double* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

// gtao.cpp Planes: the two depths where clip z / w is 0 and 1, the nearer first.
void planes(float a, float b, float& near_plane, float& far_plane) {
  constexpr float kInfinity = std::numeric_limits<float>::infinity();
  float w0 = a != 0.0f ? -b / a : kInfinity;
  float w1 = a != 1.0f ? b / (1.0f - a) : kInfinity;
  if (!(w0 > 0.0f)) w0 = kInfinity;
  if (!(w1 > 0.0f)) w1 = kInfinity;
  near_plane = std::min(w0, w1);
  far_plane = std::max(w0, w1);
  if (!std::isfinite(near_plane)) near_plane = 0.0f;
}

constexpr uint32_t kFormat16 = 24, kFormat16Float = 30;  // xenos::TextureFormat k_16, k_16_FLOAT

uint32_t class_bit_index(uint32_t bit) { return uint32_t(std::countr_zero(bit)); }

}  // namespace

// camera_vote.cpp LooksLikePerspective. The first test is in floats, the rest in doubles, as there.
bool looks_like_perspective(const uint8_t* constants, bool transposed) {
  float v[16];
  std::memcpy(v, constants, sizeof(v));
  auto at = [&](int r, int c) { return transposed ? v[c * 4 + r] : v[r * 4 + c]; };
  const float fzw = at(2, 0) * at(3, 0) + at(2, 1) * at(3, 1) + at(2, 2) * at(3, 2);
  const float fww = at(3, 0) * at(3, 0) + at(3, 1) * at(3, 1) + at(3, 2) * at(3, 2);
  if (std::isfinite(fzw) && std::isfinite(fww) && !(fzw > 0.7f * fww && fzw < 1.35f * fww)) return false;
  double rows[4][3];
  for (int r = 0; r < 4; ++r) {
    for (int c = 0; c < 3; ++c) rows[r][c] = at(r, c);
  }
  const double ww = dot3(rows[3], rows[3]);
  if (!(ww > 1e-8) || !(dot3(rows[0], rows[0]) > 1e-8) || !(dot3(rows[1], rows[1]) > 1e-8)) return false;
  const double k = dot3(rows[2], rows[3]) / ww;
  if (!(k > 0.8 && k < 1.25)) return false;
  double residual = 0.0;
  for (int i = 0; i < 3; ++i) residual += (rows[2][i] - k * rows[3][i]) * (rows[2][i] - k * rows[3][i]);
  return residual <= 0.0025 * ww;
}

// CameraVote::FindMatrix.
bool find_perspective(const uint8_t* constants, const uint8_t* registers, uint32_t count, uint32_t& index,
                      bool& transposed) {
  for (uint32_t i = 0; i + 4 <= count; ++i) {
    if (registers[i + 3] != registers[i] + 3) continue;
    for (bool t : {false, true}) {
      if (looks_like_perspective(constants + size_t(i) * 16, t)) {
        index = i;
        transposed = t;
        return true;
      }
    }
  }
  return false;
}

// CameraVote::MatrixAt.
Mat4d matrix_at(const uint8_t* constants, uint32_t index, bool transposed) {
  float values[16];
  std::memcpy(values, constants + size_t(index) * 16, sizeof(values));
  Mat4d m;
  for (int r = 0; r < 4; ++r) {
    for (int c = 0; c < 4; ++c) m[r * 4 + c] = transposed ? values[c * 4 + r] : values[r * 4 + c];
  }
  return m;
}

float Projection::near_plane() const {
  float n, f;
  planes(a, b, n, f);
  return n;
}

float Projection::far_plane() const {
  float n, f;
  planes(a, b, n, f);
  return std::isfinite(f) ? f : 0.0f;
}

bool Projection::valid() const {
  return px > 0.0f && py > 0.0f && std::isfinite(px) && std::isfinite(py) && std::isfinite(a) && std::isfinite(b) &&
         b != 0.0f && near_plane() > 0.0f;
}

// GtaoProjection::FromMatrix.
bool projection_from_matrix(const Mat4d& m, Projection& out) {
  const double* x = m.data();
  const double* y = m.data() + 4;
  const double* z = m.data() + 8;
  const double* w = m.data() + 12;
  const double ww = dot3(w, w);
  if (!(ww > 1e-8) || !(dot3(x, x) > 1e-8) || !(dot3(y, y) > 1e-8)) return false;
  const double k = dot3(z, w) / ww;
  if (!(k > 0.8 && k < 1.25)) return false;
  double residual = 0.0;
  for (int i = 0; i < 3; ++i) residual += (z[i] - k * w[i]) * (z[i] - k * w[i]);
  if (residual > 0.0025 * ww) return false;
  const double cx = dot3(x, w) / ww, cy = dot3(y, w) / ww;
  const double px2 = dot3(x, x) / ww - cx * cx, py2 = dot3(y, y) / ww - cy * cy;
  if (!(px2 > 0.0) || !(py2 > 0.0)) return false;
  Projection p;
  p.px = float(std::sqrt(px2));
  p.py = float(std::sqrt(py2));
  p.cx = float(cx);
  p.cy = float(cy);
  p.a = float(k);
  p.b = float(z[3] - k * w[3]);
  if (!p.valid()) return false;
  out = p;
  return true;
}

// draw.cpp, the constants' upload: runs of the bitmap's set bits, in register order.
void pack_vertex_constants(const float* register_file, const uint64_t (&float_bitmap)[4], VertexConstants& out) {
  out.values.clear();
  out.registers.clear();
  for (uint32_t i = 0; i < 4; ++i) {
    uint64_t bits = float_bitmap[i];
    while (bits) {
      const uint32_t r = (i << 6) + uint32_t(std::countr_zero(bits));
      bits &= bits - 1;
      const auto* source = reinterpret_cast<const uint8_t*>(register_file + size_t(r) * 4);
      out.values.insert(out.values.end(), source, source + 16);
      out.registers.push_back(uint8_t(r));
    }
  }
}

// DrawPath::IsSeaShader (draw.h).
bool is_sea_shader(uint64_t ps) {
  return ps == 0x60BD629ABC6BFCFCull || ps == 0xBEAD02FECCE1E2EAull || ps == 0x2715129AEB1C7AE7ull ||
         ps == 0xED75062BA2E66F5Dull || ps == 0xC7F420106FAD9628ull || ps == 0xFEFCD04010C7CA86ull ||
         ps == 0x1139C2856EADF277ull || ps == 0xF819F26C2C47D01Bull;
}

// D191 (draw.cpp, the glass's draws): shaders_beach/glass/glass_t01's two pixel shaders.
bool is_glass_shader(uint64_t ps) { return ps == 0xA98B19DAA168DDAEull || ps == 0x5FD03DF368EEF02Eull; }

// IsScopeMask (draw.cpp), its built in pairs.
bool is_scope_mask(uint64_t vs, uint64_t ps) {
  return vs == 0x962547C8BB566F8Bull && (ps == 0x8DD620FF8D8BB8FAull || ps == 0x589877255C25EA63ull);
}

// renderer.cpp ExecuteDraw, D834. E20CB2628975A77D is an effect only where the first target is not of the output's
// size: at that size it is the painted clouds' (D249).
bool is_effect_shader(uint64_t ps, bool output_sized) {
  return ps == 0x0F79C07341B8A6DAull || ps == 0x2787E655836200FEull || ps == 0x56764E04420DC7EFull ||
         ps == 0x66C95D39154FF344ull || ps == 0x92E4718A17BA7DE8ull || ps == 0xCB44050787464809ull ||
         ps == 0xDE60E17F72CE8181ull || (ps == 0xE20CB2628975A77Dull && !output_sized) ||
         ps == 0x1AA831CDF5B75782ull || ps == 0xCECF4C44CCC81788ull;
}

const char* stage_name(Stage stage) {
  static const char* const kNames[] = {
      "opaque start", "models",    "ground decals",  "late models", "ground rings", "opaque sky",     "surface mask",
      "occlusion",    "light",     "opaque end",     "before dome", "effects",      "after sea",      "fog",
      "over fog",     "reactive",  "late sky",       "particles",   "lens",         "scene end",      "upscale",
      "motion blur",  "depth of field", "sun rays",  "skin bloom",  "view end",     "night",          "skin overlay",
      "scope"};
  static_assert(sizeof(kNames) / sizeof(kNames[0]) == size_t(Stage::kCount));
  return stage < Stage::kCount ? kNames[uint32_t(stage)] : "none";
}

void Frame::want(Listener* listener, uint32_t calls) {
  for (Told& t : listeners_) {
    if (t.listener != listener || t.calls == calls) continue;
    t.calls = calls;
    wants_changed_ = true;
  }
}

void Frame::arrange() {
  wants_changed_ = false;
  wanted_ = 0;
  for (std::vector<Listener*>* list : {&at_stage_, &at_draw_start_, &at_depth_clear_, &at_resolve_, &at_present_}) {
    list->clear();
  }
  at_draw_.clear();
  for (const Told& t : listeners_) {
    wanted_ |= t.calls;
    if (t.calls & kTellStage) at_stage_.push_back(t.listener);
    if (t.calls & kTellDrawStart) at_draw_start_.push_back(t.listener);
    if (t.calls & kTellDepthClear) at_depth_clear_.push_back(t.listener);
    if (t.calls & kTellResolve) at_resolve_.push_back(t.listener);
    if (t.calls & kTellPresent) at_present_.push_back(t.listener);
    if (t.calls & (kTellDraw | kTellDrawn)) at_draw_.push_back(t);
  }
}

void Frame::tell(StageInfo& info, Stage stage) {
  info.stage = stage;
  info.frame = frames_;
  info.in_view = s_.scene_view;
  ++counts_.stages[uint32_t(stage)];
  for (Listener* l : at_stage_) l->stage(stage, info);
}

// renderer.cpp ApplyFog: once a frame, the flags gone whatever comes of it. The picture after the sea goes first when
// the sea was the last drawn (D190).
void Frame::run_fog(StageInfo& info) {
  if (!fog_armed_) return;
  const bool dome = fog_dome_;
  fog_armed_ = fog_dome_ = false;
  if (!s_.scene_color || !s_.scene_depth) return;
  if (sea_due_) {
    sea_due_ = false;
    tell(info, Stage::kAfterSea);
  }
  info.dome = dome;
  tell(info, Stage::kFog);
  info.dome = false;
  run_over_fog(info);
}

// renderer.cpp's end of ApplyFog (D426), which draws only at the sky dome's moment. Here every view has it while its depth
// is the world's: one without terrain or without a dome too.
void Frame::run_over_fog(StageInfo& info) {
  if (!over_fog_armed_) return;
  over_fog_armed_ = false;
  if (s_.scene_color && s_.scene_depth) tell(info, Stage::kOverFog);
}

// renderer.cpp ApplyLateSky: only with this frame's dome camera; the fog at once after it.
void Frame::run_late_sky(StageInfo& info) {
  if (!late_sky_armed_) return;
  late_sky_armed_ = fog_dome_ = false;
  if (!s_.scene_color || !s_.scene_depth || !dome_camera_) return;
  tell(info, Stage::kLateSky);
  fog_armed_ = true;
  run_fog(info);
}

ResolveOutcome Frame::resolve_before(const ResolveCall& call) {
  ResolveOutcome out;
  out.points = classify_resolve(profile_, call);
  const ResolvePoints& p = out.points;
  StageInfo info;
  info.resolve = &out;
  // ExecuteResolve, in its order: the upscale point first (D119's view ends there: g_auto_view_done).
  if (p.upscale_point) {
    ++counts_.upscale_points;
    out.view_end = s_.scene_view;
    tell(info, Stage::kReactive);
    run_late_sky(info);
    run_fog(info);
    run_over_fog(info);
    tell(info, Stage::kParticles);
    const bool lens_later = temporal_ && s_.scene_view;  // D826
    if (!lens_later) tell(info, Stage::kLens);
    tell(info, Stage::kSceneEnd);
    if (s_.scene_view) {
      // UpscaleScene.
      tell(info, Stage::kUpscale);
      if (lens_later) tell(info, Stage::kLens);
      tell(info, Stage::kMotionBlur);
      tell(info, Stage::kDepthOfField);
      tell(info, Stage::kSunRays);
      tell(info, Stage::kSkinBloom);
      tell(info, Stage::kViewEnd);
      s_.scene_color = s_.scene_depth = false;
      s_.auto_view_done = true;
      s_.scene_view = false;
    }
  }
  // D132: once a frame, inside the main view (g_scene_view && !g_gtao_done).
  if (p.ao_point) {
    ++counts_.ao_points;
    if (s_.scene_view && !s_.ao_done) {
      out.ao_main = true;
      s_.ao_done = true;
      ++counts_.ao_main;
      // ApplyOpaqueEffects.
      if (s_.scene_color && s_.scene_depth) {
        for (Stage stage : {Stage::kOpaqueStart, Stage::kModels, Stage::kGroundDecals, Stage::kLateModels,
                            Stage::kGroundRings, Stage::kOpaqueSky}) {
          tell(info, stage);
        }
        // The fog waits for the game's water when the view has the terrain's camera, else our sky waits for the dome's.
        fog_armed_ = terrain_seen_;
        late_sky_armed_ = !terrain_seen_;
        fog_dome_ = false;
        over_fog_armed_ = true;
        for (Stage stage : {Stage::kSurfaceMask, Stage::kOcclusion, Stage::kGlobalLight}) tell(info, stage);
      }
      if (s_.scene_color) tell(info, Stage::kOpaqueEnd);
    }
  }
  // Profile::box_2d_after_composite: the scene copy; the composite comes next.
  if (p.scene_copy) {
    ++counts_.scene_copies;
    s_.hud_phase = 1;
    s_.scene_copied_this_frame = true;
  }
  // Before the Resolve copies: where ExecuteResolve runs the upscale point's effects and the opaque effects (task T-0224).
  for (Listener* l : at_resolve_) l->before_resolve(out);
  return out;
}

void Frame::resolve_after(ResolveOutcome& out, const ResolveCall& call, uint8_t* physical, uint64_t size) {
  const ResolvePoints& p = out.points;
  // CaptureResolve: D165 on the game's thread, after the call.
  if (physical && p.zeroed) out.zeroed = zero_resolve(p, call.fetch, physical, size);
  if (p.zeroed) ++counts_.zeroed_resolves;
  counts_.zeroed_bytes += out.zeroed;
  for (Listener* l : at_resolve_) {
    if (p.upscale_point) l->upscale_point(out);
    if (out.ao_main) l->ao_point(out);
    if (p.scene_copy) l->scene_copy(out);
    l->after_resolve(out);
  }
}

ResolveOutcome Frame::resolve(const ResolveCall& call, uint8_t* physical, uint64_t size) {
  ResolveOutcome out = resolve_before(call);
  resolve_after(out, call, physical, size);
  return out;
}

// A draw that leaves some of what is behind it: its blend is not "this colour, and nothing of the other".
static bool shows_through(const DrawStart& d) { return (d.blend_control & 0x1FFF) != 1; }

bool Frame::draw_start(const DrawStart& d) {
  if (hud_left_out()) {
    ++counts_.draws_left_out;
    return false;
  }
  StageInfo info;
  info.draw = &d;
  const bool dome_pixel = d.pixel_shader && d.pixel_hash == kSkyDomePixel;
  // ExecuteDraw: the fog before the first draw after the sky dome's that is not one of the world's own (D267: on the
  // dome's targets, depth tested, and no quad over the screen). Our late sky before any draw after the dome.
  if (d.pixel_shader && (fog_armed_ || late_sky_armed_)) {
    if (dome_pixel) {
      fog_dome_ = true;
      dome_color_ = d.color_info;
      dome_depth_ = d.depth_info;
    } else if (fog_dome_) {
      const bool screen_quad = (d.initiator >> 16) == 6 && ((d.initiator >> 6) & 3) == 2;
      const bool world = d.color_info == dome_color_ && d.depth_info == dome_depth_ && (d.depth_control & 2) != 0 &&
                         !screen_quad && !(fog_first_ && shows_through(d));
      if (late_sky_armed_) {
        run_late_sky(info);
      } else if (!world) {
        run_fog(info);
      }
    }
  }
  // D834: before the frame's first effect draw after the dome, in the view.
  if (s_.scene_view && d.pixel_shader) {
    if (dome_pixel) {
      dome_in_view_ = true;
    } else if (dome_in_view_ && !effects_seen_ && s_.scene_color) {
      const bool output_sized = d.first_width == profile_.output_width && d.first_height == profile_.output_height;
      if (is_effect_shader(d.pixel_hash, output_sized)) {
        effects_seen_ = true;
        tell(info, Stage::kBeforeEffects);
      }
    }
  }
  // DrawInternal: the dome's vertex shader, whatever it is drawn into (D829, and the dome's camera).
  if (d.vertex_hash == kSkyDomeVertex && !dome_camera_) {
    dome_camera_ = true;
    tell(info, Stage::kBeforeDome);
  }
  bool drawn = true;
  for (Listener* l : at_draw_start_) drawn &= l->draw_start(d);
  if (!drawn) {
    ++counts_.draws_left_out;
    return false;
  }
  // D190: the picture just after the sea's last draw, before the next draw that is not the sea's.
  if (sea_due_ && !(d.pixel_shader && is_sea_shader(d.pixel_hash))) {
    sea_due_ = false;
    tell(info, Stage::kAfterSea);
  }
  return true;
}

// renderer.cpp FogBeforeDepthClear (D267, its fifth step).
void Frame::depth_clear(bool scene, bool resolve) {
  if (!scene) return;
  ++counts_.depth_clears;
  StageInfo info;
  info.clear = true;
  (void)resolve;
  run_fog(info);
  run_over_fog(info);
  info.frame = frames_;
  info.in_view = s_.scene_view;
  for (Listener* l : at_depth_clear_) l->before_depth_clear(info);
}

DrawPoints Frame::decide(const DrawInfo& d, State& s) {
  DrawPoints out;
  const bool output_sized = d.sized_width == profile_.output_width && d.sized_height == profile_.output_height;
  const bool color0_output = d.color0_width == profile_.output_width && d.color0_height == profile_.output_height;
  if (output_sized) out.classes |= kClassOutputSized;
  // The camera's matrix is looked for only at the few draws that ask (matrices.h, D310).
  const bool constants = d.vertex_registers != nullptr;
  auto camera = [&](Mat4d& m) {
    uint32_t reg = 0;
    bool transposed = false;
    if (!find_camera(d.vertex_hash, d.vertex_registers, d.vertex_float_bitmap, packed_, reg, transposed)) return false;
    m = matrix_at(reinterpret_cast<const uint8_t*>(d.vertex_registers), reg, transposed);
    return true;
  };

  // D119 (DrawPath::Draw with SetSceneStart): while no main view is open and none reached the upscale point this
  // frame, the first depth writing draw of the output's size with a perspective in its vertex constants starts it.
  if (!s.scene_view && !s.auto_view_done && output_sized && d.depth_write && constants) {
    Mat4d m;
    if (camera(m)) {
      out.view_start = true;
      s.scene_view = true;
      s.scene_color = s.scene_depth = false;
      out.have_projection = projection_from_matrix(m, out.projection);
    }
  }
  // ExecuteDraw's end: the scene's targets.
  if (s.scene_view && color0_output && d.color_count) {
    out.scene_color = s.scene_color = true;
    if (d.depth_bound) out.scene_depth = s.scene_depth = true;
  }

  // ExecuteDraw, Profile::box_2d_after_composite: the phases by the first colour target's size.
  if (color0_output && d.color_count) {
    if (s.hud_phase == 1) {
      out.composite = true;
    } else if (s.hud_phase == 2) {
      out.hud = true;
    } else if (!s.scene_copied_this_frame && !s.scene_copied_last_frame) {
      out.frame_2d = true;
    }
  }

  // The classes.
  if (d.pixel_shader) {
    if (d.pixel_hash == kSkyDomePixel) out.classes |= kClassSkyDome;
    if (d.pixel_hash == kSkyDomeHalfPixel) out.classes |= kClassSkyDomeHalf;
    if (is_sea_shader(d.pixel_hash)) out.classes |= kClassSea;
    if (is_glass_shader(d.pixel_hash)) out.classes |= kClassGlass;
  }
  if (color0_output && is_scope_mask(d.vertex_hash, d.pixel_hash)) out.classes |= kClassScopeMask;
  if (out.hud) out.classes |= kClassHud;
  // CaptureTerrain: the main view's draw with a pixel shader and a colour target, depth tested, whose vertex shader
  // reads one fetch constant (a 3D or cube binding of it gives way to another), a 2D k_16_FLOAT or k_16 texture at
  // least 1024 wide.
  if (output_sized && d.pixel_shader && d.color_count && d.depth_enable && !d.vertex_textures.empty() && d.fetch) {
    const VertexTexture* chosen = &d.vertex_textures[0];
    bool one = true;
    for (const VertexTexture& t : d.vertex_textures) {
      if (t.fetch_constant != d.vertex_textures[0].fetch_constant) one = false;
      if (!t.three_d_or_cube) chosen = &t;
    }
    if (one && chosen->fetch_constant < 32) {
      const uint32_t* f = d.fetch[chosen->fetch_constant];
      const uint32_t type = f[0] & 3, format = f[1] & 0x3F, dimension = (f[5] >> 9) & 3;
      const uint32_t width = (f[2] & 0x1FFF) + 1;
      if (type == 2 && (format == kFormat16Float || format == kFormat16) && dimension == 1 && width >= 1024) {
        out.classes |= kClassTerrain;
      }
    }
  }
  // D163 (the model lamps): an indexed draw of the output's size that writes depth, whose count is a model's. The
  // counts come from the API's NightModels; the glue passes them in (models_).
  if (d.indexed && output_sized && d.depth_write) {
    for (uint32_t count : models_) {
      if (count == d.index_count) {
        out.classes |= kClassModel;
        break;
      }
    }
  }
  // ClassifyWeapon: the nearest depth range (the weapon's own), or a "farther" draw that gives the world's py once a
  // frame; a projection of the constants it reads with py above 0.3, below 20 for the nearest range (aimed in, a rifle's
  // view narrows: NativeXRenderer 0.4.8.7) and below 6 for the farther one.
  if (constants) {
    const bool nearest = d.z_min > 0.99f && d.z_max > 0.005f && d.z_max < 0.05f;
    const bool farther = !nearest && d.z_max < d.z_min && d.z_min < 0.05f && s.world_py_frame != frames_;
    if (nearest || farther) {
      Mat4d m;
      Projection p;
      if (camera(m) && projection_from_matrix(m, p) && p.py > 0.3f && p.py < (nearest ? 20.0f : 6.0f)) {
        if (farther) {
          s.world_py = p.py;
          s.world_py_frame = frames_;
          out.classes |= kClassWeaponWorld;
        } else if (s.world_py > 0.0f && std::abs(p.py - s.world_py) > 0.02f * s.world_py) {
          out.classes |= kClassWeapon;
        }
        if (!out.have_projection) {
          out.have_projection = true;
          out.projection = p;
        }
      }
    }
  }
  if (out.composite) s.hud_phase = 2;  // after the draw, as ExecuteDraw sets it after Draw
  return out;
}

const DrawPoints& Frame::preview(const DrawInfo& d) {
  previewed_s_ = s_;
  return previewed_ = decide(d, previewed_s_);
}

DrawPoints Frame::draw(const DrawInfo& d, bool previewed) {
  const bool view = s_.scene_view, ao_done = s_.ao_done;
  if (previewed) s_ = previewed_s_;
  const DrawPoints out = previewed ? previewed_ : decide(d, s_);
  if (out.view_start) {
    ++counts_.view_starts;
    terrain_seen_ = false;
  }
  // CaptureTerrain's gate: g_scene_view && !g_gtao_done, as they stood before the draw.
  if ((out.classes & kClassTerrain) && view && !ao_done) terrain_seen_ = true;
  // D190: a draw of the sea's into the output sized colour target.
  if ((out.classes & kClassSea) && d.color_count && d.color0_width == profile_.output_width &&
      d.color0_height == profile_.output_height) {
    sea_due_ = true;
  }
  if (out.composite) ++counts_.composites;
  if (out.hud) ++counts_.hud_draws;
  if (out.frame_2d) ++counts_.frame_2d_draws;
  for (uint32_t bits = out.classes; bits; bits &= bits - 1) ++counts_.classes[class_bit_index(bits & (0u - bits))];
  for (const Told& t : at_draw_) {
    if (t.calls & kTellDraw) {
      if (out.view_start) t.listener->view_start(d, out);
      if (out.composite) t.listener->composite(d, out);
      if (out.classes != kClassNone && out.classes != kClassOutputSized) t.listener->draw(d, out);
    }
    if (t.calls & kTellDrawn) t.listener->drawn(d, out);
  }
  // ExecuteDraw after the composite's draw: the night, the weapon skin's overlay, the scope.
  if (out.composite) {
    StageInfo info;
    info.drawn = &d;
    for (Stage stage : {Stage::kNight, Stage::kSkinOverlay, Stage::kScope}) tell(info, stage);
  }
  return out;
}

// ExecutePresent: the frame's state back to its start.
void Frame::present() {
  s_.hud_phase = 0;
  s_.scene_copied_last_frame = s_.scene_copied_this_frame;
  s_.scene_copied_this_frame = false;
  s_.scene_view = false;
  s_.auto_view_done = false;
  s_.ao_done = false;
  s_.scene_color = s_.scene_depth = false;
  terrain_seen_ = false;
  fog_armed_ = late_sky_armed_ = fog_dome_ = over_fog_armed_ = false;
  dome_camera_ = dome_in_view_ = effects_seen_ = sea_due_ = false;
  ++frames_;
  for (Listener* l : at_present_) l->present();
  if (wants_changed_) arrange();
}

}  // namespace bf::render::features
