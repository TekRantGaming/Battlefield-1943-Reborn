// NativeXRenderer - guest draws on DiligentCore (internal).
//
// A draw call (DrawIndexedVertices, DrawVertices...) returns; the state tracker holds the GPU state the
// draw runs with (D12). DrawPath draws it on the host, as the SDK's Vulkan command processor does in
// IssueDraw, with the SDK's own pieces where they are backend-independent:
//   - shaders: the last microcode loaded, translated to SPIR-V by the SDK (shaders.h);
//   - primitives and indices: the SDK's PrimitiveProcessor (primitives.h);
//   - vertex and index data: the guest memory mirror (guest_memory.h), uploaded as pages change;
//   - viewport, scissor, depth and color normalization, system constants: the SDK's draw utilities and a
//     port of UpdateSystemConstantValues;
//   - fixed-function state: a DiligentCore pipeline (pipelines.h);
//   - textures: the SDK's TextureCache (guest_textures.h), resolved textures and placeholders (textures.h).
// Render targets are the host targets of the surfaces the D3D device has bound (targets.h).

#pragma once

#include <native_x_renderer/native_x_renderer.h>
#include "flat_map64.h"
#include "wet_bake.h"
#include <rex/graphics/pipeline/shader/spirv_translator.h>

#include <array>
#include <cstring>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <limits>
#include <memory>
#include <span>
#include <thread>
#include <unordered_map>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <unordered_set>
#include <vector>
#include <type_traits>
#include <utility>

#include "Buffer.h"
#include "DeviceContext.h"
#include "internal.h"
#include "RefCntAutoPtr.hpp"
#include "Sampler.h"
#include "TextureView.h"
#include "camera_vote.h"
#include "gtao.h"
#include "terrain.h"
#include "motion.h"
#include "pipelines.h"
#include "scale.h"
#include "storage.h"
#include "state.h"

#include <rex/graphics/compat.h>  // rex::graphics::RegisterFile (SDK v0.11+: rex::xenos::RegisterFile)
namespace rex::memory {
class Memory;
}  // namespace rex::memory

namespace native_x_renderer {

// perf-1219 (D2108): an allocator whose resize leaves new elements default-initialised (bytes not zeroed). The draw's
// kept constants are resized every draw and then written whole by the copies that follow: the zeroing std::vector
// does first was 0.9% of the render thread (a memset per draw: run pm_reborn).
template <typename T>
struct NoZeroAllocator : std::allocator<T> {
  using value_type = T;
  template <typename U>
  struct rebind {
    using other = NoZeroAllocator<U>;
  };
  NoZeroAllocator() noexcept = default;
  template <typename U>
  NoZeroAllocator(const NoZeroAllocator<U>&) noexcept {}
  template <typename U>
  void construct(U* p) noexcept(std::is_nothrow_default_constructible_v<U>) {
    ::new (static_cast<void*>(p)) U;
  }
  template <typename U, typename... Args>
  void construct(U* p, Args&&... args) {
    ::new (static_cast<void*>(p)) U(std::forward<Args>(args)...);
  }
};
using ByteBuffer = std::vector<uint8_t, NoZeroAllocator<uint8_t>>;

class Device;
struct DrawContext;
class GuestMemory;
class GuestTextures;
class PipelineCache;
class PipelineStorage;
class Primitives;
class ResolvedTextures;
class ShaderCache;
class Textures;
struct HostTarget;

// D154: the frames' cameras and their moves (SetAttachedCameraMove), from the game's thread.
void RecordAttachedCameraMove(const float* position, const float* move, const float* placed);

// D605: a view-projection's eye, the place where its rows 0, 1 and 3 (clip x, y and w) are all 0; false if those rows
// do not fix one.
bool XmasCameraEye(const float (*wvp)[4], double eye[3]);

class Blitter;

struct BufferUploads {
  struct Upload {
    Diligent::IBuffer* buffer;
    uint64_t size;
    uint8_t* data;
  };
  std::array<Upload, 6> list{};
  uint32_t count = 0;
};

class DrawPath {
 public:
  DrawPath();
  ~DrawPath();

  // The title detaches (SDK v0.11+: the bfnative driver's detach observer, after its command processor stopped): the
  // write listeners on the title's memory released, which the title's unload waits for. Nothing reads guest memory
  // afterwards.
  void DetachTitle();

  // `registers`: the renderer's copy of the register file (D71), which outlives the draw path.
  // `storage`: where the shaders and pipelines are kept between runs, a path without extension (D42);
  // empty for none.
  bool Initialize(Device& device, rex::graphics::RegisterFile& registers, rex::memory::Memory& memory,
                  ResolvedTextures& resolved, const RenderScale& scale, const std::filesystem::path& storage);

  // Guest memory a draw reads that the game may have reused since the draw was captured (D71): an inline draw's
  // vertices and indices, in the command buffer. `data` holds them as they were.
  struct Copy {
    uint32_t address = 0;  // GPU address
    const uint8_t* data = nullptr;
    uint32_t size = 0;
  };
  // Draws a finished draw call with its programs and the copies of its inline data. `targets`: the host targets
  // of the surfaces the device has bound (RT0-3, then depth), null where none. `tiled`: inside
  // BeginTiling/EndTiling, where the per-tile window registers are not in the tracker; the draw covers every tile
  // once, the targets being of their size (D60).
  void Draw(const StateTracker::Program& vertex_program, const StateTracker::Program& pixel_program,
            std::span<const Copy> copies, const std::array<HostTarget*, 5>& targets, bool tiled);

  // Uploads ahead (D98): a draw whose own requests copied (ending the render pass) calls `callback` before it
  // draws, which looks at the draws queued behind it: AddDrawRanges adds the guest memory ranges a draw reads as
  // vertices and indices, `regs` being its registers, if its vertex shader has been analyzed already (a new one is
  // analyzed at its draw); then UploadAhead requests them all at once, so that their copies are recorded with the
  // draw's own, and the draws find their data uploaded.
  void SetUploadAhead(void (*callback)()) { upload_ahead_ = callback; }
  // D829: called once a frame just before the game's sky dome is drawn (after the view's opaque draws and its decals:
  // the tyre tracks), on the draw's thread; the context may be used directly (the draw's targets are bound again).
  void SetBeforeSkyDome(void (*callback)()) { before_sky_dome_ = callback; }
  void AddDrawRanges(const StateTracker::Program& vertex_program, const rex::graphics::RegisterFile& regs,
                     std::vector<std::pair<uint32_t, uint32_t>>& ranges);
  void UploadAhead(const std::vector<std::pair<uint32_t, uint32_t>>& ranges, uint32_t draws);
  // The window UploadAhead opened is over: the next command was not in it.
  void EndAheadWindow();

  // After the frame was presented.
  void EndFrame();
  // Something else bound render targets (a clear, a resolve, Present): the next draw binds its own again, sets
  // its viewport and scissor again (DiligentCore resets the viewport with the render targets, D81), and commits
  // its shader resources again (D82: the other work committed its own, or submitted the command buffer).
  uint64_t committed_direct_uses_ = 0;  // Recorder::direct_uses at the last commit of a binding set
  void TargetsChanged() {
    bound_valid_ = false;
    viewport_valid_ = false;
    committed_ = nullptr;
  }
  // D155: the renderer's blitter, for writing a resolve into the guest memory mirror before a draw reads it.
  void SetBlitter(Blitter* blit) { blit_ = blit; }
  // The address of a depth resolve whose words (D64) the draws since the last call read, 0 if none (D113).
  uint32_t TakePackedRead();
  // The next draws are a 2D layer kept at the game's aspect ratio (native_x_renderer::SetGameAspectBox, D43).
  // align: where the box sits on the wider axis, 0 its start (left), 0.5 the middle, 1 its end (right): a HUD
  // anchored to the screen's edges (Profile::box_2d_after_composite, native_x_renderer_hud_layout).
  void SetAspectBox(bool on, float align = 0.5f) { aspect_box_ = on, aspect_align_ = align; }
  // The boxed draws are a HUD of small inline quads placed by their vertex shader's constants (Battlefield 1943): each
  // one's place on screen is worked out from the quad and the constants: one across the whole width is stretched, and
  // with `edges` one in the left or right third is boxed against that edge. debug: a log of the decisions.
  void SetHudClassify(bool on, bool edges, bool debug) { hud_classify_ = on, hud_edges_ = edges, hud_debug_ = debug; }
  // The HUD's scale (native_x_renderer_hud_scale, native_x_renderer_minimap_scale; 1 is the game's): each boxed HUD
  // draw is scaled about the screen's point its part of the HUD hangs on (a corner, an edge's middle, the centre), so
  // a group of draws keeps its shape; the bottom left group (the minimap) by its own factor. Not a menu's frames.
  void SetHudScale(float hud, float minimap) { hud_scale_ = hud, minimap_scale_ = minimap; }
  // native_x_renderer_alpha_to_coverage's value (D69, D114): at the start, and live when it changes (D951).
  void SetAlphaToCoverage(const std::string& mode);
  // The decisions' tallies and a sample, for the renderer's periodic log; cleared.
  std::string TakeHudLog();
  // D168, the picture in picture sniper scope (scope.h). watch (renderer.cpp, every frame while the game reports its
  // view): the game's scoped picture (IsScopeMask: its composite of the zoomed view with the black ring round it, and
  // the black pass of the scope's raise) is noticed, so the scope's pass runs right after it, before the HUD. log: each
  // draw after the composite logged (1 a frame without the scope, 2 one with it, 3 after the present: the research).
  void SetScopeFrame(bool watch, int log) { scope_watch_ = watch, scope_log_ = log, scope_logged_ = 0; }
  // The game's own sky is not drawn (sky.h draws another): Battlefield 1943's sky dome and the haze laid over it.
  void SetSkipGameSky(bool on) { skip_game_sky_ = on; }
  // D190: the sea's reflection is the renderer's own: the game's cube map left out of the sea's shaders.
  void SetOwnSeaReflection(bool on) { own_sea_reflection_ = on; }
  // D837: the sea's draws kept for its mask (the upscaler's reactive mask) without the reflection too.
  void SetSeaMaskWanted(bool on) { sea_mask_wanted_ = on; }
  // D240: the sea's cube maps as the renderer's sky of the hour (SeaSkyView), with or without that reflection.
  void SetOwnSeaSky(bool on) { own_sea_sky_ = on; }
  // D191: the window glass's reflection is the renderer's own: the cube map left out of its shaders, its draws kept.
  void SetOwnGlassReflection(bool on) { own_glass_reflection_ = on; }
  // The game's shadow map as what receives shadows last got it (the world's draws, not the first person weapon's):
  // its view (Battlefield 1943: three cascades, a layer each) and each cascade's transform from the world (three
  // rows: x and y within -0.5 to 0.5 inside it, z the depth it is compared with; shadowed where z is the greater).
  // What stands under something along the light: the rain's cover (sky.h). False before any this frame.
  struct ShadowMap {
    Diligent::RefCntAutoPtr<Diligent::ITextureView> view;
    float cascades[3][3][4] = {};
    uint64_t frame = ~uint64_t(0);
  };
  const ShadowMap& shadow_map() const { return shadow_map_; }
  // The game's sky dome's matrix of this frame (its vertex shader's constants 0 to 3: the dome is set about the
  // camera, so its linear part is the view's): for the renderer's own sky in a view that shows no terrain (the
  // terrain's draws are where the sky's camera otherwise comes from). False if no dome was drawn this frame yet.
  bool DomeCamera(float m[4][4]) const;
  // The camera's place in the world as the game's lit shaders last had it (and the frame of that), for a view with
  // no terrain in it; false before any.
  bool WorldCamera(float eye[3], uint64_t* frame = nullptr) const;
  // Wetness on the first person weapon and hands ("weapons and objects drip and have a realistic wetness that dries
  // when not directly in rain or water", tried there first; 14 Nov 2026). Their colour texture (Battlefield 1943: the
  // pixel shader's texture 2, 1024 x 1024 DXT1) is drawn with a wet copy of itself in its place: darker, with beads
  // of water that stay where they are on the model, since they are in its texture. The copies are made by the
  // renderer (Sky::WetCopy) between draws: what is wanted is asked here, and given back with SetWetCopy.
  // D2203 (perf-ally-1219): the wet copy shader's `relief` of a texture (its colour on the whole, the shader's own
  // textureLod(srcTex, 0.5, 16)), read back once from the GPU: with it the renderer knows whether the copy is the same
  // at any time (a normal map or other texture the shader passes through, or the hands' copy without beads), and such
  // a copy is made again only when the wetness or the texture's data changes, not 60 times a second.
  struct WetRelief {
    Diligent::RefCntAutoPtr<Diligent::ITexture> staging;  // the 1x1 float read back
    uint64_t frame = 0;  // the frame it was asked in
    int state = 0;       // 0 not asked, 1 asked (copied to staging), 2 known, 3 failed
    float rgb[3] = {};
  };
  struct WetRequest {
    Diligent::RefCntAutoPtr<Diligent::ITextureView> original, copy;  // copy: the one to draw over, if there is one
    bool skin = false;  // the hands': wet, without drops
    bool vehicle = false;  // D217: a vehicle's: its copy twice as fine, its drops raindrop-sized
    bool relief_only = false;  // D217: a vehicle's other texture: drops raised only if it is a normal map
    std::shared_ptr<WetRelief> relief;  // D2203
  };
  // How many beads there are (0 to 1) and how strongly the wetness shows (0 to 1; drying fades it); tint_slot (a
  // developer's check, -1: none): that texture of the weapon's pixel shaders is drawn red instead.
  void SetWeaponWet(float count, float show, int tint_slot, double seconds) {
    wet_count_ = count, wet_show_ = show, wet_tint_ = tint_slot, wet_seconds_ = seconds;
  }
  double wet_seconds() const { return wet_seconds_; }
  bool TakeWetRequests(std::vector<WetRequest>& out);
  // timeless (D2203): 1 the copy is the same at any time (made again only when the wetness or the texture changes),
  // 0 it moves with the clock, -1 not known yet.
  void SetWetCopy(Diligent::ITextureView* original, Diligent::ITextureView* copy, int timeless = -1);
  // D2203: the settings the copies' class depends on (the wet shader's mode, the plain weapon, the developer's
  // check), as one key: a change forgets every copy's class.
  void SetWetClassKey(int key) {
    if (key == wet_class_key_) return;
    wet_class_key_ = key;
    for (WetCopy& w : wet_copies_) w.timeless = -1, w.asked = true;
  }
  float wet_count() const { return wet_count_; }
  float wet_show() const { return wet_show_; }
  // The first person weapon's view's projection, as its last draw had it (the weapon skin's particles; 0: none yet).
  float weapon_px() const { return weapon_px_; }
  float weapon_py() const { return weapon_py_; }
  int wet_tint() const { return wet_tint_; }
  // The hash of the pixel shader a draw with this program will use (0: none), before the draw is made.
  uint64_t PixelShaderHash(const StateTracker::Program& program);
  // Battlefield 1943's outdoor light, changed where its shaders get it (14 Nov 2026, "override the light values
  // where the renderer hands them to the game's shaders"): the sun's colour and the sky's and the ground's light are
  // float constants of 737 of its shaders (bf_lights.inc, from the shaders' own constant tables), and each is
  // multiplied by these as the constants are uploaded for a draw. The sun's direction and the shadows stay the game's.
  struct OutdoorLight {
    bool on = false;
    float key[3] = {1.0f, 1.0f, 1.0f};     // the sun's light (outdoorLightKeyColor and its specular colour)
    float sky[3] = {1.0f, 1.0f, 1.0f};     // the sky's (outdoorLightTopColor)
    float ground[3] = {1.0f, 1.0f, 1.0f};  // the ground's (outdoorLightBottomColor)
    // The sun (or the moon) moved ("Yes, move the sun"): where the light comes from now, radians, the azimuth from
    // the world's +z toward +x. The shading's direction is replaced, and the game's shadow pass is turned with it
    // (draw.cpp, LatchShadowTurn).
    bool turn = false;
    float azimuth = 0.0f, elevation = 0.0f;
    // The game's own painted sky is drawn (not sky.h's): its layers' colorScale is multiplied by the sky's light.
    bool game_sky = false;
    float painted[3] = {1.0f, 1.0f, 1.0f};
    // 0 to 1: with the shadows turned, they fall from toward 80 degrees up: an overcast's, straight under things, and
    // the rain's cover (sky.h) is then what is under something from nearly straight above.
    float steep = 0.0f;
    // D295: the sea's light as the game lights it (D245's one factor for all of it), 0 to 1; below 0 the key colour's
    // luminance, as before (sky.h, SkyLightUnderClouds).
    float sea = -1.0f;
  };
  // Once a frame, before its draws.
  void SetOutdoorLight(const OutdoorLight& light);
  // The direction the game's shaders last got as the sun's (outdoorLightDir, the world's); false before any.
  bool GameLightDir(float out[3]) const {
    for (int i = 0; i < 3; ++i) out[i] = game_light_dir_[i];
    return game_light_dir_valid_;
  }
  // Whether the last draw was the game's scoped picture (asked once after each draw).
  bool TakeScopeMaskDrawn() {
    const bool drawn = scope_mask_drawn_;
    scope_mask_drawn_ = false;
    return drawn;
  }
  // D168: while the scope's lens is drawn (until the frame's end), the game's reticle, a full screen 2D quad drawn with
  // the HUD, is cut to the lens's square (host pixels of the output; right <= left: not cut), so its lines end at the
  // lens and the world around it has none.
  void SetScopeClip(int left, int top, int right, int bottom) { scope_clip_ = Diligent::Rect{left, top, right, bottom}; }
  // At the frame's end: whether it was a menu (its boxed area), and the frame's run state cleared.
  void EndHudFrame() {
    hud_menu_ = (hud_backdrop_ || GameMenuRecently()) && !hud_mesh_;
    hud_tally_.menu_frames += hud_menu_;
    hud_scope_ = hud_mesh_;
    hud_area_ = 0, hud_prev_ = {}, hud_mesh_ = false, hud_backdrop_ = false;
    hud_seen_last_.swap(hud_seen_);
    hud_seen_.clear();
    hud_panels_.clear();
    ++hud_frame_;
  }
  // The next draws are the main 3D view's (D47): those into targets of this guest size are shifted by the
  // jitter, in host pixels.
  // The depth range of the last jittered draw's viewport (z of the near plane, of the far plane): reversed
  // when near is above far, as in games that clear depth to 0.
  // The viewport depth range of the last draw that offered to the camera vote (the world's: Battlefield 1943's first
  // person weapon, drawn last with another range, offers none that wins). For the motion blur's reprojection.
  float vote_z_min() {
    DrainMotion();
    return vote_z_[0];
  }
  float vote_z_max() {
    DrainMotion();
    return vote_z_[1];
  }
  // D827: that draw's projection (clip z = a x view z + b, clip w = view z; and px, py), and the last offering draw's
  // that is not the world's (Battlefield 1943's first-person weapon: near 0.1 m, far 7.5 m) with its depth range. The
  // world's clip z is 0 at about 21 m in Battlefield 1943, and nearer than that below 0: not clipped, stored above the
  // near plane's depth (up to about 0.014 against 0.0047).
  // a = b = 0: not known.
  void VoteProjection(float world[4], float weapon[4], float weapon_z[2]) {
    DrainMotion();
    std::memcpy(world, vote_projection_, sizeof(vote_projection_));
    std::memcpy(weapon, weapon_projection_, sizeof(weapon_projection_));
    weapon_z[0] = weapon_vote_z_[0], weapon_z[1] = weapon_vote_z_[1];
  }
  float jittered_z_min() const { return jittered_z_[0]; }
  float jittered_z_max() const { return jittered_z_[1]; }
  void SetJitter(bool on, float x, float y, uint32_t guest_width, uint32_t guest_height) {
    jitter_on_ = on;
    jitter_[0] = x;
    jitter_[1] = y;
    jitter_size_[0] = guest_width;
    jitter_size_[1] = guest_height;
  }
  // The motion of objects that move on their own (D48, motion.h): the jittered draws that write depth are
  // matched with the last frame's, and those that moved are kept for DrawObjectMotion.
  void SetObjectMotion(bool on) {  // (set before every draw: the motion thread waited for only at a change, D819)
    if (on == object_motion_on_) return;
    DrainMotion();
    object_motion_on_ = on;
  }
  // The camera's reprojection by a vote of the same draws (D118, camera_vote.h): each offers the matrix its
  // world-view-projection gives from this frame's clip space to the last frame's.
  void SetCameraVote(bool on) {
    if (on == camera_vote_on_) return;
    DrainMotion();
    camera_vote_on_ = on;
  }
  // The main 3D view found from the draws (D119): while waiting, the first draw into a target of the jitter's size that
  // writes depth with a perspective matrix in its vertex constants starts it (it and the next ones are jittered, as
  // after SetJitter(true), when `jitter`). TakeSceneStarted: whether a draw started it since the last call.
  void SetSceneStart(bool waiting, bool jitter) {
    waiting_for_scene_ = waiting;
    jitter_scene_ = jitter;
  }
  bool TakeSceneStarted() {
    bool started = scene_started_;
    scene_started_ = false;
    return started;
  }
  // The perspective matrix of the draw that started it (column form: clip = m x position), its world-view-projection:
  // the camera's planes and field of view for frame generation (D124).
  const Mat4d& scene_start_matrix() const { return scene_start_matrix_; }
  // D132: the camera's projection by a vote of the output-size depth-writing draws with a perspective matrix since the
  // last call (King Kong's AoCameraFinder): the view's first draw can be another camera's (Battlefield 1943 draws its
  // first person weapon's depth first, near 0.1 and far 7.5). The projection most draws agree on; false if none.
  void SetProjectionVote(bool on) { projection_vote_ = on; }
  // With its draws' viewport depth range (Battlefield 1943 maps the world's depth to 0.0047 down to 0, reversed).
  bool TakeProjection(GtaoProjection& out, float& z_min, float& z_max);
  // The main view's terrain draws are kept in `terrain` (terrain.h; null: none).
  void SetTerrainCapture(TerrainFrame* terrain) { terrain_ = terrain; }
  // D427: the main view's camera in each depth partition from the world's draws the matrix table lists (a
  // view-projection at c12; or a matrix there with the object's world at c16, tried as both the view-projection and
  // the object's world-view-projection), for the Christmas pieces where no terrain is drawn (looking up from a
  // carrier) or not in every partition. In each partition the camera most draws agree on. Off: none kept.
  void SetXmasViewCapture(bool on) { xmas_view_capture_ = on; }
  // That camera's partitions of frame `frame` (or of the one before, if this one has none yet); false if none.
  // D605: with `pick`, in each partition the camera most draws agree on among those `pick` takes (it is given the
  // camera and may write another in its place: one moved from a carrier's own space into the world's); a partition
  // with none is left out.
  using XmasPick = std::function<bool(const float (*cam)[4], float (*use)[4])>;
  bool XmasViewNow(TerrainFrame* out, uint64_t frame, const XmasPick& pick = {}) const;
  // D605: every camera the listed draws of that frame (as XmasViewNow takes it) voted for, up to `max`; their count.
  uint32_t XmasViewCameras(uint64_t frame, std::array<float, 16>* out, uint32_t max) const;
  // D169: the sky dome's camera kept in `sky` (null: none), the first of a frame's.
  // D163: the night's lamps on models: a main view draw that writes depth with one of these index counts reports its
  // world-view-projection (column form) to `report`; null: none.
  // `index_counts` holds pairs: an index count, the first register of the model's world matrix.
  // D217: the vehicles' bodies, by their draws' index counts (pairs as SetModelLamps's: an index count, a register),
  // wet in the rain as the first person weapon is (their colour texture drawn with a wet copy); null: none.
  // D482: with each pair, the model's controls (wet_bake.h's WetModelClear).
  void SetWetModels(const std::vector<uint32_t>* index_counts, const std::vector<WetModelClear>* clears) {
    wet_models_ = index_counts, wet_model_clears_ = clears;
  }
  // D470: the weapon's and the vehicles' meshes baked into their colour textures' space as they are drawn wet
  // (wet_bake.h), for the weather on their surface in the mesh's own space (native_x_renderer_wet_surface_model).
  void SetWetSurfaceModel(bool on) { wet_surface_model_ = on; }
  void SetModelLamps(const std::vector<uint32_t>* index_counts, void (*report)(uint32_t, const Mat4d&)) {
    model_lamp_counts_ = index_counts;
    model_lamp_report_ = report;
  }
  // D222: the parts drawn only while a building stands (its roof), by their draws' index counts (sorted): a main view
  // draw that writes depth with one of them reports the places of the rigid matrices among its vertex shader's
  // constants c16 to c47 (at most 4, x y z each) to `report`; null: none.
  void SetIntactParts(const std::vector<uint32_t>* index_counts, void (*report)(uint32_t, const float*, uint32_t)) {
    intact_counts_ = index_counts;
    intact_report_ = report;
  }
  // NXR_ROOMS_PARTS=1 (tests, 0.4.8.6 rain2): every such draw reported, whatever its index count (what each building
  // is drawn of, to tell its parts that go when it is destroyed).
  void SetIntactAll(bool all) { intact_all_ = all; }
  // D422: where the buildings with rooms stand (x y z each), while the event is on (their shared textures recoloured
  // only in the draws there); null: none.
  void SetXmasHutPlaces(const std::vector<float>* places) { xmas_hut_places_ = places; }
  // The vote of the main view's draws since the last call (column form: last clip = r x this clip), and starts the
  // next. False when no draw offered one. The winner is also kept for DrawObjectMotion (D120).
  bool TakeCameraVote(Mat4d& reprojection, uint32_t& votes, uint32_t& offers) {
    DrainMotion();
    bool voted = camera_vote_.Result(reprojection, votes, offers);
    camera_vote_.Begin();
    ++vote_views_;
    camera_winner_valid_ = voted;
    if (voted) camera_winner_ = reprojection;
    return voted;
  }
  // The next draw waits for its shaders' translation and its pipeline instead of being skipped (D101): a draw into
  // an offscreen target, which may be drawn once and resolved (a mask, a blurred copy of the scene). `budget_ms`:
  // 0 waits up to the limit (3 s); else the frame's waits together stop at that many ms, and the draw is skipped
  // (D128).
  // D406: true while a new MSAA setting's stored pipelines are being made in the background.
  bool MsaaPreparing() const { return msaa_prep_boost_; }
  void SetWaitForPipelines(bool on, double budget_ms = 0.0) {
    wait_for_pipelines_ = on;
    wait_budget_ms_ = budget_ms;
  }
  // The float constants that hold a texture's size (Profile::texture_size_constants, D93).
  // D164: pixel shaders that read their pixel position get it as the host pixel's centre less one guest pixel.
  void SetParamGenTexelCentre(bool on) { param_gen_texel_centre_ = on; }
  // D265: a stored vertex variant with this run's nan_clip.
  uint64_t StoredVertexModification(uint64_t value) const;
  // D197: the shadow map's fetch constant for soft shadows (Profile::soft_shadow_fetch_constant), before Initialize.
  void SetSoftShadowFetchConstant(uint32_t fetch_constant) { soft_shadow_fetch_constant_ = fetch_constant; }
  void SetTextureSizeConstants(const Profile::TextureSizeConstant* constants, uint32_t count) {
    texture_size_constants_ = std::span(constants, count);
  }
  // Draws the motion of the kept draws into `motion` (kMotionVectorFormat), where their depth equals
  // `depth`'s (the depth-stencil view of the main view's depth target), over the camera's motion. Returns
  // how many were drawn. Binds its own targets (the next draw binds its own again).
  uint32_t DrawObjectMotion(Diligent::ITextureView* motion, Diligent::ITextureView* depth);
  // The player's weapon skin's light on the gun's own mesh (weapon_skin.h): this frame's skinned draws of the first
  // person weapon drawn again into `target` (cleared to nothing first; the depth's size), with their own vertex
  // shader and the skin's pixel shader, where their depth is what `depth` holds. The count. Binds its own targets.
  uint32_t DrawSkinOver(Diligent::ITextureView* target, Diligent::ITextureView* depth);
  // D416: the Christmas event's lights in the palms (christmas_look.h): this frame's draws of the palms' trunks and
  // crowns drawn again into `color` (added to it), with their own vertex shader and the lights' pixel shader, where
  // their depth is what `depth` holds (the main view's, its twin with MSAA: draws of another sample count are left).
  // The count; clears the kept draws. Binds its own targets.
  uint32_t DrawXmasPalms(Diligent::ITextureView* color, Diligent::ITextureView* depth);
  bool HasXmasPalms() const;
  // D539: where the last frame's palms with those lights stand, from their trunks' draws (the matrix table's
  // worldMatrix): the world's origin x y z and its up axis (the matrix's second column, its scale kept), 6 floats each.
  const std::vector<float>& XmasPalmPlaces() const { return xmas_palm_places_last_; }
  // D432: the draws kept out of the ambient occlusion (Profile::ao_keep_out_vertex_shaders), kept while `on` (set
  // every frame by the renderer: native_ao_keep_out with the occlusion on).
  void SetAoKeepOutShaders(const uint64_t* hashes, size_t count) {
    for (size_t i = 0; i < std::size(ao_keep_out_vs_); ++i) ao_keep_out_vs_[i] = i < count ? hashes[i] : 0;
  }
  void SetAoKeepOut(bool on) { ao_keep_out_on_ = on; }
  bool HasAoKeepOut() const;
  // This frame's kept draws drawn again into `mask` (R8_UNORM, one sample, cleared to 0 by the caller) as 1 where their
  // depth is what `depth` holds (the main view's one-sample depth, the same size). The count; clears the kept draws.
  uint32_t DrawAoKeepOut(Diligent::ITextureView* mask, Diligent::ITextureView* depth);
  void ClearAoKeepOut();
  // D447, D448: the surface weather's mask (Profile::surface_mask_shaders), its draws kept while `on` (set every frame
  // by the renderer: any of its users on). DrawSurfaceMask: this frame's kept draws drawn again into `mask` (RGBA8, one
  // sample, cleared to 0 by the caller), each into its channels, where it is the nearest thing (a draw that wrote
  // depth: its depth equal to what `depth` holds; one that did not, a decal: by its own depth test). The count; clears
  // the kept draws.
  void SetSurfaceMaskShaders(const native_x_renderer::Profile::SurfaceMaskShader* shaders, size_t count) {
    for (size_t i = 0; i < std::size(surface_mask_); ++i) surface_mask_[i] = i < count ? shaders[i] : native_x_renderer::Profile::SurfaceMaskShader{};
  }
  // (D475: `channels` the mask's channels drawn: all with snow; only alpha, the run-offs' keep-out, in rain alone.)
  void SetSurfaceMask(bool on, uint8_t channels = 15) { surface_mask_on_ = on && channels; surface_mask_channels_ = channels; }
  void SetSurfaceMaskVehicles(bool on) { surface_mask_vehicles_ = on; }  // D481: the vehicles' draws in its alpha
  // D504: the vehicles' draws marked in its alpha at 0.8 (no lying snow on them), with snow lying.
  void SetSurfaceMaskSnowVehicles(bool on) { surface_mask_snow_vehicles_ = on; }
  // D642: the models the snow only speckles (Profile::snow_light_models), marked in its alpha at 0.2 with snow lying.
  void SetSnowLightModels(const native_x_renderer::Profile::SnowLightModel* models, size_t count) {
    for (size_t i = 0; i < std::size(snow_light_models_); ++i)
      snow_light_models_[i] = i < count ? models[i] : native_x_renderer::Profile::SnowLightModel{};
  }
  void SetSnowBareModels(const native_x_renderer::Profile::SnowLightModel* models, size_t count) {  // D647
    for (size_t i = 0; i < std::size(snow_bare_models_); ++i)
      snow_bare_models_[i] = i < count ? models[i] : native_x_renderer::Profile::SnowLightModel{};
  }
  void SetBlockerSkipGrass(bool on) { blocker_skip_grass_ = on; }  // D647: the undergrowth covers nothing
  void SetSurfaceMaskSnowLight(bool on) { surface_mask_snow_light_ = on; }
  // D668: the lying snow held by the world: the roads' draws kept for their map (`on` with the mask's roads); a listed
  // light snow model's place kept for good. DrawRoadMap: the roads not in the map yet drawn into it (R8, a render target
  // of one mip) by `to_map` (rows, world to clip); their count. ForgetRoads: the map was cleared (another level).
  void SetSnowInWorld(bool on) { snow_in_world_ = road_map_on_ = on; }
  bool HasRoadDraws() const { return !road_draws_.empty(); }
  uint32_t DrawRoadMap(Diligent::ITextureView* map, const float to_map[16]);
  void ForgetRoads() { road_seen_.clear(); }
  void SetSurfaceMaskNear(bool on) { surface_mask_near_ = on; }  // D527: at or a hair nearer, not equal alone
  // D533: the profile's grass tint shaders (Profile::grass_tint_shaders), and once a frame the tint's swap: (hue, amount)
  // for the system constants' soft_shadow[3] of the white grass's draws (amount 0: the game's own tint), and whether
  // the ferns and bushes are left green (D449's dusting on: their tint left as it is).
  void SetGrassTintShaders(const native_x_renderer::Profile::GrassTintShader* shaders, size_t count) {
    for (size_t i = 0; i < std::size(grass_tint_shaders_); ++i)
      grass_tint_shaders_[i] = i < count ? shaders[i] : native_x_renderer::Profile::GrassTintShader{};
  }
  void SetGrassTint(const float row[4], bool foliage_dust) {
    for (int i = 0; i < 4; ++i) grass_tint_[i] = row[i];
    grass_tint_foliage_dust_ = foliage_dust;
  }
  // D507: the vehicles' bodies (the D217 list) left out of the blocker map while it snows (no lee behind them).
  void SetBlockerSkipVehicles(bool on) { blocker_skip_vehicles_ = on; }
  // D641: the map's models known by their mesh and place, not their shaders (a muzzle flash's light swaps those).
  void SetBlockerByPlace(bool on) { blocker_by_place_ = on; }
  bool HasSurfaceMask() const { return !surface_draws_.empty(); }
  uint32_t DrawSurfaceMask(Diligent::ITextureView* mask, Diligent::ITextureView* depth);
  // D191: the window glass's draws of this frame drawn again into `mask` (R32 float, cleared to 0 by the caller): each
  // pixel the nearest pane's depth, untested (the reflection's pass tests it against the world's depth). The count.
  uint32_t DrawGlassMask(Diligent::ITextureView* mask, bool sea = false, Diligent::ITextureView* depth = nullptr);
  // D252: the planar reflection (Reflections: Planar). While on, the main view's world draws (those that write depth,
  // but the first person weapon's and the sea's) are kept, to be drawn again mirrored in the sea's plane.
  void SetPlanarReflection(bool on) { planar_on_ = on; }
  uint32_t planar_draw_count() const { return uint32_t(planar_draws_.size()); }
  bool sea_seen() const { return sea_seen_; }  // a draw of the sea's in the view this frame (D252)
  // Draws the kept draws into `color` (RGBA16F) with `depth` (D32_FLOAT, cleared to 0: the depth grows toward the
  // eye), mirrored in the plane y = `sea` (each depth partition's view-projection from this frame's terrain, `terrain`),
  // what is under the water clipped by an oblique near plane. `debug` 1: drawn as they were (no mirror), a check that
  // the replay matches the view. `scale`: the targets' size over the view's (0.5: half; the viewports and scissors
  // scaled by it). Returns how many were drawn; the list is emptied.
  uint32_t DrawPlanar(Diligent::ITextureView* color, Diligent::ITextureView* depth, float sea, int debug,
                      const TerrainFrame* terrain, float scale = 1.0f);
  // D304: the rain's and the snow's blocker map (sky.h, Sky::BlockerTarget). While on (the frames it is made on), the
  // main view's world draws the planar reflection would keep (those that write depth, but the first person weapon's and
  // the sea's) are kept, the terrain's patches left out, to be drawn again from above.
  // D306: spread over `slices` frames, the draws of slice `slice` kept this frame (each model's slice for good, given it
  // when first seen: the lightest then), so the map's draws cost the same every frame.
  void SetBlockerKeep(bool on, uint32_t slice = 0, uint32_t slices = 1) {
    blocker_keep_ = on, blocker_slice_ = slice, blocker_slices_ = slices < 1 ? 1 : slices > 16 ? 16 : slices;
  }
  bool blocker_keeping() const { return blocker_keep_; }
  // D643: the draws left out of the map since the last call because their pipelines were still being made.
  uint32_t TakeBlockerMissing() { return std::exchange(blocker_missing_, 0u); }
  uint32_t blocker_draw_count() const { return uint32_t(blocker_draws_.size()); }
  // Draws the kept draws into `depth` (D32_FLOAT, `size` texels square, cleared to 0 by the caller: larger is higher) with
  // `color` (R8, written and not read: their own pixel shaders cut out what they cut out, a palm's fronds), through
  // `to_map` (rows, clip = to_map x (world, 1)): each draw's world-view-projection taken back to the world by its depth
  // partition's view-projection from this frame's terrain (as DrawPlanar), then into the map. The system constants'
  // viewport transform as none (clip = NDC). Returns how many were drawn; the list is emptied (null targets: only that).
  uint32_t DrawBlockers(Diligent::ITextureView* color, Diligent::ITextureView* depth, const double to_map[16],
                        uint32_t size, const TerrainFrame* terrain);
  uint32_t glass_draw_count() const { return uint32_t(glass_draws_.size()); }
  uint32_t sea_draw_count() const { return uint32_t(sea_draws_.size()); }  // D190: the sea's, the same way
  // D190: the picture as it was just after the sea's last draw this frame (null: not taken), before anything
  // see-through drawn over it (a flag, smoke); TakeSeaAfter takes it now if the sea was the last drawn.
  Diligent::ITexture* sea_after() const;
  bool sea_after_due() const { return sea_after_due_; }
  // D190: the renderer's sky for the sea's own sky cube: its zenith and horizon as shown (exposure in), RGB.
  void SetSeaSky(const float zenith[3], const float horizon[3]);
  // D205: the sea's height (the renderer's sky reads it), for the turned shadows' pivot; NaN when not known.
  void SetSeaLevel(float sea) { sea_level_ = sea; }
  void TakeSeaAfter();
  static bool IsSeaShader(uint64_t ps) {
    return ps == 0x60BD629ABC6BFCFCull || ps == 0xBEAD02FECCE1E2EAull || ps == 0x2715129AEB1C7AE7ull ||
           ps == 0xED75062BA2E66F5Dull || ps == 0xC7F420106FAD9628ull || ps == 0xFEFCD04010C7CA86ull ||
           ps == 0x1139C2856EADF277ull || ps == 0xF819F26C2C47D01Bull;
  }

  // D806: for the draws kept for a motion draw because registers other than their matrix changed, how often each
  // register was the first such one (since the last call).
  std::array<uint32_t, 256> TakeMotionRegisterCounts() {
    DrainMotion();
    std::array<uint32_t, 256> out = motion_register_counts_;
    motion_register_counts_ = {};
    return out;
  }
  struct Stats {
    uint32_t draws = 0, drawn = 0, no_targets = 0, failed = 0;
    uint32_t translating = 0;  // skipped: a shader was still being translated (D34)
    uint32_t compiling = 0;    // skipped: their pipeline was still compiling (D28)
    // Draws that waited for their shaders or pipeline instead (D101), and how long.
    uint32_t waited = 0;
    double waited_ms = 0.0, max_waited_ms = 0.0;
    // D406: pipelines the stored set's preparation created this frame (not built on a draw's demand).
    uint32_t stored_prepared = 0;
    // Texture bindings: resolved, guest, placeholders, and placeholders for the other dimension's binding.
    uint32_t textures_resolved = 0, textures_guest = 0, textures_placeholder = 0, textures_other_dimension = 0;
    uint32_t copies = 0;  // buffer copies (guest memory pages, converted indices)
    // Texture and sampler variables set, and draws that committed their shader resources (D82); binding sets
    // created, and kept now (D111).
    uint32_t bindings_set = 0, committed = 0;
    uint32_t binding_sets_created = 0, binding_sets_kept = 0;
    // Inline draws whose data the game had reused by the time they were drawn, restored from their copy (D71).
    uint32_t inline_restored = 0;
    // Object motion (D48): main view draws matched with the last frame's, of those the ones that moved,
    // and their motion draws drawn; those that moved with the camera only, left to the camera's motion (D120).
    uint32_t motion_matched = 0, motion_moved = 0, motion_drawn = 0, motion_camera = 0;
    // D806: why a moved draw got a motion draw: no perspective matrix found, other registers changed, or its
    // reprojection not the camera's.
    uint32_t motion_no_matrix = 0, motion_other_registers = 0, motion_not_camera = 0;
    uint64_t motion_candidates = 0, motion_summarized = 0, motion_match_ns = 0, motion_draw_ns = 0;
    uint64_t motion_wait_ns = 0, motion_keep_ns = 0;  // D820: the render thread waiting for the motion thread, making the motion draws
    uint64_t motion_crowded = 0;  // D812
    uint64_t motion_queued = 0, motion_queued_crowded = 0, motion_queue_bytes = 0;  // D1004: draws queued, of them crowded, bytes copied
    uint64_t motion_small_change = 0;  // D813: moved draws without a matrix, changed in 1 or 2 registers
    uint32_t motion_longest_key = 0;
    uint64_t uploaded_bytes = 0;
    uint64_t unchanged_bytes = 0;  // requested again, not copied: unchanged (D35)
    // Guest memory pages rewritten every frame, left unwatched: compared at each request (D97), how many now, and
    // the memory their copy on the CPU takes (D110).
    uint64_t unwatched_hashed_bytes = 0;
    uint32_t unwatched_pages = 0;
    uint64_t unwatched_copy_bytes = 0;
    // Uploads ahead (D98): the batches requested and the draws they covered.
    uint32_t ahead_batches = 0, ahead_draws = 0;
    // Shader analyses and pipelines (render thread), translations with their host shaders (worker threads).
    internal::CreationTime analyses, translations, pipelines;
  };
  Stats TakeStats();
  // Totals for the log.
  size_t shader_count() const;
  size_t pipeline_count() const;
  // win-0486: the pipeline cache, for the first-use timers in the hitch line.
  const PipelineCache* pipeline_cache() const { return pipelines_.get(); }
  // Guest texture loads since the start.
  uint64_t texture_loads() const;
  uint64_t texture_loaded_bytes() const;
  uint64_t texture_loads_unchanged() const;
  uint64_t textures_unsupported() const;
  // Guest textures on the host now: count and bytes.
  uint64_t texture_count() const;
  uint64_t texture_host_bytes() const;

 private:
  bool DrawInternal(const StateTracker::Program& vertex_program, const StateTracker::Program& pixel_program,
                    std::span<const Copy> copies, const std::array<HostTarget*, 5>& targets);
  // ShaderCache::Get and GetHostShader through the caches below (D81).
  void NoteShadowMap(uint32_t stage, uint32_t fetch_constant, Diligent::IDeviceObject* view);
  rex::graphics::SpirvShader* FindShader(rex::graphics::xenos::ShaderType type, const StateTracker::Program& program,
                                         bool* new_failure);
  Diligent::IShader* FindHostShader(rex::graphics::SpirvShader& shader, uint64_t modification, bool& pending);
  // The stored shaders and pipelines (D42): read, then the pipelines created as their shaders get ready.
  void OpenStorage(const std::filesystem::path& storage);
  void PrepareStored();
  void PublishStoredProgress();
  void SavePipelineCache();
  void FillSystemConstants(const DrawContext& draw);
  void CaptureTerrain(const rex::graphics::RegisterFile& regs, const rex::graphics::SpirvShader& vertex_shader,
                      const Diligent::Viewport& viewport, const Diligent::Rect& scissor, const PipelineState& state);
  // Keeps a draw that moved for DrawObjectMotion (D48).
  struct MotionDraw;
  struct SkinDraw;
  struct XmasDraw;
  void KeepXmasDraw(rex::graphics::SpirvShader& vertex_shader, uint64_t vertex_modification, const PipelineState& state,
                    const Diligent::Viewport& viewport, const Diligent::Rect& scissor, Diligent::IBuffer* index_buffer,
                    uint64_t index_offset, Diligent::VALUE_TYPE index_type, uint32_t vertex_count);
  // D416: what this draw's pixel shader samples of the Christmas look's textures (XmasNote, in the bindings' loop).
  void XmasNote(uint32_t fetch_constant, const rex::graphics::SpirvShader& pixel_shader);
  bool xmas_on_ = false;       // ChristmasOn() at this draw
  bool snow_grass_on_ = false;  // D428: the grass white now (SnowGrassOn) at this draw
  uint32_t xmas_snow_draws_ = 0;  // D419: this frame's particle draws made snow
  uint8_t xmas_kind_now_ = 0;  // the kind of the palm texture this draw samples (0: none)
  uint8_t xmas_head_now_ = 0;  // D421: the kind of the head or kit texture this draw samples (0: none)
  // D422: the places of the buildings with rooms (x y z each; null: none), and whether this draw is at one (-1: not
  // looked yet).
  const std::vector<float>* xmas_hut_places_ = nullptr;
  uint8_t xmas_bomber_now_ = 0;   // D423: the kind of the bomber texture this draw samples (0: none)
  bool xmas_bomb_now_ = false;    // D423: this draw samples the raid's bombs' texture
  uint64_t xmas_draw_keys_[8] = {};  // (NXR_XMAS_HUT_LOG: this draw's textures' content keys, and format/size)
  uint32_t xmas_draw_fwh_[8][3] = {};
  uint32_t xmas_draw_key_n_ = 0;
  void XmasRaidLog(const rex::graphics::RegisterFile& regs, uint32_t index_count);
  int8_t xmas_at_hut_ = -1;
  bool XmasAtHut(const rex::graphics::RegisterFile& regs);
  template <typename Bindings>
  uint8_t XmasHutGrey(const Bindings& bindings);
  uint8_t xmas_location_ = 0, xmas_u_ = 0, xmas_v_ = 1;  // the interpolator its place on that texture comes in
  std::vector<XmasDraw> xmas_draws_;
  std::vector<uint8_t> xmas_data_;
  // Hotfix 0.4.8.11: the palms' bulbs' cost on the render thread (DrawXmasPalms logs it every 600 frames).
  uint64_t xmas_stat_frames_ = 0, xmas_stat_kept_ = 0, xmas_stat_drawn_ = 0, xmas_stat_bytes_ = 0;
  double xmas_stat_ms_ = 0.0, xmas_keep_ms_ = 0.0;
  std::vector<float> xmas_palm_places_, xmas_palm_places_last_;  // D539
  Diligent::RefCntAutoPtr<Diligent::IShader> xmas_palm_ps_[16];
  uint32_t xmas_palm_failed_ = 0;  // a bit per interpolator whose shader did not compile
  // D432: the draws kept out of the ambient occlusion (XmasDraw's record: the same replay).
  void KeepAoKeepOutDraw(rex::graphics::SpirvShader& vertex_shader, uint64_t vertex_modification,
                         const PipelineState& state, const Diligent::Viewport& viewport, const Diligent::Rect& scissor,
                         Diligent::IBuffer* index_buffer, uint64_t index_offset, Diligent::VALUE_TYPE index_type,
                         uint32_t vertex_count);
  void KeepSurfaceMaskDraw(rex::graphics::SpirvShader& vertex_shader, uint64_t vertex_modification,
                           const PipelineState& state, const Diligent::Viewport& viewport, const Diligent::Rect& scissor,
                           Diligent::IBuffer* index_buffer, uint64_t index_offset, Diligent::VALUE_TYPE index_type,
                           uint32_t vertex_count, uint8_t channels);
  native_x_renderer::Profile::SurfaceMaskShader surface_mask_[24] = {};
  bool surface_mask_on_ = false;
  uint8_t surface_mask_channels_ = 15;  // D475
  bool surface_mask_vehicles_ = false;  // D481
  bool surface_mask_snow_vehicles_ = false;  // D504
  bool surface_mask_near_ = true;  // D527
  bool blocker_skip_vehicles_ = false;  // D507
  bool blocker_by_place_ = true;        // D641
  bool surface_mask_snow_light_ = false;  // D642
  native_x_renderer::Profile::SnowLightModel snow_light_models_[12];  // D642
  native_x_renderer::Profile::SnowLightModel snow_bare_models_[4];    // D647
  bool blocker_skip_grass_ = false;                                   // D647
  struct SnowLightPlace {
    float at[3] = {};
    uint64_t frame = 0;  // the frame it was last drawn in, and one (0: never)
  };
  SnowLightPlace snow_light_places_[8];
  bool SnowLightDraw(uint64_t vs, uint32_t vertex_count);
  // D647: whether this draw is a vehicle's (its body known already, or a listed part, or what is drawn at the place of
  // a body this frame); a body's place is noted.
  SnowLightPlace snow_vehicle_places_[64];
  uint32_t snow_vehicle_place_next_ = 0;
  bool SnowVehicleDraw(uint64_t vs, uint32_t vertex_count, bool body);
  bool snow_vehicle_draw_ = false;  // D504: this draw a vehicle's body (the D217 list), with snow lying
  bool surface_failed_ = false;
  std::vector<XmasDraw> surface_draws_;
  std::vector<uint8_t> surface_data_;
  void ReplayMaskDraw(const XmasDraw& draw, const uint8_t* data);
  // D668: the roads' map.
  struct RoadKey {
    uint64_t key;
    uint32_t matrix;
    bool transposed;
  };
  void KeepRoadDraw(rex::graphics::SpirvShader& vertex_shader, uint64_t vertex_modification, const PipelineState& state,
                    Diligent::IBuffer* index_buffer, uint64_t index_offset, Diligent::VALUE_TYPE index_type,
                    uint32_t guest_count, uint32_t vertex_count);
  bool snow_in_world_ = false, road_map_on_ = false;
  std::vector<XmasDraw> road_draws_;
  std::vector<uint8_t> road_data_;
  std::vector<RoadKey> road_keys_;
  std::unordered_set<uint64_t> road_seen_;
  Diligent::RefCntAutoPtr<Diligent::IShader> surface_ps_;
  Diligent::RefCntAutoPtr<Diligent::IShader> surface_cloth_ps_;  // D485
  Diligent::RefCntAutoPtr<Diligent::IShader> surface_vehicle_ps_;  // D504
  Diligent::RefCntAutoPtr<Diligent::IShader> surface_snow_light_ps_;  // D642
  uint64_t ao_keep_out_vs_[4] = {};
  bool ao_keep_out_on_ = false;
  native_x_renderer::Profile::GrassTintShader grass_tint_shaders_[4] = {};  // D533
  float grass_tint_[4] = {};
  float grass_tint_row_[4] = {};  // this draw's (gamma encoded for a gamma fetch)
  bool grass_tint_foliage_dust_ = true;
  bool grass_tint_draw_ = false;  // this draw's pixel shader is D533's (FillSystemConstants fills soft_shadow[3])
  bool keep_out_failed_ = false;
  std::vector<XmasDraw> keep_out_draws_;
  std::vector<uint8_t> keep_out_data_;
  Diligent::RefCntAutoPtr<Diligent::IShader> keep_out_ps_;
  void KeepSkinDraw(rex::graphics::SpirvShader& vertex_shader, uint64_t vertex_modification, const PipelineState& state,
                    const Diligent::Viewport& viewport, const Diligent::Rect& scissor, Diligent::IBuffer* index_buffer,
                    uint64_t index_offset, Diligent::VALUE_TYPE index_type, uint32_t vertex_count);
  // D551: the held flag's draws (SetHeldFlagMatrices), kept from the world's pass with their own pipeline, and drawn again
  // before the first person weapon's first draw after it (DrawHeld, into the weapon's targets: the same formats).
  struct HeldDraw {
    Pipeline* pipeline;
    size_t data;
    uint32_t vs_size, ps_size;
    uint32_t objects, object_count;
    Diligent::Viewport viewport;
    Diligent::Rect scissor;
    Diligent::IBuffer* index_buffer;
    uint64_t index_offset;
    Diligent::VALUE_TYPE index_type;
    uint32_t vertex_count;
    float blend[4];
    uint32_t stencil_reference;
    bool stencil;
    uint16_t rtv_formats[4];
    uint16_t dsv_format;
    uint8_t render_target_count, samples;
    const void* depth_view;  // the depth target it was drawn into
    int which;  // 0 the pole, 1 the flag
  };
  std::vector<HeldDraw> held_draws_;
  std::vector<uint8_t> held_data_;
  std::vector<Diligent::IDeviceObject*> held_objects_;
  std::vector<Diligent::IDeviceObject*> held_set_objects_;
  uint64_t held_frame_ = ~0ull;   // the frame held_on_ and the list are for
  bool held_on_ = false;          // the flag is held this frame (its draws are looked for)
  float held_matrix_[2][16] = {};
  bool held_have_[2] = {};
  uint32_t held_drawn_ = 0, held_kept_total_ = 0, held_mismatch_ = 0;
  uint64_t held_clears_at_ = 0;  // the depth clears counted when it was last drawn (NXR_HELD_LOG)
  float weapon_z_[2] = {};     // the weapon draw's depth range (ClassifyWeapon)
  void HeldFrame();
  int HeldMatch();
  int held_match_ = -1;  // this draw's (HeldMatch)
  void KeepHeldDraw(Pipeline* pipeline, bool binding_sets, const PipelineState& state, const Diligent::Viewport& viewport,
                    const Diligent::Rect& scissor, Diligent::IBuffer* index_buffer, uint64_t index_offset,
                    Diligent::VALUE_TYPE index_type, uint32_t vertex_count, const float blend[4], bool stencil,
                    uint32_t stencil_reference);
  void DrawHeld(const PipelineState& state);
  void KeepPlanarDraw(rex::graphics::SpirvShader& vertex_shader, const rex::graphics::SpirvShader* pixel_shader,
                      const PipelineState& state, const Diligent::Viewport& viewport, const Diligent::Rect& scissor,
                      Diligent::IBuffer* index_buffer, uint64_t index_offset, Diligent::VALUE_TYPE index_type,
                      uint32_t vertex_count, const float blend[4]);
  void KeepGlassDraw(rex::graphics::SpirvShader& vertex_shader, uint64_t vertex_modification, const PipelineState& state,
                     const Diligent::Viewport& viewport, const Diligent::Rect& scissor, Diligent::IBuffer* index_buffer,
                     uint64_t index_offset, Diligent::VALUE_TYPE index_type, uint32_t vertex_count, bool sea = false);
  void KeepMotionDraw(rex::graphics::SpirvShader& vertex_shader, uint64_t vertex_modification,
                      const PipelineState& state, const uint8_t* previous_constants,
                      const Diligent::Viewport& viewport, const Diligent::Rect& scissor,
                      Diligent::IBuffer* index_buffer, uint64_t index_offset, Diligent::VALUE_TYPE index_type,
                      uint32_t vertex_count, const Mat4d* reprojection, const uint8_t* constants,
                      uint32_t register_count, const uint8_t* extra);

  Device* device_ = nullptr;
  rex::graphics::RegisterFile* registers_ = nullptr;
  RenderScale scale_;  // D37
  bool aspect_box_ = false;  // D43
  float aspect_align_ = 0.5f;
  bool hud_classify_ = false, hud_edges_ = false, hud_debug_ = false;
  bool scope_watch_ = false, scope_mask_drawn_ = false;  // D168
  int scope_log_ = 0, scope_logged_ = 0;
  Diligent::Rect scope_clip_{};  // D168: SetScopeClip
  float hud_scale_ = 1.0f, minimap_scale_ = 1.0f;
  // The texture the HUD draw being placed samples (its first: width, height, guest format), 0 without one. A draw
  // from the game's crosshair sheet is never a world marker (ClassifyHudDraw).
  uint32_t hud_sheet_w_ = 0, hud_sheet_h_ = 0, hud_sheet_format_ = 0;
  struct HudTally {
    uint64_t draws = 0, stretched = 0, left = 0, right = 0, middle = 0, unknown = 0, markers = 0, menu_frames = 0;
    std::string samples;
    int sampled = 0;
  } hud_tally_;
  // One HUD draw's place (ClassifyHudDraw): stretched with the 3D view, boxed (at an alignment), or reaching from the
  // screen's edge to the boxed place of its inner edge (a scope's side bars, a menu's backing that runs off the canvas).
  enum class HudMode { kBox, kStretch, kExtendLeft, kExtendRight, kOversize, kPoint };
  struct HudPlace {
    HudMode mode = HudMode::kBox;
    float align = 0.5f;
    double lo = 0, hi = 0;  // its x extent in clip space, when known
    double point_x = -1;    // kPoint: the marker's own x (canvas pixels, 1280 wide), below 0 when not known
    double y_lo = 0, y_hi = 0;  // and its y extent (up is +1)
    // 13 Nov 2026 (the HUD's scale): the height it is scaled about, 0 the canvas's top, 0.5 its middle, 1 its
    // bottom, from the third of the height its centre is in; a panel's contents and a line's next glyphs take
    // their first's, like the alignment.
    float anchor_y = 0.5f;
    float anchor_x = 0.5f;  // the width it is scaled about with a centred HUD (0 left, 0.5 middle, 1 right)
  };
  HudPlace ClassifyHudDraw(std::span<const Copy> copies, uint64_t vertex_shader);
  // D168: an inline 2D quad's extent in clip space (lo x, hi x, lo y, hi y) by the transform its vertex shader's
  // constants hold, found as ClassifyHudDraw finds it (rows, then columns); false when none is found. No side effects.
  bool HudClipExtent(std::span<const Copy> copies, uint32_t count, double out[4]) const;
  // Within a frame: the last placed draw (a line of text's glyphs follow their first), and the frame's covered area.
  struct HudPrev {
    bool valid = false;
    uint64_t vertex_shader = 0;
    double lo = 0, hi = 0, y_lo = 0, y_hi = 0;
    HudPlace place;
  } hud_prev_;
  double hud_area_ = 0;    // this frame's boxed area (clip space units, full screen 4), overlays of full height left out
  bool hud_menu_ = false;  // the last frame's was a menu's (over 0.3 of the screen): no edges, all in the middle
  bool hud_mesh_ = false;  // this frame drew a 3D overlay (a scope's mask): never a menu
  bool hud_scope_ = false;  // the last frame did: a scope is up
  // This frame drew a backdrop over exactly the whole canvas (a menu's: the spawn screen, the scoreboard, 12 Nov
  // 21:00 logs). The in-game HUD draws none; its covered area was no sign (a large invisible container there made
  // every frame a menu, 12 Nov 22:08).
  bool hud_backdrop_ = false;
  // World markers (HudMode::kPoint): the frame's placed draws in order, matched with the last frame's by their order and
  // size; one whose place changed while the same size moves with the world (a flag's marker as the camera turns).
  struct HudSeen {
    double cx = 0, cy = 0, w = 0, h = 0;
  };
  std::vector<HudSeen> hud_seen_, hud_seen_last_;
  std::vector<uint64_t> hud_moving_until_;  // by order: the frame until which it counts as a world marker
  std::vector<uint8_t> hud_moved_frames_;   // by order: frames in a row it moved (3 make a world marker)
  uint64_t hud_frame_ = 0;
  // Panels: this frame's larger boxed draws; a draw inside one goes where it went (a minimap's icons, a menu's items).
  struct HudPanel {
    double lo, hi, y_lo, y_hi;
    HudPlace place;
  };
  std::vector<HudPanel> hud_panels_;
  bool wait_for_pipelines_ = false;  // D101
  double wait_budget_ms_ = 0.0;      // D128: for this draw, 0 none
  bool compile_boosted_ = false;    // D266: the compile threads raised for this frame's waits
  double frame_waited_ms_ = 0.0;     // D128: the waits since the last TakeStats (once a frame)
  bool jitter_on_ = false;   // D47
  float jitter_[2] = {};
  uint32_t jitter_size_[2] = {};
  float jittered_z_[2] = {0.0f, 1.0f};
  float vote_z_[2] = {0.0f, 1.0f};
  float vote_projection_[4] = {};    // D827: a, b, px, py
  float weapon_projection_[4] = {};  // D827
  float weapon_vote_z_[2] = {0.0f, 1.0f};
  ResolvedTextures* resolved_ = nullptr;  // watching memory_ (D70)
  std::unique_ptr<GuestMemory> memory_;
  std::unique_ptr<GuestTextures> guest_textures_;  // after memory_: destroyed first
  std::unique_ptr<Primitives> primitives_;
  std::unique_ptr<ShaderCache> shaders_;
  std::unique_ptr<PipelineCache> pipelines_;
  std::unique_ptr<Textures> textures_;
  // Kept between runs (D42).
  std::unique_ptr<PipelineStorage> storage_;
  // D402 (rendering plan stage 3 D1): a pipeline new to the run is stored once it compiled; one that failed is not
  // (kept off the records, so off the uploads and the shipped set). Checked once a frame before the records' flush.
  std::vector<std::pair<Pipeline*, PipelineStorage::PipelineRecord>> store_when_compiled_;
  uint32_t failed_not_stored_ = 0;
  void StoreCompiled();
  struct Stored {
    rex::graphics::SpirvShader* vertex_shader;
    uint64_t vertex_modification;
    rex::graphics::SpirvShader* pixel_shader;
    uint64_t pixel_modification;
    PipelineState state;
    bool motion = false;  // D137: an object motion pipeline (its pixel shader NativeXRenderer's)
  };
  std::vector<Stored> stored_;  // stored pipelines not created yet
  // D406 (rendering plan stage 3 A2): the stored pipelines of the other MSAA settings (D265 leaves them out at load),
  // queued when the setting changes in play; the setting they were left out for.
  std::vector<Stored> stored_other_msaa_;
  uint32_t stored_msaa_ = 1;
  bool msaa_prep_boost_ = false;  // D406: the compile threads at normal priority until those are made
  std::chrono::steady_clock::time_point msaa_prep_start_;
  // D137: stored object motion pipelines, made only once a draw asked for object motion (DLSS, FSR 3.1).
  std::vector<Stored> stored_motion_;
  uint32_t stored_total_ = 0;
  // D134: the stored pipelines created and still compiling on DiligentCore's threads, and how many are done.
  std::vector<Pipeline*> stored_compiling_;
  bool cache_was_empty_ = false;  // D135: DiligentCore's pipeline cache started with no data
  bool driver_changed_ = false;   // stage 1b/4: the saved driver results were another card's or driver's
  uint32_t stored_done_ = 0;
  std::chrono::steady_clock::time_point stored_start_;
  Diligent::RefCntAutoPtr<Diligent::IPipelineStateCache> pipeline_cache_;
  std::filesystem::path pipeline_cache_path_;
  uint32_t pipelines_unsaved_ = 0;   // created since the pipeline cache was last saved
  uint32_t frames_since_created_ = 0;
  uint32_t frames_since_saved_ = UINT32_MAX / 2;  // the first save does not wait (D52)
  // The pipeline cache is saved on a thread of its own: tens of MB that the driver serializes and that are
  // written to disk took 30-80 ms on the render thread (D45).
  std::thread save_thread_;
  std::atomic<bool> saving_{false};
  std::atomic<bool> save_failed_{false};
  Diligent::RefCntAutoPtr<Diligent::IBuffer> system_constants_buffer_;
  Diligent::RefCntAutoPtr<Diligent::IBuffer> bool_loop_constants_buffer_;
  Diligent::RefCntAutoPtr<Diligent::IBuffer> fetch_constants_buffer_;
  // Object motion (D48) and the camera vote (D118).
  bool object_motion_on_ = false;
  bool camera_vote_on_ = false;
  CameraVote camera_vote_;
  // D138: tick interpolation. Per main view object (D48's key): its world-view-projection after its last two changes,
  // the time since the last one, and whether it moves in the game's tick rhythm (unchanged on the frames between).
  struct TickEntry {
    float prev[16], cur[16];
    float raw[16];          // this frame's matrix as the game gave it
    float out[16];          // and as it was drawn, when blended
    double phase = 0;       // seconds since the last change, by the frames' own times
    uint64_t frame = 0;     // the last frame it was drawn in
    uint32_t unchanged = 0; // frames since the last change
    bool have_prev = false, stepped = false, blended_now = false;
  };
  std::unordered_map<uint64_t, std::vector<TickEntry>> tick_entries_;  // by D48's key: the objects drawn with it
  bool tick_interpolation_ = false;
  double frame_seconds_ = 0;  // the last frame's time (EndFrame to EndFrame)
  std::chrono::steady_clock::time_point last_end_frame_{};
  uint64_t tick_frame_ = 1;   // frames ended, for the entries
  uint64_t tick_blended_ = 0, tick_blended_frame_ = 0;  // draws blended since the last log, this frame
  // D154: a draw of a model placed from another camera moved onto the frame's (in the mapped constants).
  void MoveAttached(const uint32_t* regs, uint32_t first, const uint64_t* float_bitmap, uint8_t* mapped);
  // D2104: MoveAttached's last reading of AttachedRecent, and the record count and frame it was read at.
  uint64_t attached_records_seen_ = ~0ull, attached_checked_frame_ = ~0ull;
  bool attached_recent_ = false;
  void MoveWeaponLayer(const uint32_t* regs, uint32_t first, const uint64_t* float_bitmap, uint8_t* mapped);
  void ApplyOutdoorLight(uint64_t shader_hash, uint32_t stage, const uint32_t* regs, uint32_t first,
                         const uint64_t* float_bitmap, uint8_t* mapped);
  BufferUploads uploads_;
  uint64_t attached_moved_ = 0, attached_seen_ = 0;  // since the last log
  Blitter* blit_ = nullptr;  // D155
  double tick_why_[8] = {};
  uint64_t tick_trace_frame_ = 0;
  // D138: the camera's clip space step of the tick (last matrix times the inverse of this one, the same for every
  // object that did not move on its own), voted by the blended draws, for the draws that cannot be matched.
  struct TickCandidate {
    Mat4d first, sum;
    uint32_t votes = 0;
  };
  std::vector<TickCandidate> tick_candidates_;
  uint32_t tick_offers_ = 0;
  Mat4d tick_d_last_{};
  bool tick_d_last_valid_ = false;
  double tick_f_ = -1;               // this frame's blend fraction (the blended draws'), -1 before the first
  uint64_t tick_blended_last_ = 0;   // draws blended last frame: the view moves in the tick when many are
  uint64_t tick_corrected_ = 0;      // draws given the camera's blend since the last log
  uint32_t tick_trace_count_ = 0;
  uint64_t draw_vertex_shader_ = 0;  // D310: the draw's vertex shader (its hash), for CameraVote::FindCameraMatrix
  uint64_t tick_trace_shader_ = 0;  // the draw's vertex shader, for NXR_TICK_TRACE=3  // draws not blended since the last log, by reason
  // The first perspective-looking block of four registers from `from`: blended (TickBlock); its index, or UINT32_MAX.
  uint32_t TickInterpolate(uint64_t key, const uint8_t* constants, const uint8_t* registers, uint32_t count,
                           uint8_t* mapped, uint32_t from);
  void TickBlock(uint64_t key, const uint8_t* constants, uint32_t index, bool transposed, uint8_t* mapped);
  bool waiting_for_scene_ = false, jitter_scene_ = false, scene_started_ = false;  // D119
  Mat4d scene_start_matrix_{};
  bool projection_vote_ = false;
  const std::vector<uint32_t>* model_lamp_counts_ = nullptr;  // D163
  void (*model_lamp_report_)(uint32_t, const Mat4d&) = nullptr;
  const std::vector<uint32_t>* intact_counts_ = nullptr;  // D222
  void (*intact_report_)(uint32_t, const float*, uint32_t) = nullptr;
  bool intact_all_ = false;  // NXR_ROOMS_PARTS
  TerrainFrame* terrain_ = nullptr;  // the frame's terrain (terrain.h)
  // D427 (SetXmasViewCapture): each partition's candidate cameras and how many draws had each.
  struct XmasViewBand {
    TerrainFrame::Partition part;
    std::array<uint32_t, 6> votes{};
    std::array<std::array<float, 16>, 6> cams{};
    uint32_t count = 0;
  };
  struct XmasViewFrame {
    uint64_t frame = ~0ull;
    std::array<XmasViewBand, 4> bands;
    uint32_t band_count = 0;
    uint8_t depth_func = 0;
  };
  void CaptureXmasView(const rex::graphics::RegisterFile& regs, const Diligent::Viewport& viewport,
                       const Diligent::Rect& scissor, const PipelineState& state);
  bool xmas_view_capture_ = false;
  XmasViewFrame xmas_view_now_, xmas_view_last_;
  const XmasViewFrame* XmasViewFrameAt(uint64_t frame) const;
  std::vector<std::pair<GtaoProjection, uint32_t>> projections_;
  std::vector<std::pair<float, float>> projection_ranges_;  // each candidate's viewport depth range (its first draw's)
  // The last vote's winner, the camera's reprojection (D120).
  bool camera_winner_valid_ = false;
  Mat4d camera_winner_{};
  std::span<const Profile::TextureSizeConstant> texture_size_constants_;
  std::array<uint32_t, 256> motion_register_counts_{};  // D806
  // D819: object motion's matching and the camera vote's offers for the jittered draws run on a thread of their own,
  // in the draws' order, from a copy of what each draw's needs and its motion draw would need (MotionJob, its bytes
  // in its batch's data: the vertex constants, their registers, then the system, bool/loop and fetch constants). The
  // render thread waits for it only where it reads what it found (DrainMotion: the vote taken, the motion drawn, the
  // frame's end, the stats); the motion draws are made then, on the render thread, as before. They were 1 to 1.5 ms a
  // frame of the render thread's 7 on Guadalcanal with an upscaler, which then set the frame rate.
  struct MotionJob {
    uint64_t key = 0, shader_hash = 0, vertex_modification = 0;
    rex::graphics::SpirvShader* vertex_shader = nullptr;
    uint32_t count = 0;
    size_t at = 0;            // its bytes in the batch's data
    bool no_textures = false; // the vertex shader samples none (a motion pipeline binds none)
    bool crowded = false;     // D1004: its key left to the camera's motion (ObjectMotion::Crowded): no constants copied
    bool crowded_check = false;  // NXR_MOTION_CROWDED_CHECK=1: Crowded said so, but copied and matched whole to check it
    float z_min = 0, z_max = 1;
    uint32_t jitter_size[2] = {};  // (set by the render thread during the frame)
    PipelineState state{};
    Diligent::Viewport viewport{};
    Diligent::Rect scissor{};
    Diligent::IBuffer* index_buffer = nullptr;
    uint64_t index_offset = 0;
    Diligent::VALUE_TYPE index_type = Diligent::VT_UNDEFINED;
    uint32_t vertex_count = 0;
  };
  // D839: an allocator whose resize leaves the new bytes as they are (QueueMotion writes every byte it adds): a vector's
  // resize zero-filled each draw's copy before it was written, as much again as the copy itself.
  template <typename T>
  struct UninitializedAllocator : std::allocator<T> {
    template <typename U>
    struct rebind {
      using other = UninitializedAllocator<U>;
    };
    UninitializedAllocator() = default;
    template <typename U>
    UninitializedAllocator(const UninitializedAllocator<U>&) {}
    template <typename U>
    void construct(U* p) {
      ::new (static_cast<void*>(p)) U;
    }
    template <typename U, typename... Args>
    void construct(U* p, Args&&... args) {
      ::new (static_cast<void*>(p)) U(std::forward<Args>(args)...);
    }
  };
  struct MotionBatch {
    std::vector<MotionJob> jobs;
    std::vector<uint8_t, UninitializedAllocator<uint8_t>> data;
  };
  uint64_t vote_views_ = 0;  // TakeCameraVote's calls (NXR_VOTE_LOG)
  struct MotionKept {  // a job the worker found moved: its motion draw is made at DrainMotion
    const MotionBatch* batch;
    uint32_t job;
    const uint8_t* previous;
    bool has_reprojection;
    Mat4d reprojection;
  };
  struct MotionCounts {
    uint32_t camera = 0, no_matrix = 0, other_registers = 0, not_camera = 0;
    uint64_t small_change = 0;
  };
  void QueueMotion(MotionJob job, uint32_t extra_size, const uint8_t* system, const uint8_t* bool_loop,
                   const uint8_t* fetch);
  void DrainMotion();
  void MotionWorker();
  void ProcessMotion(const MotionBatch& batch, uint32_t index);  // on the worker
  std::thread motion_thread_;
  std::mutex motion_mutex_;
  std::condition_variable motion_wake_, motion_idle_;
  std::vector<std::unique_ptr<MotionBatch>> motion_queue_;      // given to the worker, in order
  std::vector<std::unique_ptr<MotionBatch>> motion_done_;       // done by it since the last DrainMotion
  std::vector<std::unique_ptr<MotionBatch>> motion_free_;       // for reuse
  std::unique_ptr<MotionBatch> motion_filling_;                 // the render thread's, not yet given
  std::vector<MotionKept> motion_kept_;                         // the worker's, read after DrainMotion
  MotionCounts motion_counts_;                                  // the worker's
  uint64_t crowded_checked_ = 0, crowded_wrong_ = 0;             // D1004's check (the worker's, read after DrainMotion)
  bool motion_busy_ = false, motion_stop_ = false;
  bool motion_queued_ = false;  // a job given since the last DrainMotion (render thread)
  std::vector<uint8_t> motion_shared_last_;  // D821: the shared buffers' bytes the last motion draw mapped
  std::unordered_map<uint64_t, uint32_t> matrix_hints_;  // D808: a vertex shader's matrix register, for FindMatrixHinted
  bool param_gen_texel_centre_ = false;
  // D197: soft shadows. The fetch constant (UINT32_MAX: none) and the translated shaders' constants for them
  // (SystemConstants::soft_shadow), worked out once a frame from the cascades (UpdateSoftShadows).
  uint32_t soft_shadow_fetch_constant_ = UINT32_MAX;
  float soft_shadow_[4][4] = {};
  void UpdateSoftShadows();
  // native_x_renderer_alpha_to_coverage (D69, D114): blended by the alpha on surfaces the game draws with MSAA
  // (`msaa`), at 1x (`one`); else the shader's dither.
  struct {
    bool msaa = true, one = false;
  } alpha_to_coverage_blend_;
  bool draw_output_sized_ = false;  // D672: this draw goes into a target of the output's size
  bool skip_game_sky_ = false;
  bool own_sea_reflection_ = false;
  bool sea_mask_wanted_ = false;  // D837
  bool own_sea_sky_ = false;  // D240
  // D252: the planar reflection's kept draws: the mirrored pipeline (one colour target, its own depth), the draw's
  // packed vertex and pixel float constants then its system, bool/loop and fetch constants (planar_data_), where its
  // world-view-projection is among the vertex constants, and its textures and samplers (planar_objects_, as
  // binding_objects_ lists them).
  struct PlanarDraw {
    Pipeline* pipeline;
    size_t data;
    uint32_t vs_size, ps_size;
    // The world-view-projections it may draw with: the first register of each perspective block among the packed
    // vertex constants (up to 4; a shader that indexes its constants has all 256, with blocks left from other draws).
    uint32_t matrices[4];
    bool transposed[4];
    uint32_t matrix_count;
    uint32_t objects, object_count;
    Diligent::Viewport viewport;
    Diligent::Rect scissor;
    Diligent::IBuffer* index_buffer;
    uint64_t index_offset;
    Diligent::VALUE_TYPE index_type;
    uint32_t vertex_count;
    float blend[4];
  };
  bool planar_on_ = false;
  bool sea_seen_ = false;
  std::vector<PlanarDraw> planar_draws_;
  std::vector<uint8_t> planar_data_;
  std::vector<Diligent::IDeviceObject*> planar_objects_;
  std::vector<Diligent::IDeviceObject*> planar_set_objects_;  // (one draw's, for FindSet)
  ByteBuffer pixel_constants_;  // this draw's pixel shader float constants, packed (while planar_on_)
  uint32_t planar_no_matrix_ = 0, planar_not_ready_ = 0, planar_under_ = 0, planar_culled_ = 0;
  bool planar_cull_ = true;  // native_x_renderer_planar_cull
  // D304: the blocker map's kept draws, as the planar reflection's (their pipeline: the draw's shaders, depth only into
  // the map's own depth, no culling).
  bool blocker_keep_ = false;
  std::vector<PlanarDraw> blocker_draws_;
  std::vector<uint8_t> blocker_data_;
  std::vector<Diligent::IDeviceObject*> blocker_objects_;
  uint32_t blocker_no_matrix_ = 0, blocker_not_ready_ = 0, blocker_terrain_ = 0, blocker_culled_ = 0;
  // D306: the slices (SetBlockerKeep): each model's (its shaders, its vertex count, its indices' place in the guest's
  // memory), and how many draws each slice had this frame and the last (a new model goes to the lightest).
  uint32_t blocker_slice_ = 0, blocker_slices_ = 1;
  FlatMap64<uint8_t> blocker_slice_of_;  // D2103: a flat table
  uint32_t blocker_load_[2][16] = {};
  uint32_t blocker_other_slices_ = 0;  // draws left for their own slice's frame, since the last line
  // D427: each model at each place (its key and its world matrix's place, to 5 cm): the frames it was first and last
  // seen there unbroken. Only what has stood still half a second is kept for the map.
  struct BlockerStill {
    uint64_t first = 0, last = 0;
    bool rested = false;  // D643: it stood still half a second at this place once
  };
  FlatMap64<BlockerStill> blocker_still_;  // D2103: a flat table
  uint32_t blocker_missing_ = 0;  // D643
  uint32_t blocker_moving_ = 0;  // draws left out as moving, since the last line
  void KeepBlockerDraw(rex::graphics::SpirvShader& vertex_shader, const rex::graphics::SpirvShader* pixel_shader,
                       const PipelineState& state, const Diligent::Rect& scissor, Diligent::IBuffer* index_buffer,
                       uint64_t index_offset, Diligent::VALUE_TYPE index_type, uint32_t vertex_count, const float blend[4]);
 public:
  void SetPlanarCull(bool on) { planar_cull_ = on; }
 private:
  // D252: this draw's terrain patch (CaptureTerrain): its corner in the world (c21), its grid step (c20.x), its
  // heightmap's corner (c22.zw) and the heightmap's fetch; `terrain_patch_` false for any other draw.
  bool terrain_patch_ = false;
  float terrain_patch_at_[5] = {};  // corner x, z; step; heightmap u, v of the corner
  rex::graphics::xenos::xe_gpu_texture_fetch_t terrain_patch_fetch_{};
  float terrain_patch_height_[2] = {};  // c20.y, c21.y: height = texel x the first plus the second
  // The heightmap's highest point in each 16 x 16 texel cell (128 x 128 for 2048 x 2048), in the world's metres, read
  // from the game's memory once for each heightmap (its address): a patch whose cells are all under the water is not
  // drawn in the mirror (all of it would be clipped there anyway).
  uint32_t planar_heights_address_ = 0, planar_heights_size_ = 0;
  std::vector<float> planar_cell_top_;
  bool PlanarPatchUnderWater();
  float sea_level_ = std::numeric_limits<float>::quiet_NaN();  // D205
  bool sea_after_due_ = false;
  Diligent::RefCntAutoPtr<Diligent::ITexture> sea_after_source_, sea_after_;
  uint64_t sea_after_frame_ = ~0ull;
  bool own_glass_reflection_ = false;
  struct GlassDraw {
    Pipeline* pipeline;
    size_t data;  // in glass_data_: the vertex constants, then the system, bool/loop and fetch constants
    uint32_t constants_size;
    Diligent::Viewport viewport;
    Diligent::Rect scissor;
    Diligent::IBuffer* index_buffer;
    uint64_t index_offset;
    Diligent::VALUE_TYPE index_type;
    uint32_t vertex_count;
  };
  std::vector<GlassDraw> glass_draws_, sea_draws_, last_glass_;
  std::vector<uint8_t> last_glass_data_;  // (NXR_GLASS_DEBUG: the first glass draw's vertex constants, for the log)
  std::vector<uint8_t> glass_data_, sea_data_;
  Diligent::RefCntAutoPtr<Diligent::IShader> glass_pixel_shader_;
  bool glass_pixel_shader_failed_ = false;
  OutdoorLight outdoor_light_;
  float game_light_dir_[3] = {};
  bool game_light_dir_valid_ = false;
  // The shadows turned with the light. Learned from the last frame's draws: the three cascades' transforms as what
  // receives shadows got them, and the camera's place. Latched once a frame (LatchShadowTurn): per cascade the
  // matrix a caster's clip position is multiplied by, the same for a receiver's shadow coordinate, and the inverse
  // of the cascade's linear part (which cascade a caster's matrix belongs to).
  float draw_shadow_[3][3][4] = {};  // the draw's own, kept if its pixel shader tells the camera's place
  bool draw_shadow_valid_ = false;
  // D218: this frame's cascade transforms as a listed receiver got them, to find them in the vertex constants of a
  // receiver the light table does not list; and where each such vertex shader has them (its first register).
  float frame_shadow_[3][3][4] = {};
  uint64_t frame_shadow_frame_ = ~0ull;
  std::unordered_map<uint64_t, uint32_t> unlisted_receivers_;
  FlatMap64<uint32_t> light_facts_[2];  // perf-1219 (D2106): ApplyOutdoorLight's facts of a shader, by stage
  float shadow_turn_keep_ = 1.0f;  // D218: how much of the turn is kept at the camera's height (1 low, 0 high up)
  uint64_t shadow_turn_frame_ = 0;
  bool shadow_turn_frame_valid_ = false;
  float dome_m_[4][4] = {};
  uint64_t dome_frame_ = ~uint64_t(0);
  ShadowMap shadow_map_;
  struct WetCopy {
    Diligent::RefCntAutoPtr<Diligent::ITextureView> original, copy;
    float count = -1.0f, show = -1.0f;  // what the copy was made with
    bool skin = false;
    bool vehicle = false;               // D217
    bool relief_only = false;           // D217
    uint64_t used = 0;                  // the frame it was last drawn with or asked for
    double seconds = -1.0;              // and when: the water runs, so the copy is made anew 60 times a second (D217; 15 before)
    bool asked = false;
    uint32_t loads = 0;                 // D2203: the original's data loads when it was asked (a new load: asked again)
    int8_t timeless = -1;               // D2203 (SetWetCopy)
    std::shared_ptr<WetRelief> relief;  // D2203
  };
  int wet_class_key_ = -1;  // D2203
  std::vector<WetCopy> wet_copies_;
  float wet_count_ = 0.0f, wet_show_ = 0.0f;
  double wet_seconds_ = 0.0;
  int wet_tint_ = -1;
  // D190: the sea's own sky cube (fetch 6 of Wake Island's and Coral Sea's sea shaders) as the renderer's sky.
  Diligent::IDeviceObject* SeaSkyView(uint32_t stage, uint32_t fetch_constant, Diligent::IDeviceObject* view,
                                      const rex::graphics::SpirvShader& pixel_shader, bool cube);
  Diligent::RefCntAutoPtr<Diligent::ITexture> sea_sky_cube_;
  float sea_sky_[2][3] = {};
  bool sea_sky_dirty_ = true;
  Diligent::IDeviceObject* SkinView(uint32_t stage, uint32_t fetch_constant, Diligent::IDeviceObject* view,
                                   const rex::graphics::SpirvShader& pixel_shader, const rex::graphics::RegisterFile& regs);
  Diligent::IDeviceObject* WetView(uint32_t stage, uint32_t fetch_constant, Diligent::IDeviceObject* view,
                                   const rex::graphics::SpirvShader& pixel_shader, const rex::graphics::RegisterFile& regs);
  // This draw is the first person weapon's or hands' (ClassifyWeapon): in the nearest depth range, with another
  // field of view than the world's (the world's: the last seen in a draw of a farther range).
  bool weapon_draw_ = false;
  bool vehicle_draw_ = false;                        // D217: this draw is a vehicle's body (wet_models_)
  bool vehicle_relief_ = false;                      // D217: this texture of it is not its colour
  const std::vector<uint32_t>* wet_models_ = nullptr;  // D217
  const std::vector<WetModelClear>* wet_model_clears_ = nullptr;  // D482
  const WetModelClear* vehicle_clear_ = nullptr;                   // D482: this vehicle draw's controls
  bool wet_surface_model_ = false;                     // D470
  Diligent::ITextureView* wet_bake_view_ = nullptr;    // D470: this draw's colour texture with a wet copy
  uint32_t vehicle_world_register_ = ~0u;              // D470: this vehicle draw's world matrix's first register
  uint32_t weapon_constants_ = 0;  // how many float constants the weapon's draw's vertex shader takes (bones: many)
  float world_py_ = 0.0f;
  float weapon_px_ = 0.0f, weapon_py_ = 0.0f;
  uint64_t world_py_frame_ = ~uint64_t(0);
  void ClassifyWeapon(const uint32_t* regs, uint32_t first, const uint64_t* float_bitmap, float z_min, float z_max);
  bool shadow_map_pending_ = false;  // this draw's pixel shader samples it with the world's transforms
  float seen_shadow_[3][3][4] = {};
  bool seen_shadow_valid_ = false;
  float seen_camera_[3] = {};
  float world_camera_[3] = {};
  uint64_t world_camera_frame_ = 0;
  bool world_camera_valid_ = false;
  bool seen_camera_valid_ = false;
  struct ShadowTurn {
    bool on = false;
    float dir[4] = {};
    float caster[3][3][4] = {};
    float receiver[3][3][4] = {};
    float inverse[3][3][3] = {};
  } shadow_turn_;
  float last_miss_[12] = {};  // NXR_SHADOW_LOG: the last caster's rows no cascade was found for
  void LatchShadowTurn();
  ObjectMotion object_motion_;
  Diligent::RefCntAutoPtr<Diligent::IShader> motion_pixel_shader_;  // created on first use
  bool EnsureMotionPixelShader();
  bool motion_pixel_shader_failed_ = false;
  Diligent::RefCntAutoPtr<Diligent::IBuffer> motion_constants_buffer_;
  ByteBuffer vertex_constants_;  // this draw's vertex shader float constants, packed
  ByteBuffer vertex_registers_;  // the registers they come from (D2108: not zeroed when resized)
  std::vector<MotionDraw> motion_draws_;
  // The weapon skin's mesh pass (DrawSkinOver): this draw's skinned copy (SkinView; null: not a skinned draw), the
  // draws kept and their constants, its pixel shader and its texture's sampler.
  Diligent::IDeviceObject* skin_tex_now_ = nullptr;
  // NXR_SKIN_3P_LOG=1 (a developer's, for the skin on other players' guns): the first person gun's colour texture's
  // place in the game's memory, and whether this draw (not the first person weapon's) has a texture from there.
  uint32_t skin_gun_address_ = 0;
  bool skin_3p_hit_ = false;
  // A developer's weapon export (weapon_export.h): this draw's pixel shader's textures as the game has them.
  struct ExportTexture {
    uint32_t fetch;
    Diligent::IDeviceObject* view;
  };
  std::vector<ExportTexture> export_textures_;
  std::vector<SkinDraw> skin_draws_, recorder_skin_done_;
  std::vector<uint8_t> skin_data_;
  Diligent::RefCntAutoPtr<Diligent::IShader> skin_over_shader_;
  Diligent::RefCntAutoPtr<Diligent::ISampler> skin_sampler_;
  bool skin_over_failed_ = false;
  std::vector<uint8_t> motion_data_;  // their constants
  // Kept between draws, as the SDK does: some fields are written only when they apply.
  rex::graphics::SpirvShaderTranslator::SystemConstants system_constants_{};
  // The render targets the last draw bound (RT0-3, depth), so that a draw with the same ones does not
  // bind them again: DiligentCore puts a barrier after every transition out of a writable state, even to
  // the same state, and the barrier ends the render pass (D30).
  std::array<Diligent::ITextureView*, 5> bound_{};
  uint32_t bound_count_ = 0;
  bool bound_valid_ = false;
  // The pipeline whose shader resources the last draw committed (D82): a draw with the same pipeline and the
  // same textures and samplers draws with them, unless the render targets changed since (TargetsChanged, the
  // draw path's own binds) or one of its textures is no longer readable. With binding sets (D111), the set.
  const void* committed_ = nullptr;
  uint64_t mirror_binds_seen_ = 0;  // D822
  // A draw's textures and samplers as its binding set lists them (D111), kept to reuse the memory; whether the
  // binding sets went over their limit once.
  std::vector<Diligent::IDeviceObject*> binding_objects_;
  bool many_sets_logged_ = false;
  // What the draws look up again and again (D81), direct-mapped, only what was found: the analyzed shader by its
  // microcode's hash and type (ShaderCache's map), the host shader of a translation by the shader and its
  // modification (the shader's translations, then ShaderCache's map; kept once ready, which they stay).
  struct ShaderEntry {
    uint64_t hash = 0;
    uint32_t type = UINT32_MAX;
    rex::graphics::SpirvShader* shader = nullptr;
  };
  std::array<ShaderEntry, 256> shader_entries_{};
  void (*upload_ahead_)() = nullptr;  // D98
  void (*before_sky_dome_)() = nullptr;  // D829
  uint64_t before_sky_dome_frame_ = UINT64_MAX;
  struct HostShaderEntry {
    const rex::graphics::SpirvShader* shader = nullptr;
    uint64_t modification = 0;
    Diligent::IShader* host = nullptr;
  };
  std::array<HostShaderEntry, 1024> host_shader_entries_{};
  // The viewport and scissor the last draw set: a draw with the same ones does not set them again while the
  // render targets stay bound (D81). DiligentCore records both into the command buffer on every call.
  Diligent::Viewport viewport_{};
  Diligent::Rect scissor_{};
  bool viewport_valid_ = false;
  // The bool/loop constants last uploaded, and in which frame: the same ones are not uploaded again within the
  // frame (a dynamic buffer keeps its data until the frame ends, D81). Object motion's draws upload their own into
  // the same buffer.
  std::array<uint8_t, (8 + 32) * 4> uploaded_bool_loop_{};
  uint64_t uploaded_frame_ = UINT64_MAX;
  Stats stats_;
};

// D134: the stored pipelines made at start (DrawPath::PublishStoredProgress), for StorageProgress; any thread.
void StoredPipelineProgress(uint32_t* queued, uint32_t* done, uint32_t* loading, uint32_t* finished);
// Nothing stored is left to wait for (no storage, or no draw path).
void SetStoredPipelinesFinished();

}  // namespace native_x_renderer
