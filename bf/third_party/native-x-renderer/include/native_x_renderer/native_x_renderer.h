// NativeXRenderer - native renderer for Xbox 360 games recompiled with the ReXGlue SDK.
//
// Replaces the drawing done through the game's XDK Direct3D library with host rendering on
// DiligentCore (Vulkan), keeping the SDK's Xenos emulation as the fallback. See native_x_renderer/README.md
// and native_x_renderer/docs/.
//
// Phase 1: the trace and the observer. The game reports its D3D entry points through hooks.h,
// describes its D3D device layout in a Profile, and calls Initialize() once before the guest starts.
// Nothing is drawn yet: the Xenos path draws.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace rex::system {
class IGraphicsSystem;
}  // namespace rex::system
namespace rex::ui {
class Window;
}  // namespace rex::ui

namespace native_x_renderer {

// Bumped when the interface the game side uses changes.
inline constexpr int kVersionMajor = 0;
inline constexpr int kVersionMinor = 6;

// One line for the game's startup log: version and what the library does at this stage.
const char* Describe();

#if defined(__APPLE__)
// macOS: the Vulkan loader beside the program (vulkan/lib), loaded once, with MoltenVK's driver file (vulkan/share/
// vulkan/icd.d) named for it unless the environment names one; its handle, null if it did not load. What opens Vulkan
// before the renderer does (the game's choice of GPU) takes the loader from here.
void* MacVulkanLoader();
#endif

// The D3D entry points a game can report (calls.inc).
enum class Call : uint8_t {
#define NATIVE_X_RENDERER_CALL(id, arguments, flags) k##id,
#include <native_x_renderer/calls.inc>
#undef NATIVE_X_RENDERER_CALL
  kCount
};
inline constexpr size_t kCallCount = size_t(Call::kCount);

const char* CallName(Call call);

// Where the D3D device structure keeps what NativeXRenderer reads, as byte offsets from the device
// pointer (r3 of every device call). The values depend on the XDK version the game was built with:
// see docs/xdk-d3d-reference.md. kUnknown means "not known for this game".
inline constexpr uint32_t kUnknown = 0xFFFFFFFFu;

struct DeviceLayout {
  // The 64-bit dirty masks that a draw's flush uploads from the shadow. Their number and order change
  // between XDK versions (POTCAWE, 5426: six masks from +0, fetch slots in the fourth; GRAW, 2417: five from
  // +16, fetch slots in the third). NativeXRenderer reads three of them. The float constants: one bit per
  // group of 4 vec4, group 0 in the most significant bit. The fetch constants: one bit per slot, slot s in
  // bit fetch_dirty_slot0_bit - s (bit 0 the least significant).
  uint32_t vs_constants_dirty = kUnknown;     // u64
  uint32_t ps_constants_dirty = kUnknown;     // u64
  uint32_t fetch_constants_dirty = kUnknown;  // u64
  uint32_t fetch_dirty_slot0_bit = kUnknown;  // 31 to 63
  uint32_t command_buffer_write = kUnknown;  // u32: address of the last dword written (pre-increment)
  uint32_t fetch_constants = kUnknown;       // 32 slots x 6 dwords (register 0x4800)
  uint32_t vs_float_constants = kUnknown;    // 256 vec4 (0x4000)
  uint32_t ps_float_constants = kUnknown;    // 256 vec4 (0x4400)
  uint32_t bool_loop_constants = kUnknown;   // 0x4900

  // The register shadow, in contiguous groups of registers.
  struct RegisterGroup {
    uint32_t offset = 0;
    uint16_t first_register = 0;
    uint16_t count = 0;
  };
  std::array<RegisterGroup, 8> register_groups{};

  uint32_t fence_counter = kUnknown;     // u32: fence of the command buffer segment being written
  uint32_t write_back_block = kUnknown;  // u32 pointer: [+0] last fence the GPU reached
  uint32_t flags = kUnknown;             // u32: tiling and predication flag bytes

  uint32_t vertex_declaration = kUnknown;
  uint32_t index_buffer = kUnknown;
  uint32_t render_targets = kUnknown;  // 4 surface pointers
  uint32_t depth_stencil = kUnknown;
  uint32_t vertex_buffers = kUnknown;  // one pointer per stream
  uint32_t textures = kUnknown;        // one pointer per sampler
  uint32_t viewport = kUnknown;        // x, y, width, height, min z, max z (floats)
  uint32_t pixel_shader = kUnknown;
  uint32_t vertex_shader = kUnknown;
  uint32_t predication_mask = kUnknown;
  uint32_t tile_count = kUnknown;
  uint32_t tile_rects = kUnknown;  // x1, y1, x2, y2 per tile
  // Only for a game that commits inline draws itself (an EndVertices inlined into the engine, D77): where
  // BeginVertices and BeginIndexedVertices save the address of the last dword of their packets, which EndVertices
  // copies into the write pointer (Kameo, XDK 2099: +13620). The next call that finds the write pointer there
  // draws the inline draw first. kUnknown when the game calls EndVertices (hooked) or never begins one itself.
  uint32_t inline_draw_end = kUnknown;
  // A device that records a command buffer instead of drawing (the XDK's command buffer devices, created by
  // Direct3D_CreateDevice for recording; Battlefield 1943, XDK 7978: the flag byte +10940 has 0x80): the byte at
  // recording_flags with any bit of recording_mask set. Calls on such a device, on whatever thread records, are only
  // traced: they do not reach the state tracker, the observer or the renderer, which follow the main device. kUnknown
  // when the game records no command buffers.
  uint32_t recording_flags = kUnknown;
  uint8_t recording_mask = 0;
};

// A bit field of a u32: (value >> shift) & ((1 << bits) - 1).
struct BitField {
  uint8_t shift = 0;
  uint8_t bits = 0;
  uint32_t Get(uint32_t value) const { return (value >> shift) & ((1u << bits) - 1u); }
};

// Where the XDK's resource objects keep what NativeXRenderer reads, as byte offsets in the object. Like the
// device layout, they depend on the XDK version (docs/xdk-d3d-reference.md).
struct ObjectLayout {
  // A texture's fetch constant: 6 dwords, as in the device's fetch constants (the front buffer, resolve
  // destinations).
  uint32_t texture_fetch = kUnknown;
  // A surface (render target, depth stencil): its RB_SURFACE_INFO (pitch, MSAA), its RB_COLOR_INFO or
  // RB_DEPTH_INFO, and a u32 with its width and height minus one.
  uint32_t surface_info = kUnknown;
  uint32_t surface_color_depth_info = kUnknown;
  uint32_t surface_size = kUnknown;
  BitField surface_width_minus_one;
  BitField surface_height_minus_one;
  // A vertex or index buffer's base address and size (the trace prints them).
  uint32_t buffer_address = kUnknown;
  uint32_t buffer_size = kUnknown;
};

// Everything NativeXRenderer needs to know about one game's D3D library.
// A draw of the 2D layer after the main 3D view (Profile::overlay_motion, D124), as the profile's overlay_motion_adjust
// sees it: its vertex shader (the microcode's XXH3 hash), its vertex count, its vertices' positions this frame and the
// last (x then y, pixels of the canvas), and whether the last ones are a matched draw's (else they are this frame's:
// no movement). The adjustment may write `previous`.
struct OverlayDraw {
  uint64_t vertex_shader;
  uint32_t vertex_count;
  const float* positions;
  float* previous;
  bool matched;
};

struct Profile {
  const char* game = "";
  const char* xdk_version = "";  // as read from the XEX (for example "2.0.5426")
  DeviceLayout device;
  ObjectLayout objects;
  // The game's output resolution (its front buffer): the image the render scale fits to the screen.
  uint32_t output_width = 1280, output_height = 720;
  // The return address of the Resolve call that copies the finished scene: after the game's
  // post-processing, before its HUD is composited. NativeXRenderer's antialiasing (FXAA or SMAA) is applied to
  // that copy, a texture of the game's output size (resolves from the same caller to other sizes are not
  // the scene). 0: no antialiasing.
  uint32_t scene_resolve_caller = 0;
  // When the game resolves through a function of its own that every resolve goes through (GRAW), the return
  // address one level up as well, in the function that called that one (D65; the trace prints both, as
  // "from <caller> < <its caller>"). It is read from the frame's LR slot, which __savegprlr fills: a game
  // built with the codegen's non_volatile_as_local needs the shared SDK patch that keeps that store. 0: not
  // checked.
  uint32_t scene_resolve_outer_caller = 0;
  // When such copies come more than once a frame (Kameo: the scene with its fog, then the bloom composite, into the
  // same texture), only the first one of each frame is antialiased (D94): the post-processing after it adds no edges.
  // False: every one.
  bool scene_resolve_once = false;
  // The game's hooks mark its views (BeginView with the scene's matrix, EndViewGeometry): DLSS and FSR 3.1 jitter the
  // main 3D view between them and run at its end (D47). False: the view is found from the draws, with
  // upscale_resolve_caller (D119).
  bool view_hooks = false;
  // The return address of the Resolve call that copies the finished 3D scene before the game's post-processing reads
  // it, for a game whose views are found from the draws (D119): the main 3D view starts at its first draw of the
  // output size that writes depth with a perspective matrix in its vertex constants (the camera vote's, D118), and
  // ends here, where DLSS or FSR 3.1 runs on it before the copy. It may be scene_resolve_caller (GH Metallica: its
  // copy comes before its HUD and note highway, which stay out of the view). 0: no DLSS or FSR 3.1 without hooks.
  uint32_t upscale_resolve_caller = 0;
  // The return address of the Resolve call of the output-size depth that comes right after the main view's opaque
  // draws (before its water, particles and first person weapon): the ambient occlusion (gtao.cpp, D132) is worked
  // out from the depth and multiplied into the scene's colour just before it. Needs the view found from the draws
  // (upscale_resolve_caller). 0: no ambient occlusion.
  uint32_t ao_resolve_caller = 0;
  // D432: the vertex shaders (their microcode's XXH3 hash; 0: none) of draws kept out of the ambient occlusion: where
  // such a draw is the nearest thing in the picture, the occlusion is not multiplied in. Battlefield 1943: its
  // undergrowth (grass, ferns), which the Xbox 360 drew with no occlusion. native_ao_keep_out off: as everything else.
  uint64_t ao_keep_out_vertex_shaders[4] = {};
  // D447, D448: the draws marked in the surface weather's mask (an RGBA8 target of the scene's size, drawn where such a
  // draw is the nearest thing, as D432's): each a shader's hash (its vertex shader's, or its pixel shader's with
  // `by_pixel`) and the mask's channels it sets (1 red: foliage the snow dusts; 2 green: roads the snow keeps off; 4
  // blue: the grass drawn white in snow; 8 alpha: not the ground, no run-off, D475; 16: cloth, a half in alpha, the
  // wet's darkening only, D485). The fog pass reads it. 0: none.
  struct SurfaceMaskShader {
    uint64_t hash = 0;
    bool by_pixel = false;
    uint8_t channels = 0;
  };
  SurfaceMaskShader surface_mask_shaders[24] = {};
  // D642: models the lying snow only speckles, no build-up (Battlefield 1943's carriers and bridges): a draw's vertex
  // shader (its ucode hash; 0: any) and its count of vertices (indices); every part drawn at such a draw's place is the
  // model's. 0 vertices: none.
  struct SnowLightModel {
    uint64_t vertex_shader = 0;
    uint32_t vertex_count = 0;
  };
  SnowLightModel snow_light_models[12] = {};
  // D647: parts of vehicles that are draws of their own (Battlefield 1943's tank treads): no lying snow on them, as on
  // the bodies (D504). What is drawn at a body's own place is the vehicle's too (its tyres, its gun).
  SnowLightModel snow_bare_models[4] = {};
  // D533: the pixel shaders that multiply the grass's texture by a tint of their own (Battlefield 1943's undergrowth:
  // its colour map, sampler_ugCacheColormap), and the texture fetch constant of that tint. In the draws of the grass
  // drawn white (D428), that tint goes toward a neutral of its own brightness as the snow builds up
  // (native_x_renderer_snow_grass_tint). 0: none.
  struct GrassTintShader {
    uint64_t pixel_shader = 0;
    uint32_t fetch_constant = 0;
  };
  GrassTintShader grass_tint_shaders[4] = {};
  // D197: the pixel shaders' texture fetch constant of the game's sun shadow map, a stacked depth texture with a
  // cascade a layer, which they filter themselves with point taps at half texel offsets (Battlefield 1943: 0, its
  // outdoorLightShadowmapTexture). The translator then gives their compares a softer filter whose penumbra widens
  // with the blocker's distance (native_x_renderer_soft_shadows). UINT32_MAX: none.
  uint32_t soft_shadow_fetch_constant = UINT32_MAX;
  // Resolves whose destination the game then reads on the CPU (D165, D430). A resolve stays on the host (D70): its
  // texels reach guest memory only where a draw reads them as vertices (D140). A CPU reader would get what that memory
  // held before: zeros in a fresh process, another level's leftovers once the heap has been used again. For a resolve
  // that matches an entry here (the return address of the Resolve call; its caller's too when the game resolves
  // through one function of its own, 0: any; the destination's size, 0: any; its guest format, -1: any) the
  // destination's guest bytes are set to zero as the game makes the call, on its own thread (D165), and the renderer's
  // thread then writes the resolve's texels there in the guest's layout as it runs the resolve (D430), before the
  // command processor's next signal lets the game see the GPU past it. Battlefield 1943's undergrowth cell masks: its
  // jobs place the game's own undergrowth (grass, ferns, bushes) from them. caller 0: an unused entry.
  struct CpuReadResolve {
    uint32_t caller = 0, outer_caller = 0, width = 0, height = 0;
    int32_t format = -1;
  };
  CpuReadResolve cpu_read_resolves[4];
  // The game draws its 2D layer after the main 3D view (its HUD; GH Metallica's note highway and notes) with inline
  // vertices whose first two floats are their position in pixels of the output canvas (output_width x output_height).
  // With frame generation those draws' motion comes from their vertices, each draw matched with the last frame's
  // (D124), and the HUD-less picture is not used: the 2D layer moves as it moved, the scene's motion behind it.
  bool overlay_motion = false;
  // With overlay_motion: called on the renderer's thread at the frame's end with its 2D layer's draws in order, before
  // their motion is drawn, where the vertices do not show the movement (GH Metallica's board stands still while its
  // texture scrolls): the game sets their last positions. nullptr: none.
  void (*overlay_motion_adjust)(OverlayDraw* draws, size_t count) = nullptr;
  // The game's hooks widen its 16:9 cameras by AspectFactor() (D43): NativeXRenderer then fills an output of any
  // aspect ratio, with a separate render scale per axis, instead of showing the 16:9 image with bars.
  bool widens_cameras = false;
  // With widens_cameras, a game without hooks round its 2D views whose frame is: the scene's copy
  // (scene_resolve_caller), then only smaller targets (a bloom chain), then one draw of the output's size (the
  // composite), then the HUD into the output: every draw of the output's size after that first one goes into the
  // aspect box (D43), and so does every one in a frame without a scene's copy (a loading screen, a video, a menu)
  // when the frame before had none either. Battlefield 1943 (D162's order).
  bool box_2d_after_composite = false;
  // Float constants in which the game gives its shaders the size of a texture they sample, as (width, height,
  // 1 / width, 1 / height), to compute texel positions themselves (POTCAWE's shadow maps: a bilinear filter of four
  // point samples on the map's texels). A resolve result is larger on the host (the render scale, the shadow scale,
  // D92): when the texture bound to `fetch_constant` is one, and the constant holds exactly its guest size, the draw
  // gets its host size instead, so the game's filter works on the host's texels (D93).
  struct TextureSizeConstant {
    bool pixel_shader = true;     // in the pixel shader's float constants, else the vertex shader's
    uint32_t constant = 0;        // the float constant (0-255)
    uint32_t fetch_constant = 0;  // the texture's fetch constant (0-31)
  };
  const TextureSizeConstant* texture_size_constants = nullptr;
  uint32_t texture_size_constant_count = 0;
  // The game's pixel shaders that read their pixel position (PsParamGen) sample at it plus one texel (Battlefield
  // 1943's water and the composites of its half resolution layers): with a render scale the position given them is
  // the host pixel's centre less one guest pixel, so they read the texel under the host pixel (D164; the SDK
  // translator's param_gen_texel_centre). False: the SDK's floor(position) / scale.
  bool param_gen_texel_centre = false;
};

// Call once, before the guest starts (for example in ReXApp::OnPostSetup). Reads the cvars, logs the
// configuration and turns the hooks on if a feature needs them. The profile must outlive the run.
// graphics: the runtime's graphics system (the observer registers a draw observer there; the renderer
// turns its host rendering off). window: the game's window (the renderer presents there). Call it from
// the UI thread: the renderer detaches the SDK's presenter from the window.
// cache_root: the runtime's cache directory (ReXApp: runtime()->cache_root()), where the renderer keeps the
// shaders and pipelines between runs; empty for none.
void Initialize(const Profile& profile, rex::system::IGraphicsSystem* graphics, rex::ui::Window* window,
                const std::filesystem::path& cache_root = {});

// The pages before the title (a launcher: the UI system's Dear ImGui dialogs) on the game's window, until the renderer
// starts (SDK v0.11+: no presenter draws them; pregame.cpp). Start once the window is open, present once per frame of
// the pages, and stop before Initialize (or when the program ends without the title). All on the UI thread.
bool StartPreGamePresenter(rex::ui::Window* window);
void PresentPreGameFrame();
void StopPreGamePresenter();

// Whether NativeXRenderer draws the game (the native_x_renderer cvar, and the renderer started), as of Initialize.
// For game settings that NativeXRenderer does not support yet (for example POTCAWE's 2x MSAA, rendered in two
// EDRAM tiles).
bool Renders();

// Whether the GPU device was lost (the graphics driver reset the GPU): nothing more can be drawn, though the game runs
// on. Checked every 30 frames (renderer.cpp WatchDeviceLoss); once true, it stays true.
bool DeviceLost();

// The pipelines stored by earlier runs (or a game's setup, D134), made before play: how many, how many are compiled,
// whether the storage was read (at the first draw), and whether all are done (also when there is nothing to make or
// NativeXRenderer does not draw). For a setup screen over the game's first frames; callable from any thread.
void StorageProgress(uint32_t* queued, uint32_t* done, uint32_t* loading, uint32_t* finished);
// Rendering plan stage 4 (5 Dec 2026): whether the saved driver results were another card's or driver's (or damaged),
// so the stored pipelines compile from nothing at this start: the game shows its shader page for it. Known once the
// storage was opened (before the first frame StorageProgress counts); callable from any thread.
bool DriverChanged();
// D402: the pipelines this card and driver failed to compile (listed by earlier runs, and this one's), left out.
uint32_t FailedPipelines();

// D142: a game's own pictures over a guest texture's (Battlefield 1943's controller button prompts in its UI atlases,
// in the player's chosen style). After each load of the base level of a guest k_8_8_8_8 2D texture with a single mip,
// `fn` gets its size and its guest data (as the game holds it: tiled, big endian, width * height * 4 bytes) and may
// fill `rgba` (width * height * 4, RGBA8, top row first), which is then written over level 0. No scan: only textures
// the game draws are seen, once per load. Null: none. From any thread; the call is on the renderer's thread.
// D160: `fn` returning true takes the texture as one of its own, filled or not (an empty `rgba` leaves the texture as
// it is): after RepatchTextures, each texture it took is offered again with `again` true, its guest data unchanged
// since it was last offered (a texture whose data changed is offered at its load, `again` false), before the next draw
// that follows.
// 13 Nov 2026 (HD packs): when the HD pack has an uncompressed picture for a texture `fn` filled, `fn` is called once
// more with `scale` above 1 and `hd_base`, the pack's picture (R, G, B, A rows, width * scale by height * scale), and
// fills `rgba` at that size (in the byte order it uses at scale 1): the HD picture with the game's own pictures drawn
// at its size, which is then what draws sample. `scale` is 1 and `hd_base` null in every other call.
using TexturePatchFn = bool (*)(uint32_t width, uint32_t height, const uint8_t* guest_data, std::vector<uint8_t>& rgba,
                                bool again, uint32_t scale, const uint8_t* hd_base);
void SetTexturePatcher(TexturePatchFn fn);
// D200: sharper copies of a game's 8 bit textures (Battlefield 1943's text: its glyph atlases are made for 720p, and
// drawn larger at higher resolutions). After each load of the base level of a guest k_8 2D texture with a single mip,
// `fn` gets its size and its guest data (as the game holds it: tiled, width * height bytes) and may fill `out` with a
// picture `scale` (2 to 8) times as wide and as high, one byte a texel, top row first, and return true: draws then
// sample that in place of the game's texture (made once for that data and kept for the session, as an HD pack's, with
// or without native_x_renderer_hd_textures, while SetUpscaledTextures is on). False: the game's own. Null: none. Called on the renderer's thread.
using TextureUpscaleFn = bool (*)(uint32_t width, uint32_t height, const uint8_t* guest_data, std::vector<uint8_t>& out,
                                  uint32_t& scale);
void SetTextureUpscaler(TextureUpscaleFn fn);
// D200: the same for the k_8_8_8_8 textures the patcher (D142) takes: where the HD pack has no picture for one, `fn`
// gets its size and guest data (tiled, big endian, width * height * 4 bytes) and may fill `rgba` with a picture `scale`
// (2 to 8) times as wide and as high (R, G, B, A rows, as an HD pack's), which then serves as `hd_base` for the
// patcher's call at that scale (the patcher's pictures drawn into it). Also for a texture the patcher took and left
// as it is (an empty `rgba` at scale 1). Null: none.
using TextureUpscaleRgbaFn = bool (*)(uint32_t width, uint32_t height, const uint8_t* guest_data,
                                      std::vector<uint8_t>& rgba, uint32_t& scale);
void SetTextureUpscalerRgba(TextureUpscaleRgbaFn fn);
// D200: and for any other k_8_8_8_8 (6) or DXT4_5 (20) 2D texture with a single mip (one the patcher did not take):
// `fn` gets its size, guest format, whether it is tiled, and its guest data (width * height * 4 bytes, or the DXT
// blocks, as the game holds them) and may fill `rgba` (R, G, B, A rows, `scale` times as wide and as high, 2 to 8); it
// is then drawn in place of the game's texture, as the k_8 one is. Null: none.
using TextureUpscaleImageFn = bool (*)(uint32_t width, uint32_t height, uint32_t format, bool tiled,
                                       const uint8_t* guest_data, std::vector<uint8_t>& rgba, uint32_t& scale);
void SetTextureUpscalerImage(TextureUpscaleImageFn fn);
// D200: whether the upscalers' copies are drawn (true at the start): false draws the game's own textures again, at once
// (the copies are kept, so true shows them again at once too).
void SetUpscaledTextures(bool on);
// Compiles the antialiasing passes' compute shaders (CMAA 2) without a device and logs the result: how many of them
// failed (a developer's check that needs no window; NXR_SHADER_TEST=1 in Battlefield 1943 Reborn).
int TestUtilityShaders();
// D160: the textures the patcher took are offered to it again before the next draw, for pictures that follow the
// game's state (Battlefield 1943's keyboard prompts: the keys of a vehicle's seat differ from a soldier's on foot).
// From any thread.
void RepatchTextures();
// 29 Nov 2026 (Battlefield 1943's keyboard players: the first vehicle of a run drew the seated prompts' HD atlases on
// the renderer's thread, one frame of about 80 ms): the patcher's pictures for states the game may switch to, made
// ahead. `variants` (the patcher's own numbers for those states, never 0) replace the last list; a worker offers each
// texture the patcher took, and each one it takes later, to it once for each variant, as after RepatchTextures (its
// guest data copied when it was asked for), with TexturePatchVariant() returning that variant on the worker. Where
// the texture has an HD picture (D149's pack or D200's upscaler) the HD picture of what the patcher drew is made
// there too and kept with the ones made before, so a RepatchTextures to that state later puts it back at once. No
// texture's own pictures change. A variant already kept costs only the patcher's call at the game's size. An empty
// list stops it. From any thread.
void PrepareTexturePictures(const std::vector<uint32_t>& variants);
// The variant the patcher is called for on this thread (PrepareTexturePictures' worker), 0 for the game's state as
// it is (every other call).
uint32_t TexturePatchVariant();

// How much wider the rendered image is than the game's (output aspect ratio over the game's), when
// NativeXRenderer fills an output that is not 16:9 (Profile::widens_cameras, D43): above 1 for a wider output,
// below 1 for a taller one. The game's camera hooks widen its 16:9 views by it. 1 otherwise. Fixed at
// Initialize.
double AspectFactor();

// Whether the draws from now on are a 2D layer laid out for the game's aspect ratio (a HUD, menus, a video
// behind them). While NativeXRenderer fills an output of another aspect ratio (AspectFactor() != 1, D43), those
// draws go into a box of the game's aspect ratio in the middle of their render target instead of being
// stretched with the 3D view. Set by the game's hooks around its 2D views; off again at every Present.
void SetGameAspectBox(bool on);

// A world marker the game projected to its HUD this moment (a capture flag's icon, a name tag), in pixels of the
// game's output (1280x720): with Profile::box_2d_after_composite on a wider output, a HUD draw on it is placed where
// the widened 3D view shows that point, not in the 16:9 box. Any thread; kept 0.2 s.
void NoteHudMarker(float x, float y);
// Whether a HUD marker was noted within `radius` pixels of (x, y) in the last 0.2 s.
// marker_x, when given, gets the nearest marker's x (canvas pixels).
bool NearHudMarker(double x, double y, double radius, double* marker_x = nullptr, double* marker_y = nullptr,
                   bool newest = false);  // newest: the latest point within radius, not the nearest
// D168: the picture in picture sniper scope (Battlefield 1943 Reborn: Settings > Enhancements, experimental). Each
// frame from the game's camera: whether it is on, the camera's right, up and back in the world, the tangent of half its
// own (unzoomed) vertical field of view as rendered, and how far it is zoomed now (the tangent of half the field of
// view now over that of the camera's own: 1 not zoomed, a sight about 0.7, a sniper scope far less). Any thread.
void NoteScopeView(bool on, const float right[3], const float up[3], const float back[3], float tan_half_v_own, float zoom);
// For the renderer: the last noted, if it is on and was noted in the last 0.25 s.
bool ScopeView(float right[3], float up[3], float back[3], float& tan_half_v_own, float& zoom);
// The camera the world was last drawn from (the sky's and the fog's view, each frame they run; the game's weather
// sounds put the thunder where the sky flashed): the eye (world metres, y up), the view's right and forward (unit, in
// the world), and how many seconds ago it was noted. False before the first. Any thread.
void NoteListenerView(const float eye[3], const float right[3], const float forward[3]);
bool ListenerView(float eye[3], float right[3], float forward[3], double* age);
// Whether the camera is under cover (the sky's look about twice a second while the fog pass runs with the rain's cover
// map: most of five places round it under something), and how many seconds ago it was looked at. False before the
// first. Any thread.
void NoteEyeCovered(bool covered);
bool EyeCovered(double* age);
// D298: how hard it rains where the camera is (0 none to 1 heavy, under the cloud that rains there: the sky's rain map,
// read back a few times a second while the fog pass runs with it) and how wet the ground there is (0 to 1), and how many
// seconds ago that was noted (1e9: never; NXR_SKY_DEFINES=OLD_RAIN_MAP never notes it). Any thread.
void NoteRainHere(float rain, float wet);
float RainHere(double* age, float* wet = nullptr);
// D299: the wind where the camera is, as a share of the match's (1: as the match's wind on open level ground between
// gusts; less in a rise's lee, more over a rise and in a gust: the sky's wind field), how stirred the air is there (0
// to 1), and how many seconds ago that was noted (1e9: never; NXR_SKY_DEFINES=OLD_WIND_FIELD never notes it). Any
// thread.
void NoteWindHere(float share, float stirred);
float WindHere(double* age, float* stirred = nullptr);
// One of the game's own menu screens is up now (its UI says so about once a second): the 2D layer is a menu, kept
// together in the middle, not anchored to the edges. Any thread.
void NoteGameMenu();
// Whether NoteGameMenu came within the last 1.5 s.
bool GameMenuRecently();
void SetVsync(bool on);

// D150: a fixed GPU workload timed once, for a first start's auto detect: started now, run at a present soon after;
// its time (ms) once known (false until then; -1 if it could not run). About 0.6 ms on an RTX 4070 Ti.
void GpuBenchmarkStart();
bool GpuBenchmarkResult(double* ms);

// D158: whether NVIDIA Image Scaling runs on this GPU (asked at startup when native_x_renderer_scaling is nis, or with
// native_x_renderer_check_nis), and the GPU's name; false until the renderer has started and asked.
bool NisSupport(bool* runs, std::string* gpu);

// Which temporal upscalers run on this GPU (asked at the renderer's start): FSR 4 and FSR 3.1 as AMD's library lists
// them for the GPU, XeSS as Intel's library answers, DLSS on an NVIDIA GeForce RTX. False until the renderer has started.
bool TemporalSupport(bool* fsr4, bool* fsr3, bool* xess, bool* dlss);

// Developer tests (a camera tour): the terrain's ground height at world x, z, read from its heightmap (terrain.h), asked
// for with a number and answered a few frames later (GroundProbeResult true once it is, with that number).
void GroundProbe(float x, float z, uint32_t id);
bool GroundProbeResult(uint32_t* id, float* ground);
// D205: the ground's height under (x, z) for the renderer's own use (the turned shadows' pivot): asked through the
// probe whenever it is free, the last answer within 40 m returned (false before one).
bool CameraGround(float x, float z, float* ground);
// D239: the shadow ray (from the sun to the ground) the game's own shadow setup should build its cascades from, given
// the one it was about to use: the sky's sun's while the day and night cycle moves it; false to leave the game's.
bool ShadowSourceDirection(const float game_ray[3], float out_ray[3]);

// D163: a lamp of the level, for the night (Battlefield 1943 Reborn: lit while its day and night cycle is dark: the
// level's lampposts, from its own files): where its light comes from, where it points, how far it reaches, its colour.
struct NightLamp {
  float position[3] = {};                // the bulb in the world (the game's units, metres, y up)
  float direction[3] = {};               // a spot's axis (unit); 0, 0, 0: a point light
  float color[3] = {1.0f, 0.8f, 0.55f};  // linear, times its strength
  float range = 15.0f;                   // metres: no light beyond
  float cone_inner = 35.0f, cone_outer = 60.0f;  // a spot's half angles in degrees: full light within, none beyond
  float glow = 0.25f;                    // the bulb's glow, its radius in metres (0: none)
  // D170: firelight wavers (0 steady, 1 a fire's full flicker, its own rhythm from where it is); a spot can turn round
  // the world's up axis (radians a second, 0 still: a lighthouse's beam).
  float flicker = 0.0f;
  float spin = 0.0f;
  // D528 (the user, 13 Dec 2026: "when a light pole is destroyed along with it's light source model, a ghost projection
  // of light still remains on the ground"): a level lamp on a breakable object. `intact`: the index counts of the draws
  // of the part that carries the lamp (gone once that part is destroyed); `base`: of a part drawn while any of the
  // object stands (its ruin); two levels of detail each, 0 none; both drawn at the object's placed position `object`.
  // The lamp goes out once the first has been missing on a few frames on which the second was drawn there, and comes
  // back if it is drawn again. All 0: always lit.
  uint32_t intact[2] = {};
  uint32_t base[2] = {};
  float object[3] = {};
};
// The level's lamps, copied (count 0: none). Lit only at night.
void NightLamps(const NightLamp* lamps, uint32_t count);

// The world's clock and weather as a match's server keeps them (14 Nov 2026: "cloud coverage, rate, weather
// percentage, day/night adjustment and time scale settings ... for servers"): while `valid`, these are drawn
// instead of the player's own sky settings, so every player of a match sees the same hour and the same clouds.
// The renderer runs the clocks on by itself from the moment this is set; a server's game sets it again every few
// seconds.
struct WorldState {
  bool valid = false;         // false: the player's own settings (no match, or its server keeps none)
  bool day_night = false;     // the light, the shadows and the sky follow the hour
  double hour = 16.0;         // the time of day now, 0 to 24
  double day_minutes = 0.0;   // minutes a whole day takes; 0: the hour stands still
  float cloud_cover = 0.35f;  // 0 to 1
  float cloud_rate = 0.33f;   // how fast the clouds form and change, 1: Beachhead's full speed
  float weather = 0.0f;       // 0 fair to 1 heavy overcast (CurrentWorldState: the weather where the camera is, D208)
  float storm = 0.0f;         // D208: the match's own weather, the hurricane's stage (CurrentWorldState's; 0 elsewhere)
  float fog = 0.0f;           // the distance fog, 0 to 1
  float ground_fog = 0.0f;    // the ground fog, 0 to 1
  float ground_fog_height = 0.5f;   // D231: the ground fog's depth, metres (the surface fog: shin high)
  float ground_fog_sparse = 0.7f;   // D231: how sparse its patches are, 0 everywhere to 1 a few
  float wind = 0.3f;          // the wind, 0 calm to 1 a gale: how far the rain leans
  float cloud_height = 450.0f;  // the cloud base over the sea, metres: low enough, the planes fly through the clouds
  int storm_type = 0;           // D224: the storm's type (storm.h StormType): 0 a thunderstorm, 1 a hurricane
  double cloud_seconds = 0.0; // the clouds' drift clock now, seconds
  double cloud_evolve = 0.0;  // the clouds' forming clock now (seconds times the rate, summed)
  bool admin_held = false;    // D609: the match's admin set the world (not Night Ops' or Daybreak's hold): an event's
                              // own look (the Christmas dusk and overcast) takes the host's hour and weather instead
  bool storm_none = false;    // D636: the weather set here has no storm in it (the Christmas event's own weather, its
                              // boss and Present Run rounds): storm (the match's weather) makes none off the map
};
void SetWorldState(const WorldState& state);
// D228: a storm's radar pattern, baked by tools/storm_bake.py from real radar (Hurricane Michael's, 10 Oct 2018):
// `count` frames of width x height bytes (the rain's intensity, 0 to 255; row 0 the north, eye-centred), the eye's
// radius in pixels, kilometres a pixel and minutes between frames. Copied. The storm's clouds are built on it (the
// fluid weather plan's step 3).
struct StormPattern {
  const uint8_t* frames = nullptr;
  uint32_t width = 0, height = 0, count = 0;
  float eye_px = 0.0f, km_per_px = 0.0f, minutes = 0.0f;
};
void SetStormPattern(const StormPattern& pattern);
// The storm's lightning strikes that start after `from` and by `to` on the world's clock (WorldState::cloud_seconds),
// for their thunder (the game's weather sounds): when each starts, where it is from the middle of the 4 km square the
// eye is in (metres; the sky's flash is lit there), its strokes and its strength (0 to 1). None while the player has
// lightning off or the weather is under a storm. Returns how many were written (at most `max`).
struct LightningStrike {
  double at = 0.0;
  float x = 0.0f, z = 0.0f;
  int strokes = 1;
  float strength = 1.0f;
  bool bolt = false;  // D225: a bolt to the ground (else a flash inside the clouds)
};
uint32_t LightningStrikes(double from, double to, float weather, LightningStrike* out, uint32_t max);
// D440, D441: the measured lightning on (native_x_renderer_parity_lightning): LightningStrikes gives its strikes, and
// a strike's thunder is the measured (ParityThunderOf: its volume, 1.3 near to 0.4 far; its delay 0.15 s a km).
bool ParityLightning();
// D512: the weather's sounds' thunder driver (0 to 1): the measured thunder value at `weather` (as the measured strikes
// take it) over 10; 0 with the player's lightning off; thinned as the snow's share thins the strikes (D457).
float ThunderDriver(float weather);
bool ParityThunderOf(double at, float* volume);
// What is drawn now: the server's (run on to this moment) or the player's own settings.
WorldState CurrentWorldState();
// D221: a new round or level is coming in (the game's round end, its next level's load): for `seconds` from now the
// world is drawn as SetWorldState last set it, at once, not eased over the usual 25 s, so the last round's storm does
// not clear on screen in the next; and what its rain left (the wet lens and what is held, the storm's sway, the clouds'
// frames) is dried at once. Each such jump in that time dries them again.
void SnapWorld(double seconds);
// D640 (the user, 15 Dec 2026: snow on the Reborn Operations servers' maps after the Christmas event's): what the weather
// left on the ground (the rain map's wetness and its lying snow, the grass's white with it) cleared at once: called
// when another server is joined (its load's start) and when the Christmas event goes off. `why` for the log.
void ClearGroundWeather(const char* why);

// Community Night 1 (TekRantGaming, 3 Dec 2026; an event): the sky as a disco to the beat of the song the server streams
// (the game's event_music.cpp): the clouds, the horizon, the distance and ground fog, the storm and the lightning in the
// beat's colours, and a light in the clouds on each beat. amount 0: none (the sky as ever). Set by the game's sound
// thread each 5 ms while the song plays.
struct Disco {
  float amount = 0.0f;                   // 0 to 1: how much of the disco (the song's fade in and out)
  float color[3] = {};                   // the beat's colour, linear and saturated: the low sky, the fog, the light
  float color2[3] = {};                  // a second colour: the sky's top
  float pulse = 0.0f;                    // the beat's light now, 0 to 1 (1 on a bar's first beat, dying in 0.16 s)
  float bass = 0.0f, high = 0.0f;        // the song's bass and highs now, 0 to 1
  uint32_t beat = 0;                     // counts the beats: each one lights another part of the clouds
  float bolt = 0.0f;                     // a bar's lightning bolt now, 0 to 1 (struck on the bar's first beat)
  uint32_t bar = 0;                      // counts the bars: each one's bolt another shape, somewhere else ahead
  // A map's own look for the night (the server's, Community Night 1's Iwo Jima): 0 none, 1 neon80s (the sky, the fog,
  // the clouds, the light on the world and the lamps in neon purples, pinks and cyans), by theme_amount (0 to 1).
  uint32_t theme = 0;
  float theme_amount = 0.0f;
  // Wake Island's show (TekRantGaming, 4 Dec 2026: "a light show using the skybox ... night club lasers lights shoot up
  // into the sky on the horizon ... spinning dancing objects in the skybox ... it should all be white or yellow ... the
  // skybox could look like a disco ball", then "full RGB lighting ... all the light sources on the map should suddenly
  // beat to the music and the ground fog too", then the storm's): searchlights and laser fans round the level, a
  // mirror ball over its middle, its spots on the sky and the world. show: 0 none, 1 the white and yellow light show,
  // 2 the RGB club (the lamps and a club's smoke on the ground to the beat), 3 the storm's (all of 2 in the storm),
  // 4 the Christmas show (D611: 1's lights calmer, warm whites and golds with red and green, moving with the beats).
  uint32_t show = 0;
  float show_amount = 0.0f;  // 0 to 1 (the song's fade)
  float song_time = 0.0f;    // seconds into the song by its frames (the server's clock: the same on every screen)
  uint32_t song_beat = 0;    // the song's own beat number (the encoder's): the lasers' patterns change by its bars
};
void SetDisco(const Disco& disco);
// The Christmas event (D316, docs/CHRISTMAS-EVENT.md): on only while the joined official server's host says so (the
// game's comms, kEvents from events.json on the event server). Off at the start.
void SetChristmas(bool on);
// D418: for the event's sounds (the game's christmas_audio.cpp): the event on now (SetChristmas's word), and the seconds
// since the air raid's bombers were last drawn while it was on (huge: not seen).
bool ChristmasOn();
double ChristmasBombersSeconds();
// Santa's Air Raid (docs/CHRISTMAS-CORAL.md): while set (each frame; a second without one ends it) the Christmas
// event's weather keeps the host's own world (Daybreak's dawn) instead of its dusk preset, and its snow falls by
// `fall` (0 none to 1 a steady snowfall, clouds gathering with it) on a lying cover of `cover` (0 to 0.75).
void SetEventSnow(float fall, float cover);
// D602: 1943 Reborn's Wake Island Frozen (docs/CHRISTMAS-FROZEN.md; the game's bf/src/xmas_frozen.cpp): the lagoon's
// ice, drawn while the frozen level is loaded (christmas_ice.h). `field` is width x height cells of two bytes, `cell`
// metres apart, cell (i, j) at x0 + i * cell, z0 + j * cell: the first byte the signed distance to the ice's edge as
// 128 + 8 x metres (inside positive), the second how near the open sea is (255 at it, 0 from 12 m off). `top` is the
// ice's top (the raised ground's height). Null: no ice (any other level).
void SetFrozenIce(const uint8_t* field, uint32_t width, uint32_t height, float x0, float z0, float cell, float top);
// A drawing in the ground (1943 Reborn's sand drawing on Wake Island; the game's bf/src/sand_drawing.cpp; the renderer's
// ground_decal.h): a mesh laid on the ground, `vertex_count` vertices of five floats (world x, y, z, then the texture's u,
// v), a triangle list, and its texture, `width` x `height` RGBA8 texels: r, g the drawn surface's normal along u and
// along v (0.5 flat; its up is what is left of a unit length), b how much darker the sand is there (255 as it is), a how
// strongly it applies. `right` and `up`: the world's x, z of the texture's u axis and of its up (minus v). It is drawn as
// the light and shade of that surface on whatever the game drew there, fading out from `fade_from` to `fade_to` metres
// away. Copied; null takes it away (any level but the one it is for).
struct GroundDecal {
  const float* vertices = nullptr;
  uint32_t vertex_count = 0;
  const uint8_t* rgba = nullptr;
  uint32_t width = 0, height = 0;
  float right[2] = {1.0f, 0.0f}, up[2] = {0.0f, 1.0f};
  float fade_from = 50.0f, fade_to = 80.0f;
};
void SetGroundDecal(const GroundDecal* decal);
// 1943 Reborn's Christmas boss mode (docs/CHRISTMAS-BOSS.md; the game's bf/src/xmas_boss_client.cpp): what to draw of
// it now, in the world's space (xmas_boss.h). Set every frame while the mode runs; `on` false, or no set for a second,
// draws nothing.
struct BossScene {
  bool on = false;
  float at[3] = {};     // the tree's foot: its trunk at the sea, lower while it rises or sinks
  float yaw = 0.0f;     // radians: its face toward (sin yaw, cos yaw) in x, z
  float lean[2] = {};   // its top's offset in metres (x, z): its sway, a throw, a stagger, its fall
  float squash = 1.0f;  // its height's scale
  float arms[2] = {};   // its left and right arms raised, radians
  float mouth = 0.0f;   // 0 shut to 1 wide (a roar, a laugh)
  float eyes = 1.0f;    // its eyes' glow, 0 to 2
  float roots = 0.0f;   // its roots' glow (a wave's charge), 0 to 1
  float hurt = 0.0f;    // a hit's flash, 0 to 1
  bool rage = false;    // red eyes and star
  // Santa's Air Raid (docs/CHRISTMAS-CORAL.md; bf/src/xmas_coral_client.cpp) draws only things: no tree.
  bool tree = true;
  enum Kind : uint8_t {
    kPresent = 0, kBauble = 1, kSparks = 2, kBlast = 3, kSplash = 4,
    // Santa's Air Raid's: a gift under its balloons (amount: 1 full, 0 a far one's few parts), a cracker along `fwd`
    // (turn its spin), Santa's sleigh and reindeer flying along `fwd` (turn the clock: their gallop), a coal depot on
    // the ground (amount its health, 0 to 1), a beam of light up from `pos` (size its height; colour 0 red, 1 gold;
    // amount its strength), a burst of confetti (turn its age, 0 to 1), a paper crown (turn its spin), a parachute
    // with its load under it (colour 0 Santa, 1 a golden gift; size the canopy's radius), coal flung out (a burst).
    kGift = 5, kCracker = 6, kSleigh = 7, kDepot = 8, kBeam = 9, kConfetti = 10, kCrown = 11, kChute = 12, kCoal = 13,
  };
  struct Thing {
    float pos[3] = {};
    float size = 1.0f;   // metres: a present's side, a bauble's radius, a burst's reach
    float turn = 0.0f;   // radians: its spin; a burst's age, 0 to 1
    uint8_t kind = kPresent;
    uint8_t colour = 0;  // 0 to 3 (a gift's 0 to 4: 4 gold)
    float fwd[3] = {0.0f, 0.0f, 1.0f};  // the way it faces or flies (a cracker, the sleigh), unit
    float amount = 1.0f;
    // A tree's pile (Present Run): the level's ground round its foot, metres against pos, way i (of 8) along
    // (cos 45i deg, sin 45i deg) at 1.1 m (ground[i]) and 2.6 m (ground[8 + i]); all 0 on flat ground.
    float ground[16] = {};
  };
  std::vector<Thing> things;
  struct Wall {  // a wave's front: a wall of sea `width` wide across `dir`, `height` high, rolling along dir
    float at[3] = {}, dir[2] = {0.0f, 1.0f};
    float width = 100.0f, height = 10.0f;
  };
  std::vector<Wall> walls;
  struct Strip {  // a glowing strip (a carrier's warning, a landing mark)
    float from[3] = {}, to[3] = {};
    float width = 0.5f, glow = 1.0f;
    uint8_t colour = 0;  // 0 red, 1 gold, 2 ice
  };
  std::vector<Strip> strips;
  // The three stage fight (D426, 10 Dec 2026). The tree drawn `scale` times its mesh's 92 m; `wet` (0 to 1) the sea
  // streaming off it (a sheen, rivulets, drips and the sheets of water off its tiers); `stage` its look (2 rimed with
  // ice, 3 charged by its storm); `shift` a stage's change now (0 to 1: its hardened shell's glow).
  float scale = 1.0f, wet = 0.0f, shift = 0.0f;
  uint8_t stage = 1;
  // The rise's (or sinking's) wake: seconds since the sea broke over it (-1 none), and how far it has risen (0 to 1).
  float wake = -1.0f, wake_rise = 0.0f;
  // The hurricane over its head: its strength (0 to 1; its cloud grows from its middle), place and radius.
  float storm = 0.0f, storm_at[3] = {}, storm_radius = 100.0f;
  float flash = 0.0f;  // a lightning flash's light now (0 to 1): the storm's cloud and the tree lit by it
  enum Kind2 : uint8_t {
    // The three stage fight's things (after Santa's Air Raid's): an ice shard from the storm (along fwd); a column of
    // spray (size its height, turn its age 0 to 1); a ring of foam and swell spreading on the sea (size its last
    // radius, turn its age); a glow (size, turn its age); the minions (fwd their heading, turn their clock, amount:
    // a gingerbread man's fuse 0 to 1; colour a variety); a strike's mark (turn its warning, 0 to 1).
    kShardIce = 14, kPlume = 15, kRing = 16, kGlow = 17, kBat = 18, kGinger = 19, kAngel = 20, kBoltMark = 21,
  };
  enum Kind3 : uint8_t {
    // Present Run's (the game's docs/CHRISTMAS-PRESENTS.md, bf/src/xmas_presents_client.cpp): a Christmas tree at a
    // flag (pos its foot, size its height; colour its lights, 0 nobody's, 1 the viewer's team's, 2 the other's, +4 a
    // team's home tree; amount a delivery's flash, 0 to 1); the presents piled under it (pos the tree's foot, size how
    // many, to 30); a present on the ground (size its side, turn its spin, colour 0 to 4, 4 the golden one; amount 0
    // lying, up to 1 dropped and glowing); the presents a soldier carries on his back (pos where the soldier stands,
    // fwd the way he faces, size how many, colour 4 a golden one among them; put on the soldier drawn nearest).
    kFirTree = 22, kPile = 23, kParcel = 24, kCarried = 25,
  };
  struct Bolt {  // a lightning strike from the storm's cloud to `to` (age 0 to 1 over its flicker)
    float from[3] = {}, to[3] = {};
    float age = 0.0f;
    uint32_t seed = 0;
  };
  std::vector<Bolt> bolts;
};
void SetBoss(const BossScene& scene);
// D610: a Christmas boss round is on (any of its phases, the match before the tree rises too), said every frame by
// bf/src/xmas_boss_client.cpp: the event's weather is then the boss round's own sunny day with light snow
// (christmas.cpp). Off after 1 s unsaid.
void SetBossRound(bool on);
// D613: a Present Run round is on (xmas_presents_client.cpp, every frame): its own sunny look, a late afternoon's low
// sun with a little more cloud and snow than the boss round's. Off after 1 s unsaid.
void SetPresentRound(bool on);
// A shake of the view (the tree's roar, a wave's hit, a bauble bomb close by): `strength` 0 to 1 for `seconds`.
void BossQuake(float strength, float seconds);
// The look set now (SetDisco), for the renderer's own light and lamps.
Disco DiscoNow();

// D163: lamps that move with a model (a jeep's headlights): a draw of the main view with this many indices (one of the
// model's levels of detail) is that model; its lamps are in its own space (x right, y up, z forward), placed each frame
// by its world matrix, three rigid rows (the position in their fourth floats) in its vertex shader's float constants
// from `matrix_register` (Battlefield 1943: the camera in c16, then a matrix per part of the model from c17 in the
// parts' order). Copied (count 0: none). Lit only at night.
struct NightModelLamps {
  uint32_t index_count = 0;
  uint32_t matrix_register = 17;
  NightLamp lamps[4];
  uint32_t lamp_count = 0;
  // D482: the model's controls (a steering wheel, a stick, a dashboard and gauges, a cockpit's inside), kept clear of
  // the rain's beads and runs: its parts so (bit n: the vertices on bone n, the vertex's part byte), and a box in the
  // frame of the part `box_part` (its own vertices' places: min x, y, z, max x, y, z; ~0: none).
  uint64_t clear_parts = 0;
  uint32_t box_part = ~0u;
  float clear_box[6] = {};
};
void NightModels(const NightModelLamps* models, uint32_t count);
// D222: the rooms of the level's buildings (TekRantGaming, 23 Nov 2026: at night "the insides of buildings are far too
// dark"). The game lights a room by the sky's light alone (its baked occlusion takes most of it), and at night that
// is nearly nothing. What lies inside a room is drawn `lift` times as bright at full night, before the game's bloom
// and exposure, so the room keeps its own colours and shading. A room is a box in its own space: the world to it by
// three rows (x, y, z; the fourth float of each the offset), its middle at 0, its half size `half`: the inside faces
// of its walls, floor and ceiling. Copied (count 0: none).
struct NightRoom {
  float to_local[3][4] = {};
  float half[3] = {};
  float lift = 3.0f;
  float centre[3] = {};  // its middle in the world (to choose the nearest)
  // A pitched roof's underside: the top falls this much a metre from the middle along the room's x and z (0: flat).
  float slope[2] = {};
  // A part the game draws only while the building stands (its roof), by its draws' index counts (two levels of
  // detail; 0 none): the room is lit unless that part has been missing from the building's place `building` (its
  // placed position) for a few seconds while that place was in view, so a destroyed house's rubble is not lit. All 0:
  // always.
  uint32_t intact[2] = {};
  float building[3] = {};
};
void NightRooms(const NightRoom* rooms, uint32_t count);
// D178: the models' lamps are lit only on a model someone is in: the player's own while the game says the player sits
// in a vehicle (the model nearest the camera), any other while it drives.
void NightVehicleSeated(bool seated);
// D208: the level's play area (its capture points' middle, world metres): where the hurricane comes to; D213: its
// reach (metres from the middle), the hurricane's size.
void SetMapArea(float x, float z, float reach);
// D208: where the players are gathered (x, z pairs, at most 8): a share of the storm's strikes fall near them.
void SetPlayerGroups(const float* xz, uint32_t count);
// D231: what pushes the ground fog about (ground_fog.h). The game tells what moves near the camera after each of its
// ticks (soldiers, vehicles, planes passing low: world metres and metres a second; at most 32 are kept, a list not
// renewed for half a second is dropped), and a blast or a shot when one happens (`strength`: the air's speed there,
// m/s). From any thread.
struct FogMover {
  float position[3] = {};
  float velocity[3] = {};
  float radius = 1.0f;  // metres (a box: the margin round it)
  // D267, third step: a box (a vehicle): its footprint's axis (x, z, unit) and its half sizes along it and across
  // (metres; 0: a circle of `radius`), `position` its middle.
  float axis[2] = {1.0f, 0.0f};
  float half[2] = {};
};
void SetFogMovers(const FogMover* movers, uint32_t count);
void FogBlast(const float position[3], float radius, float strength);
void FogShot(const float from[3], const float to[3], float strength);

// D1211 (Battlefield 1943 Reborn's Accessibility > Colour vision, 17 Dec 2026): a 3x3 colour matrix (rows, linear light)
// for the presented picture, the game's HUD included, our ImGui menus not: the colour-blind mode's correction at the
// player's strength. Null or the identity: off (no pass at all). Any thread.
void SetColourFilter(const float matrix[9]);
// D1201: the Reduce flashing lights level as the renderer has it now (0 off, 1 reduced, 2 minimal), for the game's own
// effects (cvar native_x_renderer_reduce_flashes).
int FlashLevel();
// D322: rings painted on the ground (Capture the Flag's return zones), drawn under what stands on them (ground_rings.h).
// The game hands in the rings now each frame, at most kMaxGroundRings (a list not renewed for half a second is
// dropped). From any thread.
constexpr uint32_t kMaxGroundRings = 4;
struct GroundRing {
  float centre[3] = {};  // world metres; the ring lies on the terrain there, or flat at this height off it
  float radius = 1.0f;   // metres to the stroke's middle
  float width = 0.22f;   // metres across the stroke
  float turn = 0.0f;     // radians the dashes are turned by (about +y, from +x toward +z)
  float colour[4] = {1.0f, 1.0f, 1.0f, 0.65f};  // the paint's, 0 to 1, alpha its strength
};
void SetGroundRings(const GroundRing* rings, uint32_t count);
// The renderer drew the ground rings in the last quarter second (false: the game should draw them itself, e.g. over
// the picture: the moment they are drawn at exists only with the AO or the GI on).
bool GroundRingsDrawn();
// D193: the player is on foot, not in a vehicle: a strong storm shakes the view only then (and only in the open).
void SetEyeOnFoot(bool on_foot);
// D269: how strongly a plane in cloud is buffeted now (0 to 1; the pad hook nudges the stick by it).
float CloudBuffet();
// The view is the player's own, alive in the world (on foot or in a seat), not the camera of a death, the deploy
// screen or a menu: only then can the sea splash on it (true until told otherwise).
void SetEyeInWorld(bool in_world);

// The game starts drawing a view: a camera's image (its 3D scene, a reflection, a shadow map, a 2D layer).
// `scene_view_projection`: for a view of the 3D world, its view-projection matrix (16 floats, rows, as the
// game gives them to its shaders, for a row vector); null for any other view. With DLAA
// (native_x_renderer_antialiasing = dlaa, D47), the 3D view drawn into targets of the game's output size (the
// main one: reflections and shadow maps are smaller) is jittered from frame to frame.
void BeginView(const float* scene_view_projection);

// A frame's camera and how to move models the game placed from another camera onto it (D154: Battlefield 1943 places
// a tank's vision slit at each 30 Hz tick from that tick's camera, and draws it so on the frames between, where the
// view is blended on every frame). `position`: the frame's camera position as its view gets it (x, y, z); `move`: 16
// floats, column form (rows: world = move x world), taking a model placed from the tick's camera to the frame's;
// `placed`: the position of the camera the models were placed from (x, y, z). A draw in a near projection (near plane
// under half a metre) with a world matrix in three consecutive registers that puts the eye at a recorded position, and
// whose object holds that record's placed camera within half a metre, is drawn moved. (Until D156 the object had to
// hold the frame's eye within half a metre: the air raid's bomb sight, up to a tick of a bomber's flight from the
// frame's eye, was left out on the frames a whole tick behind.)
void SetAttachedCameraMove(const float* position, const float* move, const float* placed);
// D605: the local soldier's camera's eye in the world's space, from the game's thread each time the game places it; the
// Christmas pieces take the camera whose eye is there when the picture has no terrain (a quarter second without one:
// none known).
void SetMainCameraEye(const float* eye);
// The first person weapon's picture moved in the view (Battlefield 1943's SMG iron sights, 0.4.2): `move` is a rigid
// 4x4 in the view's own space (column form, rows m[r * 4 + c]: x right, y up, z forward, metres), applied to every
// draw whose projection has the first person weapon's own vertical field of view (`fov_degrees`, as the game gives it
// to its weapon view this frame: the world's camera has another); null: none. From the game's thread, each frame it
// applies.
void SetWeaponLayerMove(const float* move, float fov_degrees);
// D551: the flag the local player holds in first person drawn in the first person weapon's pass, so the hands and it
// hide each other as one model (the user, 14 Dec 2026: "The pole and flag asset needs to be in the actual hand and
// weapon projection space"). The game draws the world, clears the depth and then draws the weapon and the hands, so a
// world draw is always behind them. `pole` and `flag`: each model's world matrix as the game sets it (4 x 4, rows: its
// three axes then its place, metres); null: not held. The world's draws in the nearest depth range with that matrix
// among their vertex constants (three registers, its columns: the place in the fourth) are kept and drawn again before
// the weapon's first draw. From the game's thread, each frame it applies (a quarter second without ends it).
void SetHeldFlagMatrices(const float* pole, const float* flag);
// The game's crosshair not drawn for the next quarter second (Battlefield 1943: aiming down an SMG's own sights, as
// its rifles and pistols hide it): HUD draws (no depth test) from the crosshair sheet (256 x 256, 8_8_8_8) are left
// out. From the game's thread, each frame it applies.
void HideCrosshair();
// How far the player's aim down the sights is in, 0 to 1 (the game's own zoom blend), for the renderer's depth of field
// (dof.h, native_x_renderer_ads_dof). From the game's thread, each frame a first person weapon is held.
void SetAdsBlend(float blend);
// The skin the player's own held weapon wears (weapon_skin.h): 0 none, 1 electric. Only this game's first person
// weapon is drawn with it; nothing is sent. Held for a quarter second: from the game's thread, each frame it applies.
void SetWeaponSkin(int skin);
// Where the skinned weapon's magazine is, for the skin's lightning strike down it: 0 under the gun (the Thompson), 1
// out to its left (the Type 100).
void SetWeaponSkinMagazine(int where);
// The name of the first person weapon the player holds now (the game's own, in lower case; when it changes). Only a
// developer's build with the weapon export uses it (weapon_export.h); nothing otherwise.
void NoteHeldWeapon(const char* name);
// The player fired a shot of their own: a reactive skin answers it (the electric skin's storm is stirred up for a
// few seconds: more lightning, sooner).
void WeaponSkinShot();
// The motion blur leaves out the objects' own motion (native_x_renderer_motion_blur_objects) for the next quarter second
// (Battlefield 1943: while the player's free look turns a vehicle's outside view round it, the vehicle is not blurred).
// The upscalers' motion vectors keep it. From the game's thread, each frame it applies.
void SetObjectMotionBlurPaused();

// The view's 3D drawing is done and its post-processing starts. For the main 3D view, DLAA runs here on its
// color and depth, and the game's post-processing then reads the antialiased image.
void EndViewGeometry();

// ---- Diagnostics (a game's players' logs: Battlefield 1943 Reborn's Settings > Diagnostics, its black box)

// One presented frame as the renderer saw it: the time since the last present and where it went, and what the frame
// made or loaded. Given to the FrameDiagnosticsFn after each present, on the renderer's thread.
// The renderer's thread's time, every part of it named (FrameDiagnostics::slice_ms): the commands it ran by kind, and
// the frame end's steps (a part of "frame end"). With idle_ms (waiting for the game's next commands) they make the
// whole time between two frames; what no slice covers is "not covered" (none, unless something is not timed yet).
enum FrameSlice : int {
  kSliceDraws, kSliceClears, kSliceResolves, kSliceTiling, kSliceQueries, kSlicePresents, kSliceFrameEnd, kSliceBeginView,
  kSliceEndViewGeometry, kSliceAspectBox, kSliceTopCount,  // the commands (they cover the thread's busy time)
  // The frame end's steps (inside kSliceFrameEnd).
  kSliceFrameEndDeviceCheck = kSliceTopCount, kSliceFrameEndSdk, kSliceFrameEndFreeTargets, kSliceFrameEndQueries,
  kSliceFrameEndStats, kSliceFrameEndLogs, kSliceFrameEndDrawPath, kSliceCount
};
const char* FrameSliceName(int slice);

struct FrameDiagnostics {
  uint64_t frame = 0;
  float interval_ms = 0;     // since the last present
  float gpu_wait_ms = 0;     // waiting for the GPU (the frames in flight)
  float renderer_ms = 0;     // the renderer's own work on its thread
  float swap_ms = 0, submit_ms = 0;
  uint32_t draws = 0, drawn = 0;
  uint32_t skipped_translating = 0, skipped_compiling = 0, failed_draws = 0;
  uint32_t waited_draws = 0;  // draws that waited for their shaders or pipeline
  float waited_ms = 0;
  uint32_t pipelines = 0;     // pipelines created (the call on this thread; compiling goes on on workers)
  float pipelines_ms = 0;
  uint32_t analyses = 0, translations = 0;
  float analyses_ms = 0, translations_ms = 0;
  uint32_t texture_loads = 0;
  uint32_t texture_load_kb = 0;
  float texture_load_ms = 0;     // the loads' time on the renderer's thread
  uint32_t largest_load_kb = 0;  // this frame's largest texture load and its size
  uint16_t largest_load_width = 0, largest_load_height = 0;
  uint32_t hd_made = 0;          // HD or upscaled copies made (a pack's picture, the upscalers', the patcher's)
  float hd_ms = 0;
  uint32_t uploaded_kb = 0;      // guest memory uploaded for draws
  // The game's thread and the renderer's: the game's waits for room in the renderer's queue (the renderer behind), the
  // command processor's waits at its signals for the queue to empty, and how many frames the game has ended that the
  // renderer has not shown yet.
  float game_waited_ms = 0, gate_waited_ms = 0;
  uint16_t frames_behind = 0;
  // The renderer's thread by phase (its own work: draws, clears, resolves, effects, present with the swap chain's
  // acquire and present), and the CPU time the thread actually ran in the frame (less than its work: it waited, or the
  // OS gave its core to someone else).
  float draws_ms = 0, resolves_ms = 0, effects_ms = 0, present_ms = 0;
  float thread_cpu_ms = -1;
  // The thread's whole time since the last frame: each slice (FrameSlice), waiting for commands, and the wall time.
  float slice_ms[kSliceCount] = {};
  float idle_ms = 0, wall_ms = 0;
};
using FrameDiagnosticsFn = void (*)(const FrameDiagnostics& frame);
// Null: none (the default). From any thread.
void SetFrameDiagnostics(FrameDiagnosticsFn fn);

// The renderer's totals since the start, for a game's per-scene summaries (the difference of two calls). Any thread.
struct DiagnosticsTotals {
  uint64_t frames = 0;
  // Pipelines: made, and of those ready within kQuickPipelineMs of their creation (most likely from the driver's
  // cache or the stored ones), the slower ones (compiled: a new one on this PC), the ones that failed.
  uint64_t pipelines = 0, pipelines_quick = 0, pipelines_slow = 0, pipelines_failed = 0;
  double pipelines_slow_ms = 0, pipeline_slowest_ms = 0;
  uint64_t shader_failures = 0;  // a guest shader that could not be analysed or translated
  uint64_t texture_loads = 0, texture_load_bytes = 0;
  double texture_load_ms = 0;
  uint64_t hd_made = 0, hd_remade = 0;  // HD copies made; remade after RepatchTextures
  uint64_t swap_chain_resizes = 0, swap_chain_rebuilds = 0;
  // HD copies made again whose picture is the same as one made before this run (a cache would have kept it), and
  // the time they took.
  uint64_t hd_same_again = 0;
  double hd_same_again_ms = 0;
  // HD copies put back from the patched pictures' cache instead of made again, and the time that took.
  uint64_t hd_reused = 0;
  double hd_reused_ms = 0;
  // The pipeline storage (kept between runs): shaders, translations and pipelines added to it this run, the bytes
  // written, and whether a write failed.
  uint64_t stored_shaders = 0, stored_translations = 0, stored_pipelines = 0, stored_bytes = 0;
  bool storage_failed = false;
  // Rendering plan stage 1b item 2: draws skipped by cause and waits over the run; the same since the stored
  // pipelines were made ("in play"), with the pipelines created since then.
  uint64_t skipped_translating = 0, skipped_compiling = 0, skipped_failed = 0, waited = 0;
  double waited_ms = 0;
  uint64_t play_skipped_translating = 0, play_skipped_compiling = 0, play_skipped_failed = 0, play_pipelines = 0;
  uint64_t play_waited = 0;
  double play_waited_ms = 0;
  uint64_t bad_constant_draws = 0;  // stage 1b item 6: skinned draws with bone constants not numbers or infinite
};
inline constexpr double kQuickPipelineMs = 20.0;
DiagnosticsTotals GetDiagnosticsTotals();

// The video memory (the GPU's device-local heaps) as the driver reports it (VK_EXT_memory_budget where the GPU has
// it: how much is used, by this process, and how much it may use before the driver starts moving memory out); false
// when the renderer does not draw or the driver says nothing. Any thread (a query, never a wait).
struct VideoMemory {
  uint64_t used = 0, budget = 0;  // bytes, this process's use and its budget (0: not known)
  uint64_t heap_size = 0;         // the device-local heaps' size
};
bool QueryVideoMemory(VideoMemory* out);

// D1701: what a frame costs the two that can hold the game's frames back, as the medians of the last 9 frames: the
// GPU's time a frame (the frame timer's duration query, a few frames late) and the renderer's own work a frame on its
// thread (FrameDiagnostics::renderer_ms). Both are busy times, never the waits between frames, so a frame pacer that
// holds frames to them does not measure its own holds. False when either has no frame in the last half second (no
// GPU duration queries, a minimised or loading game). Any thread.
bool RecentFrameCosts(float* gpu_ms, float* renderer_ms);
// D1702: the frames the game has ended (its D3D Present has returned, on its own thread) that the renderer has not
// presented yet: how far the game is ahead of the renderer. Inside the game's VdSwap (its Present still running) the
// frame being handed over is not counted yet. to_the_gpu: the frames whose present has not returned instead (a present
// returns once the GPU is at most two frames behind it), so the GPU's backlog counts too. Any thread (two counters,
// read apart: off by one now and then; a frame ended without a present makes the second drift: the caller allows for
// it).
uint32_t FramesAheadOfRenderer(bool to_the_gpu = false);

// The GPU time of the renderer's own passes (sky, fog, GTAO, SSGI, upscaler, ...) in one frame, as the duration
// queries measured it (native_x_renderer_gpu_sections; read a few frames later, so a recent frame may have none yet):
// up to `max` (name, ms) pairs, the largest first. The frame is FrameDiagnostics::frame's. Any thread.
struct GpuSection {
  const char* name;
  float ms;
};
uint32_t GpuSectionsOfFrame(uint64_t frame, GpuSection* out, uint32_t max);
// Each section's GPU time summed since the start, and the frames it was timed in (with native_x_renderer_gpu_sections
// _every above 1, one frame in N): a benchmark's scope takes the difference of two reads, ms / frames a timed frame.
// Up to `max`, in the renderer's own order. Any thread.
struct GpuSectionTotal {
  const char* name;
  double ms;
  uint64_t frames;
};
uint32_t GpuSectionTotals(GpuSectionTotal* out, uint32_t max);
// The calling thread's CPU time so far, in ms (-1 not known): for a game's per-frame "ran X ms of the frame" (a clock
// read; on Windows it moves in scheduler ticks).
double ThreadCpuMs();

// The diagnostics' own lines in the log (the game's Settings > Diagnostics > Rendering; native_x_renderer_diagnostics):
// each pipeline that took over 50 ms to compile with its shaders' hashes (at most 30 a minute), the HD textures remade
// after RepatchTextures as one line per call with its reason, swap chain resizes.
// RepatchTextures with what changed, for that line ("the prompts' style"). The string lives for the whole run.
void RepatchTextures(const char* why);

}  // namespace native_x_renderer
