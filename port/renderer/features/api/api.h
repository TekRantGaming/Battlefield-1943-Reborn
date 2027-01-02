// The game side API of our render layer (tasks T-0209 and T-0244, docs/renderer-parity.md section 5, and the track api of
// docs/recomp-into-decomp.md): what Reborn's own code tells the renderer, with the names, arguments, fields and defaults
// that Reborn 0.4.8.12 (11530c90) calls, so that its code moves over with no change of its own beyond the include.
// A file of Reborn that calls `native_x_renderer::X` reads `bf::render::api::X` through compat.h, or through
// include/native_x_renderer/native_x_renderer.h of this folder. No header of NativeXRenderer is needed.
// test/names.py lists any name Reborn's code uses and this API does not have.
//
// Each call keeps what it is told, as NativeXRenderer keeps it (the same time windows, clamps and copies), and the
// renderer features (port/renderer/features/<name>, the tasks T-0046 proposed) read it with the `Feature side`
// functions at the end. What NativeXRenderer works out inside a feature (the sky's clock, the lightning, the ground's
// height, the benchmark, the vendors' support) is answered here as NativeXRenderer answers with that feature off, until
// the feature gives its answer through a provider (set_*_provider) or a note (note_*). docs/r2d/api.md lists each with
// the feature that reads or gives it.
//
// Only what Reborn's code uses is here (the steward's note on T-0244). Not here: Describe, CallName, the Call list, and
// MacVulkanLoader and g_shot_sink (macOS only). include/native_x_renderer/hooks.h is ours and hooks nothing.
//
// Host C++20 with the standard library. Any thread, as NativeXRenderer's.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace rex::system {
class IGraphicsSystem;
}  // namespace rex::system
namespace rex::ui {
class Window;
}  // namespace rex::ui

namespace bf::render::api {

// ---- The game's profile and the start (NativeXRenderer's, field for field: Reborn's native_x_renderer_bf1943.cpp
// fills it). What each field means: NativeXRenderer's header. Our layer's frame points (port/renderer/features/frame)
// keep their own copy of the fields they need.

inline constexpr uint32_t kUnknown = 0xFFFFFFFFu;

struct DeviceLayout {
  uint32_t vs_constants_dirty = kUnknown;
  uint32_t ps_constants_dirty = kUnknown;
  uint32_t fetch_constants_dirty = kUnknown;
  uint32_t fetch_dirty_slot0_bit = kUnknown;
  uint32_t command_buffer_write = kUnknown;
  uint32_t fetch_constants = kUnknown;
  uint32_t vs_float_constants = kUnknown;
  uint32_t ps_float_constants = kUnknown;
  uint32_t bool_loop_constants = kUnknown;
  struct RegisterGroup {
    uint32_t offset = 0;
    uint16_t first_register = 0;
    uint16_t count = 0;
  };
  std::array<RegisterGroup, 8> register_groups{};
  uint32_t fence_counter = kUnknown;
  uint32_t write_back_block = kUnknown;
  uint32_t flags = kUnknown;
  uint32_t vertex_declaration = kUnknown;
  uint32_t index_buffer = kUnknown;
  uint32_t render_targets = kUnknown;
  uint32_t depth_stencil = kUnknown;
  uint32_t vertex_buffers = kUnknown;
  uint32_t textures = kUnknown;
  uint32_t viewport = kUnknown;
  uint32_t pixel_shader = kUnknown;
  uint32_t vertex_shader = kUnknown;
  uint32_t predication_mask = kUnknown;
  uint32_t tile_count = kUnknown;
  uint32_t tile_rects = kUnknown;
  uint32_t inline_draw_end = kUnknown;
  uint32_t recording_flags = kUnknown;
  uint8_t recording_mask = 0;
};

// A bit field of a u32: (value >> shift) & ((1 << bits) - 1).
struct BitField {
  uint8_t shift = 0;
  uint8_t bits = 0;
  uint32_t Get(uint32_t value) const { return (value >> shift) & ((1u << bits) - 1u); }
};

struct ObjectLayout {
  uint32_t texture_fetch = kUnknown;
  uint32_t surface_info = kUnknown;
  uint32_t surface_color_depth_info = kUnknown;
  uint32_t surface_size = kUnknown;
  BitField surface_width_minus_one;
  BitField surface_height_minus_one;
  uint32_t buffer_address = kUnknown;
  uint32_t buffer_size = kUnknown;
};

struct OverlayDraw {
  uint64_t vertex_shader;
  uint32_t vertex_count;
  const float* positions;
  float* previous;
  bool matched;
};

struct Profile {
  const char* game = "";
  const char* xdk_version = "";
  DeviceLayout device;
  ObjectLayout objects;
  uint32_t output_width = 1280, output_height = 720;
  uint32_t scene_resolve_caller = 0;
  uint32_t scene_resolve_outer_caller = 0;
  bool scene_resolve_once = false;
  bool view_hooks = false;
  uint32_t upscale_resolve_caller = 0;
  uint32_t ao_resolve_caller = 0;
  // Draws the ambient occlusion leaves alone, by their vertex shader (the undergrowth). 0 ends the list.
  uint64_t ao_keep_out_vertex_shaders[4] = {};
  // Draws written into the weather's surface mask, by their vertex shader (or pixel shader with by_pixel). channels: 1
  // foliage the snow dusts, 2 a road it keeps off, 4 grass drawn white, 8 no water running off, 16 cloth.
  struct SurfaceMaskShader {
    uint64_t hash = 0;
    bool by_pixel = false;
    uint8_t channels = 0;
  };
  SurfaceMaskShader surface_mask_shaders[24] = {};
  // Models with a thin snow cover, and models with none, by their vertex shader (0: any) and their vertex count.
  struct SnowLightModel {
    uint64_t vertex_shader = 0;
    uint32_t vertex_count = 0;
  };
  SnowLightModel snow_light_models[12] = {};
  SnowLightModel snow_bare_models[4] = {};
  // The undergrowth's pixel shaders and the fetch constant of the colour map that tints them.
  struct GrassTintShader {
    uint64_t pixel_shader = 0;
    uint32_t fetch_constant = 0;
  };
  GrassTintShader grass_tint_shaders[4] = {};
  uint32_t soft_shadow_fetch_constant = UINT32_MAX;
  // Resolves the game's own code reads back from guest memory (the undergrowth's 64 x 64 masks): the memory is zero from
  // the call on, and holds the resolve's texels once the renderer has run it. 0.4.8.7 only zeroed them (zeroed_resolves).
  struct CpuReadResolve {
    uint32_t caller = 0, outer_caller = 0, width = 0, height = 0;
    int32_t format = -1;
  };
  CpuReadResolve cpu_read_resolves[4];
  bool overlay_motion = false;
  void (*overlay_motion_adjust)(OverlayDraw* draws, size_t count) = nullptr;
  bool widens_cameras = false;
  bool box_2d_after_composite = false;
  struct TextureSizeConstant {
    bool pixel_shader = true;
    uint32_t constant = 0;
    uint32_t fetch_constant = 0;
  };
  const TextureSizeConstant* texture_size_constants = nullptr;
  uint32_t texture_size_constant_count = 0;
  bool param_gen_texel_centre = false;
};

// Once, before the guest starts, from the UI thread. Kept for the layer (initialize_args); the layer's start provider,
// when there is one, starts the layer and its answer is Renders(). With none, Renders() stays as set_renders left it
// (false), as NativeXRenderer with native_x_renderer off.
void Initialize(const Profile& profile, rex::system::IGraphicsSystem* graphics, rex::ui::Window* window,
                const std::filesystem::path& cache_root = {});

// N07: the pages before the title, on the UI thread. Answered by the present task (T-0210) through its provider; with
// none, Start answers false (NativeXRenderer's answer when it has no device for them) and the other two do nothing.
bool StartPreGamePresenter(rex::ui::Window* window);
void PresentPreGameFrame();
void StopPreGamePresenter();

// Whether our layer draws the game (NativeXRenderer's Renders): set by the layer at its start.
bool Renders();

// N01: the GPU device was lost. Set by the backend (set_device_lost); once true, it stays true.
bool DeviceLost();
// Whether the picture stands: a call into the graphics driver has not come back for half a second, or the device is lost. The
// game may run on behind it. Ours.
bool CardStands();

// D134: the stored pipelines, as the layer last told them (set_storage_progress). Nothing queued and all finished until
// it does, as NativeXRenderer answers when it does not draw.
void StorageProgress(uint32_t* queued, uint32_t* done, uint32_t* loading, uint32_t* finished);
// The player goes to this map ("Wake Island", or a level's folder): what it is drawn with is made first, and
// StorageProgress says finished once the rest of that takes no longer than the join. Ours.
void SetNextMap(const std::string& name);
// Whether the stored pipelines were made by another card or driver, so that they compile from nothing at this start
// (set_driver_changed), and how many pipelines could not be made (note_failed_pipeline).
bool DriverChanged();
uint32_t FailedPipelines();

// D142, D160, D200: the game's texture patcher and upscalers, kept for the texture task (row 23).
using TexturePatchFn = bool (*)(uint32_t width, uint32_t height, const uint8_t* guest_data, std::vector<uint8_t>& rgba,
                                bool again, uint32_t scale, const uint8_t* hd_base);
void SetTexturePatcher(TexturePatchFn fn);
using TextureUpscaleFn = bool (*)(uint32_t width, uint32_t height, const uint8_t* guest_data, std::vector<uint8_t>& out,
                                  uint32_t& scale);
void SetTextureUpscaler(TextureUpscaleFn fn);
using TextureUpscaleRgbaFn = bool (*)(uint32_t width, uint32_t height, const uint8_t* guest_data,
                                      std::vector<uint8_t>& rgba, uint32_t& scale);
void SetTextureUpscalerRgba(TextureUpscaleRgbaFn fn);
using TextureUpscaleImageFn = bool (*)(uint32_t width, uint32_t height, uint32_t format, bool tiled,
                                       const uint8_t* guest_data, std::vector<uint8_t>& rgba, uint32_t& scale);
void SetTextureUpscalerImage(TextureUpscaleImageFn fn);
void SetUpscaledTextures(bool on);
// A developer's check of the renderer's own shaders: how many did not compile. Ours are built ahead: 0.
int TestUtilityShaders();
void RepatchTextures();
// N13: the patcher's pictures for later states, made ahead by the texture task (row 23) from the list kept here
// (texture_picture_variants). TexturePatchVariant: this thread's variant, set by that task's worker
// (set_texture_patch_variant); 0 on every other thread.
void PrepareTexturePictures(const std::vector<uint32_t>& variants);
uint32_t TexturePatchVariant();

// D43: the output's aspect ratio over the game's. 1 until the wide screen task (row 5) sets it.
double AspectFactor();
void SetGameAspectBox(bool on);
// HUD markers, kept 0.2 s in cells of 64 pixels of the game's 1280 x 720, at most 1024 a cell.
void NoteHudMarker(float x, float y);
// N19: marker_y, and `newest`: the latest marker within the radius in place of the nearest.
bool NearHudMarker(double x, double y, double radius, double* marker_x = nullptr, double* marker_y = nullptr,
                   bool newest = false);
// D168: kept 0.25 s while on.
void NoteScopeView(bool on, const float right[3], const float up[3], const float back[3], float tan_half_v_own, float zoom);
bool ScopeView(float right[3], float up[3], float back[3], float& tan_half_v_own, float& zoom);
void NoteListenerView(const float eye[3], const float right[3], const float forward[3]);
bool ListenerView(float eye[3], float right[3], float forward[3], double* age);
void NoteEyeCovered(bool covered);
bool EyeCovered(double* age);
// The rain over the listener and its wetness, 0 to 1 (the sky says it each frame; the weather's sounds ask). age: how
// long ago in seconds, 1e9 before any, and then no rain. A value that is not finite counts as none.
void NoteRainHere(float rain, float wet);
float RainHere(double* age, float* wet = nullptr);
// The wind at the listener as a share of the weather's (0 to 4, 1 before any), and how far it is stirred (0 to 1).
void NoteWindHere(float share, float stirred);
float WindHere(double* age, float* stirred = nullptr);
void NoteGameMenu();
bool GameMenuRecently();
void SetVsync(bool on);

// D150: answered by the present task (row 4) through its provider; false until then.
void GpuBenchmarkStart();
bool GpuBenchmarkResult(double* ms);
// D158 and the temporal upscalers: false until the layer's start (or its feature task) says.
bool NisSupport(bool* runs, std::string* gpu);
bool TemporalSupport(bool* fsr4, bool* fsr3, bool* xess, bool* dlss);

// The ground's height under a place, asked for and answered a few frames later by whoever holds the terrain (the probe
// slot below, ground_probe_asked). One slot: a second ask takes the first one's place. The answer is given once.
// CameraGround is the camera's own ask, made whenever the slot is free: the last answer within 40 m of the place.
// With nobody answering the results stay false, as NativeXRenderer's with no terrain captured.
void GroundProbe(float x, float z, uint32_t id);
bool GroundProbeResult(uint32_t* id, float* ground);
bool CameraGround(float x, float z, float* ground);

// N05, D239: the game's shadow ray turned to the sky's sun, by NativeXRenderer's rule (draw.cpp), from what the sky
// latches each frame (set_sun_source). False with no sky, as NativeXRenderer with the sun source off.
bool ShadowSourceDirection(const float game_ray[3], float out_ray[3]);

// D163.
struct NightLamp {
  float position[3] = {};
  float direction[3] = {};
  float color[3] = {1.0f, 0.8f, 0.55f};
  float range = 15.0f;
  float cone_inner = 35.0f, cone_outer = 60.0f;
  float glow = 0.25f;
  float flicker = 0.0f;
  float spin = 0.0f;
  // A lamp on an object that can be destroyed: the index counts of the draws of the part that carries it, those of a part
  // drawn while anything of the object stands (two levels of detail each, 0 none), and where the object stands. The lamp
  // goes out when the first is missing on a few frames that drew the second there. All 0: always lit.
  uint32_t intact[2] = {};
  uint32_t base[2] = {};
  float object[3] = {};
};
void NightLamps(const NightLamp* lamps, uint32_t count);

struct WorldState {
  bool valid = false;
  bool day_night = false;
  double hour = 16.0;
  double day_minutes = 0.0;
  float cloud_cover = 0.35f;
  float cloud_rate = 0.33f;
  float weather = 0.0f;
  float storm = 0.0f;
  float fog = 0.0f;
  float ground_fog = 0.0f;
  float ground_fog_height = 0.5f;  // N03, D231
  float ground_fog_sparse = 0.7f;  // N03, D231
  float wind = 0.3f;
  float cloud_height = 450.0f;
  int storm_type = 0;  // N03, D224: 0 a thunderstorm, 1 a hurricane
  double cloud_seconds = 0.0;
  double cloud_evolve = 0.0;
  bool admin_held = false;  // the match's admin set it: an event's own look takes this hour and weather
  bool storm_none = false;  // this weather has no storm in it, so `storm` makes none off the map
};
void SetWorldState(const WorldState& state);
// N03, D228: copied when it has frames, a size and 1 to 256 frames; else nothing changes.
struct StormPattern {
  const uint8_t* frames = nullptr;
  uint32_t width = 0, height = 0, count = 0;
  float eye_px = 0.0f, km_per_px = 0.0f, minutes = 0.0f;
};
void SetStormPattern(const StormPattern& pattern);
struct LightningStrike {
  double at = 0.0;
  float x = 0.0f, z = 0.0f;
  int strokes = 1;
  float strength = 1.0f;
  bool bolt = false;  // N03, D225
};
// None until the sky task (row 18, 19) gives its provider, as NativeXRenderer with lightning off.
uint32_t LightningStrikes(double from, double to, float weather, LightningStrike* out, uint32_t max);
// How strongly the weather's sounds should thunder, 0 to 1. 0 until the sky gives its provider (lightning off).
float ThunderDriver(float weather);
// The sky task's provider when there is one; else the state last set, as it was set (the clocks are the sky's).
WorldState CurrentWorldState();
void SnapWorld(double seconds);
// The snow, puddles and prints on the ground go at once (another map is loading, the event ended). ground_clears.
void ClearGroundWeather(const char* why);

// ---- The events (Community Night, Christmas). Kept for the event feature, with NativeXRenderer's lifetimes.

// The show's light, from the sound thread: the colours, the beat, the song. All zero: none.
struct Disco {
  float amount = 0.0f;
  float color[3] = {};
  float color2[3] = {};
  float pulse = 0.0f;
  float bass = 0.0f, high = 0.0f;
  uint32_t beat = 0;
  float bolt = 0.0f;
  uint32_t bar = 0;
  uint32_t theme = 0;
  float theme_amount = 0.0f;
  uint32_t show = 0;
  float show_amount = 0.0f;
  float song_time = 0.0f;
  uint32_t song_beat = 0;
};
void SetDisco(const Disco& disco);

// The event server's word. Going off also clears the ground's weather.
void SetChristmas(bool on);
bool ChristmasOn();
// Seconds since the event's bombers were last drawn (note_bombers_drawn); more than a day before any.
double ChristmasBombersSeconds();
// The event's own snow: falling 0 to 1, lying 0 to 0.75. A second without a call ends it.
void SetEventSnow(float fall, float cover);
// Wake Island Frozen's ice: width * height cells of two bytes, `cell` metres each from (x0, z0), its top at height top.
// Copied. Null, a side under two cells, a cell not above 0 or a top that is not finite: no ice.
void SetFrozenIce(const uint8_t* field, uint32_t width, uint32_t height, float x0, float z0, float cell, float top);

// A picture lying on the ground: a mesh (5 floats a vertex: x, y, z, u, v; three vertices a triangle) with a width x
// height RGBA texture. right and up are the picture's axes on the ground (x, z). It fades out between two distances.
// Copied. Null, fewer than three vertices or no texture: none.
struct GroundDecal {
  const float* vertices = nullptr;
  uint32_t vertex_count = 0;
  const uint8_t* rgba = nullptr;
  uint32_t width = 0, height = 0;
  float right[2] = {1.0f, 0.0f}, up[2] = {0.0f, 1.0f};
  float fade_from = 50.0f, fade_to = 80.0f;
};
void SetGroundDecal(const GroundDecal* decal);
// Ours: one more beside it, as often as there are more. The next SetGroundDecal takes them all away.
void AddGroundDecal(const GroundDecal& decal);

// The Christmas modes' things in the world, given every frame. A second without a call draws none.
struct BossScene {
  bool on = false;
  float at[3] = {};
  float yaw = 0.0f;
  float lean[2] = {};
  float squash = 1.0f;
  float arms[2] = {};
  float mouth = 0.0f;
  float eyes = 1.0f;
  float roots = 0.0f;
  float hurt = 0.0f;
  bool rage = false;
  bool tree = true;
  enum Kind : uint8_t {
    kPresent = 0,
    kBauble = 1,
    kSparks = 2,
    kBlast = 3,
    kSplash = 4,
    kGift = 5,
    kCracker = 6,
    kSleigh = 7,
    kDepot = 8,
    kBeam = 9,
    kConfetti = 10,
    kCrown = 11,
    kChute = 12,
    kCoal = 13,
  };
  struct Thing {
    float pos[3] = {};
    float size = 1.0f;
    float turn = 0.0f;
    uint8_t kind = kPresent;
    uint8_t colour = 0;
    float fwd[3] = {0.0f, 0.0f, 1.0f};
    float amount = 1.0f;
    float ground[16] = {};
  };
  std::vector<Thing> things;
  struct Wall {
    float at[3] = {}, dir[2] = {0.0f, 1.0f};
    float width = 100.0f, height = 10.0f;
  };
  std::vector<Wall> walls;
  struct Strip {
    float from[3] = {}, to[3] = {};
    float width = 0.5f, glow = 1.0f;
    uint8_t colour = 0;
  };
  std::vector<Strip> strips;
  float scale = 1.0f, wet = 0.0f, shift = 0.0f;
  uint8_t stage = 1;
  float wake = -1.0f, wake_rise = 0.0f;
  float storm = 0.0f, storm_at[3] = {}, storm_radius = 100.0f;
  float flash = 0.0f;
  enum Kind2 : uint8_t {
    kShardIce = 14,
    kPlume = 15,
    kRing = 16,
    kGlow = 17,
    kBat = 18,
    kGinger = 19,
    kAngel = 20,
    kBoltMark = 21,
  };
  enum Kind3 : uint8_t { kFirTree = 22, kPile = 23, kParcel = 24, kCarried = 25 };
  struct Bolt {
    float from[3] = {}, to[3] = {};
    float age = 0.0f;
    uint32_t seed = 0;
  };
  std::vector<Bolt> bolts;
};
void SetBoss(const BossScene& scene);
// The boss's round and Present Run have a weather of their own. Said each frame; a second without a call ends it.
void SetBossRound(bool on);
void SetPresentRound(bool on);
// The view shakes. A weaker shake does not take the place of a stronger one still running.
void BossQuake(float strength, float seconds);

struct NightModelLamps {
  uint32_t index_count = 0;
  uint32_t matrix_register = 17;
  NightLamp lamps[4];
  uint32_t lamp_count = 0;
  // The model's controls (a wheel, a stick, gauges), kept clear of the rain's beads: a bit for each part (the vertices
  // on that bone), and a box (its least and most corners) in the frame of the part box_part (~0: none).
  uint64_t clear_parts = 0;
  uint32_t box_part = ~0u;
  float clear_box[6] = {};
};
void NightModels(const NightModelLamps* models, uint32_t count);
// N02, D222. Copied (count 0: none).
struct NightRoom {
  float to_local[3][4] = {};
  float half[3] = {};
  float lift = 3.0f;
  float centre[3] = {};
  float slope[2] = {};
  uint32_t intact[2] = {};
  float building[3] = {};
};
void NightRooms(const NightRoom* rooms, uint32_t count);
void NightVehicleSeated(bool seated);
void SetMapArea(float x, float z, float reach);
// At most 8 pairs are kept.
void SetPlayerGroups(const float* xz, uint32_t count);
// N03, D231: at most 32 movers are kept, and the list is read only within 0.5 s of the call (fog_movers). A blast or a
// shot is kept until the fog takes it, at most 16 waiting (take_fog_once).
struct FogMover {
  float position[3] = {};
  float velocity[3] = {};
  float radius = 1.0f;
  float axis[2] = {1.0f, 0.0f};  // a box in place of the circle: its long axis on the ground
  float half[2] = {};            // and its half sizes; 0: the circle
};
void SetFogMovers(const FogMover* movers, uint32_t count);
void FogBlast(const float position[3], float radius, float strength);
// Told of each FogBlast too, on the game's thread (the Christmas event's cleared snow, D318). One, null at first.
using BlastListener = void (*)(const float position[3], float radius);
void set_blast_listener(BlastListener listener);
void FogShot(const float from[3], const float to[3], float strength);
void SetEyeOnFoot(bool on_foot);
// True until told otherwise.
void SetEyeInWorld(bool in_world);

void BeginView(const float* scene_view_projection);
void SetAttachedCameraMove(const float* position, const float* move, const float* placed);
void SetWeaponLayerMove(const float* move, float fov_degrees);
// Kept 0.25 s.
void HideCrosshair();
void SetAdsBlend(float blend);
// Kept 0.25 s.
void SetWeaponSkin(int skin);
// N03: 0 under the gun, 1 out to its left; kept as told (the skin clamps it).
void SetWeaponSkinMagazine(int where);
// For a developer's build with NativeXRenderer's weapon export only: nothing otherwise, as here.
void NoteHeldWeapon(const char* name);
// N03: a shot of the player's own (weapon_skin_shots).
void WeaponSkinShot();
// Kept 0.25 s.
void SetObjectMotionBlurPaused();
void EndViewGeometry();

// A colour matrix over the finished picture (rows of three, colour blind help). Null or the identity: off. An entry that
// is not finite is the identity's, the others are held within 4.
void SetColourFilter(const float matrix[9]);
// How the HUD's parts lie that hang on the top or the bottom of the picture (features/hud, once a frame), for what Reborn draws
// beside them. `ends`: at the picture's very top and bottom, in half of a screen that is split left and right, where the game's
// picture is only a part of the height; else in the middle of it. `scale`: their size, about the point that they hang on.
struct HudFit {
  bool ends = false;
  float scale = 1.0f;
};
HudFit HudFitNow();
// native_x_renderer_reduce_flashes: 0 off, 1 reduced, 2 minimal (set_flash_level, once a frame).
int FlashLevel();

// Rings painted on the ground (Capture the Flag). At most 4 are kept; one with a place, radius or turn that is not
// finite, or no radius, is left out. Half a second without a call drops them.
constexpr uint32_t kMaxGroundRings = 4;
struct GroundRing {
  float centre[3] = {};
  float radius = 1.0f;
  float width = 0.22f;
  float turn = 0.0f;
  float colour[4] = {1.0f, 1.0f, 1.0f, 0.65f};
};
void SetGroundRings(const GroundRing* rings, uint32_t count);
// The rings were drawn in the last quarter second (note_ground_rings_drawn), so the game does not paint its own.
bool GroundRingsDrawn();

// How rough the cloud round the eye is, 0 to 1 (set_cloud_buffet by the sky); a plane's sticks shake by it.
float CloudBuffet();
// The local soldier's camera, each frame. Kept 0.25 s. An eye that is not finite is not taken.
void SetMainCameraEye(const float* eye);
// The carried flag's two models' world matrices (4 x 4 each; null: not held). Kept 0.25 s.
void SetHeldFlagMatrices(const float* pole, const float* flag);

// ---- N12: diagnostics (Reborn's Settings > Diagnostics). The layer reports what it measures through the feature
// side; until it does, the answers are NativeXRenderer's with nothing measured: no frames, zero totals, no video
// memory, no GPU sections.

enum FrameSlice : int {
  kSliceDraws, kSliceClears, kSliceResolves, kSliceTiling, kSliceQueries, kSlicePresents, kSliceFrameEnd, kSliceBeginView,
  kSliceEndViewGeometry, kSliceAspectBox, kSliceTopCount,
  kSliceFrameEndDeviceCheck = kSliceTopCount, kSliceFrameEndSdk, kSliceFrameEndFreeTargets, kSliceFrameEndQueries,
  kSliceFrameEndStats, kSliceFrameEndLogs, kSliceFrameEndDrawPath, kSliceCount
};
// NativeXRenderer's names, "?" outside the list.
const char* FrameSliceName(int slice);

struct FrameDiagnostics {
  uint64_t frame = 0;
  float interval_ms = 0;
  float gpu_wait_ms = 0;
  float renderer_ms = 0;
  float swap_ms = 0, submit_ms = 0;
  uint32_t draws = 0, drawn = 0;
  uint32_t skipped_translating = 0, skipped_compiling = 0, failed_draws = 0;
  uint32_t waited_draws = 0;
  float waited_ms = 0;
  uint32_t pipelines = 0;
  float pipelines_ms = 0;
  uint32_t analyses = 0, translations = 0;
  float analyses_ms = 0, translations_ms = 0;
  uint32_t texture_loads = 0;
  uint32_t texture_load_kb = 0;
  float texture_load_ms = 0;
  uint32_t largest_load_kb = 0;
  uint16_t largest_load_width = 0, largest_load_height = 0;
  uint32_t hd_made = 0;
  float hd_ms = 0;
  uint32_t uploaded_kb = 0;
  float game_waited_ms = 0, gate_waited_ms = 0;
  uint16_t frames_behind = 0;
  float draws_ms = 0, resolves_ms = 0, effects_ms = 0, present_ms = 0;
  float thread_cpu_ms = -1;
  float slice_ms[kSliceCount] = {};
  float idle_ms = 0, wall_ms = 0;
};
using FrameDiagnosticsFn = void (*)(const FrameDiagnostics& frame);
// Kept for the layer's present (frame_diagnostics_fn). Null: none.
void SetFrameDiagnostics(FrameDiagnosticsFn fn);

struct DiagnosticsTotals {
  uint64_t frames = 0;
  uint64_t pipelines = 0, pipelines_quick = 0, pipelines_slow = 0, pipelines_failed = 0;
  double pipelines_slow_ms = 0, pipeline_slowest_ms = 0;
  uint64_t shader_failures = 0;
  uint64_t texture_loads = 0, texture_load_bytes = 0;
  double texture_load_ms = 0;
  uint64_t hd_made = 0, hd_remade = 0;
  uint64_t swap_chain_resizes = 0, swap_chain_rebuilds = 0;
  uint64_t hd_same_again = 0;
  double hd_same_again_ms = 0;
  uint64_t hd_reused = 0;
  double hd_reused_ms = 0;
  uint64_t stored_shaders = 0, stored_translations = 0, stored_pipelines = 0, stored_bytes = 0;
  bool storage_failed = false;
  // Draws left out by cause, and draws that waited for their pipeline: over the run, and since the stored pipelines
  // were made (play_).
  uint64_t skipped_translating = 0, skipped_compiling = 0, skipped_failed = 0, waited = 0;
  double waited_ms = 0;
  uint64_t play_skipped_translating = 0, play_skipped_compiling = 0, play_skipped_failed = 0, play_pipelines = 0;
  uint64_t play_waited = 0;
  double play_waited_ms = 0;
  uint64_t bad_constant_draws = 0;  // draws whose bones held a value that is not finite
};
inline constexpr double kQuickPipelineMs = 20.0;
// The layer's totals provider when there is one; else all zero.
DiagnosticsTotals GetDiagnosticsTotals();

struct VideoMemory {
  uint64_t used = 0, budget = 0;
  uint64_t heap_size = 0;
};
// False while the layer does not draw, after DeviceLost, or with no provider; else the provider's answer.
bool QueryVideoMemory(VideoMemory* out);

struct GpuSection {
  const char* name;
  float ms;
};
// The sections noted for that frame (note_gpu_section), the largest first, as NativeXRenderer's ring of 512 frames and
// 64 sections keeps them. 0 when none were noted.
uint32_t GpuSectionsOfFrame(uint64_t frame, GpuSection* out, uint32_t max);
// Every section's time since the start and the frames it was timed in, by number, at most max.
struct GpuSectionTotal {
  const char* name;
  double ms;
  uint64_t frames;
};
uint32_t GpuSectionTotals(GpuSectionTotal* out, uint32_t max);
// What a frame costs the GPU and the renderer's thread: the medians of the last 9 frames noted (note_gpu_frame,
// note_renderer_frame). False when either has none in the last half second.
bool RecentFrameCosts(float* gpu_ms, float* renderer_ms);
// How many frames the game has ended that the renderer has not presented yet, or with to_the_gpu whose present has not
// returned yet (note_frame_captured, note_frame_presented, note_frame_shown).
uint32_t FramesAheadOfRenderer(bool to_the_gpu = false);
// The calling thread's CPU time in ms (-1 not known), from the system's clock as NativeXRenderer reads it.
double ThreadCpuMs();

// RepatchTextures with its reason, kept for the layer's diagnostics line (repatch_reason). The string lives for the run.
void RepatchTextures(const char* why);

// ---- Feature side: what the features read, and what they give ----

// The layer's start: whether it draws, and what the vendors' libraries say.
void set_renders(bool on);
void set_aspect_factor(double factor);
void set_nis_support(bool runs, const std::string& gpu);
void set_temporal_support(bool fsr4, bool fsr3, bool xess, bool dlss);

// Providers of the answers a feature works out. Null: the answer with that feature off.
using BenchmarkProvider = bool (*)(double* ms);
void set_benchmark_provider(BenchmarkProvider fn);
bool benchmark_requested();  // GpuBenchmarkStart was called; taken once
using WorldProvider = WorldState (*)();
void set_world_provider(WorldProvider fn);
using LightningProvider = uint32_t (*)(double from, double to, float weather, LightningStrike* out, uint32_t max);
void set_lightning_provider(LightningProvider fn);

struct Textures {
  TexturePatchFn patcher = nullptr;
  TextureUpscaleFn upscaler = nullptr;
  TextureUpscaleRgbaFn upscaler_rgba = nullptr;
  TextureUpscaleImageFn upscaler_image = nullptr;
  bool upscaled_on = true;
  uint32_t repatch_count = 0;
};
Textures textures();

bool vsync();                    // SetVsync's last; true before any
bool game_aspect_box();          // SetGameAspectBox's last; Present clears it (frame.h)
void clear_game_aspect_box();

struct WorldSet {
  WorldState state;
  double age = 1e9;  // seconds since SetWorldState; 1e9 before any
  double snap_until = 0.0;  // seconds from now the snap lasts (0 or less: none)
  uint32_t snaps = 0;       // SnapWorld calls so far
};
WorldSet world_set();

std::vector<NightLamp> night_lamps();
struct NightModelSet {
  std::vector<NightModelLamps> models;
  uint32_t version = 0;  // NightModels calls so far
};
NightModelSet night_models();
bool night_vehicle_seated();
struct MapArea {
  bool known = false;
  float x = 0.0f, z = 0.0f, reach = 0.0f;  // reach 0 until a positive one is given
};
MapArea map_area();
std::vector<float> player_groups();  // x, z pairs
bool eye_on_foot();                  // true before any call

// The one probe slot of GroundProbe and CameraGround: what is asked now (false: nothing), and its answer. An answer to a
// number no longer asked is dropped. A camera's number is kCameraProbeBase or more; its ground is taken when finite and
// between -1000 and 5000 m.
struct Probe {
  float x = 0.0f, z = 0.0f;
  uint32_t id = 0;
};
constexpr uint32_t kCameraProbeBase = 0x800000;
bool ground_probe_asked(Probe* probe);
void answer_ground_probe(uint32_t id, float ground);

// BeginView and EndViewGeometry, in the order told, since the last take (the frame takes them).
struct ViewEvent {
  bool begin = false;  // false: EndViewGeometry
  bool has_matrix = false;
  float matrix[16] = {};
};
std::vector<ViewEvent> take_view_events();

// D154: the last 16 SetAttachedCameraMove records (a ring), each with its age; NativeXRenderer uses those under 0.5 s.
struct CameraMove {
  float position[3] = {}, placed[3] = {};
  double move[16] = {};
  double age = 1e9;  // seconds; 1e9 for a slot never written
};
std::vector<CameraMove> attached_camera_moves();
// The weapon layer's move while on and within 0.25 s of the last call with a move (a call with none ends it).
struct WeaponMove {
  bool on = false;
  double move[16] = {};
  float py = 0.0f;  // 1 / tan(half the weapon view's vertical field of view, clamped to 1 to 170 degrees)
};
WeaponMove weapon_layer_move();
// How often SetWeaponLayerMove and SetAttachedCameraMove were called so far. Read with no lock, so that a draw can ask.
uint32_t view_moves_told();
bool crosshair_hidden();          // within 0.25 s of HideCrosshair
float ads_blend();                // SetAdsBlend's last (clamped to 0 to 1) within 0.25 s of it, else 0
int weapon_skin();                // the skin while within 0.25 s of SetWeaponSkin, else 0
bool object_motion_blur_paused(); // within 0.25 s of SetObjectMotionBlurPaused

// ---- Feature side of the calls that 0.4.8.7 added (task T-0244)

// The start: what Initialize was given (profile null before it), and the layer's start provider.
struct InitializeArgs {
  const Profile* profile = nullptr;
  rex::system::IGraphicsSystem* graphics = nullptr;
  rex::ui::Window* window = nullptr;
  std::filesystem::path cache_root;
};
InitializeArgs initialize_args();
using StartProvider = bool (*)(const Profile& profile, rex::system::IGraphicsSystem* graphics, rex::ui::Window* window,
                               const std::filesystem::path& cache_root);
void set_start_provider(StartProvider fn);

// N07: the present task's pages before the game.
struct PreGamePresenter {
  bool (*start)(rex::ui::Window* window) = nullptr;
  void (*present)() = nullptr;
  void (*stop)() = nullptr;
};
void set_pre_game_presenter(const PreGamePresenter& presenter);

// N01: the backend found the device lost.
void set_device_lost();
// Who knows whether a call into the driver stands.
void set_card_stands_provider(bool (*fn)());

// N13: the variants last asked for, and how many times PrepareTexturePictures was called (a new list each time).
struct TexturePictureVariants {
  std::vector<uint32_t> variants;
  uint32_t generation = 0;
};
TexturePictureVariants texture_picture_variants();
void set_texture_patch_variant(uint32_t variant);  // this thread's, for TexturePatchVariant
const char* repatch_reason();                      // RepatchTextures(why)'s last, null before one

// N05, D239: what the sky latches for ShadowSourceDirection (angles in radians; valid false: no answer).
struct SunSource {
  bool valid = false;
  double sun_azimuth = 0, sun_elevation = 0, steep = 0, light_azimuth = 0, light_elevation = 0;
};
void set_sun_source(const SunSource& source);
bool sun_source_fed();  // ShadowSourceDirection answered true within the last 0.5 s

// N02.
struct NightRoomSet {
  std::vector<NightRoom> rooms;
  uint32_t version = 0;  // NightRooms calls so far
};
NightRoomSet night_rooms();

// How often each copied set was given so far. Read with no lock, so a feature takes its copy only when the number moved.
// `textures`: how often a value of textures() changed, each RepatchTextures among them; `texture_pictures`: the calls of
// PrepareTexturePictures.
struct SetVersions {
  uint32_t night_lamps = 0, night_models = 0, night_rooms = 0, storm_pattern = 0, frozen_ice = 0, ground_decal = 0;
  uint32_t textures = 0, texture_pictures = 0;
};
SetVersions set_versions();

// N03.
struct StormPatternSet {
  StormPattern pattern;        // its frames null: the bytes below
  std::vector<uint8_t> bytes;  // width * height * count
  uint32_t version = 0;        // patterns taken so far (0: none)
};
StormPatternSet storm_pattern();
// The pushers of the ground fog, as NativeXRenderer's GroundFog::Pusher: kind 0 a mover, 1 a blast, 2 a shot (its
// velocity is where the shot ends; radius 0.8).
struct FogPusher {
  int kind = 0;
  float position[3] = {};
  float velocity[3] = {};
  float radius = 1.0f;
  float strength = 1.0f;
  float axis[2] = {1.0f, 0.0f}, half[2] = {};  // a mover's box, when both half sizes are above 0
};
std::vector<FogPusher> fog_movers(double* age);  // empty when the list is 0.5 s old or more; age in seconds
std::vector<FogPusher> take_fog_once();          // the blasts and shots in order, taken
bool eye_in_world();
int weapon_skin_magazine();
struct WeaponSkinShots {
  uint32_t count = 0;  // WeaponSkinShot calls so far
  double age = 1e9;    // seconds since the last; 1e9 before any
};
WeaponSkinShots weapon_skin_shots();

// N12: what the layer measures.
FrameDiagnosticsFn frame_diagnostics_fn();
using DiagnosticsTotalsProvider = DiagnosticsTotals (*)();
void set_diagnostics_totals_provider(DiagnosticsTotalsProvider fn);
using VideoMemoryProvider = bool (*)(VideoMemory* out);
void set_video_memory_provider(VideoMemoryProvider fn);
// A GPU section's time in a frame (id 0 to 63, summed when noted twice); the name must live for the run.
void note_gpu_section(uint64_t frame, int id, const char* name, double ms);

// ---- Feature side of the calls of 0.4.8.12

// The layer: its stored pipelines (StorageProgress, DriverChanged, FailedPipelines), the frames (RecentFrameCosts,
// FramesAheadOfRenderer). note_frame_captured on the game's thread when its frame is ended, note_frame_presented when
// the renderer has ended that frame, note_frame_shown when its present returned.
// `told`: next_map's, as the layer knew it. What is finished says nothing of a map that was named since.
void set_storage_progress(uint32_t queued, uint32_t done, uint32_t loading, uint32_t finished, uint32_t told = 0);
std::string next_map(uint32_t* told = nullptr);  // SetNextMap's, empty before the first; `told`: how often it was called
void set_driver_changed(bool changed);
void note_failed_pipeline();
void note_gpu_frame(double ms);
void note_renderer_frame(double ms);
void note_frame_captured();
void note_frame_presented();
void note_frame_shown();

// The sky.
using ThunderProvider = float (*)(float weather);
void set_thunder_provider(ThunderProvider fn);
void set_cloud_buffet(float amount);
uint32_t ground_clears();  // ClearGroundWeather calls so far
void set_flash_level(int level);
// How much larger the HUD is than its settings say, for a small part of a split screen: 1 and up.
void set_hud_lift(float lift);
float HudLift();
void set_hud_fit(bool ends, float scale);
bool main_camera_eye(double eye[3]);  // false: none in the last quarter second

// The HUD and the frame's end.
bool colour_filter(float matrix[9]);  // false: off (the matrix is then the identity)
std::vector<GroundRing> ground_rings();
void note_ground_rings_drawn();
struct HeldFlag {
  bool pole = false, flag = false;  // which of the two is held
  float pole_matrix[16] = {}, flag_matrix[16] = {};
};
HeldFlag held_flag();

// The events. Disco is given with every number that is not finite as 0.
Disco disco();
void note_bombers_drawn();
bool event_snow(float* fall, float* cover);  // false: none in the last second
struct FrozenIce {
  std::vector<uint8_t> bytes;  // 2 a cell; empty: no ice
  uint32_t width = 0, height = 0;
  float x0 = 0.0f, z0 = 0.0f, cell = 1.0f, top = 0.0f;
  uint32_t version = 0;
};
FrozenIce frozen_ice();
bool frozen_ice_set();
struct GroundDecalSet {
  std::vector<float> vertices;  // 5 a vertex; empty: none
  std::vector<uint8_t> rgba;
  uint32_t width = 0, height = 0;
  float right[2] = {1.0f, 0.0f}, up[2] = {0.0f, 1.0f}, fade_from = 50.0f, fade_to = 80.0f;
  uint32_t version = 0;
};
GroundDecalSet ground_decal();
std::vector<GroundDecalSet> more_ground_decals();  // those of AddGroundDecal
bool ground_decal_set();

// Paint on a flat face in the world, ours (features/ground/sign.h). Null: none. Given from any thread.
struct Sign {
  std::vector<std::vector<uint8_t>> levels;  // RGBA, each half as large as the one before; alpha: how much is paint
  uint32_t width = 0, height = 0;
  float corner[3] = {}, right[3] = {}, down[3] = {};  // the upper left corner, then the face's two sides
  float bright = 1.0f;  // paint of 1 makes what is under it twice as bright as this
};
void set_sign(std::shared_ptr<const Sign> sign);
std::shared_ptr<const Sign> sign(uint32_t* version);
uint32_t sign_version();
bool boss_scene(BossScene* out);  // false: off, or none in the last second
float boss_storm();               // the boss tree's storm, 0 to 1; 0 with no scene
bool boss_round();
bool present_round();
// The shake running now: its strength, seconds since its start, its length.
bool boss_quake(float* strength, double* since, double* length);

// For tests: every kept value back to its start and the clock's moves undone, the clock moved by `seconds`, and the clock
// held (it then moves only when moved; a reset leaves it held).
void reset_for_test();
void advance_clock_for_test(double seconds);
void hold_clock_for_test(bool on);

// The probe's names of 0.4.8.7. Only port/renderer/features/game/test still uses them: delete them with its rename.
inline void GrassProbe(float x, float z, uint32_t id) { GroundProbe(x, z, id); }
inline bool GrassProbeResult(uint32_t* id, float* ground) { return GroundProbeResult(id, ground); }
inline bool GrassCameraGround(float x, float z, float* ground) { return CameraGround(x, z, ground); }
inline bool grass_probe_asked(Probe* probe) { return ground_probe_asked(probe); }
inline void answer_grass_probe(uint32_t id, float ground) { answer_ground_probe(id, ground); }

}  // namespace bf::render::api
