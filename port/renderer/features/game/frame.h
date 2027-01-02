// The features' frame (task T-0209, docs/renderer-feature-frame.md): the points of a frame that Reborn's renderer
// features run at, and the classes of draws they need, found from the game's calls as NativeXRenderer finds them
// (Reborn 96ff0b1f: renderer.cpp, draw.cpp, draw.h, camera_vote.cpp, gtao.cpp; NativeXRenderer is MIT, Copyright (c)
// 2026 Gustavo Garcia). The rules are written again here, each with the place it follows; test/ checks them against
// NativeXRenderer's own text.
//
// The glue, here and in the features' files, is what drives a frame: features/api/session_features.cpp in the program,
// a test's own code in a test. It tells the frame each Resolve (with its return address) before and after our Resolve
// is recorded (task T-0224), each draw, each Present. The frame answers which points the call is and
// which classes the draw is in, sets D165's undergrowth masks to zero in guest memory, and hands the points on to the
// features that listen (Listener).
//
// A feature is built into the glue through the list of game features below (task T-0221): when the glue makes its
// frame it calls each feature's attach with the frame, the glue's kept draws and the session, and the feature adds its
// listeners. A listener that records at a point takes the frame's command buffer from HostSession::frame_commands
// (port/renderer/draw/src/session.h), which ends the session's render pass; the glue does not end it. At the resolve
// points (scene copy, upscale, AO) the session's resolve has ended it already when the glue handed it the resolve (no
// texture missing and no fault in the plan); at a draw point the draw's pass is still open until frame_commands is
// called; before a Resolve (Listener::before_resolve) the last draw's pass is open too. The feature records outside
// any render pass and leaves none open; the session's next draw begins its pass again and binds its whole state. At
// Present the frame's commands are submitted already (the glue's Swap ends the frame before Present): what a listener
// records there goes into the next frame's command buffer. The resolve registry, the targets, the device, the
// allocator and the point of each submit come from the session too (session.h). HostSession::flush submits what was
// recorded, so that the GPU begins it while the game goes on.
//
// The moments (0.4.8.12, docs/r2d/core.md H1 to H3): Listener::stage is called at every moment of the frame at which
// a feature draws, in the order NativeXRenderer 0.4.8.12 draws its own passes, so that features that know nothing of
// each other come in the right order. Listener::draw_start is called before anything of a draw is recorded and may
// leave the draw out. Listener::before_depth_clear is called before the depth of the scene is cleared. At all three a
// feature may record (HostSession::frame_commands). FrameDriver (driver.h) calls the frame from the session's hooks.
//
// Host C++20, no Vulkan and nothing of the game, ReXGlue, NativeXRenderer or DiligentCore. One thread at a time (the
// glue's lock).
#pragma once
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <utility>
#include <vector>

#include "../frame/frame_points.h"

namespace bf::render::draw {
class HostSession;
struct DrawCall;      // host_draw.h
struct GuestSurface;  // targets.h
}

namespace bf::render::features {

// ---- Perspective matrices in vertex constants (camera_vote.cpp, gtao.cpp) ----

// A 4 x 4 in column form: clip = m x position, rows m[r * 4 + c].
using Mat4d = std::array<double, 16>;

// CameraVote's LooksLikePerspective: the 16 floats at `constants` (rows, or columns when `transposed`) have clip z and
// w rows almost parallel, and x, y and w rows that are not zero.
bool looks_like_perspective(const uint8_t* constants, bool transposed);
// CameraVote::FindMatrix: the first of `count` constants (16 bytes each, their register numbers in `registers`) that
// starts four consecutive registers holding a perspective, untransposed first.
bool find_perspective(const uint8_t* constants, const uint8_t* registers, uint32_t count, uint32_t& index,
                      bool& transposed);
// CameraVote::MatrixAt.
Mat4d matrix_at(const uint8_t* constants, uint32_t index, bool transposed);
// GtaoProjection::FromMatrix: the projection's scales and planes, false when it is not a valid perspective.
struct Projection {
  float px = 0.0f, py = 0.0f, cx = 0.0f, cy = 0.0f, a = 0.0f, b = 0.0f;
  float near_plane() const;
  float far_plane() const;
  bool valid() const;
};
bool projection_from_matrix(const Mat4d& m, Projection& out);

// The float constants a vertex shader reads, in register order, packed (16 bytes each), with their register numbers:
// what NativeXRenderer keeps as vertex_constants_ and vertex_registers_ (draw.cpp, the constants' upload), and what
// ClassifyWeapon lists. `registers_file` is the 256 vec4 of the vertex shader's float constants.
struct VertexConstants {
  std::vector<uint8_t> values;
  std::vector<uint8_t> registers;
};
void pack_vertex_constants(const float* register_file, const uint64_t (&float_bitmap)[4], VertexConstants& out);

// ---- Draw classes ----

enum DrawClass : uint32_t {
  kClassNone = 0,
  kClassSkyDome = 1u << 0,         // the sky dome: pixel shader 8ABF56776060E64C (draw.cpp, the sky's draws)
  kClassSkyDomeHalf = 1u << 1,     // the sky dome into the half size effects layer: pixel shader E059F66662ECF0A4
  kClassSea = 1u << 2,             // DrawPath::IsSeaShader: the sea's 8 pixel shaders
  kClassGlass = 1u << 3,           // D191: the window glass, pixel shaders A98B19DAA168DDAE and 5FD03DF368EEF02E
  kClassTerrain = 1u << 4,         // CaptureTerrain's test: the main view's terrain, from its heightmap
  kClassScopeMask = 1u << 5,       // D168: IsScopeMask, a draw of the output's size
  kClassWeapon = 1u << 6,          // ClassifyWeapon: the first person weapon and hands
  kClassWeaponWorld = 1u << 7,     // ClassifyWeapon's "farther" draw that gave the world's projection this frame
  kClassHud = 1u << 8,             // a draw after the composite of a frame with a 3D view (g_hud_phase 2)
  kClassModel = 1u << 9,           // D163: a main view draw whose index count is a NightModels model's
  kClassOutputSized = 1u << 10,    // its size target (the first colour target, else depth) has the output's size
};

bool is_sea_shader(uint64_t pixel_hash);
bool is_glass_shader(uint64_t pixel_hash);
// IsScopeMask's built in pairs (NXR_SCOPE_MASK's research pairs are not taken).
bool is_scope_mask(uint64_t vertex_hash, uint64_t pixel_hash);

constexpr uint64_t kSkyDomePixel = 0x8ABF56776060E64Cull;
constexpr uint64_t kSkyDomeHalfPixel = 0xE059F66662ECF0A4ull;
constexpr uint64_t kSkyDomeVertex = 0x00AB67BFF5297087ull;  // both dome shaders' vertex shader (D829, DomeCamera)
// D834: the pixel shaders of the game's effects (smoke, dust, spray, fire, flashes, tracers). `output_sized`: the first
// surface bound has the output's size, where E20CB2628975A77D draws the painted clouds and not an effect.
bool is_effect_shader(uint64_t pixel_hash, bool output_sized);

// A vertex shader's texture binding after translation (port/renderer/draw/src/shader_info.h TextureBinding, which
// NativeXRenderer's GetTextureBindingsAfterTranslation gives): its fetch constant, its dimension as the translator
// binds it (1 2D, 1D included; 2 3D or stacked; 3 cube: the SDK's FetchOpDimension), its sign, and whether it is bound
// as 3D or stacked, or as a cube (CaptureTerrain takes another binding of the same constant over those).
struct VertexTexture {
  uint32_t fetch_constant = 0;
  bool three_d_or_cube = false;
  uint8_t dimension = 1;
  bool is_signed = false;
};
inline VertexTexture vertex_texture(uint32_t fetch_constant, uint8_t dimension, bool is_signed) {
  VertexTexture t;
  t.fetch_constant = fetch_constant;
  t.dimension = dimension;
  t.is_signed = is_signed;
  t.three_d_or_cube = dimension == 2 || dimension == 3;
  return t;
}

// The host view a vertex texture binding of a draw sampled, as the draw bound it (TextureViews::view with the draw's
// fetch constant, dimension, sign and frame; a guest texture never loaded gives the placeholder, as the draw's texture
// set does). This file has no Vulkan, so Vulkan's handle and values are plain integers: `view` holds the VkImageView's
// bits (memcpy it back), `format` is its VkFormat, `layout` the VkImageLayout the image is in now (a resolved texture's
// `use`; guest textures and placeholders stay in VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL). `kind` is the
// draw's ViewKind (texture_bindings.h): 0 resolved, 1 guest, 2 placeholder, 3 another dimension (the placeholder).
struct VertexTextureView {
  uint64_t view = 0;
  uint64_t image = 0;  // its image's number (backend::Image::serial): a later view can have this one's handle
  uint32_t format = 0;
  uint32_t layout = 0;
  uint8_t kind = 2;
};

// A draw's host viewport and scissor as it set them (HostDraws::Last host_viewport and host_scissor, VkViewport and
// VkRect2D): the viewport has DiligentCore's flip, y at the bottom and a negative height.
struct HostViewport {
  float x = 0.0f, y = 0.0f, width = 0.0f, height = 0.0f, min_depth = 0.0f, max_depth = 1.0f;
  // DiligentCore's Viewport: TopLeftY and Height, for code ported from NativeXRenderer.
  float top() const { return height < 0.0f ? y + height : y; }
  float rows() const { return height < 0.0f ? -height : height; }
};
struct HostScissor {
  int32_t x = 0, y = 0;
  uint32_t width = 0, height = 0;
};

// What the frame needs of a draw. The glue fills it from the native state and the shaders' analysis records.
struct DrawInfo {
  uint64_t vertex_hash = 0, pixel_hash = 0;
  bool pixel_shader = false;  // a pixel shader is drawn with (DrawInternal's pixel_shader)
  // The targets: the guest size of the first colour target bound, and of the size target (the first colour target,
  // else depth); width 0: none.
  uint32_t color0_width = 0, color0_height = 0;
  uint32_t sized_width = 0, sized_height = 0;
  uint32_t color_count = 0;  // colour targets drawn into (render_target_count)
  bool depth_bound = false;  // a depth surface is bound
  bool depth_enable = false, depth_write = false;
  float z_min = 0.0f, z_max = 1.0f;  // the viewport's depth range
  bool indexed = false;
  uint32_t index_count = 0;  // the guest draw's vertex count (indices for an indexed draw)
  // The vertex shader's float constants (256 vec4) and which it reads; null: none read.
  const float* vertex_registers = nullptr;
  uint64_t vertex_float_bitmap[4] = {};
  // The vertex shader's texture bindings after translation, in binding order (the glue reads them from the translated
  // module of the draw, task T-0225), and the 32 fetch constants (six words each).
  std::vector<VertexTexture> vertex_textures;
  const uint32_t (*fetch)[6] = nullptr;

  // What the draw was drawn with on the host (task T-0225; CaptureTerrain keeps these): the viewport and scissor, the
  // NDC transform the vertex shader applies (the system constants' ndc_scale and ndc_offset, HostDraws::Last::
  // viewport), the depth compare (a VkCompareOp) and whether depth is clamped (depthClampEnable; DiligentCore's
  // DepthClipEnable false). Zero when the glue has none.
  HostViewport host_viewport;
  HostScissor host_scissor;
  float ndc_scale[3] = {}, ndc_offset[3] = {};
  uint8_t depth_compare = 0;
  bool depth_clamp = false;
  // NativeXRenderer's gate of CaptureTerrain before this draw (renderer.cpp SetTerrainCapture: g_scene_view &&
  // !g_gtao_done). `main_view`: the main view found from the draws is open (Frame::scene_view before this draw, so a
  // draw that starts the view is not in it). `ao_done`: the view's AO point ran this frame (ResolveOutcome::ao_main).
  // NativeXRenderer sets g_gtao_done only while its GTAO or SSGI is on; with both off its gate is the view alone. The
  // glue sets both.
  bool main_view = false;
  bool ao_done = false;
  // The five surfaces the draw was drawn with (colors 0 to 3, then depth: DrawCall::surfaces, task T-0224), for a
  // feature that keeps the scene's targets (NativeXRenderer's g_scene_color and g_scene_depth). Null in the tests.
  const draw::GuestSurface* surfaces = nullptr;

  // The host view of vertex_textures[binding] as the draw bound it (VertexTextureView). Only while a listener's call
  // for this draw runs: the draw's guest bindings are requested then, and the next draw requests its own. False when
  // there is no such binding or no session (the tests: both null). Asking marks the texture used in the draw's frame,
  // as the draw did.
  bool (*vertex_view)(void* context, uint32_t binding, VertexTextureView& out) = nullptr;
  void* vertex_view_context = nullptr;
  bool view_of(uint32_t binding, VertexTextureView& out) const {
    return vertex_view && binding < vertex_textures.size() && vertex_view(vertex_view_context, binding, out);
  }
};

// The binding of `d.vertex_textures` that CaptureTerrain samples the heightmap through (draw.cpp): every binding names
// one fetch constant, and the last that is not 3D or stacked and not a cube is taken, else the first. -1 when there
// is none or the constants differ. The terrain class (kClassTerrain) is decided on this binding's fetch constant.
inline int terrain_binding(const DrawInfo& d) {
  if (d.vertex_textures.empty()) return -1;
  int chosen = 0;
  for (uint32_t i = 0; i < d.vertex_textures.size(); ++i) {
    if (d.vertex_textures[i].fetch_constant != d.vertex_textures[0].fetch_constant) return -1;
    if (!d.vertex_textures[i].three_d_or_cube) chosen = int(i);
  }
  return chosen;
}

// A draw of the game before anything of it is recorded (Listener::draw_start), with the register words
// NativeXRenderer's ExecuteDraw reads there. The driver fills it from the native state.
struct DrawStart {
  uint64_t vertex_hash = 0, pixel_hash = 0;
  bool pixel_shader = false;   // a pixel program is loaded (c.programs[1])
  uint32_t initiator = 0;      // VGT_DRAW_INITIATOR: bits 0 to 5 the primitive, 6 and 7 the index source, 16 up the count
  uint32_t color_info = 0;     // RB_COLOR_INFO
  uint32_t depth_info = 0;     // RB_DEPTH_INFO
  uint32_t depth_control = 0;  // RB_DEPTHCONTROL: 2 the test, 4 the write
  uint32_t blend_control = 0;  // RB_BLENDCONTROL0
  // The guest size of the first surface bound (colors 0 to 3, then depth), and of color 0 (0: none).
  uint32_t first_width = 0, first_height = 0;
  uint32_t color0_width = 0, color0_height = 0;
  const float* vertex_registers = nullptr;  // the 256 vec4 of the vertex shader's float constants
  const float* pixel_registers = nullptr;   // and the pixel shader's
  const draw::GuestSurface* surfaces = nullptr;  // colors 0 to 3, then depth
  const draw::DrawCall* call = nullptr;          // the whole draw (host_draw.h)
  uint32_t vertex_count() const { return initiator >> 16; }
};

struct ResolveOutcome;

// The moments of a frame at which NativeXRenderer 0.4.8.12 draws the passes of its features, in the order they come.
enum class Stage : uint8_t {
  // The end of the view's opaque draws: before the depth Resolve of the AO point, once a frame, while the scene has a
  // colour and a depth target (ApplyOpaqueEffects, in its order).
  kOpaqueStart,   // the ground probe
  kModels,        // the event's decorations and tree, the ice
  kGroundDecals,  // a drawing in the ground
  kLateModels,    // the event's presents, hats and sleighs, the palms
  kGroundRings,
  kOpaqueSky,    // a sky of our own; the cameras noted
  kSurfaceMask,  // the surface weather's mask
  kOcclusion,
  kGlobalLight,
  kOpaqueEnd,  // the colour kept for the reactive mask (D825)
  // While the view draws, each before the draw that calls it.
  kBeforeDome,     // before the sky dome's first draw of the frame (D829)
  kBeforeEffects,  // before the first effect draw after the dome (D834)
  kAfterSea,       // before the first draw after the sea's that is not the sea's, or before the fog (D190)
  // The fog over the view, once a frame: before the first draw after the dome that is not one of the world's (D267),
  // before the scene's depth is cleared, or at the upscale point.
  kFog,
  // What is seen through and stands in the world, over the sea and its fog (the event's glows and spray, D426), once a
  // frame: right after the fog, else before the scene's depth is cleared or at the upscale point. The scene's depth is
  // the world's then: the game clears it for the first person weapon, and at the frame's end it holds only that.
  kOverFog,
  // The upscale point: before the Resolve of the finished scene.
  kReactive,   // the reactive mask (D825, D830, D837)
  kLateSky,    // in a view without terrain: our sky after the dome's draws. kFog follows at once
  kParticles,  // the weather's
  kLens,       // the water and frost on the lens. With a temporal upscaler in the view after kUpscale (D826)
  kSceneEnd,   // steps once a frame: the storm's clouds (D229), the clouds' mass (D232)
  // Only in the main view (UpscaleScene, in its order).
  kUpscale,
  kMotionBlur,
  kDepthOfField,
  kSunRays,    // D279
  kSkinBloom,  // the weapon skin's
  kViewEnd,    // the last moment the scene's targets are known: their depth kept for later passes (D162)
  // After the composite's draw, over the output's picture and under the HUD.
  kNight,
  kSkinOverlay,
  kScope,
  kCount,
};
const char* stage_name(Stage stage);

struct StageInfo {
  Stage stage = Stage::kCount;
  uint64_t frame = 0;    // the Presents so far
  bool in_view = false;  // the main view is open
  // kFog: called at the sky dome's moment (the dome was drawn before it), the world's depth still in the view (D426).
  bool dome = false;
  bool clear = false;                       // called before a clear of the scene's depth
  const DrawStart* draw = nullptr;          // the draw that called it and is not recorded yet
  const DrawInfo* drawn = nullptr;          // kNight and after: the composite's draw, recorded
  const ResolveOutcome* resolve = nullptr;  // the Resolve that called it, not recorded yet
};

struct DrawPoints {
  bool view_start = false;  // D119: this draw started the main 3D view
  bool composite = false;   // the first draw into a target of the output's size after the scene copy
  bool hud = false;         // after the composite (also in kClassHud)
  bool frame_2d = false;    // a frame with no scene copy in it or in the last: menus, loading
  // The draw's color 0 is the scene's colour target now, and its depth the scene's depth (ExecuteDraw's g_scene_color
  // and g_scene_depth: a draw in the main view into a color 0 of the output's size, the draw that starts it included).
  bool scene_color = false, scene_depth = false;
  uint32_t classes = kClassNone;
  // D119: the matrix that started the view, and ClassifyWeapon's projection, when found.
  bool have_projection = false;
  Projection projection;
};

struct ResolveOutcome {
  ResolvePoints points;
  uint32_t zeroed = 0;          // D165: guest bytes that were not zero and are now
  bool ao_main = false;         // the AO point, the first of the frame inside the main view
  bool view_end = false;        // D119: the upscale point ended the main view found from the draws
};

// What a feature hears. Each function has a default that does nothing.
class Listener {
 public:
  virtual ~Listener() = default;
  // A moment of the frame (Stage). Nothing of the next draw, clear or Resolve is recorded yet.
  virtual void stage(Stage, const StageInfo&) {}
  // Before anything of a draw is recorded, after the moments the draw calls and before kAfterSea. False leaves the
  // draw out: it is not recorded, not classed and not told. Every listener is asked.
  virtual bool draw_start(const DrawStart&) { return true; }
  // Before the depth of the scene is cleared, by a ClearF after its colours' clears or by a Resolve after its copy,
  // and after kFog when the fog still waited.
  virtual void before_depth_clear(const StageInfo&) {}
  // Before every Resolve our layer records (task T-0224): the outcome's points, ao_main and view_end are decided, the
  // copy is not made yet, and D165 has not run (zeroed is 0). NativeXRenderer's ExecuteResolve runs the upscale point's
  // effects and the opaque effects (AO and GI) here, before TargetFor and its copy. A feature that records here takes
  // the frame's command buffer from HostSession::frame_commands.
  virtual void before_resolve(const ResolveOutcome&) {}
  // After the Resolve was recorded and D165 ran, at the points (as before task T-0224), then after_resolve for every
  // Resolve.
  virtual void scene_copy(const ResolveOutcome&) {}
  virtual void upscale_point(const ResolveOutcome&) {}
  virtual void ao_point(const ResolveOutcome&) {}
  virtual void after_resolve(const ResolveOutcome&) {}
  virtual void view_start(const DrawInfo&, const DrawPoints&) {}
  virtual void composite(const DrawInfo&, const DrawPoints&) {}
  // After every draw that has a class (or a point), so that a feature can keep it (kept_draws.h).
  virtual void draw(const DrawInfo&, const DrawPoints&) {}
  // After every draw our layer drew, classed or not, after the calls above (task T-0224). DrawInfo::main_view is the
  // main view before the draw and DrawInfo::surfaces its surfaces: NativeXRenderer's projection vote and its scene's
  // targets come from draws of no class but the output's size.
  virtual void drawn(const DrawInfo&, const DrawPoints&) {}
  virtual void present() {}
};

// The calls a Listener takes (Frame::add, Frame::want). There are a few thousand draws in a frame, so a feature that is
// off asks for kTellPresent alone, where it reads its settings, and costs nothing at a draw.
enum Tell : uint32_t {
  kTellStage = 1u << 0,       // stage
  kTellDrawStart = 1u << 1,   // draw_start
  kTellDepthClear = 1u << 2,  // before_depth_clear
  kTellResolve = 1u << 3,     // before_resolve, scene_copy, upscale_point, ao_point, after_resolve
  kTellDraw = 1u << 4,        // view_start, composite, draw
  kTellDrawn = 1u << 5,       // drawn
  kTellPresent = 1u << 6,     // present
  // No call: what a ResolveOutcome says of the main view (view_end, ao_main and with it ao_point) is asked for. It
  // comes from the draws, which nobody may tell the frame of when no listener asks (Frame::wants_draws).
  kTellView = 1u << 7,
  kTellAll = (1u << 8) - 1,
};

class Frame {
 public:
  explicit Frame(const FrameProfile& profile = bf1943_profile()) : profile_(profile) {}

  // Not from within a call of a listener.
  void add(Listener* listener, uint32_t calls = kTellAll) {
    listeners_.push_back({listener, calls});
    arrange();
  }
  // Told before every listener added with add (the driver's Scene, so that a feature finds it up to date).
  void add_first(Listener* listener, uint32_t calls = kTellAll) {
    listeners_.insert(listeners_.begin(), {listener, calls});
    arrange();
  }
  // Other calls for a listener, Tell bits. From the next end of present() on: a feature asks in its own present(), and
  // the frame after it is told so from its start.
  void want(Listener* listener, uint32_t calls);
  // Whether anything that comes from the draws is asked for: a listener takes more than the Resolves' own points and
  // the Present, or the HUD is hidden. When not, draw_start, draw and depth_clear need not be called; whoever leaves
  // them out does so for whole frames, from a present() to a present().
  bool wants_draws() const { return hud_hidden_ || (wanted_ & ~uint32_t(kTellResolve | kTellPresent)) != 0; }
  // D163: the index counts of the models with lamps (the API's NightModels), for kClassModel.
  void set_model_counts(std::vector<uint32_t> counts) { models_ = std::move(counts); }

  // A Resolve in two steps (task T-0224), on the game's thread. resolve_before before our Resolve is recorded: the
  // points and the frame's state, and Listener::before_resolve. resolve_after once it returned, with the outcome
  // resolve_before gave: D165 on guest memory (`physical`: guest physical memory from GPU address 0, `size` bytes; null:
  // nothing written), then the listeners' calls at the points and after_resolve. No draw or Present comes between.
  ResolveOutcome resolve_before(const ResolveCall& call);
  void resolve_after(ResolveOutcome& out, const ResolveCall& call, uint8_t* physical, uint64_t size);
  // Both steps at once (the tests, and a frame told after the Resolve).
  ResolveOutcome resolve(const ResolveCall& call, uint8_t* physical, uint64_t size);
  // Before anything of a draw is recorded: the moments it calls, then Listener::draw_start. False: the draw is left
  // out, because a listener said so or because the HUD is hidden (hud_left_out).
  bool draw_start(const DrawStart& start);
  // Before a depth clear, by a ClearF or by a Resolve (`resolve`). `scene`: the target is the scene's depth. Nothing
  // happens for another target.
  void depth_clear(bool scene, bool resolve);
  // A draw our layer drew: the glue tells it after the session recorded the draw (the classes and points decide what
  // a feature does with it). A draw that was not drawn is not told. `previewed`: preview() was asked about this draw,
  // and nothing was told since; its answer is taken.
  DrawPoints draw(const DrawInfo& info, bool previewed = false);
  // What draw() would answer now, with nothing changed and nobody told.
  const DrawPoints& preview(const DrawInfo& info);
  // At Present 82160850: the frame ends.
  void present();

  // NativeXRenderer's hidden HUD (native_x_renderer_hide_hud: ExecuteDraw draws nothing while the HUD phase is 2). A
  // feature sets it (the check build's mirror for the benchmark's free camera, task T-0212); the glue then leaves out
  // its draws while hud_left_out() holds. Off by default; kept until set again.
  void set_hud_hidden(bool on) { hud_hidden_ = on; }
  bool hud_left_out() const { return hud_hidden_ && s_.hud_phase == 2; }

  // A temporal upscaler runs (NativeXRenderer's g_temporal): in the main view the lens then comes after kUpscale.
  void set_temporal(bool on) { temporal_ = on; }
  bool temporal() const { return temporal_; }
  // The fog comes before the first thing one can see through (smoke, fire, glass, flags), and not over it. Who asks for that
  // lets each of them fade by its own distance (../weather/game/outdoor_light.h, `fog_a_metre`). Off: after them all, as in
  // NativeXRenderer.
  void set_fog_first(bool on) { fog_first_ = on; }
  // At kReactive: the fog or the late sky is still to be drawn over the view, before kParticles.
  bool fog_waits() const { return fog_armed_ || late_sky_armed_; }

  // The state, for the tests and the glue's report.
  int hud_phase() const { return s_.hud_phase; }
  bool scene_view() const { return s_.scene_view; }
  bool ao_done() const { return s_.ao_done; }
  bool scene_copied_this_frame() const { return s_.scene_copied_this_frame; }
  uint64_t frames() const { return frames_; }
  struct Counts {
    uint64_t scene_copies = 0, upscale_points = 0, ao_points = 0, ao_main = 0, zeroed_resolves = 0, zeroed_bytes = 0;
    uint64_t view_starts = 0, composites = 0, hud_draws = 0, frame_2d_draws = 0;
    uint64_t draws_left_out = 0, depth_clears = 0;  // depth_clears: of the scene's depth
    uint64_t classes[11] = {};
    uint64_t stages[uint32_t(Stage::kCount)] = {};
  };
  const Counts& counts() const { return counts_; }

 private:
  // What a draw's points and classes are decided from.
  struct State {
    // Profile::box_2d_after_composite: 0 before the scene copy, 1 after it (the composite next), 2 after the composite.
    int hud_phase = 0;
    bool scene_copied_this_frame = false, scene_copied_last_frame = false;
    // D119: the main view found from the draws, and whether it reached the upscale point this frame.
    bool scene_view = false, auto_view_done = false;
    bool ao_done = false;  // D132: the AO point ran this frame
    bool scene_color = false, scene_depth = false;  // the scene has a colour and a depth target
    // ClassifyWeapon: the world's projection py this frame (world_py_frame == frames_ when set).
    float world_py = 0.0f;
    uint64_t world_py_frame = ~0ull;
  };
  DrawPoints decide(const DrawInfo& d, State& s);
  void tell(StageInfo& info, Stage stage);
  void run_late_sky(StageInfo& info);
  void run_fog(StageInfo& info);
  void run_over_fog(StageInfo& info);

  // The lists of the calls from listeners_.
  void arrange();

  const FrameProfile& profile_;
  struct Told {
    Listener* listener;
    uint32_t calls;
  };
  std::vector<Told> listeners_;
  // Who is told what, each in the order of listeners_.
  std::vector<Listener*> at_stage_, at_draw_start_, at_depth_clear_, at_resolve_, at_present_;
  std::vector<Told> at_draw_;     // kTellDraw, kTellDrawn or both
  uint32_t wanted_ = 0;           // the calls of every listener together
  bool wants_changed_ = false;
  std::vector<uint32_t> models_;
  bool hud_hidden_ = false, temporal_ = false;
  State s_;
  State previewed_s_;  // the last preview's answer, and the state after it
  DrawPoints previewed_;
  // The moments (renderer.cpp's g_fog_ready, g_fog_dome and g_sky_late, D834's and D829's frames, sea_after_due_).
  bool terrain_seen_ = false;     // a terrain draw in this view before its AO point
  bool fog_armed_ = false, late_sky_armed_ = false, fog_dome_ = false;
  bool over_fog_armed_ = false;   // from the opaque end until kOverFog was told
  uint32_t dome_color_ = 0, dome_depth_ = 0;
  bool dome_camera_ = false;      // the dome's vertex shader drew this frame
  bool dome_in_view_ = false;     // the dome's pixel shader drew in the view this frame
  bool effects_seen_ = false;     // kBeforeEffects was told this frame
  bool fog_first_ = false;
  bool sea_due_ = false;
  uint64_t frames_ = 0;
  Counts counts_;
  VertexConstants packed_;
};

// ---- The features built into the game glue (task T-0221) ----

class KeptDraws;  // kept_draws.h
class Scene;      // scene.h
class PartTimer;  // ../api/gpu_parts.h

// What the glue hands a feature when it makes its frame.
struct FeatureHost {
  Frame* frame = nullptr;                // add the listeners here
  KeptDraws* kept = nullptr;             // the glue's kept draws: want() the classes to keep
  draw::HostSession* session = nullptr;  // null when the glue has no session (nothing to draw with)
  Scene* scene = nullptr;                // the scene's targets, cameras and masks; null without a session
  PartTimer* timer = nullptr;            // told where a part of the frame begins and ends, for its time; may be null
};

// A feature of the program. Its own file holds a static GameFeature and adds it to the list with add_game_feature, from
// a static object of that file; the file joins a list of the build (features/api/sources.txt, weather/sources.txt), and
// nothing else changes. The glue calls each attach once, when it makes its frame, in the order of the names, and each
// report when it writes its report, after the frame's own lines.
struct GameFeature {
  const char* name = nullptr;
  void (*attach)(const FeatureHost& host) = nullptr;
  void (*report)(FILE* out) = nullptr;  // may be null
  GameFeature* next = nullptr;          // the list's, set by add_game_feature
};

// The first of the list. A pointer with a constant start, so a static object of any file may add to it before main.
inline GameFeature*& game_features() {
  static GameFeature* first = nullptr;
  return first;
}

// Adds a feature in the order of the names (a name already there: the feature is not added, false). One thread, before
// the glue makes its frame.
inline bool add_game_feature(GameFeature& feature) {
  if (!feature.name) return false;
  GameFeature** at = &game_features();
  while (*at && std::strcmp((*at)->name, feature.name) < 0) at = &(*at)->next;
  if (*at && std::strcmp((*at)->name, feature.name) == 0) return false;
  feature.next = *at;
  *at = &feature;
  return true;
}

}  // namespace bf::render::features
