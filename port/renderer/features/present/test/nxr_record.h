// What the test of our present (task T-0210) asks of NativeXRenderer's own code (nxr_present.cc, built by run.py from
// local/reborn into the build folder, never committed), and the record of what that code draws. The test runs the
// record on the GPU with NativeXRenderer's shaders (test_present.cpp) and compares it with ours.
#pragma once
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include <vulkan/vulkan_core.h>

struct ImDrawData;

namespace nxr_ref {

// The formats of DiligentCore's textures the present makes.
enum class Format : uint8_t { kRgba16f, kR32ui, kRgba8, kRgba32f, kOther };

struct Texture {
  uint32_t width = 0, height = 0;
  Format format = Format::kOther;
  std::vector<uint8_t> init;  // its first texels, when made with data
  bool external = false;      // the test's (the front buffer, the window): no image made for it by the record
};

enum class OpKind : uint8_t { kCreate, kUpdate, kClear, kBlit, kDraw, kDispatch, kOverlay };
enum class BlitKind : uint8_t { kColor, kColorScaled, kColorGamma };
enum class DrawPass : uint8_t { kEasu, kRcas, kCas };

struct Rect {
  int32_t x = 0, y = 0;
  uint32_t width = 0, height = 0;
};

struct Op {
  OpKind kind = OpKind::kCreate;
  int texture = -1;              // kCreate, kUpdate: the texture; the others: the target
  std::vector<uint8_t> data;     // kUpdate: the texels; kDraw, kDispatch, kOverlay: the constants
  float color[4] = {};           // kClear
  BlitKind blit = BlitKind::kColor;
  DrawPass pass = DrawPass::kEasu;
  int source = -1, ramp = -1;    // the textures read
  Rect from, to;                 // kBlit: the rectangles
  uint32_t swizzle = 0;          // kBlit
  bool gamma_pwl = false;        // kBlit
  float scale = 1.0f;            // kBlit: options.scale
  Rect viewport;                 // kDraw, kOverlay
  int32_t scissor[4] = {};       // left, top, right, bottom
  bool scaler = false;           // kDispatch: NVScaler, else NVSharpen
  uint32_t groups[2] = {};       // kDispatch
  int vertices = -1, indices = -1;  // kOverlay: the snapshots of its buffers
  uint32_t first_index = 0, index_count = 0;
  int32_t base_vertex = 0;
};

struct Recording {
  std::vector<Texture> textures;
  std::vector<Op> ops;
  std::vector<std::vector<uint8_t>> buffers;  // the overlay's vertex and index buffers as drawn
};

// A fresh record. Textures made before (the overlay's) are kept.
void reset();
const Recording& recording();
// A texture of the test's: the front buffer, the window's image.
int external_texture(uint32_t width, uint32_t height, Format format);

// ---- The chain ----
// A new Scaling with NativeXRenderer's sharpness switch for this filter (0 bilinear, 1 fsr, 2 nis) and sharpness. The
// NIS block sizes are NVIDIA's (the test's GPU's, checked by the test).
void init_scaling(int filter, float sharpness);
// The values the switch left: rcas stops, nis sharpness, cas sharpness, active.
void scaling_values(float& rcas, float& nis, float& cas, bool& active);
// A new DisplayGamma: `reported` false is a graphics system that cannot report the ramp.
void init_gamma(bool reported);
void set_ramp(const uint32_t (&table)[256], const uint32_t (&pwl)[128][3], uint64_t version);
// ComposePicture of `front` (-1: none) into `target`, the window's size `width` x `height`.
void compose(int front, uint32_t front_width, uint32_t front_height, uint32_t guest_format, uint32_t swizzle,
             int target, uint32_t width, uint32_t height);
void present_area(int32_t (&out)[4]);
// Scaling::Steps.
std::vector<std::pair<uint32_t, uint32_t>> steps(uint32_t in_w, uint32_t in_h, uint32_t out_w, uint32_t out_h);

// ---- The overlay ----
// A new Overlay (0.4.8.7's) with its pipeline, as after Initialize.
void init_overlay();
// Overlay::Present over `target` (`width` x `height`), the UI system's DrawOverlays handing it `frame` (null: no
// dialog open).
void overlay_present(int target, uint32_t width, uint32_t height, ImDrawData* frame);
// Overlay::ReleaseTextures.
void overlay_release();

// ---- The pages before the game (0.4.8.7's pregame.cpp) ----
// A PreGame as StartPreGamePresenter leaves it: its device's back buffer is `target` (`width` x `height`).
void pregame_start(int target, uint32_t width, uint32_t height);
// PresentPreGameFrame, the window minimized or not, the UI system handing the overlay `frame`.
void pregame_frame(bool minimized, ImDrawData* frame);
// StopPreGamePresenter. Returns the frames it presented.
uint64_t pregame_stop();

// ---- The rules ----
struct ScaleIn {
  uint32_t guest_width, guest_height;
  bool widens_cameras;
  uint32_t output_width, output_height, max_texture_2d;
  bool fill_screen;
  double aspect, resolution_scale, upscale_ratio;
};
struct ScaleOut {
  float x, y;
  double aspect_factor;
};
ScaleOut choose_scale(const ScaleIn& in);
std::vector<VkPresentModeKHR> present_modes_for(const std::string& mode, bool vsync_mailbox);
std::string wanted_present_mode(int vsync, bool force_vsync, const std::string& cvar);
// NVIDIA's NVScalerUpdateConfig and NVSharpenUpdateConfig as NativeXRenderer calls them, into 112 bytes.
bool nis_scaler(uint8_t (&config)[112], float sharpness, uint32_t in_w, uint32_t in_h, uint32_t tex_w, uint32_t tex_h,
                uint32_t out_w, uint32_t out_h);
bool nis_sharpen(uint8_t (&config)[112], float sharpness, uint32_t in_w, uint32_t in_h, uint32_t tex_w,
                 uint32_t tex_h);
// NIS_Config.h's tables and NISOptimizer's sizes.
const float* nis_coef_scale();
const float* nis_coef_usm();
void nis_optimizer(int arch, bool scaler, uint32_t& width, uint32_t& height, uint32_t& threads);

}  // namespace nxr_ref
