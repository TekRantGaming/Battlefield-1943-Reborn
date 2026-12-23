// NativeXRenderer - see draw.h.

#include "draw.h"

#include <atomic>
#include <set>
#include <native_x_renderer/native_x_renderer.h>

#include "blit.h"
#include "christmas.h"
#include "christmas_look.h"

#include "device.h"
#include "diag.h"
#include "glsl.h"
#include "guest_memory.h"
#include "guest_textures.h"
#include "pipelines.h"
#include "primitives.h"
#include "shaders.h"
#include "state.h"
#include "storage.h"
#include "targets.h"
#include "textures.h"
#include "weapon_export.h"
#include "wet_bake.h"
#include "weapon_skin.h"
#include "screen_comfort.h"  // FlashLevel (D1201)

#include <rex/bit.h>
#include <rex/system/interfaces/graphics.h>
#include <rex/types.h>
#include <rex/cvar.h>
#include <rex/graphics/register_file.h>
#include <rex/graphics/registers.h>
#include <rex/graphics/util/draw.h>
#include <rex/graphics/pipeline/texture/util.h>  // D252: GetTiledOffset2D
#include <rex/logging.h>
#include <rex/system/kernel_state.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <bit>
#include <cmath>
#include <chrono>
#include <cstdio>
#include <unordered_map>
#include <cstring>
#include <fstream>
#include <mutex>
#include <numeric>
#include <set>
#include <unordered_map>
#include <utility>
#include <iterator>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>

#include <xxhash.h>
#if defined(_MSC_VER)
#include <intrin.h>  // (__rdtsc: NXR_DRAW_PROFILE; SSE2: HasBadNumber)
#elif defined(__x86_64__)
#include <x86intrin.h>
#endif

REXCVAR_DEFINE_DOUBLE(native_x_renderer_effects_sky_light, 1.8, "NativeXRenderer",
                      "D672: with the renderer's own sky, how much brighter the effects' smoke and dust are by day (the "
                      "trails of rockets, shells, grenades and bullets, which were no brighter than that sky and were "
                      "lost against it); 1: as the game has them").range(1.0, 4.0);
REXCVAR_DEFINE_INT32(native_x_renderer_draw_log, 0, "NativeXRenderer",
                     "Bring-up: log the first N draws NativeXRenderer processes (primitive, indices, shaders)");
REXCVAR_DECLARE(int32_t, anisotropic_override);  // the SDK's: forced anisotropic filtering (textures.cpp)
REXCVAR_DECLARE(bool, native_x_renderer_soft_shadows_alpha_tested);  // shadows.cpp (D258)
REXCVAR_DECLARE(int32_t, native_x_renderer_msaa);
REXCVAR_DECLARE(double, native_x_renderer_upscaler_mip_bias);  // renderer.cpp (D836)
REXCVAR_DECLARE(bool, native_x_renderer_wet_item_sizes);  // renderer.cpp (D474)  // renderer.cpp's MsaaSetting (D265's load filter)
REXCVAR_DEFINE_STRING(native_x_renderer_alpha_to_coverage, "blend", "NativeXRenderer",
                      "Alpha to coverage on targets without MSAA (D69, D114): auto (blend on surfaces the game draws "
                      "with MSAA, dither on those it draws at 1x), blend (the color blended by its alpha, depth written "
                      "where the alpha is at least 0.5: close to the game's MSAA) or dither (the shader's 2x2 pattern, "
                      "as on the console without MSAA). Default blend since hotfix 0.4.8.1 (Transparent edges: Smooth)");

// D483: the flags' cloth (the user, 13 Dec 2026: "I noticed the flags have a transparency to them. Can we make that
// solid/opaque?"). The game draws a capture point's flag with a particle-style pair (a quad list, VS 74C2EE64938F7712,
// PS E20CB2628975A77D): premultiplied alpha, no depth written, its alpha a dissolve of a mask times a fade against
// the scene's depth, so the cloth's back shows through its front and the world through both.
REXCVAR_DEFINE_STRING(native_x_renderer_flag_cloth, "game", "NativeXRenderer",
                      "The flags' cloth (D483): game (as the game draws it, see-through), depth (depth written where "
                      "its alpha is at least 0.5, so its front hides its back) or solid (as depth, and not blended)");
REXCVAR_DEFINE_BOOL(native_x_renderer_keep_pipeline_cache, false, "NativeXRenderer",
                    "Keep DiligentCore's pipeline cache for the whole run (D173). Off: it is let go once the stored "
                    "pipelines are compiled and the cache is saved (the driver's binaries of every stored pipeline, "
                    "tens of MB of system memory); the pipelines new in play are then compiled without it");
REXCVAR_DEFINE_BOOL(native_x_renderer_sea_game_light, true, "NativeXRenderer",
                    "D245: the sea lit as the game lights it (its sun's direction, its sky's, ground's and sun's colours, "
                    "its own painted sky reflected), only as bright as the hour");
REXCVAR_DEFINE_BOOL(native_x_renderer_ground_relief, true, "NativeXRenderer",
                    "D241: the ground's relief (tyre ruts, footprints, ripples) lit by a lower sun while the day and "
                    "night's stands higher than the game's own, as bright on flat ground");
REXCVAR_DEFINE_BOOL(native_x_renderer_ground_relief_game_sun, true, "NativeXRenderer",
                    "D241: the ground's relief lit from the game's own sun (its direction too) while the day and night's "
                    "stands higher, blended in over 15 degrees above the game's height; the brightness stays the hour's");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_ground_relief_game_sun_weight, 1.0, "NativeXRenderer",
                      "D244: with the game's sun, how far toward its direction the ground patches and tyre tracks are lit "
                      "(0 the hour's, 1 the game's)");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_ground_relief_terrain_weight, 1.0, "NativeXRenderer",
                      "D244: with the game's sun, how far toward its direction the terrain itself (its hills too) is lit");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_ground_relief_strength, 0.5, "NativeXRenderer",
                      "D241: how far down toward the game's own sun the ground's relief is lit (0 the sky's sun, 1 the "
                      "game's: the ruts as the game shows them, but the slopes turned from the sun much darker)");
REXCVAR_DEFINE_BOOL(native_x_renderer_sun_source, true, "NativeXRenderer",
                    "D239: the sky's sun given to the game's own shadow setup (its cascades and what casts shadows follow "
                    "it) instead of turning its shadows afterwards");
REXCVAR_DEFINE_BOOL(native_x_renderer_tick_interpolation, false, "NativeXRenderer",
                    "Objects that move in the game's 30 Hz tick drawn between their last two ticks' positions, by the "
                    "time since the last one (D138): in a vehicle, where the camera moves only in the tick, the vehicle "
                    "and the world move smoothly above 30 FPS, one tick behind. Off: a draw that cannot be matched is drawn "
                    "with the tick's camera while its neighbours are blended, and gaps show (run vcam5)");

namespace native_x_renderer {

// D551: the depth clears of the guest's (renderer.cpp), counted for the held flag's diagnosis.
std::atomic<uint64_t> g_depth_clears{0};
std::atomic<bool> g_held_trace{false};  // NXR_HELD_TRACE: this frame's draws and clears in order
void NoteDepthClear() {
  g_depth_clears.fetch_add(1, std::memory_order_relaxed);
  if (g_held_trace.load(std::memory_order_relaxed)) REXLOG_INFO("[native_x_renderer] held trace: DEPTH CLEAR");
}
bool WeaponLayerMoveNow(double out[16]);  // (below, with RecordWeaponLayerMove)
float AdsBlendNow();                      // dof.cpp: how far the zoom is in (0 to 1)
void NoteFirstPersonWeaponDrawn();        // sky.cpp: the sea splashes only on a view that holds a weapon

// A developer's: the next draws logged (renderer.cpp names the moment).
std::atomic<int> g_dump_next_draws{0};
void DumpNextDraws(int count) { g_dump_next_draws.store(count, std::memory_order_relaxed); }

using namespace Diligent;
namespace rg = rex::graphics;
namespace xenos = rex::graphics::xenos;
namespace reg = rex::graphics::reg;
namespace draw_util = rex::graphics::draw_util;
using Translator = rg::SpirvShaderTranslator;

REXCVAR_DEFINE_DOUBLE(native_partition_overlap, 0.005, "NativeXRenderer",
                      "D263: how far a depth partition's draws reach past its inner bounds, a share of the bound's "
                      "distance (0.005: 4 cm at 7.5 m), so neighbouring partitions overlap and leave no seam (0: off)");

// D263: Battlefield 1943 draws the world in depth partitions (0.1 to 7.5 m, 7.5 to 21.4 m, beyond), each with its own
// projection, viewport depth range and clipping, the stored depth 0.1 / distance in all. Clipped twice with different
// matrices, ground that crosses a bound left a line of pixels drawn by neither (the sky through it, a wavy contour at
// a fixed view depth over the ground; less visible at the console's 720p). A depth-writing draw's range is widened past
// each bound inside 0..1 and its clip space z scaled to match, so a pixel's depth is as before and the partitions
// overlap by a sliver. z: the range's ends, then the NDC z scale and offset; changed in place.
void PartitionOverlap(float z[4], bool depth_write) {
  const float k = float(REXCVAR_GET(native_partition_overlap));
  const float d = z[1] - z[0];
  if (!depth_write || k <= 0.0f || std::abs(d) < 1e-9f) return;
  const auto inner = [](float v) { return v > 0.0f && v < 1.0f; };
  const float ea = inner(z[0]) ? k * z[0] / std::abs(d) : 0.0f, eb = inner(z[1]) ? k * z[1] / std::abs(d) : 0.0f;
  if (ea == 0.0f && eb == 0.0f) return;
  static std::set<std::pair<int, int>> said;  // each partition once
  if (said.size() < 8 && said.insert({int(z[0] * 1e5f), int(z[1] * 1e5f)}).second) {
    REXLOG_INFO("[native_x_renderer] D263: ground partition {:.5f}..{:.5f} widened to {:.5f}..{:.5f} (to {:.3f} m..{:.3f} m)",
                z[0], z[1], z[0] - ea * d, z[1] + eb * d, 0.1f / std::max(z[0] - ea * d, 1e-7f),
                0.1f / std::max(z[1] + eb * d, 1e-7f));
  }
  z[0] = std::clamp(z[0] - ea * d, 0.0f, 1.0f), z[1] = std::clamp(z[1] + eb * d, 0.0f, 1.0f);
  z[2] /= 1.0f + ea + eb, z[3] = (z[3] + ea) / (1.0f + ea + eb);
}

const rg::SpirvShader::TranslatedTextureBinding* TerrainHeightBinding(const rg::RegisterFile& regs,
                                                      const rg::SpirvShader& vertex_shader);  // below

namespace {
uint8_t GroundKind(uint64_t hash);  // below (D241)

// 0.4.8.6's bad-position clip (Modification::vertex::nan_clip, D256): 0 off (NXR_NAN_CLIP=0, a diagnosis aid), 1 on,
// 2 off in every other period of NXR_AB_PERIOD frames (NXR_AB_NAN_CLIP=1).
int NanClipMode() {
  static const int mode = [] {
    if (const char* v = std::getenv("NXR_NAN_CLIP"); v && *v == '0') return 0;
    if (const char* v = std::getenv("NXR_AB_NAN_CLIP"); v && *v == '1') return 2;
    return 1;
  }();
  return mode;
}
}  // namespace

// opt-win (14 Dec 2026): whether any of these words is what float arithmetic makes of a bad number (an infinity or the
// default NaN, either sign), as the bad positions check below tests them: the quick look done on every bone palette while
// it is copied (in the cache then), the check's own word by word pass only when this finds one. The same answer as that
// pass; it took a third of the constants' checks' time on Guadalcanal (NXR_DRAW_PROFILE, 14 Dec).
namespace {
bool HasBadNumber(const uint32_t* w, size_t n) {
#if defined(__SSE2__) || defined(_M_X64) || defined(_M_AMD64)
  const __m128i magnitude = _mm_set1_epi32(0x7FFFFFFF), inf = _mm_set1_epi32(0x7F800000),
                nan = _mm_set1_epi32(0x7FC00000);
  __m128i found = _mm_setzero_si128();
  size_t i = 0;
  for (; i + 4 <= n; i += 4) {
    const __m128i m = _mm_and_si128(_mm_loadu_si128(reinterpret_cast<const __m128i*>(w + i)), magnitude);
    found = _mm_or_si128(found, _mm_or_si128(_mm_cmpeq_epi32(m, inf), _mm_cmpeq_epi32(m, nan)));
  }
  if (_mm_movemask_epi8(found)) return true;
  for (; i < n; ++i) {
    const uint32_t m = w[i] & 0x7FFFFFFFu;
    if (m == 0x7F800000u || m == 0x7FC00000u) return true;
  }
  return false;
#else
  for (size_t i = 0; i < n; ++i) {
    const uint32_t m = w[i] & 0x7FFFFFFFu;
    if (m == 0x7F800000u || m == 0x7FC00000u) return true;
  }
  return false;
#endif
}
bool BadNumbersOld() {  // NXR_BAD_NUMBERS_OLD=1 (A/B): the word by word pass on every such draw, as before
  static const bool old = [] {
    const char* v = std::getenv("NXR_BAD_NUMBERS_OLD");
    return v && *v == '1';
  }();
  return old;
}
}  // namespace

// opt-win (14 Dec 2026): NXR_DRAW_PROFILE=1 (a measuring aid): DrawInternal's CPU time by step, logged every 600 frames
// as microseconds a draw and milliseconds a frame (the time stamp counter; nothing is timed without it).
namespace {
enum DrawStep {
  kStepShaders, kStepPrimitives, kStepShaderMods, kStepTargets, kStepPipeline, kStepViewport, kStepTextures,
  kStepVertices, kStepConstants, kStepConstSystem, kStepConstCheck, kStepConstNan, kStepConstCopy, kStepConstHooks, kStepConstFetch,
  kStepBindings, kStepRecord, kStepPlace, kStepIssue, kStepAfter, kStepCount
};
const char* const kStepNames[kStepCount] = {"shaders",   "primitives", "shader mods", "targets and state", "pipeline",
                                            "viewport",  "texture loads", "vertex data", "constants (state)", "constants (system)",
                                            "constants (checks)", "constants (bad numbers)",
                                            "constants (copy)", "constants (hooks)",
                                            "constants (bool and fetch)", "bindings",
                                            "record",    "placing", "issue", "after"};
const bool g_draw_profile = [] {
  const char* v = std::getenv("NXR_DRAW_PROFILE");
  return v && *v == '1';
}();
uint64_t g_step_ticks[kStepCount] = {};
uint64_t g_step_draws = 0;
inline uint64_t ProfileTicks() {
#if defined(__x86_64__) || defined(_M_X64)
  return __rdtsc();
#else
  return uint64_t(std::chrono::steady_clock::now().time_since_epoch().count());
#endif
}
struct DrawProfile {
  uint64_t last = 0;
  int step = kStepShaders;
  DrawProfile() {
    if (g_draw_profile) last = ProfileTicks(), ++g_step_draws;
  }
  ~DrawProfile() {
    if (g_draw_profile) g_step_ticks[step] += ProfileTicks() - last;
  }
  void Mark(int next) {
    if (!g_draw_profile) return;
    const uint64_t t = ProfileTicks();
    g_step_ticks[step] += t - last;
    last = t, step = next;
  }
};
void DrawProfileLog(uint64_t frame) {
  static uint64_t logged = 0, at_ticks = ProfileTicks();
  static auto at = std::chrono::steady_clock::now();
  if (!g_draw_profile || frame == logged || frame % 600) return;
  const uint64_t frames = logged ? frame - logged : 600;
  logged = frame;
  const auto now = std::chrono::steady_clock::now();
  const uint64_t t = ProfileTicks();
  const double us_a_tick = std::chrono::duration<double, std::micro>(now - at).count() / double(std::max<uint64_t>(t - at_ticks, 1));
  at = now, at_ticks = t;
  uint64_t total = 0;
  for (uint64_t v : g_step_ticks) total += v;
  const double draws = double(std::max<uint64_t>(g_step_draws, 1));
  std::string text;
  for (int k = 0; k < kStepCount; ++k)
    text += fmt::format("{}{} {:.2f}", k ? ", " : "", kStepNames[k], double(g_step_ticks[k]) * us_a_tick / draws);
  REXLOG_INFO("[native_x_renderer] draw profile (opt-win): frame {}: {:.0f} draws a frame, {:.2f} us a draw, {:.2f} ms a "
              "frame; us a draw by step: {}",
              frame, draws / double(frames), double(total) * us_a_tick / draws,
              double(total) * us_a_tick / 1000.0 / double(frames), text);
  std::fill(std::begin(g_step_ticks), std::end(g_step_ticks), uint64_t(0));
  g_step_draws = 0;
}
}  // namespace

// D265 (0.4.8.10): a stored vertex variant takes this run's nan_clip, as D164 does for the pixel position. The bit is
// decided per draw from this device (clip distances), the switch above and the host vertex shader type (a point list
// never gets the plain type: points and rectangles are expanded in the vertex shader, primitives.cpp); none of it is
// stored. Taken as stored, no record from before 0.4.8.6 (the shipped list's 3,371) matched a draw any more, so every
// pipeline a level needed was made in play and its draws skipped meanwhile (D28, D34): 220 to 302 a level.
// D411 (rendering plan stage 3 B4): the vertex shader types the guard covers, for the draw and the stored record alike
// (a rule kept in one place, so the two never differ: D265). Points and rectangle lists too: each of a point's four
// corners runs the guest shader on the same vertex (all four clipped), and a rectangle's made fourth corner takes its
// clip distances from the three (the translator's rectangle path); a bad corner is put at (0, 0, 0, 1) first, so
// nothing is stretched across the screen even where a sliver stays.
static bool NanClipCovers(rg::Shader::HostVertexShaderType type) {
  return type == rg::Shader::HostVertexShaderType::kVertex ||
         type == rg::Shader::HostVertexShaderType::kPointListAsTriangleStrip ||
         type == rg::Shader::HostVertexShaderType::kRectangleListAsTriangleStrip;
}

uint64_t DrawPath::StoredVertexModification(uint64_t value) const {
  Translator::Modification m(value);
  m.vertex.nan_clip =
      NanClipMode() != 0 && shaders_->features().clip_distance && NanClipCovers(m.vertex.host_vertex_shader_type) ? 1 : 0;
  return m.value;
}

// What one draw computed, for the system constants.
struct DrawContext {
  const rg::RegisterFile* regs;
  const rg::PrimitiveProcessor::ProcessingResult* primitives;
  const draw_util::ViewportInfo* viewport;
  bool polygonal;
  uint32_t used_texture_mask;
  bool alpha_to_coverage_blended;  // D69: no dither; a depth-writing draw tests alpha against 0.5
  bool depth_write;
  bool terrain_overlap;  // D263: a depth-writing terrain draw (its partition widened)
  bool cut_half = false;  // D483: the flags' cloth, its alpha tested against 0.5 where it writes depth
};

namespace {

// Registers one draw changes for itself, restored when it returns.
class ScopedRegisters {
 public:
  explicit ScopedRegisters(rg::RegisterFile& registers) : registers_(registers) {}
  ~ScopedRegisters() {
    for (uint32_t i = count_; i-- > 0;) registers_[saved_[i].first] = saved_[i].second;
  }
  void Set(uint32_t index, uint32_t value) {
    saved_[count_++] = {index, registers_[index]};
    registers_[index] = value;
  }

 private:
  rg::RegisterFile& registers_;
  std::array<std::pair<uint32_t, uint32_t>, 8> saved_{};
  uint32_t count_ = 0;
};

// Xenos blend factors to DiligentCore, as the SDK's D3D12 backend maps them: there are no constant alpha
// factors (the constant color is used), and the alpha channel takes the alpha version of color factors.
BLEND_FACTOR BlendFactor(xenos::BlendFactor factor, bool alpha) {
  switch (uint32_t(factor)) {
    case 1: return BLEND_FACTOR_ONE;
    case 4: return alpha ? BLEND_FACTOR_SRC_ALPHA : BLEND_FACTOR_SRC_COLOR;
    case 5: return alpha ? BLEND_FACTOR_INV_SRC_ALPHA : BLEND_FACTOR_INV_SRC_COLOR;
    case 6: return BLEND_FACTOR_SRC_ALPHA;
    case 7: return BLEND_FACTOR_INV_SRC_ALPHA;
    case 8: return alpha ? BLEND_FACTOR_DEST_ALPHA : BLEND_FACTOR_DEST_COLOR;
    case 9: return alpha ? BLEND_FACTOR_INV_DEST_ALPHA : BLEND_FACTOR_INV_DEST_COLOR;
    case 10: return BLEND_FACTOR_DEST_ALPHA;
    case 11: return BLEND_FACTOR_INV_DEST_ALPHA;
    case 12: case 14: return BLEND_FACTOR_BLEND_FACTOR;
    case 13: case 15: return BLEND_FACTOR_INV_BLEND_FACTOR;
    case 16: return BLEND_FACTOR_SRC_ALPHA_SAT;
    default: return BLEND_FACTOR_ZERO;
  }
}

BLEND_OPERATION BlendOp(xenos::BlendOp op) {
  switch (op) {
    case xenos::BlendOp::kSubtract: return BLEND_OPERATION_SUBTRACT;
    case xenos::BlendOp::kMin: return BLEND_OPERATION_MIN;
    case xenos::BlendOp::kMax: return BLEND_OPERATION_MAX;
    case xenos::BlendOp::kRevSubtract: return BLEND_OPERATION_REV_SUBTRACT;
    default: return BLEND_OPERATION_ADD;
  }
}

// Xenos compare functions and stencil operations are DiligentCore's, minus one.
uint8_t Compare(xenos::CompareFunction function) { return uint8_t(uint32_t(function) + 1); }
uint8_t Stencil(xenos::StencilOp op) { return uint8_t(uint32_t(op) + 1); }

// The longest a draw into an offscreen target waits for its translations and pipeline before it is skipped after all
// (D101): a pipeline the driver has never seen takes up to a few hundred milliseconds.
constexpr std::chrono::milliseconds kPipelineWaitLimit{3000};

constexpr uint32_t kBoolLoopConstantsSize = (8 + 32) * 4;
constexpr uint32_t kFetchConstantsSize = 32 * 6 * 4;

RefCntAutoPtr<IBuffer> CreateConstantBuffer(IRenderDevice* device, const char* name, uint32_t size) {
  BufferDesc desc;
  desc.Name = name;
  desc.Size = size;
  desc.Usage = USAGE_DYNAMIC;
  desc.BindFlags = BIND_UNIFORM_BUFFER;
  desc.CPUAccessFlags = CPU_ACCESS_WRITE;
  RefCntAutoPtr<IBuffer> buffer;
  device->CreateBuffer(desc, nullptr, &buffer);
  return buffer;
}

// A dynamic buffer's new contents (new memory each time), written until the end of the scope and recorded then.
void Upload(IDeviceContext* context, IBuffer* buffer, uint64_t size, const uint8_t* data) {
  void* mapped = nullptr;
  context->MapBuffer(buffer, MAP_WRITE, MAP_FLAG_DISCARD, mapped);
  if (!mapped) return;
  std::memcpy(mapped, data, size);
  context->UnmapBuffer(buffer, MAP_WRITE);
}

class MappedBuffer {
 public:
  MappedBuffer(Recorder& recorder, IBuffer* buffer, BufferUploads* pending = nullptr)
      : recorder_(recorder), buffer_(buffer), size_(buffer->GetDesc().Size), data_(recorder.Bytes(size_)),
        pending_(pending) {}
  ~MappedBuffer() {
    if (pending_) {
      pending_->list[pending_->count++] = {buffer_, size_, data_};
      return;
    }
    recorder_.Do([buffer = buffer_, size = size_, data = data_](IDeviceContext* context) {
      Upload(context, buffer, size, data);
    });
  }
  uint8_t* data() const { return data_; }

 private:
  Recorder& recorder_;
  IBuffer* buffer_;
  uint64_t size_;
  uint8_t* data_;
  BufferUploads* pending_;
};

// The motion pixel shader (D48): the two positions the motion vertex shader writes, in clip space, to host
// pixels with the viewport's scale (NDC Y up, pixels Y down), from this frame's position to the last frame's.
RefCntAutoPtr<IShader> CreateMotionPixelShader(IRenderDevice* device) {
  std::string source =
      "#version 450\n"
      "layout(set = 0, binding = 0) uniform XeMotionConstants {\n"
      "  vec4 ndc_to_pixels;  // half the viewport's width, minus half its height\n"
      "};\n"
      "layout(location = " + std::to_string(ShaderCache::kMotionPreviousLocation) + ") in vec4 previous_position;\n"
      "layout(location = " + std::to_string(ShaderCache::kMotionCurrentLocation) + ") in vec4 current_position;\n"
      "layout(location = 0) out vec2 out_motion;\n"
      "void main() {\n"
      "  out_motion = (previous_position.xy / previous_position.w - current_position.xy / current_position.w) *\n"
      "               ndc_to_pixels.xy;\n"
      "}\n";
  RefCntAutoPtr<IShader> shader;
  std::vector<uint32_t> spirv = CompileGlsl(GlslStage::kPixel, source, "NativeXRenderer motion PS");
  if (spirv.empty()) return shader;
  ShaderCreateInfo info;
  info.Desc.Name = "NativeXRenderer motion PS";
  info.Desc.ShaderType = SHADER_TYPE_PIXEL;
  info.Desc.UseCombinedTextureSamplers = true;
  info.ByteCode = spirv.data();
  info.ByteCodeSize = spirv.size() * sizeof(uint32_t);
  device->CreateShader(info, &shader);
  return shader;
}

// Whether every texture a pipeline's variables hold can be sampled in the state it is in (D82): what
// CommitShaderResources would otherwise transition, a texture loaded, copied or drawn into since its last commit.
// The test is DiligentCore's (ShaderResourceCacheVk::TransitionResources): depth textures are read as depth.
bool TextureReadable(ITextureView* view) {
  ITexture* texture = view->GetTexture();
  RESOURCE_STATE state = texture->GetState();
  RESOURCE_STATE required = (texture->GetDesc().BindFlags & BIND_DEPTH_STENCIL) ? RESOURCE_STATE_DEPTH_READ
                                                                                 : RESOURCE_STATE_SHADER_RESOURCE;
  return state == RESOURCE_STATE_UNKNOWN || (state & required) == required;
}

bool TexturesReadable(const Pipeline& pipeline) {
  for (const auto& objects : pipeline.texture_objects) {
    for (IDeviceObject* object : objects) {
      if (object && !TextureReadable(static_cast<ITextureView*>(object))) return false;
    }
  }
  return true;
}

// The same for a binding set's textures (D111).
bool TexturesReadable(const BindingSet& set) {
  for (ITextureView* view : set.views) {
    if (!TextureReadable(view)) return false;
  }
  return true;
}

// A warning logged the first time only (per call site).
#define NATIVE_X_RENDERER_WARN_ONCE(...)   do {                                  static bool logged = false;         if (!logged) {                        logged = true;                      REXLOG_WARN(__VA_ARGS__);         }                                 } while (false)

// A draw whose reprojection is the camera's within this many pixels of the game's frame moved with the camera only
// (D120): the camera's motion is its own, and it needs no motion draw. During the frame the vote's leader stands for
// the camera once this many draws agree on it and they are half of the offers or more.
constexpr double kCameraMotionPx = 0.1;
constexpr uint32_t kLeaderVotes = 8;

}  // namespace

// A main view draw that moved, kept for DrawObjectMotion (D48).
struct DrawPath::MotionDraw {
  Pipeline* pipeline;
  // In motion_data_: the vertex shader's float constants of this frame, then the system, bool/loop and fetch
  // constants. Those of the last frame are ObjectMotion's own, kept until the frame ends (after DrawObjectMotion):
  // not copied again (D143, 4 KB a draw for most of Guadalcanal's).
  size_t data;
  uint32_t constants_size;
  Viewport viewport;
  Rect scissor;
  const uint8_t* previous_constants;
  IBuffer* index_buffer;  // null: not indexed
  uint64_t index_offset;
  VALUE_TYPE index_type;
  uint32_t vertex_count;
  // Its own reprojection from its perspective matrix (D120), when it has one: left to the camera's motion if that is
  // the camera vote's winner.
  bool has_reprojection;
  Mat4d reprojection;
};

// A skinned draw of the first person weapon, kept for DrawSkinOver (weapon_skin.h).
// D416: a palm's draw kept to be drawn again with its lights (KeepXmasDraw, DrawXmasPalms).
struct DrawPath::XmasDraw {
  Pipeline* pipeline;
  size_t data;  // in xmas_data_: the vertex shader's float constants, then the system, bool/loop and fetch constants
  uint32_t constants_size;
  Viewport viewport;
  Rect scissor;
  IBuffer* index_buffer;  // null: not indexed
  uint64_t index_offset;
  VALUE_TYPE index_type;
  uint32_t vertex_count;
  uint16_t format;  // the colour target's
  uint8_t samples;
  float constants[12];
};

struct DrawPath::SkinDraw {
  Pipeline* pipeline;
  size_t data;  // in skin_data_: the vertex shader's float constants, then the system, bool/loop and fetch constants
  uint32_t constants_size;
  Viewport viewport;
  Rect scissor;
  IBuffer* index_buffer;  // null: not indexed
  uint64_t index_offset;
  VALUE_TYPE index_type;
  uint32_t vertex_count;
  RefCntAutoPtr<ITextureView> texture;  // the skinned copy, as a plain 2D texture
  float width, height;
};

DrawPath::DrawPath() = default;
void DrawPath::DetachTitle() {
  if (resolved_) resolved_->Watch(nullptr);
  if (primitives_) primitives_->DetachTitle();
  if (memory_) memory_->DetachTitle();
}

DrawPath::~DrawPath() {
  if (motion_thread_.joinable()) {  // D819
    {
      std::lock_guard<std::mutex> lock(motion_mutex_);
      motion_stop_ = true;
    }
    motion_wake_.notify_all();
    motion_thread_.join();
  }
  if (save_thread_.joinable()) save_thread_.join();
  if (resolved_) resolved_->Watch(nullptr);  // before the guest memory mirror goes
}

bool DrawPath::Initialize(Device& device, rg::RegisterFile& registers, rex::memory::Memory& memory,
                          ResolvedTextures& resolved, const RenderScale& scale,
                          const std::filesystem::path& storage) {
  device_ = &device;
  registers_ = &registers;
  scale_ = scale;
  IRenderDevice* render_device = device.device();
  Recorder* recorder = &device.recorder();

  // SDK v0.11+: the mirror is an SDK SharedMemory on the title's physical memory and write watches, which the bfnative
  // driver hands out (compat/rex/system/interfaces/graphics.h).
  auto* graphics = rex::system::bfnative_graphics();
  rex::IPhysicalMemory* physical = graphics ? graphics->physical_memory() : nullptr;
  rex::IPhysicalWriteWatch* watch = graphics ? graphics->write_watch() : nullptr;
  if (!physical || !watch) {
    REXLOG_ERROR("[native_x_renderer] the bfnative driver has no title memory to mirror (no title attached?)");
    return false;
  }
  memory_ = std::make_unique<GuestMemory>(*physical, *watch, render_device, recorder);
  if (!memory_->Initialize()) return false;
  // Resolved textures are invalidated when their guest memory changes, which the mirror's watches report (D70).
  resolved_ = &resolved;
  resolved.Watch(memory_.get());
  primitives_ = std::make_unique<Primitives>(registers, *physical, *watch, *memory_, render_device, recorder);
  if (!primitives_->Initialize()) {
    REXLOG_ERROR("[native_x_renderer] could not initialize primitive processing");
    return false;
  }
  shaders_ = std::make_unique<ShaderCache>();
  shaders_->SetSoftShadowFetchConstant(soft_shadow_fetch_constant_);  // D197
  if (!shaders_->Initialize(render_device, scale_)) return false;
  // The mirror in as many bindings as the translator splits it into on this device (1 on desktop GPUs).
  memory_->SetBindingCount(1u << rg::SpirvShaderTranslator::GetSharedMemoryStorageBufferCountLog2(
                               shaders_->features().max_storage_buffer_range));
  guest_textures_ = std::make_unique<GuestTextures>(registers, *memory_, resolved, render_device, recorder);
  if (!guest_textures_->Initialize()) return false;
  // Frame numbers are the device's: frame N is recorded after N - 1 presents and complete when the device's
  // frame fence reaches N.
  guest_textures_->BeginFrame(device.frames_presented() + 1, device.frames_completed());
  textures_ = std::make_unique<Textures>();
  if (!textures_->Initialize(render_device, resolved, *guest_textures_)) return false;

  system_constants_buffer_ =
      CreateConstantBuffer(render_device, "NativeXRenderer system constants", sizeof(Translator::SystemConstants));
  bool_loop_constants_buffer_ =
      CreateConstantBuffer(render_device, "NativeXRenderer bool/loop constants", kBoolLoopConstantsSize);
  fetch_constants_buffer_ = CreateConstantBuffer(render_device, "NativeXRenderer fetch constants", kFetchConstantsSize);
  // (64 bytes: the motion pass's one vec4, and after it the weapon skin's mesh pass's three, weapon_skin.cpp kOverPS.)
  motion_constants_buffer_ = CreateConstantBuffer(render_device, "NativeXRenderer motion constants", 64);
  if (!system_constants_buffer_ || !bool_loop_constants_buffer_ || !fetch_constants_buffer_ ||
      !motion_constants_buffer_) {
    return false;
  }

  PipelineBuffers buffers;
  buffers.shared_memory = memory_->view();
  if (memory_->binding_count() > 1) {
    buffers.shared_memory_parts = memory_->binding_views();
    buffers.shared_memory_part_count = memory_->binding_count();
  }
  buffers.system_constants = system_constants_buffer_;
  buffers.bool_loop_constants = bool_loop_constants_buffer_;
  buffers.fetch_constants = fetch_constants_buffer_;
  buffers.motion_constants = motion_constants_buffer_;
  pipelines_ = std::make_unique<PipelineCache>();
  pipelines_->Initialize(render_device, buffers);
  if (!storage.empty()) OpenStorage(storage);
  if (!storage_) SetStoredPipelinesFinished();  // nothing stored to wait for (D134)
  tick_interpolation_ = REXCVAR_GET(native_x_renderer_tick_interpolation);  // D138
  SetAlphaToCoverage(rex::cvar::GetFlagByName("native_x_renderer_alpha_to_coverage"));
  return true;
}

// Each draw with the game's alpha to coverage reads these (DrawIndexed's state), so a change takes effect at the next
// draw; its pipelines with the new blend are made as they are first needed (D951).
void DrawPath::SetAlphaToCoverage(const std::string& alpha_to_coverage) {
  alpha_to_coverage_blend_.msaa = alpha_to_coverage != "dither";
  alpha_to_coverage_blend_.one = alpha_to_coverage == "blend";
  REXLOG_INFO("[native_x_renderer] alpha to coverage: {}",
              alpha_to_coverage_blend_.one    ? "blended by alpha, depth where alpha >= 0.5 (D69)"
              : alpha_to_coverage_blend_.msaa ? "blended by alpha on surfaces with MSAA in the game (D69), the shader's "
                                                "2x2 dither at 1x as on the console (D114)"
                                              : "the shader's 2x2 dither, as at 1x on the console");
}

namespace {
std::atomic<bool> g_driver_changed{false};    // stage 4: DriverChanged()
std::atomic<uint32_t> g_failed_pipelines{0};  // D402: FailedPipelines()
}  // namespace

// D402 (rendering plan stage 3 D1): the pipelines new to the run go to the records once compiled; a failed one is not
// stored (it is on the failed list instead, CompileFailed), so it is never uploaded or shipped.
void DrawPath::StoreCompiled() {
  std::erase_if(store_when_compiled_, [&](auto& item) {
    Pipeline* pipeline = item.first;
    const PIPELINE_STATE_STATUS status = pipeline->pso->GetStatus();
    if (status == PIPELINE_STATE_STATUS_COMPILING) return false;
    if (status == PIPELINE_STATE_STATUS_READY && !pipeline->failed) {
      storage_->AddPipeline(item.second);
    } else {
      pipelines_->CompileFailed(*pipeline);  // logged and listed once
      if (failed_not_stored_++ < 8 || std::has_single_bit(failed_not_stored_))
        REXLOG_WARN("[native_x_renderer] a pipeline that failed to compile is not stored ({} so far, D402)",
                    failed_not_stored_);
    }
    return true;
  });
  g_failed_pipelines.store(pipelines_->failed_listed(), std::memory_order_relaxed);
}

void DrawPath::OpenStorage(const std::filesystem::path& storage) {
  IRenderDevice* render_device = device_->device();
  std::vector<uint8_t> blob;  // the cache's data
#if defined(__APPLE__)
  // No pipeline cache on macOS. MoltenVK's holds one lock over the whole cache while it translates each shader and
  // compiles it into a Metal library, so the compile threads made their shaders one at a time (a first start: 2839
  // pipelines in 334 s, the cores mostly idle). Without it each shader module has a lock of its own, and the
  // compiled shaders are kept by Metal's own cache, which a cache of ours would only repeat as MSL text.
  // D259: the pipelines Metal could not compile here, beside the records (the cache folder goes at every update).
  {
    std::filesystem::path failed = storage;
    failed += ".metal-failed";
    pipelines_->SetFailedList(failed, "macOS " + MacOSVersion());
  }
#else
  // D402: the pipelines that failed to compile with this card and driver (a driver update tries them again).
  {
    std::filesystem::path failed = storage;
    failed += ".failed";
    pipelines_->SetFailedList(failed, DriverKey(render_device));
    g_failed_pipelines.store(pipelines_->failed_listed(), std::memory_order_relaxed);
  }
  // DiligentCore's pipeline cache: the driver's binaries of the pipelines compiled before. Vulkan ignores
  // data from another device or driver.
  pipeline_cache_path_ = storage;
  pipeline_cache_path_ += ".vkcache";
  {
    std::ifstream file(pipeline_cache_path_, std::ios::binary);
    if (file) blob.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
  }
  // Rendering plan stages 1b and 4 (5 Dec 2026): whether the saved driver results are this card's and driver's, read
  // from the cache's own header (Vulkan's VkPipelineCacheHeaderVersionOne: size, version, vendor, device, the
  // driver's cache UUID). Vulkan would ignore another driver's data without a word, and the stored pipelines then
  // compile from nothing; now the log says so, and the cache is written again once they are done (as a first start).
  if (!blob.empty()) {
    const char* verdict = PipelineCacheVerdict(render_device, blob);
    REXLOG_INFO("[native_x_renderer] identity: saved driver results ({} KB): {}", blob.size() >> 10, verdict);
    if (std::strcmp(verdict, "this card and driver") != 0) {
      blob.clear();
      driver_changed_ = true;
      g_driver_changed.store(true, std::memory_order_release);  // stage 4: the game's shader page
    }
  } else {
    REXLOG_INFO("[native_x_renderer] identity: no saved driver results (a first start, or deleted by an update)");
  }
  PipelineStateCacheCreateInfo cache_info;
  cache_info.Desc.Name = "NativeXRenderer pipeline cache";
  cache_info.Desc.Mode = PSO_CACHE_MODE_LOAD_STORE;
  cache_info.pCacheData = blob.empty() ? nullptr : blob.data();
  cache_info.CacheDataSize = uint32_t(blob.size());
  render_device->CreatePipelineStateCache(cache_info, &pipeline_cache_);
  // D135: with no cache data (a first start, or a cache of another driver), the stored pipelines are compiled from
  // nothing, and the cache is saved once they are done; before, only pipelines new to the run counted, so a first
  // start that met none in play never wrote the cache.
  cache_was_empty_ = blob.empty();
  if (pipeline_cache_) pipelines_->SetCache(pipeline_cache_);
#endif

  // The shaders and pipelines of earlier runs: analyzed now, translated by the workers, and the pipelines
  // created as their shaders get ready (PrepareStored, every frame).
  std::filesystem::path records = storage;
  records += ".pipelines";
  storage_ = std::make_unique<PipelineStorage>();
  std::vector<PipelineStorage::Shader> shaders;
  std::vector<PipelineStorage::Translation> translations;
  std::vector<PipelineStorage::PipelineRecord> pipelines;
  if (!storage_->Open(records, shaders, translations, pipelines)) {
    storage_.reset();
    return;
  }
  for (const auto& shader : shaders) {
    shaders_->Get(xenos::ShaderType(shader.type), shader.ucode.data(), uint32_t(shader.ucode.size()));
  }
  bool pending = false;
  // Every stored translation, also those of draws that make no pipeline (no target, for one).
  for (const auto& translation : translations) {
    if (rg::SpirvShader* shader = shaders_->Find(xenos::ShaderType(translation.type), translation.hash)) {
      uint64_t modification = translation.modification;
      if (xenos::ShaderType(translation.type) == xenos::ShaderType::kPixel) {  // D164, as the pipelines below
        Translator::Modification m(modification);
        if (m.pixel.param_gen_enable) m.pixel.param_gen_texel_centre = param_gen_texel_centre_ ? 1 : 0;
        modification = m.value;
      } else {
        modification = StoredVertexModification(modification);  // D265
      }
      shaders_->GetHostShader(*shader, modification, pending);
    }
  }
  // Records from a device with D24_UNORM_S8_UINT depth, on one without it: its draws ask for the fallback (D103).
  const bool depth_unorm24 = DepthUnorm24Supported(render_device);
  size_t multisampled = 0;
  // D265: records that became the same once normalised (one stored before and one after the bit, or D164's pairs)
  // are prepared once.
  std::set<std::string> seen;
  size_t same = 0;
#if !defined(__APPLE__)
  const int32_t msaa_setting = REXCVAR_GET(native_x_renderer_msaa);
  const uint32_t msaa_now = msaa_setting >= 4 ? 4 : msaa_setting >= 2 ? 2 : 1;
#endif
  auto first_time = [&](const Stored& s) {
    std::string key(sizeof(void*) * 2 + 16 + sizeof(PipelineState) + 1, ' ');
    char* k = key.data();
    std::memcpy(k, &s.vertex_shader, sizeof(void*)), k += sizeof(void*);
    std::memcpy(k, &s.pixel_shader, sizeof(void*)), k += sizeof(void*);
    std::memcpy(k, &s.vertex_modification, 8), k += 8;
    std::memcpy(k, &s.pixel_modification, 8), k += 8;
    std::memcpy(k, &s.state, sizeof(PipelineState)), k += sizeof(PipelineState);
    *k = s.motion ? 1 : 0;
    if (seen.insert(std::move(key)).second) return true;
    ++same;
    return false;
  };
  for (const auto& record : pipelines) {
#if defined(__APPLE__)
    // D260: no MSAA on Apple GPUs (renderer.cpp's MsaaSetting), so no draw takes a multisampled pipeline; and compiling
    // the shared list's (other players' MSAA) failed for the largest, after minutes of Metal's retries.
    if (record.state.samples > 1) {
      ++multisampled;
      continue;
    }
#else
    // D265: the shipped list carries every MSAA setting's pipelines (players' uploads at 2x and 4x); only this run's are
    // prepared. A player who changes the setting in play gets the others built as the draws ask (as before).
    // D406: kept (without their translations queued) for a change of the setting in play.
    const bool other_msaa = record.state.samples > 1 && record.state.samples != msaa_now;
    if (other_msaa) {
      ++multisampled;
      if (record.pixel_hash == PipelineStorage::kMotionPixelHash) continue;
    }
#endif
    // D137: an object motion pipeline: kept apart until a draw asks for object motion.
    if (record.pixel_hash == PipelineStorage::kMotionPixelHash) {
      Stored stored{shaders_->Find(xenos::ShaderType::kVertex, record.vertex_hash),
                    StoredVertexModification(record.vertex_modification), nullptr, 0, record.state, true};  // D265
      if (!stored.vertex_shader) continue;
      if (!depth_unorm24 && stored.state.dsv_format == TEX_FORMAT_D24_UNORM_S8_UINT) {
        stored.state.dsv_format = TEX_FORMAT_D32_FLOAT_S8X24_UINT;
      }
      if (first_time(stored)) stored_motion_.push_back(stored);
      continue;
    }
    // D164: a stored pixel shader that reads its pixel position takes this run's way of giving it (a list stored
    // before D164, or with the other setting, matches the draws again).
    uint64_t pixel_modification = record.pixel_modification;
    {
      Translator::Modification m(pixel_modification);
      if (m.pixel.param_gen_enable) m.pixel.param_gen_texel_centre = param_gen_texel_centre_ ? 1 : 0;
      pixel_modification = m.value;
    }
    Stored stored{shaders_->Find(xenos::ShaderType::kVertex, record.vertex_hash),
                  StoredVertexModification(record.vertex_modification),  // D265
                  record.pixel_hash ? shaders_->Find(xenos::ShaderType::kPixel, record.pixel_hash) : nullptr,
                  pixel_modification, record.state};
    if (!stored.vertex_shader || (record.pixel_hash && !stored.pixel_shader)) continue;
    if (!depth_unorm24 && stored.state.dsv_format == TEX_FORMAT_D24_UNORM_S8_UINT) {
      stored.state.dsv_format = TEX_FORMAT_D32_FLOAT_S8X24_UINT;
    }
    if (!first_time(stored)) continue;
#if !defined(__APPLE__)
    if (other_msaa) {
      stored_other_msaa_.push_back(stored);  // D406
      continue;
    }
#endif
    // Queue the translations now; the workers start on them right away.
    shaders_->GetHostShader(*stored.vertex_shader, stored.vertex_modification, pending);
    if (stored.pixel_shader) shaders_->GetHostShader(*stored.pixel_shader, stored.pixel_modification, pending);
    stored_.push_back(stored);
  }
  shaders_->SetStorage(storage_.get());
#if !defined(__APPLE__)
  stored_msaa_ = msaa_now;  // D406
#endif
  stored_total_ = uint32_t(stored_.size());
  stored_start_ = std::chrono::steady_clock::now();
  REXLOG_INFO("[native_x_renderer] pipeline storage {}: {} shaders, {} translations and {} pipelines from earlier runs "
              "({} the same as another once this run's variant bits were applied, D164 and D265); pipeline cache {} KB",
              records.string(), shaders.size(), translations.size(), pipelines.size(), same, blob.size() >> 10);
#if defined(__APPLE__)
  if (multisampled) {
    REXLOG_INFO("[native_x_renderer] {} stored multisampled pipelines left out: no MSAA on this GPU (D260)",
                multisampled);
  }
#else
  if (multisampled) {
    REXLOG_INFO("[native_x_renderer] {} stored pipelines of another MSAA setting left out (this run: {}x, D265)",
                multisampled, msaa_now);
  }
#endif
}

// D134: the stored pipelines' progress at start, for a game's setup screen (StorageProgress): read on any thread.
namespace {
std::atomic<uint32_t> g_stored_queued{0}, g_stored_done{0}, g_stored_loading{0}, g_stored_finished{0};
}  // namespace

bool DriverChanged() { return g_driver_changed.load(std::memory_order_acquire); }
uint32_t FailedPipelines() { return g_failed_pipelines.load(std::memory_order_relaxed); }

void StoredPipelineProgress(uint32_t* queued, uint32_t* done, uint32_t* loading, uint32_t* finished) {
  if (queued) *queued = g_stored_queued.load(std::memory_order_relaxed);
  if (done) *done = g_stored_done.load(std::memory_order_relaxed);
  if (loading) *loading = g_stored_loading.load(std::memory_order_relaxed);
  if (finished) *finished = g_stored_finished.load(std::memory_order_acquire);
}

void SetStoredPipelinesFinished() {
  g_stored_finished.store(1, std::memory_order_release);
  SetCompileThreadsLow(true);  // D135: the game's threads first from now on
  diag::NoteStoredFinished();  // rendering plan stage 1b: counts "in play" from now on
}

void DrawPath::PublishStoredProgress() {
  // A stored pipeline is done once DiligentCore finished compiling it (or it failed, or could not be created).
  for (size_t i = 0; i < stored_compiling_.size();) {
    Pipeline* p = stored_compiling_[i];
    if (p->pso && p->pso->GetStatus() == PIPELINE_STATE_STATUS_COMPILING) {
      ++i;
      continue;
    }
    if (p->pso) pipelines_->CompileFailed(*p);  // a failure logged (and on macOS listed, D259) without a draw
    ++stored_done_;
    stored_compiling_[i] = stored_compiling_.back();
    stored_compiling_.pop_back();
  }
  g_stored_queued.store(stored_total_, std::memory_order_relaxed);
  g_stored_done.store(stored_done_, std::memory_order_relaxed);
  g_stored_loading.store(1, std::memory_order_relaxed);
  if (msaa_prep_boost_ && stored_.empty() && stored_compiling_.empty()) {  // D406
    msaa_prep_boost_ = false;
    SetCompileThreadsLow(true);
    REXLOG_INFO("[native_x_renderer] the MSAA setting's stored pipelines made in {:.0f} ms (D406)",
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - msaa_prep_start_).count());
  }
  if (stored_.empty() && stored_compiling_.empty() && !g_stored_finished.load(std::memory_order_relaxed)) {
    double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - stored_start_).count();
    REXLOG_INFO("[native_x_renderer] pipeline storage: all {} stored pipelines compiled {:.0f} ms after the first draw",
                stored_total_, ms);
    SetStoredPipelinesFinished();
  }
}

void DrawPath::PrepareStored() {
  // D137: the stored object motion pipelines join once a draw asked for object motion (this frame's draws set it), and
  // are dropped without it (they would only cost compilation).
  if (!stored_motion_.empty()) {
    if (object_motion_on_ && EnsureMotionPixelShader()) {
      stored_total_ += uint32_t(stored_motion_.size());
      stored_.insert(stored_.end(), stored_motion_.begin(), stored_motion_.end());
    }
    stored_motion_.clear();
    stored_motion_.shrink_to_fit();
  }
#if !defined(__APPLE__)
  // D406 (rendering plan stage 3 A2): the MSAA setting changed in play: the stored pipelines of the new setting are
  // prepared now, behind the settings page (their translations are mostly done already: the same shaders), instead of
  // each being built when a draw first asks for it.
  // NXR_MSAA_PREP=0 (an A/B aid): not prepared, each built when a draw asks for it, as before D406.
  static const bool msaa_prep = [] {
    const char* v = std::getenv("NXR_MSAA_PREP");
    return !(v && *v == '0');
  }();
  if (msaa_prep && !stored_other_msaa_.empty()) {
    const int32_t setting = REXCVAR_GET(native_x_renderer_msaa);
    const uint32_t msaa = setting >= 4 ? 4 : setting >= 2 ? 2 : 1;
    if (msaa != stored_msaa_) {
      stored_msaa_ = msaa;
      uint32_t queued = 0;
      bool pending = false;
      std::erase_if(stored_other_msaa_, [&](const Stored& s) {
        if (s.state.samples != msaa) return false;
        shaders_->GetHostShader(*s.vertex_shader, s.vertex_modification, pending);
        if (s.pixel_shader) shaders_->GetHostShader(*s.pixel_shader, s.pixel_modification, pending);
        stored_.push_back(s);
        ++queued;
        return true;
      });
      stored_total_ += queued;
      REXLOG_INFO("[native_x_renderer] the MSAA setting is {}x now: {} stored pipelines of it prepared in the "
                  "background (D406)", msaa, queued);
      // Made at normal priority, as at the start (D135 keeps the compile threads below the game's in play): the draws
      // of the new setting wait for them meanwhile (D266).
      if (queued && !msaa_prep_boost_) {
        msaa_prep_boost_ = true;
        SetCompileThreadsLow(false);
      }
      msaa_prep_start_ = std::chrono::steady_clock::now();
    }
  }
#endif
  if (stored_.empty()) return;
  // A bounded number per frame: each creation is quick (DiligentCore compiles them on its threads).
  constexpr uint32_t kPerFrame = 64;
#if defined(__APPLE__)
  // And on macOS no more than kInFlight still compiling: the pool takes its work first come, first served, so with
  // every stored pipeline queued at once a pipeline the screen needs now waited behind all of them (with Metal's cache
  // cold, minutes of missing draws: the logos, a red window). Topped up every frame, the threads stay as busy.
  constexpr size_t kInFlight = 64;
#else
  constexpr size_t kInFlight = SIZE_MAX;
#endif
  uint32_t created = 0;
  for (size_t i = 0; i < stored_.size() && created < kPerFrame && stored_compiling_.size() < kInFlight;) {
    Stored& s = stored_[i];
    bool vertex_pending = false, pixel_pending = false;
    if (s.motion) {
      // Its motion shader is made from the draw's own vertex shader once that is translated (GetMotionShader says
      // neither ready nor pending until then).
      IShader* base = shaders_->GetHostShader(*s.vertex_shader, s.vertex_modification, vertex_pending);
      IShader* vertex =
          base ? shaders_->GetMotionShader(*s.vertex_shader, s.vertex_modification, vertex_pending) : nullptr;
      if (vertex_pending) {
        ++i;
        continue;
      }
      if (vertex) {
        s.state.vertex_shader = vertex;
        s.state.pixel_shader = motion_pixel_shader_.RawPtr();
        bool made = false;
        if (Pipeline* p = pipelines_->Get(s.state, *s.vertex_shader, nullptr, &made, true)) {
          stored_compiling_.push_back(p);
          if (made && cache_was_empty_) ++pipelines_unsaved_;
          if (made) ++stats_.stored_prepared;  // D406: not built on a draw's demand
        } else {
          ++stored_done_;
        }
        ++created;
      } else {
        ++stored_done_;
      }
      s = stored_.back();
      stored_.pop_back();
      continue;
    }
    IShader* vertex = shaders_->GetHostShader(*s.vertex_shader, s.vertex_modification, vertex_pending);
    IShader* pixel =
        s.pixel_shader ? shaders_->GetHostShader(*s.pixel_shader, s.pixel_modification, pixel_pending) : nullptr;
    if (vertex_pending || pixel_pending) {
      ++i;
      continue;
    }
    if (vertex && (pixel || !s.pixel_shader)) {
      s.state.vertex_shader = vertex;
      s.state.pixel_shader = pixel;
      bool made = false;
      if (Pipeline* p = pipelines_->Get(s.state, *s.vertex_shader, s.pixel_shader, &made)) {
        stored_compiling_.push_back(p);
        if (made && cache_was_empty_) ++pipelines_unsaved_;
        if (made) ++stats_.stored_prepared;  // D406: not built on a draw's demand
      } else {
        ++stored_done_;
      }
      ++created;
    } else {
      ++stored_done_;  // a shader that could not be translated: nothing to compile
    }
    s = stored_.back();
    stored_.pop_back();
  }
  if (stored_.empty()) {
    double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - stored_start_).count();
    REXLOG_INFO("[native_x_renderer] pipeline storage: the {} stored pipelines created in {:.0f} ms after the first draw "
                "(their compilation continues on DiligentCore's threads)",
                stored_total_, ms);
  }
}

void DrawPath::SavePipelineCache() {
  if (!pipeline_cache_ || pipeline_cache_path_.empty() || saving_) return;
  if (save_thread_.joinable()) save_thread_.join();  // the last save, finished
  // On a thread of its own (D45): the driver's serialization and the write. Vulkan's pipeline cache is
  // synchronized internally, so pipelines can be created meanwhile; if one is added between GetData's two
  // calls, GetData returns nothing and the save is tried again later. The file is written next to the
  // cache and renamed over it, so a process killed while writing leaves the last complete cache.
  saving_ = true;
  save_thread_ = std::thread([cache = pipeline_cache_, path = pipeline_cache_path_, created = pipelines_unsaved_,
                              this]() {
    auto start = std::chrono::steady_clock::now();
    RefCntAutoPtr<IDataBlob> blob;
    cache->GetData(&blob);
    bool saved = false;
    if (blob) {
      std::filesystem::path temporary = path;
      temporary += ".tmp";
      {
        std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
        file.write(static_cast<const char*>(blob->GetConstDataPtr()), std::streamsize(blob->GetSize()));
        saved = bool(file);
      }
      std::error_code error;
      if (saved) std::filesystem::rename(temporary, path, error);
      saved = saved && !error;
    }
    if (saved) {
      double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
      REXLOG_INFO("[native_x_renderer] pipeline cache saved: {} KB, {} new pipelines, in {:.0f} ms on its own thread",
                  blob->GetSize() >> 10, created, ms);
    } else {
      save_failed_ = true;
    }
    saving_ = false;
  });
  pipelines_unsaved_ = 0;
}

rg::SpirvShader* DrawPath::FindShader(xenos::ShaderType type, const StateTracker::Program& program,
                                      bool* new_failure) {
  if (new_failure) *new_failure = false;
  ShaderEntry& entry = shader_entries_[(program.hash + uint32_t(type)) & (shader_entries_.size() - 1)];
  if (entry.shader && entry.hash == program.hash && entry.type == uint32_t(type)) return entry.shader;
  rg::SpirvShader* shader =
      shaders_->Get(type, program.ucode.data(), uint32_t(program.ucode.size()), program.hash, new_failure);
  if (shader) entry = {program.hash, uint32_t(type), shader};
  return shader;
}

IShader* DrawPath::FindHostShader(rg::SpirvShader& shader, uint64_t modification, bool& pending) {
  uint64_t key = reinterpret_cast<uintptr_t>(&shader) ^ (modification * 0x9E3779B97F4A7C15ull);
  HostShaderEntry& entry = host_shader_entries_[(key ^ (key >> 29)) & (host_shader_entries_.size() - 1)];
  if (entry.host && entry.shader == &shader && entry.modification == modification) {
    pending = false;
    return entry.host;
  }
  IShader* host = shaders_->GetHostShader(shader, modification, pending);
  if (host) entry = {&shader, modification, host};
  return host;
}

void DrawPath::AddDrawRanges(const StateTracker::Program& vertex_program, const rg::RegisterFile& regs,
                             std::vector<std::pair<uint32_t, uint32_t>>& ranges) {
  if (vertex_program.ucode.empty()) return;
  const uint32_t type = uint32_t(xenos::ShaderType::kVertex);
  const ShaderEntry& entry = shader_entries_[(vertex_program.hash + type) & (shader_entries_.size() - 1)];
  rg::SpirvShader* shader = entry.shader && entry.hash == vertex_program.hash && entry.type == type
                                ? entry.shader
                                : shaders_->Find(xenos::ShaderType::kVertex, vertex_program.hash);
  if (!shader) return;
  // RequestRanges refuses the whole request for one range out of guest memory.
  auto add = [&ranges](uint32_t start, uint32_t length) {
    if (length && start < rg::SharedMemory::kBufferSize && length <= rg::SharedMemory::kBufferSize - start) {
      ranges.emplace_back(start, length);
    }
  };
  // Vertices: as DrawInternal requests them.
  const rg::Shader::ConstantRegisterMap& constants = shader->GetConstantRegisterMap();
  for (uint32_t i = 0; i < std::size(constants.vertex_fetch_bitmap); ++i) {
    uint32_t bits = constants.vertex_fetch_bitmap[i];
    uint32_t bit;
    while (rex::bit_scan_forward(bits, &bit)) {
      bits &= ~(1u << bit);
      xenos::xe_gpu_vertex_fetch_t fetch = regs.GetVertexFetch(i * 32 + bit);
      if (fetch.type == xenos::FetchConstantType::kVertex) add(fetch.address << 2, fetch.size << 2);
    }
  }
  // Indices from memory: the range the primitive processor requests for them.
  auto initiator = regs.Get<reg::VGT_DRAW_INITIATOR>();
  if (initiator.source_select == xenos::SourceSelect::kDMA && initiator.num_indices) {
    uint32_t size_log2 = initiator.index_size == xenos::IndexFormat::kInt16 ? 1 : 2;
    uint32_t base = regs[rg::XE_GPU_REG_VGT_DMA_BASE] & ~((UINT32_C(1) << size_log2) - 1);
    add(base, uint32_t(initiator.num_indices) << size_log2);
  }
}

void DrawPath::UploadAhead(const std::vector<std::pair<uint32_t, uint32_t>>& ranges, uint32_t draws) {
  memory_->BeginWindow();
  if (ranges.empty()) return;
  memory_->RequestRanges(ranges.data(), ranges.size());
  ++stats_.ahead_batches;
  stats_.ahead_draws += draws;
}

void DrawPath::EndAheadWindow() {
  if (memory_) memory_->EndWindow();
}

void DrawPath::Draw(const StateTracker::Program& vertex_program, const StateTracker::Program& pixel_program,
                    std::span<const Copy> copies, const std::array<HostTarget*, 5>& targets, bool tiled) {
  ++stats_.draws;
  {  // NXR_SHADER_COUNTS=<first frame>,<frames> (perf-1219, a diagnosis aid): the draws of that window of presented
     // frames counted by vertex and pixel shader and first target's guest size, the busiest 48 logged once at its end.
    static const std::array<uint64_t, 2> window = [] {
      std::array<uint64_t, 2> w{0, 0};
      if (const char* v = std::getenv("NXR_SHADER_COUNTS")) {
        unsigned long long a = 0, b = 0;
        if (std::sscanf(v, "%llu,%llu", &a, &b) == 2) w = {a, b};
      }
      return w;
    }();
    if (window[1]) {
      static std::unordered_map<uint64_t, std::array<uint64_t, 4>> counts;  // key -> vs, ps, size, draws
      static bool told = false;
      const uint64_t frame = device_->frames_presented();
      if (frame >= window[0] && frame < window[0] + window[1]) {
        uint32_t size = 0;
        for (const HostTarget* t : targets)
          if (t) {
            size = (t->guest_width & 0xFFFF) << 16 | (t->guest_height & 0xFFFF);
            break;
          }
        const uint64_t key = vertex_program.hash * 0x9E3779B97F4A7C15ull ^ pixel_program.hash ^ (uint64_t(size) << 7);
        auto& c = counts[key];
        c[0] = vertex_program.hash, c[1] = pixel_program.hash, c[2] = size, ++c[3];
      } else if (frame >= window[0] + window[1] && !told) {
        told = true;
        std::vector<std::array<uint64_t, 4>> all;
        uint64_t total = 0;
        for (const auto& [k, c] : counts) all.push_back(c), total += c[3];
        std::sort(all.begin(), all.end(), [](const auto& a, const auto& b) { return a[3] > b[3]; });
        REXLOG_INFO("[native_x_renderer] shader counts (NXR_SHADER_COUNTS): frames {}..{}: {} draws, {:.1f} a frame, {} "
                    "kinds", window[0], window[0] + window[1] - 1, total, double(total) / double(window[1]), all.size());
        for (size_t i = 0; i < all.size() && i < 48; ++i)
          REXLOG_INFO("[native_x_renderer] shader counts: {:7.1f} a frame  VS {:016X} PS {:016X} target {}x{}",
                      double(all[i][3]) / double(window[1]), all[i][0], all[i][1], all[i][2] >> 16, all[i][2] & 0xFFFF);
      }
    }
  }
  ScopedRegisters overrides(*registers_);
  rg::RegisterFile& regs = *registers_;
  // Host targets have one sample (D60): the translated shaders (alpha to coverage) and the interpolation
  // are those of a surface without MSAA.
  overrides.Set(rg::XE_GPU_REG_RB_SURFACE_INFO, regs[rg::XE_GPU_REG_RB_SURFACE_INFO] & ~(3u << 16));
  if (tiled) {
    // The tile's window offset and scissor are in bin-predicated packets, which the tracker skips. The
    // host target holds every tile (D60): no offset, no window scissor (the screen scissor still applies).
    overrides.Set(rg::XE_GPU_REG_PA_SC_WINDOW_OFFSET, 0);
    overrides.Set(rg::XE_GPU_REG_PA_SC_WINDOW_SCISSOR_TL, regs[rg::XE_GPU_REG_PA_SC_WINDOW_SCISSOR_TL] & 0x80000000u);
    overrides.Set(rg::XE_GPU_REG_PA_SC_WINDOW_SCISSOR_BR, 0x2000u | (0x2000u << 16));
  }
  if (DrawInternal(vertex_program, pixel_program, copies, targets)) {
    ++stats_.drawn;
  }
}

// HideCrosshair (native_x_renderer.h): until when the crosshair sheet's HUD draws are left out.
namespace {
std::atomic<int64_t> g_hide_crosshair_until{0};  // steady clock ticks
}  // namespace
void RecordHideCrosshair() {
  g_hide_crosshair_until.store((std::chrono::steady_clock::now() + std::chrono::milliseconds(250)).time_since_epoch().count(),
                               std::memory_order_relaxed);
}
namespace {
// D168: the game's scoped picture by its shaders (the guest programs' hashes; one game, so one set), Battlefield 1943's
// with a sniper scope up: its composite of the zoomed view, which blacks out all but the round view (962547C8BB566F8B
// with 8DD620FF8D8BB8FA: every steady scoped frame, run v41scope16, 13 Nov 2026; the reticle comes later with the HUD),
// and the full screen pass of the scope's raise, after two at half size (589877255C25EA63: only while the scope comes
// up, runs v41scope5 to v41scope12). The same vertex shader draws the luminance chain's small targets, so only a draw of
// the output's size counts. NXR_SCOPE_MASK=<vs>:<ps>,... adds pairs (hex; research).
bool IsScopeMask(uint64_t vs, uint64_t ps) {
  struct Pair {
    uint64_t vs, ps;
  };
  static const std::vector<Pair> pairs = [] {
    std::vector<Pair> out = {{0x962547C8BB566F8Bull, 0x8DD620FF8D8BB8FAull}, {0x962547C8BB566F8Bull, 0x589877255C25EA63ull}};
    if (const char* v = std::getenv("NXR_SCOPE_MASK"); v && *v) {
      const std::string text = v;
      for (size_t pos = 0; pos < text.size();) {
        const size_t comma = std::min(text.find(',', pos), text.size());
        const std::string item = text.substr(pos, comma - pos);
        const size_t colon = item.find(':');
        Pair p{std::strtoull(item.substr(0, colon).c_str(), nullptr, 16),
               colon == std::string::npos ? 0 : std::strtoull(item.substr(colon + 1).c_str(), nullptr, 16)};
        if (p.vs) out.push_back(p);
        pos = comma + 1;
      }
      REXLOG_INFO("[native_x_renderer] scope: {} mask shader pairs with NXR_SCOPE_MASK's", out.size());
    }
    return out;
  }();
  for (const Pair& p : pairs)
    if (p.vs == vs && (p.ps == 0 || p.ps == ps)) return true;
  return false;
}

// The x and y extent of an inline draw's vertices (their first two floats, big-endian): lo x, hi x, lo y, hi y.
bool InlineExtent(std::span<const DrawPath::Copy> copies, uint32_t count, float out[4]) {
  if (!count || copies.size() != 1 || !copies[0].data || copies[0].size < count * 8) return false;
  const uint32_t stride = copies[0].size / count;
  out[0] = out[2] = 1e30f, out[1] = out[3] = -1e30f;
  for (uint32_t v = 0; v < count; ++v) {
    float xy[2];
    for (int i = 0; i < 2; ++i) {
      uint32_t word;
      std::memcpy(&word, copies[0].data + size_t(v) * stride + i * 4, 4);
      word = rex::byte_swap(word);
      std::memcpy(&xy[i], &word, 4);
    }
    out[0] = std::min(out[0], xy[0]), out[1] = std::max(out[1], xy[0]);
    out[2] = std::min(out[2], xy[1]), out[3] = std::max(out[3], xy[1]);
  }
  return out[0] <= out[1];
}

// D483: how a draw of the flags' cloth is drawn (native_x_renderer_flag_cloth): 0 as the game asks, 1 depth written
// where alpha >= 0.5, 2 that and not blended. Each mode it draws them in is logged once.
int FlagClothMode(uint64_t vs, uint64_t ps) {
  if (vs != 0x74C2EE64938F7712ull || ps != 0xE20CB2628975A77Dull) return 0;
  const std::string& mode = REXCVAR_GET(native_x_renderer_flag_cloth);
  const int m = mode == "solid" ? 2 : mode == "depth" ? 1 : 0;
  static int said = 0;
  if (m && said != m) {
    said = m;
    REXLOG_INFO("[native_x_renderer] flag cloth (D483): drawn {}", m == 2 ? "solid" : "with depth");
  }
  return m;
}

// D249: every distinct draw of the game's that one of our own rules leaves out (the own sky's, the crosshair's), logged
// once: the rule, its pixel and vertex shaders, vertex count and target size, so that a rule that takes more than it
// was meant to shows in any log (D243: the sky's took every map's tyre tracks). tools/skip_audit.py names each pixel
// shader's samplers and constants from the game's own constant tables and flags those that are not the sky's.
// The renderer's thread only; at most 300 lines a run.
void NoteRuleSkip(const char* rule, uint64_t ps, uint64_t vs, uint32_t vertices, uint32_t width, uint32_t height,
                  uint32_t since_dome) {
  static std::set<std::tuple<const char*, uint64_t, uint64_t, uint32_t>> seen;
  if (seen.size() >= 300 || !seen.insert({rule, ps, vs, vertices}).second) return;
  REXLOG_INFO("[native_x_renderer] rule skip: {}: PS {:016X} VS {:016X}, {} vertices, target {}x{}, {} draws after the "
              "sky dome (D249)",
              rule, ps, vs, vertices, width, height, int32_t(since_dome));
}

}  // namespace

// D422: what the houses' shared grey is in this draw: the roof's under its tiles, the frames' under their wood,
// else nothing.
template <typename Bindings>
uint8_t DrawPath::XmasHutGrey(const Bindings& bindings) {
  for (const auto& b : bindings) {
    const uint8_t k = guest_textures_->ChristmasKind(b.fetch_constant);
    if (k == kXmasHutRoofDf) return kXmasHutRoof;
    if (k == kXmasHutWoodDf) return kXmasHutTrim;
  }
  return 0;
}

// D423 (tests, NXR_XMAS_HUT_LOG): the air raid's bombers' matrices every 30 frames, and once each the draws with a
// rigid matrix within 60 m of where a bomber was the frame before (its parts, its bombs): their index counts, place
// in the bomber's own axes and textures' keys.
void DrawPath::XmasRaidLog(const rg::RegisterFile& regs, uint32_t index_count) {
  static std::vector<std::array<float, 12>> now, last;
  static uint64_t now_frame = 0, last_frame = 0;
  static std::set<uint64_t> told;
  const uint64_t frame = device_->frames_presented();
  if (frame != now_frame) {
    if (!now.empty()) last = now, last_frame = now_frame;
    now.clear();
    now_frame = frame;
  }
  float found[8][12];
  uint32_t reg[8], n = 0;
  for (uint32_t first = 0; first + 3 <= 64 && n < 8; ++first) {
    float w[12];
    std::memcpy(w, &regs[rg::XE_GPU_REG_SHADER_CONSTANT_000_X + first * 4], sizeof(w));
    bool rigid = true;
    for (int r = 0; r < 3 && rigid; ++r)
      for (int q = 0; q < 3 && rigid; ++q) {
        const float d = w[r * 4] * w[q * 4] + w[r * 4 + 1] * w[q * 4 + 1] + w[r * 4 + 2] * w[q * 4 + 2];
        rigid = std::abs(d - (r == q ? 1.0f : 0.0f)) < 0.02f;
      }
    if (!rigid || !(std::abs(w[3]) < 1e5f && std::abs(w[7]) < 1e5f && std::abs(w[11]) < 1e5f)) continue;
    reg[n] = first;
    std::memcpy(found[n++], w, sizeof(w));
    first += 2;
  }
  if (!n) return;
  if (xmas_bomber_now_ && frame % 30 == 0) {
    std::string all;
    for (uint32_t k = 0; k < n; ++k)
      all += fmt::format(" | c{}: {:.3f} {:.3f} {:.3f} {:.1f} / {:.3f} {:.3f} {:.3f} {:.1f} / {:.3f} {:.3f} {:.3f} {:.1f}", reg[k],
                         found[k][0], found[k][1], found[k][2], found[k][3], found[k][4], found[k][5], found[k][6],
                         found[k][7], found[k][8], found[k][9], found[k][10], found[k][11]);
    REXLOG_INFO("[native_x_renderer] Christmas raid (D423): frame {} bomber draw {} indices:{}", frame, index_count, all);
  }
  if (xmas_bomber_now_) {
    std::array<float, 12> m;
    std::memcpy(m.data(), found[0], sizeof(found[0]));
    now.push_back(m);
    if (frame % 30 == 0)
      REXLOG_INFO("[native_x_renderer] Christmas raid (D423): frame {} bomber {} ({} indices, {} rigid): rows {:.3f} {:.3f} "
                  "{:.3f} {:.1f} / {:.3f} {:.3f} {:.3f} {:.1f} / {:.3f} {:.3f} {:.3f} {:.1f}", frame, xmas_bomber_now_,
                  index_count, n, m[0], m[1], m[2], m[3], m[4], m[5], m[6], m[7], m[8], m[9], m[10], m[11]);
    return;
  }
  if (last.empty() || last_frame + 60 < frame) return;
  for (uint32_t k = 0; k < n; ++k) {
    const float* w = found[k];
    for (const auto& b : last) {
      const float d[3] = {w[3] - b[3], w[7] - b[7], w[11] - b[11]};
      if (d[0] * d[0] + d[1] * d[1] + d[2] * d[2] > 200.0f * 200.0f) continue;
      if (d[0] * d[0] + d[1] * d[1] + d[2] * d[2] < 2.0f * 2.0f) break;  // (the plane's own, or the camera's)
      const uint64_t id = (uint64_t(index_count) << 32) ^ (xmas_draw_key_n_ ? xmas_draw_keys_[0] : 0);
      if (told.size() < 120 && told.insert(id).second) {
        std::string keys;
        for (uint32_t t = 0; t < xmas_draw_key_n_; ++t)
          keys += fmt::format(" {:016X} ({} {}x{})", xmas_draw_keys_[t], xmas_draw_fwh_[t][0], xmas_draw_fwh_[t][1],
                              xmas_draw_fwh_[t][2]);
        // (the place in the bomber's axes: its rows are its x, y, z in the world's)
        const float lx = b[0] * d[0] + b[4] * d[1] + b[8] * d[2], ly = b[1] * d[0] + b[5] * d[1] + b[9] * d[2],
                    lz = b[2] * d[0] + b[6] * d[1] + b[10] * d[2];
        REXLOG_INFO("[native_x_renderer] Christmas raid (D423): near a bomber: {} indices at ({:.1f}, {:.1f}, {:.1f}) "
                    "in its axes, rigid {}, textures{}", index_count, lx, ly, lz, k, keys);
      }
      break;
    }
  }
}

// D422: whether this draw is at a building with rooms: a rigid matrix among its vertex shader's constants (c16 to
// c47, as D222's standing parts) whose place is within 0.75 m of one's.
bool DrawPath::XmasAtHut(const rg::RegisterFile& regs) {
  if (xmas_at_hut_ >= 0) return xmas_at_hut_ > 0;
  xmas_at_hut_ = 0;
  if (!xmas_hut_places_ || xmas_hut_places_->empty()) return false;
  const std::vector<float>& places = *xmas_hut_places_;
  for (uint32_t first = 16; first + 3 <= 48; ++first) {
    float w[12];
    std::memcpy(w, &regs[rg::XE_GPU_REG_SHADER_CONSTANT_000_X + first * 4], sizeof(w));
    bool rigid = true;
    for (int r = 0; r < 3 && rigid; ++r)
      for (int q = 0; q < 3 && rigid; ++q) {
        const float d = w[r * 4] * w[q * 4] + w[r * 4 + 1] * w[q * 4 + 1] + w[r * 4 + 2] * w[q * 4 + 2];
        rigid = std::abs(d - (r == q ? 1.0f : 0.0f)) < 0.02f;
      }
    if (!rigid) continue;
    for (size_t i = 0; i + 2 < places.size(); i += 3) {
      const float dx = w[3] - places[i], dy = w[7] - places[i + 1], dz = w[11] - places[i + 2];
      if (dx * dx + dy * dy + dz * dz < 0.75f * 0.75f) return (xmas_at_hut_ = 1) > 0;
    }
    first += 2;  // (its three rows)
  }
  return false;
}

bool DrawPath::DrawInternal(const StateTracker::Program& vertex_program, const StateTracker::Program& pixel_program,
                            std::span<const Copy> copies, const std::array<HostTarget*, 5>& targets) {
  const rg::RegisterFile& regs = *registers_;
  Recorder& recorder = device_->recorder();
  const uint64_t copies_at_start = memory_->copies();  // D98
  DrawProfileLog(device_->frames_presented());  // (opt-win: NXR_DRAW_PROFILE)
  DrawProfile profile;
  xmas_on_ = ChristmasOn();  // D416
  snow_grass_on_ = SnowGrassOn();  // D428
  xmas_kind_now_ = 0;
  xmas_head_now_ = 0;  // D421
  xmas_at_hut_ = -1;  // D422
  xmas_bomber_now_ = 0, xmas_draw_key_n_ = 0, xmas_bomb_now_ = false;  // D423

  xenos::EDRAMMode edram_mode = regs.Get<reg::RB_MODECONTROL>().edram_mode;
  if (edram_mode != xenos::EDRAMMode::kColorDepth && edram_mode != xenos::EDRAMMode::kDepthOnly) return false;

  // Shaders.
  // A program the SDK cannot analyze: where it came from, once (bring-up diagnostics).
  auto log_bad_program = [](const char* stage, const StateTracker::Program& program) {
    std::string dwords;
    for (size_t i = 0; i < program.ucode.size() && i < 512; ++i) {
      dwords += fmt::format(" {:08X}", rex::byte_swap(program.ucode[i]));
    }
    REXLOG_ERROR("[native_x_renderer] the {} program came from {} at {:#x} (packet {:#x}) in {}:{}", stage,
                 program.immediate ? "IM_LOAD_IMMEDIATE" : "IM_LOAD", program.address, program.packet,
                 CallName(program.loaded_by), dwords);
  };
  if (vertex_program.ucode.empty()) return false;
  bool new_failure = false;
  rg::SpirvShader* vertex_shader = FindShader(xenos::ShaderType::kVertex, vertex_program, &new_failure);
  if (!vertex_shader) {
    if (new_failure) log_bad_program("vertex", vertex_program);
    ++stats_.failed;
    return false;
  }
  if (vertex_shader->GetMemExportEMWritten()) {
    NATIVE_X_RENDERER_WARN_ONCE("[native_x_renderer] a vertex shader uses memory export: not supported yet");
    return false;
  }
  bool polygonal = draw_util::IsPrimitivePolygonal(regs);
  if (!draw_util::IsRasterizationPotentiallyDone(regs, polygonal)) return false;
  rg::SpirvShader* pixel_shader = nullptr;
  if (edram_mode == xenos::EDRAMMode::kColorDepth) {
    if (!pixel_program.ucode.empty()) {
      pixel_shader = FindShader(xenos::ShaderType::kPixel, pixel_program, &new_failure);
      if (!pixel_shader) {
        if (new_failure) log_bad_program("pixel", pixel_program);
        ++stats_.failed;
        return false;
      }
      if (pixel_shader->GetMemExportEMWritten()) {
        NATIVE_X_RENDERER_WARN_ONCE("[native_x_renderer] a pixel shader uses memory export: not supported yet");
        return false;
      }
      if (!draw_util::IsPixelShaderNeededWithRasterization(*pixel_shader, regs)) pixel_shader = nullptr;
    }
  }
  // D168: while the picture in picture scope watches (SetScopeFrame), the game's own scope mask pass is noticed (the
  // scope's pass follows it); with the research log, each draw after the composite is named.
  if (scope_watch_ || scope_log_) {
    const HostTarget* target = nullptr;
    for (HostTarget* t : targets)
      if (t) {
        target = t;
        break;
      }
    if (scope_log_ && ++scope_logged_ <= 400) {
      float e[4];
      const bool extent = InlineExtent(copies, regs[rg::XE_GPU_REG_VGT_DRAW_INITIATOR] >> 16, e);
      REXLOG_INFO("[native_x_renderer] scope research, {}: vs {:016X} ps {:016X}, {} vertices{}, target {}x{} ({}), depth "
                  "{}{}, blend {:08X}{}",
                  scope_log_ == 2 ? "scoped" : scope_log_ == 3 ? "after the present" : "not scoped",
                  vertex_program.hash, pixel_program.hash, regs[rg::XE_GPU_REG_VGT_DRAW_INITIATOR] >> 16,
                  copies.empty() ? "" : " inline", target ? target->guest_width : 0, target ? target->guest_height : 0,
                  fmt::ptr(target), regs.Get<reg::RB_DEPTHCONTROL>().z_enable ? "tested" : "off",
                  regs.Get<reg::RB_DEPTHCONTROL>().z_write_enable ? " written" : "",
                  regs[rg::XE_GPU_REG_RB_BLENDCONTROL0],
                  extent ? fmt::format(", x {:.1f}..{:.1f} y {:.1f}..{:.1f}", e[0], e[1], e[2], e[3]) : "");
    }
    if (scope_watch_ && target && target->guest_width == jitter_size_[0] && target->guest_height == jitter_size_[1] &&
        IsScopeMask(vertex_program.hash, pixel_program.hash))
      scope_mask_drawn_ = true;
  }
  reg::RB_DEPTHCONTROL depth_control = draw_util::GetNormalizedDepthControl(regs);
  // D483: the flags' cloth writes depth (its alpha cut at 0.5 in FillSystemConstants).
  const int flag_cloth = pixel_shader ? FlagClothMode(vertex_shader->GetUcodeDataHash(), pixel_shader->GetUcodeDataHash()) : 0;
  if (flag_cloth && depth_control.z_enable) depth_control.z_write_enable = 1;
  uint32_t param_gen_position = UINT32_MAX;
  uint32_t interpolator_mask =
      pixel_shader ? vertex_shader->GetWritesInterpolators() &
                         pixel_shader->GetInterpolatorInputMask(regs.Get<reg::SQ_PROGRAM_CNTL>(),
                                                                regs.Get<reg::SQ_CONTEXT_MISC>(), param_gen_position)
                   : 0;

  profile.Mark(kStepPrimitives);
  // Primitives and indices (this may upload the index range).
  rg::PrimitiveProcessor::ProcessingResult primitives;
  if (!primitives_->Process(primitives)) {
    NATIVE_X_RENDERER_WARN_ONCE("[native_x_renderer] primitive processing failed (primitive type {})",
            uint32_t(regs.Get<reg::VGT_DRAW_INITIATOR>().prim_type));
    ++stats_.failed;
    return false;
  }
  static int32_t logged_draws = 0;
  if (logged_draws < REXCVAR_GET(native_x_renderer_draw_log)) {
    ++logged_draws;
    REXLOG_INFO("[native_x_renderer] draw {}: VGT_DRAW_INITIATOR {:08X} DMA base {:08X} size {:08X}; guest {} x{} -> host {} x{}, "
                "index buffer type {}, VS type {}, VS {:016X} PS {:016X}",
                logged_draws, regs[rg::XE_GPU_REG_VGT_DRAW_INITIATOR], regs[rg::XE_GPU_REG_VGT_DMA_BASE],
                regs[rg::XE_GPU_REG_VGT_DMA_SIZE], uint32_t(primitives.guest_primitive_type),
                primitives.guest_draw_vertex_count, uint32_t(primitives.host_primitive_type),
                primitives.host_draw_vertex_count, uint32_t(primitives.index_buffer_type),
                uint32_t(primitives.host_vertex_shader_type), vertex_shader->GetUcodeDataHash(),
                pixel_shader ? pixel_shader->GetUcodeDataHash() : 0);
  }
  {
    // Bring-up aids (environment, read once): NXR_DRAWS_AFTER_S=<s> logs 2600 draws (two frames of a busy view) from that many seconds after the
    // first one, with their targets; NXR_SKIP_VS=<hash>[,<hash>...] skips the draws with those vertex shaders.
    static const double after_s = [] {
      const char* v = std::getenv("NXR_DRAWS_AFTER_S");
      return v && *v ? std::atof(v) : -1.0;
    }();
    static const std::vector<uint64_t> skip = [] {
      std::vector<uint64_t> out;
      if (const char* v = std::getenv("NXR_SKIP_VS")) {
        for (const char* q = v; *q;) {
          char* e = nullptr;
          uint64_t h = std::strtoull(q, &e, 16);
          if (e == q) break;
          out.push_back(h);
          q = *e == ',' ? e + 1 : e;
        }
      }
      return out;
    }();
    const uint64_t vs_hash = vertex_shader->GetUcodeDataHash();
    // The draws that follow a moment the renderer names (DumpNextDraws): the same line for each.
    if (g_dump_next_draws.load(std::memory_order_relaxed) > 0) {
      const int left = g_dump_next_draws.fetch_sub(1, std::memory_order_relaxed);
      REXLOG_INFO("[native_x_renderer] next draw {}: prim {} count {} index type {}; VS {:016X} PS {:016X}; surface "
                  "{:08X} color {:08X} depth {:08X} modecontrol {:08X} depthcontrol {:08X} blend {:08X}",
                  left, uint32_t(primitives.guest_primitive_type), primitives.guest_draw_vertex_count,
                  uint32_t(primitives.index_buffer_type), vs_hash, pixel_shader ? pixel_shader->GetUcodeDataHash() : 0,
                  regs[0x2000], regs[0x2001], regs[0x2002], regs[0x2208], regs[0x2200], regs[0x2201]);
    }
    if (after_s >= 0) {
      static const auto first = std::chrono::steady_clock::now();
      static int dumped = 0;
      if (dumped < 2600 && std::chrono::duration<double>(std::chrono::steady_clock::now() - first).count() > after_s) {
        ++dumped;
        float vp[4];
        std::memcpy(vp, &regs[0x210F], sizeof(vp));
        REXLOG_INFO("[native_x_renderer] draw dump {}: prim {} count {} index type {}; VS {:016X} PS {:016X}; surface "
                    "{:08X} color {:08X} depth {:08X} modecontrol {:08X} depthcontrol {:08X} blend {:08X} colorcontrol "
                    "{:08X}; scissor {:08X} {:08X}; viewport scale {:.1f} {:.1f} offset {:.1f} {:.1f}",
                    dumped, uint32_t(primitives.guest_primitive_type), primitives.guest_draw_vertex_count,
                    uint32_t(primitives.index_buffer_type), vs_hash, pixel_shader ? pixel_shader->GetUcodeDataHash() : 0,
                    regs[0x2000], regs[0x2001], regs[0x2002], regs[0x2208], regs[0x2200], regs[0x2201], regs[0x2202],
                    regs[0x2081], regs[0x2082], vp[0], vp[2], vp[1], vp[3]);
      }
    }
    // NXR_DUMP_VS=<hash>: that vertex shader's microcode (the SDK's disassembly) and the fetch constants of its first
    // draw, logged once.
    static const uint64_t dump_vs = [] {
      const char* v = std::getenv("NXR_DUMP_VS");
      return v && *v ? std::strtoull(v, nullptr, 16) : uint64_t(0);
    }();
    static bool dumped_vs = false;
    if (dump_vs && vs_hash == dump_vs && !dumped_vs) {
      dumped_vs = true;
      REXLOG_INFO("[native_x_renderer] VS {:016X} disassembly:\n{}", vs_hash, vertex_shader->GetUcodeDisassembly());
      if (pixel_shader)
        REXLOG_INFO("[native_x_renderer] its PS {:016X} disassembly:\n{}", pixel_shader->GetUcodeDataHash(),
                    pixel_shader->GetUcodeDisassembly());
      std::string fetch;
      for (uint32_t i = 0; i < 32 * 6; ++i) {
        if (i % 6 == 0) fetch += fmt::format("\n  fetch {:2}:", i / 6);
        fetch += fmt::format(" {:08X}", regs[0x4800 + i]);
      }
      REXLOG_INFO("[native_x_renderer] its fetch constants:{}", fetch);
      const auto& map = vertex_shader->GetConstantRegisterMap();
      std::string used;
      for (uint32_t i = 0; i < std::size(map.vertex_fetch_bitmap); ++i) {
        used += fmt::format(" {:08X}", map.vertex_fetch_bitmap[i]);
        for (uint32_t bit = 0; bit < 32; ++bit) {
          if (!(map.vertex_fetch_bitmap[i] >> bit & 1)) continue;
          const auto f = regs.GetVertexFetch(i * 32 + bit);
          used += fmt::format(" [vf{} type {} address {:08X} size {} endian {}]", i * 32 + bit, uint32_t(f.type),
                              f.address << 2, f.size << 2, uint32_t(f.endian));
        }
      }
      REXLOG_INFO("[native_x_renderer] its vertex fetch bitmap:{}; textures used {:08X}", used,
                  vertex_shader->GetUsedTextureMaskAfterTranslation());
    }
    // NXR_VS_CONSTANTS=<hash> (a bring-up aid): the first draw a frame with that vertex shader: whether its vertex
    // float constants (c0 to c255) differ from the last frame's, counted and logged every 600 frames (an animation
    // that steps at the game's 30 Hz tick shows as changes on about a third of the frames at 110 FPS).
    {
      static const uint64_t watch_vs = [] {
        const char* v = std::getenv("NXR_VS_CONSTANTS");
        return v && *v ? std::strtoull(v, nullptr, 16) : uint64_t(0);
      }();
      static uint64_t frame_seen = ~0ull;
      static uint32_t frames = 0, changed = 0;
      static std::array<uint32_t, 256 * 4> last{};
      static std::array<uint32_t, 256> counts{};
      if (watch_vs && vs_hash == watch_vs && frame_seen != device_->frames_presented()) {
        frame_seen = device_->frames_presented();
        const uint32_t* c = &regs[rg::XE_GPU_REG_SHADER_CONSTANT_000_X];
        bool any = false;
        for (uint32_t i = 0; i < 256; ++i) {
          if (std::memcmp(&c[i * 4], &last[i * 4], 16)) ++counts[i], any = true;
        }
        std::memcpy(last.data(), c, sizeof(last));
        // NXR_VS_CONSTANT_TRACE=<register>: that register and the next two (a bone's rows), every frame, for 1500 frames.
        {
          static const int trace_reg = [] {
            const char* v = std::getenv("NXR_VS_CONSTANT_TRACE");
            return v && *v ? std::atoi(v) : -1;
          }();
          static uint32_t traced = 0;
          if (trace_reg >= 0 && trace_reg < 254 && traced < 1500) {
            ++traced;
            float f[12];
            for (int k = 0; k < 12; ++k) {
              uint32_t u = c[trace_reg * 4 + k];
              std::memcpy(&f[k], &u, 4);
            }
            REXLOG_INFO("[native_x_renderer] VS constant trace: frame {} c{} {:.5f} {:.5f} {:.5f} {:.5f} | {:.5f} {:.5f} {:.5f} {:.5f} "
                        "| {:.5f} {:.5f} {:.5f} {:.5f}",
                        frame_seen, trace_reg, f[0], f[1], f[2], f[3], f[4], f[5], f[6], f[7], f[8], f[9], f[10], f[11]);
          }
        }
        ++frames;
        if (any) ++changed;
        if (frames == 600) {
          std::string per;
          for (uint32_t i = 0; i < 256; ++i)
            if (counts[i]) per += fmt::format(" c{}:{}", i, counts[i]);
          REXLOG_INFO("[native_x_renderer] VS {:016X} constants: changed on {} of {} frames; per register:{}", watch_vs,
                      changed, frames, per);
          frames = changed = 0;
          counts.fill(0);
        }
      }
    }
    // NXR_PS_LIST=<seconds> (a diagnosis aid): every pixel shader drawn in one frame that many seconds after the first
    // draw, with its draw count, logged once.
    if (pixel_shader) {
      static const double list_at = [] {
        const char* v = std::getenv("NXR_PS_LIST");
        return v && *v ? std::atof(v) : -1.0;
      }();
      if (list_at >= 0) {
        static const auto since = std::chrono::steady_clock::now();
        static uint64_t list_frame = 0;
        static bool listed = false;
        static std::vector<std::pair<uint64_t, int>> seen;
        const uint64_t now_frame = device_->frames_presented();
        if (!listed && std::chrono::duration<double>(std::chrono::steady_clock::now() - since).count() >= list_at) {
          if (!list_frame) list_frame = now_frame + 1;
          if (now_frame == list_frame) {
            const uint64_t h = pixel_shader->GetUcodeDataHash();
            auto it = std::find_if(seen.begin(), seen.end(), [h](const auto& s) { return s.first == h; });
            if (it == seen.end()) seen.push_back({h, 1});
            else ++it->second;
          } else if (now_frame > list_frame) {
            listed = true;
            std::string out;
            for (const auto& [h, n] : seen) {
              out += fmt::format(" {:016X}x{}", h, n);
            }
            REXLOG_INFO("[native_x_renderer] pixel shaders of frame {} ({}):{}", list_frame,
                        seen.size(), out);
          }
        }
      }
    }
    // NXR_DUMP_PS=<hash>[,<hash>...]: those pixel shaders' microcode, each logged once, when first drawn.
    static std::vector<uint64_t> dump_ps = [] {
      std::vector<uint64_t> out;
      if (const char* v = std::getenv("NXR_DUMP_PS")) {
        for (const char* q = v; *q;) {
          char* e = nullptr;
          const uint64_t h = std::strtoull(q, &e, 16);
          if (e == q) break;
          out.push_back(h);
          q = *e == ',' ? e + 1 : e;
        }
      }
      return out;
    }();
    if (!dump_ps.empty() && pixel_shader) {
      const auto it = std::find(dump_ps.begin(), dump_ps.end(), pixel_shader->GetUcodeDataHash());
      if (it != dump_ps.end()) {
        REXLOG_INFO("[native_x_renderer] PS {:016X} (VS {:016X}) disassembly:\n{}", *it, vs_hash,
                    pixel_shader->GetUcodeDisassembly());
        dump_ps.erase(it);
      }
    }
    if (std::find(skip.begin(), skip.end(), vs_hash) != skip.end()) return false;
    // NXR_AB_SKIP_VS=<hash>[,<hash>...] (a diagnosis aid, 0.4.8.6 horizon-0486): the draws with those vertex shaders
    // left out in every other period of NXR_AB_PERIOD presented frames (default 60), as NXR_AB_OFF does for passes.
    {
      static const std::vector<uint64_t> ab_skip = [] {
        std::vector<uint64_t> out;
        if (const char* v = std::getenv("NXR_AB_SKIP_VS")) {
          for (const char* q = v; *q;) {
            char* e = nullptr;
            uint64_t h = std::strtoull(q, &e, 16);
            if (e == q) break;
            out.push_back(h);
            q = *e == ',' ? e + 1 : e;
          }
        }
        return out;
      }();
      static const uint64_t ab_period = [] {
        const char* n = std::getenv("NXR_AB_PERIOD");
        return uint64_t(n && *n ? std::max(1, std::atoi(n)) : 60);
      }();
      if (!ab_skip.empty() && (device_->frames_presented() / ab_period) % 2 == 1 &&
          std::find(ab_skip.begin(), ab_skip.end(), vs_hash) != ab_skip.end())
        return false;
      // NXR_AB_SKIP_DYN=1: the same for every draw whose vertex shader indexes its float constants by register
      // (c[a0 + n]: the skinned models' bone palettes); each such shader logged once (at most 64).
      static const bool ab_dyn = [] {
        const char* v = std::getenv("NXR_AB_SKIP_DYN");
        return v && *v == '1';
      }();
      if (ab_dyn && vertex_shader->GetConstantRegisterMap().float_dynamic_addressing) {
        static std::set<uint64_t> said;
        if (said.size() < 64 && said.insert(vs_hash).second)
          REXLOG_INFO("[native_x_renderer] dynamic constants VS {:016X} (PS {:016X}), {} vertices", vs_hash,
                      pixel_shader ? pixel_shader->GetUcodeDataHash() : 0, primitives.guest_draw_vertex_count);
        if ((device_->frames_presented() / ab_period) % 2 == 1) return false;
      }
      // NXR_AB_BITS_DYN=1 (the same, to name the shader in one run): the phase (presented frames / NXR_AB_PERIOD) % 12
      // = 2 b + v leaves out the dynamically indexed draws whose vertex shader hash has bit b equal to v (b 0 to 5). A
      // band from one shader then shows in only one phase of each pair: its six low hash bits. Each such shader logged
      // once with its hash's low bits (at most 256).
      static const bool ab_bits = [] {
        const char* v = std::getenv("NXR_AB_BITS_DYN");
        return v && *v == '1';
      }();
      if (ab_bits && vertex_shader->GetConstantRegisterMap().float_dynamic_addressing) {
        static std::set<uint64_t> said;
        if (said.size() < 256 && said.insert(vs_hash).second)
          REXLOG_INFO("[native_x_renderer] bits dyn VS {:016X} low bits {:02X} (PS {:016X}), {} vertices", vs_hash,
                      uint32_t(vs_hash & 63), pixel_shader ? pixel_shader->GetUcodeDataHash() : 0,
                      primitives.guest_draw_vertex_count);
        const uint64_t phase = (device_->frames_presented() / ab_period) % 12;
        if (((vs_hash >> (phase / 2)) & 1) == (phase & 1)) return false;
      }
    }
    // NXR_SKIP_PS=<hash>[,<hash>...]: the same by pixel shader.
    static const std::vector<uint64_t> skip_ps = [] {
      std::vector<uint64_t> out;
      if (const char* v = std::getenv("NXR_SKIP_PS")) {
        for (const char* q = v; *q;) {
          char* e = nullptr;
          uint64_t h = std::strtoull(q, &e, 16);
          if (e == q) break;
          out.push_back(h);
          q = *e == ',' ? e + 1 : e;
        }
      }
      return out;
    }();
    if (pixel_shader && std::find(skip_ps.begin(), skip_ps.end(), pixel_shader->GetUcodeDataHash()) != skip_ps.end())
      return false;
  }
  // Battlefield 1943's sky (runs sky4 to skyB, Wake Island, 14 Nov 2026), drawn after the view's opaque draws in
  // layers (what was taken for a haze over it, 0365AC9437C0240E, is the terrain's tyre tracks: D243), the sky dome
  // (8ABF56776060E64C: six draws of 7,000 to 8,000 vertices; E059F66662ECF0A4 draws the same into the half size
  // effects layer, which is laid back over the picture), a tint added over it (471C5A0705715DB7, 240 vertices) and
  // its painted clouds as sprites (E20CB2628975A77D). With a sky of the renderer's own (sky.h) none is drawn; the
  // last two only into a target of the output's size (the effects layer keeps what else they may draw there).
  if (vertex_shader->GetUcodeDataHash() == 0x00AB67BFF5297087ull) {  // the sky dome: its camera (DomeCamera)
    if (before_sky_dome_ && before_sky_dome_frame_ != device_->frames_presented()) {  // D829
      before_sky_dome_frame_ = device_->frames_presented();
      before_sky_dome_();
      TargetsChanged();
    }
    std::memcpy(dome_m_, &regs[rg::XE_GPU_REG_SHADER_CONSTANT_000_X], sizeof(dome_m_));
    dome_frame_ = device_->frames_presented();
  }
  {  // NXR_SKY_PHASE_LOG=1 (a diagnosis aid): each pixel shader drawn just before or after the sky dome's draws (the
     // 8 before, the 24 after), once, with its vertex shader, its vertices and whether its target is the output's size:
     // the sky's shaders on every map and their variants on frames with an effect (D179, D201).
    static const bool on = std::getenv("NXR_SKY_PHASE_LOG") != nullptr;
    if (on && pixel_shader) {
      struct Seen {
        uint64_t ps = 0, vs = 0;
        uint32_t vertices = 0;
        bool full = false;
      };
      static Seen ring[8];
      static uint32_t ring_n = 0;
      static int after = 0;
      static std::set<std::pair<uint64_t, uint64_t>> said;
      const Seen s{pixel_shader->GetUcodeDataHash(), vertex_shader->GetUcodeDataHash(), primitives.host_draw_vertex_count,
                   targets[0] && targets[0]->guest_width == jitter_size_[0] &&
                       targets[0]->guest_height == jitter_size_[1]};
      auto say = [&](const Seen& x, const char* when) {
        if (x.ps && said.insert({x.ps, x.vs}).second)
          REXLOG_INFO("[native_x_renderer] sky phase: pixel shader {:016X} vertex shader {:016X}, {} vertices, {} "
                      "target, {} the dome (frame {})",
                      x.ps, x.vs, x.vertices, x.full ? "an output sized" : "another", when, device_->frames_presented());
      };
      if (s.vs == 0x00AB67BFF5297087ull) {
        for (uint32_t i = 0; i < 8; ++i) say(ring[(ring_n + i) % 8], "before");
        after = 24;
      } else if (after > 0) {
        --after;
        say(s, "after");
      }
      ring[ring_n++ % 8] = s;
    }
  }
  // NXR_AFTER_SEA=<seconds> (a diagnosis aid, the beach's wash): from that many seconds after the first draw, in one
  // frame, the 80 draws after the sea's first, whatever their target or depth test: shaders, vertices, target size, the
  // depth control and blend control words, and the first texture each samples.
  {
    static const double after_sea_at = [] {
      const char* v = std::getenv("NXR_AFTER_SEA");
      return v && *v ? std::atof(v) : -1.0;
    }();
    if (after_sea_at >= 0 && pixel_shader) {
      static const auto since = std::chrono::steady_clock::now();
      static int left = -1;
      static bool done = false;
      if (!done && left < 0 && IsSeaShader(pixel_shader->GetUcodeDataHash()) &&
          std::chrono::duration<double>(std::chrono::steady_clock::now() - since).count() >= after_sea_at) {
        left = 80;
      }
      if (left > 0) {
        --left;
        if (!left) done = true;
        std::string tex = "none";
        if (const uint32_t mask = pixel_shader->GetUsedTextureMaskAfterTranslation()) {
          const auto f = regs.GetTextureFetch(uint32_t(std::countr_zero(mask)));
          tex = fmt::format("f{} fmt {} {}x{} at {:08X}{}", std::countr_zero(mask), uint32_t(f.format),
                            uint32_t(f.size_2d.width) + 1, uint32_t(f.size_2d.height) + 1, uint32_t(f.base_address),
                            textures_->Resolved(f) ? " (a resolve)" : "");
        }
        REXLOG_INFO("[native_x_renderer] after sea {}: VS {:016X} PS {:016X} {} vertices, target {}x{}, depth control "
                    "{:08X}, blend control {:08X}, texture {}",
                    80 - left, vertex_shader->GetUcodeDataHash(), pixel_shader->GetUcodeDataHash(),
                    primitives.host_draw_vertex_count, targets[0] ? targets[0]->guest_width : 0,
                    targets[0] ? targets[0]->guest_height : 0, regs.values[rg::XE_GPU_REG_RB_DEPTHCONTROL],
                    regs.values[rg::XE_GPU_REG_RB_BLENDCONTROL0], tex);
      }
    }
  }
  // D201: the draws since the sky dome's in this frame (the sky's tint and painted clouds come right after it).
  static uint32_t draws_since_dome = ~0u;
  if (vertex_shader->GetUcodeDataHash() == 0x00AB67BFF5297087ull) {
    draws_since_dome = 0;
  } else if (draws_since_dome != ~0u) {
    ++draws_since_dome;
  }
  // NXR_SKY_KEEP_PS=<hash>,<hash>... (a diagnosis aid, D312): these pixel shaders are drawn whatever the own sky's
  // rules below say, to tell a sky draw from something else drawn with a sky shader's look (the beach's wash).
  static const std::set<uint64_t> sky_keep_ps = [] {
    std::set<uint64_t> keep;
    if (const char* v = std::getenv("NXR_SKY_KEEP_PS"))
      for (const char* c = v; *c;) {
        char* end = nullptr;
        const uint64_t h = std::strtoull(c, &end, 16);
        if (end == c) break;
        keep.insert(h);
        c = *end ? end + 1 : end;
      }
    return keep;
  }();
  draw_output_sized_ = targets[0] && targets[0]->guest_width == jitter_size_[0] &&
                       targets[0]->guest_height == jitter_size_[1];  // D672
  if (skip_game_sky_ && pixel_shader && !sky_keep_ps.count(pixel_shader->GetUcodeDataHash())) {
    const uint64_t ps = pixel_shader->GetUcodeDataHash();
    const uint64_t vs = vertex_shader->GetUcodeDataHash();
    const uint32_t vertices = primitives.host_draw_vertex_count;
    const bool full_size = targets[0] && targets[0]->guest_width == jitter_size_[0] &&
                           targets[0]->guest_height == jitter_size_[1];
    // D201: the vertex shaders and vertex counts of the sky's tint and painted clouds as the known pixel shaders below
    // draw them (Guadalcanal's tint 1CE8C9384750D860: vertex shader 65BD09519504B2B5, 240 vertices; run gfire1).
    static std::set<std::pair<uint64_t, uint32_t>> sky_shapes;
    static std::set<uint64_t> said_variant;
    auto note = [&](const char* rule) {  // D249
      NoteRuleSkip(rule, ps, vs, vertices, targets[0] ? targets[0]->guest_width : 0,
                   targets[0] ? targets[0]->guest_height : 0, draws_since_dome);
    };
    auto sky_shape = [&](const char* rule) {
      note(rule);
      if (full_size && sky_shapes.size() < 64) sky_shapes.insert({vs, vertices});
      return false;
    };
    // D243: not 0365AC9437C0240E nor 38DEA3BE39271907, taken for the sky's haze (drawn before the dome, 180 to 1,500
    // vertices, blended): by the game's own constant tables the first is the terrain's tyre tracks (the outdoor light,
    // the sun's shadow map, the heightmap, six textures with the tread, the dynamic mask's tile and indirection maps),
    // the second samples three textures as Wake Island's track strips do (617653D17C0D6DD5). Skipped, every map's tyre
    // tracks were missing with the renderer's own sky on (the user, 24 Nov 2026: "all the tire tracks are perfect in
    // the SDK renderer"; RenderDoc at flag A: the SDK's eight blended terrain draws over the sand, ours none).
    if (ps == 0x8ABF56776060E64Cull || ps == 0xE059F66662ECF0A4ull) {
      note("the game's sky dome (D179)");
      return false;
    }
    // 10FA030CD9308DE2: the tint's shader in frames with an effect drawn (a muzzle flash, an explosion: the game then
    // draws this part of its sky with other shaders, runs skyfx_n8): left drawn, the game's own sky and painted clouds
    // came back over the renderer's for as long as the effect ("when shooting and explosions trigger, they hide our sky
    // and show the original sky", the user, 16 Nov 2026).
    // D249: E20CB2628975A77D, the painted clouds' sprites, is also the effects' particle shader (D195), so it was checked:
    // at the output's size its draws come from 2 to 64 draws after the dome, all with one texture, each map's sky sheet
    // (format 59, 2048 x 1024; runs skipe_m0 to m3, NXR_E20C_LOG), and drawn they change nothing seen (the effects draw
    // into the half size effects layer, which this leaves).
    // D311: no longer passed over by default: the boats' wake trails draw with the same shader and the same sky sheet at
    // the output's size, 25 to 38 draws after the dome (a ribbon growing 6 vertices a step while the boat moves), and
    // were missing on Wake Island. NXR_SKY_SPRITES_NEAR=<n> (a diagnosis aid) passes over those within n draws after
    // the dome, as before.
    static const uint32_t sprites_near = [] {
      const char* v = std::getenv("NXR_SKY_SPRITES_NEAR");
      return v && *v ? uint32_t(std::atoi(v)) : 0u;
    }();
    // NXR_E20C_LOG=1 (a diagnosis aid, D249): each distinct first texture E20CB2628975A77D draws with at the output's
    // size, with how many draws after the dome: the clouds' sprites and the effects' textures told apart.
    static const bool e20c_log = std::getenv("NXR_E20C_LOG") != nullptr;
    if (e20c_log && ps == 0xE20CB2628975A77Dull && full_size) {
      if (const uint32_t mask = pixel_shader->GetUsedTextureMaskAfterTranslation()) {
        const auto f = regs.GetTextureFetch(uint32_t(std::countr_zero(mask)));
        const uint32_t since = std::min<uint32_t>(draws_since_dome, 999);
        static std::set<std::tuple<uint32_t, uint32_t, uint32_t, uint32_t, uint32_t>> said;
        if (said.size() < 400 && said.insert({uint32_t(f.format), uint32_t(f.size_2d.width) + 1,
                                              uint32_t(f.size_2d.height) + 1, uint32_t(f.base_address), since})
                                     .second)
          REXLOG_INFO("[native_x_renderer] E20C: texture format {} {}x{} at {:08X}, {} draws after the dome, {} "
                      "vertices",
                      uint32_t(f.format), uint32_t(f.size_2d.width) + 1, uint32_t(f.size_2d.height) + 1,
                      uint32_t(f.base_address), since, vertices);
      }
    }
    if ((ps == 0x471C5A0705715DB7ull || ps == 0x10FA030CD9308DE2ull ||
         (ps == 0xE20CB2628975A77Dull && sprites_near && draws_since_dome <= sprites_near)) &&
        full_size) {
      return sky_shape("Wake Island's sky tint and painted clouds (D179, D201)");
    }
    // Guadalcanal's, Iwo Jima's and Coral Sea's sky (runs map2_night, map3_night, 17 Nov 2026: the game's painted
    // sunset and clouds over the renderer's night): the same dome, but its tint by 1106AB346E573399 (240 vertices)
    // and its painted clouds by 3206097F1E8CC042 (vertex shader 63302D0C99305DF8, batches of 396 and 576 vertices).
    // Guadalcanal's tint and painted clouds: EE301688055DFECB and 1CE8C9384750D860 (run map1_skip: with them and its
    // haze skipped, the renderer's night sky and clouds; drawn, the game's daylit blue and clouds at 21 h).
    // 062964B870D68445: Guadalcanal's tint in frames with an effect, as 10FA030CD9308DE2 is Wake's (run gfire1: the
    // game's daylit blue sky and painted clouds round the renderer's night sky while firing at 21 h; the user, 19 Nov
    // 2026: "The bug with gunshots and explosions that I thought we fixed is happening on Guadalcanal").
    // D312: not EE301688055DFECB nor 3206097F1E8CC042: with vertex shader 63302D0C99305DF8 (batches of 396 and 576
    // vertices) they are the beach's wash (the level's wake_1 and wake_2 objects), the first on Wake Island and
    // Guadalcanal, the second on Iwo Jima and Coral Sea, not sky draws; skipped, the wash was missing on every map.
    if ((ps == 0x1106AB346E573399ull || ps == 0x1CE8C9384750D860ull || ps == 0x062964B870D68445ull) && full_size) {
      return sky_shape("the other maps' sky tint and painted clouds (D179, D201)");
    }
    // D201: any other pixel shader drawing a sky shape (a known tint's or painted clouds' vertex shader and vertex
    // count) into the output sized target within the 24 draws after the dome is the same part of the sky drawn by a
    // variant (each map's, on frames with an effect): passed over too, so maps whose variants were never seen keep
    // the renderer's sky while firing.
    // D608 (TekRantGaming's 0.4.8.10-test4 play on Coral Sea, 14 Dec 2026: "firing the main gun of the plane causes the
    // skybox to flash. I think it's showing the original skybox behind it"): the effects drawn between the dome and
    // the tint push the tint's variant further from the dome the more of them there are (his own log: Coral Sea's
    // C7149298A2818B64 23 draws after it, one short of the limit, with a rifle; a plane's guns and their tracers draw
    // many more), and past 24 draws it was drawn: the game's own tint and painted sky over the renderer's for that
    // frame. Now any draw of a sky shape into the output sized target in the same frame as the dome, however many
    // draws after it, is passed over. NXR_SKY_SHAPE_NEAR=1 (tests): within 24 draws only, as before. Each draw of a
    // sky shape that is left drawn is logged (once a pixel shader and how far after the dome, in tens of draws).
    static const bool shape_near = [] {
      const char* v = std::getenv("NXR_SKY_SHAPE_NEAR");
      return v && *v == '1';
    }();
    const bool dome_this_frame = dome_frame_ == device_->frames_presented();
    const bool shape = full_size && sky_shapes.count({vs, vertices}) != 0;
    if (shape && !(draws_since_dome <= 24 || (!shape_near && dome_this_frame && draws_since_dome != ~0u))) {
      static std::set<std::pair<uint64_t, uint32_t>> said_left;
      if (said_left.size() < 64 && said_left.insert({ps, std::min<uint32_t>(draws_since_dome, 99999) / 10}).second)
        REXLOG_INFO("[native_x_renderer] sky: pixel shader {:016X} draws the sky's shape {} draws after the dome{}: "
                    "left drawn (D608)",
                    ps, int32_t(draws_since_dome), dome_this_frame ? "" : " (no dome this frame)");
    }
    if (shape && (draws_since_dome <= 24 || (!shape_near && dome_this_frame && draws_since_dome != ~0u))) {
      if (said_variant.size() < 32 && said_variant.insert(ps).second)
        REXLOG_INFO("[native_x_renderer] sky: pixel shader {:016X} draws the sky's shape (vertex shader {:016X}, {} "
                    "vertices) {} draws after the dome: passed over as the sky's (D201, D608)",
                    ps, vs, vertices, int32_t(draws_since_dome));
      note("a sky shape after the dome (D201)");
      return false;
    }
  }
  if (!primitives.host_draw_vertex_count) return false;
  PRIMITIVE_TOPOLOGY topology;
  switch (primitives.host_primitive_type) {
    case xenos::PrimitiveType::kPointList: topology = PRIMITIVE_TOPOLOGY_POINT_LIST; break;
    case xenos::PrimitiveType::kLineList: topology = PRIMITIVE_TOPOLOGY_LINE_LIST; break;
    case xenos::PrimitiveType::kLineStrip: topology = PRIMITIVE_TOPOLOGY_LINE_STRIP; break;
    case xenos::PrimitiveType::kTriangleList: topology = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST; break;
    case xenos::PrimitiveType::kTriangleStrip: topology = PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP; break;
    default:
      NATIVE_X_RENDERER_WARN_ONCE("[native_x_renderer] host primitive type {} not supported",
              uint32_t(primitives.host_primitive_type));
      ++stats_.failed;
      return false;
  }

  profile.Mark(kStepShaderMods);
  // Shader modifications (VulkanPipelineCache::GetCurrent*ShaderModification, for a device without clip
  // and cull distances).
  Translator& translator = shaders_->translator();
  auto program_cntl = regs.Get<reg::SQ_PROGRAM_CNTL>();
  auto clip_cntl = regs.Get<reg::PA_CL_CLIP_CNTL>();
  xenos::PrimitiveType guest_primitive_type = regs.Get<reg::VGT_DRAW_INITIATOR>().prim_type;
  Translator::Modification vertex_modification(translator.GetDefaultVertexShaderModification(
      vertex_shader->GetDynamicAddressableRegisterCount(program_cntl.vs_num_reg), primitives.host_vertex_shader_type));
  vertex_modification.vertex.interpolator_mask = interpolator_mask;
  vertex_modification.vertex.tessellation_mode = 0;
  vertex_modification.vertex.user_clip_plane_count = 0;
  vertex_modification.vertex.user_clip_plane_cull = 0;
  vertex_modification.vertex.point_ps_ucp_mode = clip_cntl.ps_ucp_mode;
  if (primitives.host_vertex_shader_type == rg::Shader::HostVertexShaderType::kPointListAsTriangleStrip) {
    vertex_modification.vertex.output_point_parameters = uint32_t(param_gen_position != UINT32_MAX);
  } else {
    vertex_modification.vertex.output_point_parameters =
        uint32_t((vertex_shader->GetWritesPointSizeEdgeFlagKillVertex() & 0b001) &&
                 guest_primitive_type == xenos::PrimitiveType::kPointList);
  }
  vertex_modification.vertex.vertex_kill_and = 0;
  // 0.4.8.6, the black band at the horizon (side session horizon-0486): a skinned model's vertex shader sometimes
  // gives a position that is not a number (or infinite). NVIDIA's rasterizer drops a triangle with such a vertex;
  // AMD's (RADV, and Windows under Proton alike) drew it to the middle of the screen and beyond: screen-aligned dark
  // slabs over the sky and the far sea, a corner on the crosshair, behind the near partition, on the ROG Ally. Such a
  // vertex is put at (0, 0, 0, 1) and its triangles clipped away by one more clip distance (SpirvShaderTranslator
  // Modification::vertex::nan_clip), as NVIDIA's do. Points and rectangle lists too since D411 (NanClipCovers).
  // NXR_NAN_CLIP=0 (a diagnosis aid): off; NXR_AB_NAN_CLIP=1: off in every other period of NXR_AB_PERIOD frames
  // (default 60).
  {
    const int nan_clip_mode = NanClipMode();
    static const uint64_t ab_period = [] {
      const char* n = std::getenv("NXR_AB_PERIOD");
      return uint64_t(n && *n ? std::max(1, std::atoi(n)) : 60);
    }();
    bool nan_clip = nan_clip_mode != 0 && shaders_->features().clip_distance &&
                    NanClipCovers(primitives.host_vertex_shader_type);
    if (nan_clip_mode == 2 && (device_->frames_presented() / ab_period) % 2 == 1) nan_clip = false;
    vertex_modification.vertex.nan_clip = nan_clip ? 1 : 0;
  }
  // Translated on a worker thread (D34): until then the draw is skipped.
  bool translating = false;
  IShader* host_vertex_shader = FindHostShader(*vertex_shader, vertex_modification.value, translating);
  if (!host_vertex_shader && !translating) {
    ++stats_.failed;
    return false;
  }
  IShader* host_pixel_shader = nullptr;
  uint64_t pixel_modification_value = 0;  // for the storage (D42)
  bool param_gen = false;                 // the pixel shader reads its pixel position
  if (pixel_shader) {
    Translator::Modification pixel_modification(translator.GetDefaultPixelShaderModification(
        pixel_shader->GetDynamicAddressableRegisterCount(program_cntl.ps_num_reg)));
    pixel_modification.pixel.interpolator_mask = interpolator_mask;
    pixel_modification.pixel.interpolators_centroid =
        interpolator_mask & ~xenos::GetInterpolatorSamplingPattern(regs.Get<reg::RB_SURFACE_INFO>().msaa_samples,
                                                                   regs.Get<reg::SQ_CONTEXT_MISC>().sc_sample_cntl,
                                                                   regs.Get<reg::SQ_INTERPOLATOR_CNTL>().sampling_pattern);
    if (param_gen_position < xenos::kMaxInterpolators) {
      param_gen = true;
      pixel_modification.pixel.param_gen_enable = 1;
      pixel_modification.pixel.param_gen_interpolator = param_gen_position;
      pixel_modification.pixel.param_gen_point = uint32_t(guest_primitive_type == xenos::PrimitiveType::kPointList);
      pixel_modification.pixel.param_gen_texel_centre = param_gen_texel_centre_ ? 1 : 0;  // D164
      // D802: drawn into a reduced view (an upscaling mode's, D49), the position reverts that target's own scale,
      // given in the system constants (one translation for every mode, so a live switch needs no new shader, D804).
      for (const HostTarget* t : targets) {
        if (!t) continue;
        pixel_modification.pixel.param_gen_reduced = t->reduced ? 1 : 0;
        if (t->reduced) {
          system_constants_.param_gen_reduced_scale_inv[0] = 1.0f / std::max(t->scale.x, 1e-3f);
          system_constants_.param_gen_reduced_scale_inv[1] = 1.0f / std::max(t->scale.y, 1e-3f);
        }
        break;
      }
    } else {
      pixel_modification.pixel.param_gen_enable = 0;
      pixel_modification.pixel.param_gen_interpolator = 0;
      pixel_modification.pixel.param_gen_point = 0;
    }
    using DepthStencilMode = Translator::Modification::DepthStencilMode;
    pixel_modification.pixel.depth_stencil_mode =
        pixel_shader->IsImplicitEarlyZWriteAllowed() &&
                (!pixel_shader->IsColorTargetWritten(0) ||
                 !draw_util::DoesCoverageDependOnAlpha(regs.Get<reg::RB_COLORCONTROL>()))
            ? DepthStencilMode::kEarlyHint
            : DepthStencilMode::kNoModifiers;
    bool pixel_translating = false;
    pixel_modification_value = pixel_modification.value;
    host_pixel_shader = FindHostShader(*pixel_shader, pixel_modification.value, pixel_translating);
    if (!host_pixel_shader && !pixel_translating) {
      ++stats_.failed;
      return false;
    }
    translating |= pixel_translating;
  }
  // D101: a draw into an offscreen target waits for its translations (the workers finish them on their own); D128:
  // within the frame's budget when one is set.
  std::chrono::steady_clock::time_point wait_start{};
  bool waited = false;
  auto may_wait = [&] {
    if (wait_start == std::chrono::steady_clock::time_point{}) {
      wait_start = std::chrono::steady_clock::now();
      if (!compile_boosted_) {  // D266
        compile_boosted_ = true;
        SetCompileThreadsBoost(true);
      }
    }
    const auto elapsed = std::chrono::steady_clock::now() - wait_start;
    if (elapsed >= kPipelineWaitLimit) return false;
    return wait_budget_ms_ <= 0.0 ||
           frame_waited_ms_ + std::chrono::duration<double, std::milli>(elapsed).count() < wait_budget_ms_;
  };
  while (translating && wait_for_pipelines_ && may_wait()) {
    waited = true;
    std::this_thread::sleep_for(std::chrono::microseconds(200));
    translating = false;
    if (!host_vertex_shader) {
      host_vertex_shader = FindHostShader(*vertex_shader, vertex_modification.value, translating);
      if (!host_vertex_shader && !translating) {
        ++stats_.failed;
        return false;
      }
    }
    if (pixel_shader && !host_pixel_shader) {
      bool pixel_translating = false;
      host_pixel_shader = FindHostShader(*pixel_shader, pixel_modification_value, pixel_translating);
      if (!host_pixel_shader && !pixel_translating) {
        ++stats_.failed;
        return false;
      }
      translating |= pixel_translating;
    }
  }
  if (translating) {
    ++stats_.translating;
    return false;
  }

  profile.Mark(kStepTargets);
  // Render targets: the colors the pixel shader writes with a non-empty mask, depth if tested.
  uint32_t color_mask = pixel_shader ? draw_util::GetNormalizedColorMask(regs, pixel_shader->GetWritesColorTargets()) : 0;
  ITextureView* render_target_views[4] = {};
  ITextureView* depth_view = nullptr;
  uint32_t render_target_count = 0, samples = 0;
  PipelineState state;
  state.Reset();
  HostTarget* depth = (depth_control.z_enable || depth_control.stencil_enable) ? targets[4] : nullptr;
  // Host MSAA (targets.h): into the targets' multisampled twins when every target the draw binds has one, of one
  // sample count; else into their one-sample textures.
  uint32_t msaa = 0;
  bool msaa_alike = true;
  auto twin = [&](const HostTarget* t) {
    const uint32_t n = t->msaa_view ? t->msaa_samples : 1;
    if (msaa && msaa != n) msaa_alike = false;
    msaa = n;
  };
  for (uint32_t i = 0; i < 4; ++i)
    if (((color_mask >> (4 * i)) & 0xF) && targets[i]) twin(targets[i]);
  if (depth) twin(depth);
  const bool multisampled = msaa_alike && msaa > 1;
  for (uint32_t i = 0; i < 4; ++i) {
    if (!((color_mask >> (4 * i)) & 0xF)) continue;
    HostTarget* target = targets[i];
    if (!target) {
      color_mask &= ~(0xFu << (4 * i));
      continue;
    }
    render_target_views[i] = HostMsaaDrawView(target, multisampled, true);
    state.rtv_formats[i] = uint16_t(target->format);
    render_target_count = i + 1;
    samples = multisampled ? msaa : target->samples;
  }
  if (!render_target_count && !depth) {
    ++stats_.no_targets;
    return false;
  }
  if (depth) {
    const uint32_t depth_samples = multisampled ? msaa : depth->samples;
    if (samples && depth_samples != samples) {
      NATIVE_X_RENDERER_WARN_ONCE("[native_x_renderer] color and depth targets with different sample counts");
      ++stats_.failed;
      return false;
    }
    samples = depth_samples;
    state.dsv_format = uint16_t(depth->format);
    depth_view = HostMsaaDrawView(depth, multisampled,
                                  (depth_control.z_enable && depth_control.z_write_enable) || depth_control.stencil_enable);
  }
  // The target the draw's size and scale are taken from: the first color target, else depth.
  const HostTarget* sized = depth;
  for (uint32_t i = 0; i < render_target_count; ++i) {
    if (render_target_views[i]) {
      sized = targets[i];
      break;
    }
  }
  if (depth && (depth->reduced != sized->reduced || depth->shadow != sized->shadow)) {
    NATIVE_X_RENDERER_WARN_ONCE(
        "[native_x_renderer] color and depth targets at different scales (one reduced, D49, or a shadow map, D92)");
    ++stats_.failed;
    return false;
  }
  // D802: a pixel shader reading its pixel position in a reduced view reverts that view's scale (param_gen_reduced);
  // before it, the position was off by the ratio of the scales (D49's limit, Battlefield 1943's smeared distance).

  // Pipeline state (VulkanPipelineCache::GetCurrentStateDescription, in DiligentCore terms).
  state.vertex_shader = host_vertex_shader;
  state.pixel_shader = host_pixel_shader;
  state.render_target_count = uint8_t(render_target_count);
  state.samples = uint8_t(samples);
  state.topology = uint8_t(topology);
  auto mode_cntl = regs.Get<reg::PA_SU_SC_MODE_CNTL>();
  state.cull_mode = uint8_t(CULL_MODE_NONE);
  if (polygonal) {
    if (mode_cntl.cull_front) state.cull_mode = uint8_t(CULL_MODE_FRONT);
    if (mode_cntl.cull_back) state.cull_mode = uint8_t(CULL_MODE_BACK);
    xenos::PolygonType polygon_type = xenos::PolygonType::kTriangles;
    if (mode_cntl.poly_mode == xenos::PolygonModeEnable::kDualMode) {
      if (!mode_cntl.cull_front) polygon_type = std::min(polygon_type, mode_cntl.polymode_front_ptype);
      if (!mode_cntl.cull_back) polygon_type = std::min(polygon_type, mode_cntl.polymode_back_ptype);
    }
    state.wireframe = polygon_type != xenos::PolygonType::kTriangles &&
                      device_->device()->GetDeviceInfo().Features.WireframeFill == DEVICE_FEATURE_STATE_ENABLED;
    // The final pixels are the SDK Vulkan path's (see the viewport below), so its winding rule holds.
    state.front_counter_clockwise = mode_cntl.face ? 0 : 1;
  }
  state.depth_clip = !(clip_cntl.clip_disable &&
                       device_->device()->GetDeviceInfo().Features.DepthClamp == DEVICE_FEATURE_STATE_ENABLED);
  uint8_t stencil_reference = 0;
  if (depth) {
    state.depth_enable = depth_control.z_enable;
    state.depth_write = depth_control.z_enable && depth_control.z_write_enable;
    state.depth_func = depth_control.z_enable ? Compare(depth_control.zfunc) : Compare(xenos::CompareFunction::kAlways);
    if (depth_control.stencil_enable) {
      state.stencil_enable = 1;
      state.stencil_front[0] = Stencil(depth_control.stencilfail);
      state.stencil_front[1] = Stencil(depth_control.stencilzfail);
      state.stencil_front[2] = Stencil(depth_control.stencilzpass);
      state.stencil_front[3] = Compare(depth_control.stencilfunc);
      bool back = polygonal && depth_control.backface_enable;
      state.stencil_back[0] = back ? Stencil(depth_control.stencilfail_bf) : state.stencil_front[0];
      state.stencil_back[1] = back ? Stencil(depth_control.stencilzfail_bf) : state.stencil_front[1];
      state.stencil_back[2] = back ? Stencil(depth_control.stencilzpass_bf) : state.stencil_front[2];
      state.stencil_back[3] = back ? Compare(depth_control.stencilfunc_bf) : state.stencil_front[3];
      // One mask and reference for both faces: the back face's only when drawing back faces only (the
      // SDK's fallback for devices without separate masks).
      auto ref_mask = regs.Get<reg::RB_STENCILREFMASK>(back && mode_cntl.cull_front ? rg::XE_GPU_REG_RB_STENCILREFMASK_BF
                                                                                    : rg::XE_GPU_REG_RB_STENCILREFMASK);
      state.stencil_read_mask = uint8_t(ref_mask.stencilmask);
      state.stencil_write_mask = uint8_t(ref_mask.stencilwritemask);
      stencil_reference = uint8_t(ref_mask.stencilref);
    }
    float slope = 0.0f, constant = 0.0f;
    draw_util::GetPreferredFacePolygonOffset(regs, polygonal, slope, constant);
    state.depth_bias = draw_util::GetD3D10IntegerPolygonOffset(regs.Get<reg::RB_DEPTH_INFO>().depth_format, constant);
    // The slope is per host pixel, smaller at a higher scale: the factor grows with the target's scale, as on the
    // Xenos path (the larger axis, for more bias rather than less), so the bias stays what the game asked (D92).
    state.slope_scaled_depth_bias =
        slope * xenos::kPolygonOffsetScaleSubpixelUnit * std::max(sized->scale.x, sized->scale.y);
  } else {
    state.depth_func = Compare(xenos::CompareFunction::kAlways);
  }
  for (uint32_t i = 0; i < render_target_count; ++i) {
    PipelineState::Target& target = state.targets[i];
    target.write_mask = uint8_t((color_mask >> (4 * i)) & 0xF);
    if (!target.write_mask) continue;
    auto blend = regs.Get<reg::RB_BLENDCONTROL>(reg::RB_BLENDCONTROL::kRTRegisterIndices[i]);
    target.src = uint8_t(BlendFactor(blend.color_srcblend, false));
    target.dst = uint8_t(BlendFactor(blend.color_destblend, false));
    target.op = uint8_t(BlendOp(blend.color_comb_fcn));
    // NXR_FOAM=1|2 (a diagnosis aid): the draws that write the stencil and PS 617653D17C0D6DD5's (stencil tested
    // equal; once taken for the beach's wash, which is EE301688055DFECB, D312), each kind once, with the stencil's
    // state and the depth target's format; 2: 617653D17C0D6DD5 drawn with no stencil test.
    {
      static const int foam = [] {
        const char* v = std::getenv("NXR_FOAM");
        return v && *v ? std::atoi(v) : 0;
      }();
      if (foam && depth_control.stencil_enable && pixel_shader) {
        const uint64_t ps = pixel_shader->GetUcodeDataHash();
        const bool writes = state.stencil_write_mask &&
                            (depth_control.stencilzpass != xenos::StencilOp::kKeep ||
                             depth_control.stencilfail != xenos::StencilOp::kKeep ||
                             depth_control.stencilzfail != xenos::StencilOp::kKeep);
        const bool wash = ps == 0x617653D17C0D6DD5ull;
        static std::set<std::tuple<uint64_t, uint32_t, uint32_t>> said;
        if ((writes || wash) && said.size() < 64 &&
            said.insert({ps, regs.values[rg::XE_GPU_REG_RB_STENCILREFMASK], depth_control.value}).second)
          REXLOG_INFO("[native_x_renderer] foam: {} PS {:016X} VS {:016X}, stencil ref {} mask {:02X} write {:02X}, depth "
                      "control {:08X}, depth target format {}, {} vertices, frame {}",
                      wash ? "the wash" : "a stencil writer", ps, vertex_shader->GetUcodeDataHash(), stencil_reference,
                      state.stencil_read_mask, state.stencil_write_mask, depth_control.value,
                      depth ? int(depth->format) : -1, primitives.host_draw_vertex_count, device_->frames_presented());
        if (wash && foam == 2) state.stencil_enable = 0;
      }
    }
    target.src_alpha = uint8_t(BlendFactor(blend.alpha_srcblend, true));
    target.dst_alpha = uint8_t(BlendFactor(blend.alpha_destblend, true));
    target.op_alpha = uint8_t(BlendOp(blend.alpha_comb_fcn));
    target.blend_enable = !(target.src == BLEND_FACTOR_ONE && target.dst == BLEND_FACTOR_ZERO &&
                            target.op == BLEND_OPERATION_ADD && target.src_alpha == BLEND_FACTOR_ONE &&
                            target.dst_alpha == BLEND_FACTOR_ZERO && target.op_alpha == BLEND_OPERATION_ADD);
    if (!target.blend_enable) target.src = target.dst = target.op = target.src_alpha = target.dst_alpha = target.op_alpha = 0;
  }
  // NXR_ID_MASK_DYN=1 (a diagnosis aid, 0.4.8.6 horizon-0486: which skinned model draws the black band): a draw whose
  // vertex shader indexes its constants by register writes only the colour channels whose bit of its shader's hash
  // is 0 (bit 0 red, 1 green, 2 blue, 3 alpha): on frames whose (number / 6) is even the hash's bits 0-3, on the
  // others bits 4-7. Where such a draw is the last to write, the scene before the sky (NXR_STAGE_DUMP's presky) keeps
  // the clear (76 grey, alpha 0) in its masked channels. Each such shader logged once with its low byte (at most 256).
  {
    static const bool id_mask = [] {
      const char* v = std::getenv("NXR_ID_MASK_DYN");
      return v && *v == '1';
    }();
    if (id_mask && vertex_shader->GetConstantRegisterMap().float_dynamic_addressing) {
      const uint64_t vs = vertex_shader->GetUcodeDataHash();
      static std::set<uint64_t> said;
      if (said.size() < 256 && said.insert(vs).second)
        REXLOG_INFO("[native_x_renderer] id mask VS {:016X} low byte {:02X} (PS {:016X}), {} vertices", vs,
                    uint32_t(vs & 0xFF), pixel_shader ? pixel_shader->GetUcodeDataHash() : 0,
                    primitives.guest_draw_vertex_count);
      const uint32_t bits = uint32_t(vs >> ((device_->frames_presented() / 6) % 2 ? 4 : 0)) & 0xF;
      for (uint32_t i = 0; i < render_target_count; ++i) state.targets[i].write_mask &= uint8_t(~bits & 0xF);
    }
  }
  // Alpha to coverage on host targets with one sample (D69). With the game's MSAA it covers a fraction of
  // each pixel's samples equal to the alpha, and the resolve blends them with what is behind; the shader's
  // dither does it in 2x2 pixels instead, which shows as dots. So the dither is off, a target that does not
  // blend blends by the alpha, and a draw that writes depth writes it where the alpha is at least 0.5
  // (FillSystemConstants): mostly covered pixels still hide what is drawn behind them later. A target that
  // blends already (GRAW fades objects with alpha blending and alpha to coverage together) keeps its blend:
  // somewhat more opaque than the game's MSAA where the alpha is between 0 and 1. On a surface the game draws at 1x,
  // the console dithers too, and its objects are solid there: the dither stays (D114; blending made GH Metallica's
  // hair see-through).
  bool guest_msaa = regs.Get<reg::RB_SURFACE_INFO>().msaa_samples != xenos::MSAASamples::k1X;
  bool alpha_to_coverage_blended = (guest_msaa ? alpha_to_coverage_blend_.msaa : alpha_to_coverage_blend_.one) &&
                                   pixel_shader && regs.Get<reg::RB_COLORCONTROL>().alpha_to_mask_enable;
  // How much of the game is drawn this way (13 Nov 2026, the rendering quirks: a dither that shimmers, or none at
  // all?): its draws with alpha to coverage counted, said once after the first 2000 and how they are drawn.
  if (pixel_shader && regs.Get<reg::RB_COLORCONTROL>().alpha_to_mask_enable) {
    static uint64_t seen = 0, blended = 0, at_1x = 0;
    ++seen, blended += alpha_to_coverage_blended, at_1x += !guest_msaa;
    if (seen == 2000)
      REXLOG_INFO("[native_x_renderer] alpha to coverage: the game's first 2000 such draws, {} on surfaces it draws at "
                  "1x, {} blended by alpha and {} dithered (native_x_renderer_alpha_to_coverage)",
                  at_1x, blended, seen - blended);
  }
  if (alpha_to_coverage_blended) {
    for (uint32_t i = 0; i < render_target_count; ++i) {
      PipelineState::Target& target = state.targets[i];
      if (!target.write_mask || target.blend_enable) continue;
      target.blend_enable = 1;
      target.src = target.src_alpha = uint8_t(BLEND_FACTOR_SRC_ALPHA);
      target.dst = target.dst_alpha = uint8_t(BLEND_FACTOR_INV_SRC_ALPHA);
      target.op = target.op_alpha = uint8_t(BLEND_OPERATION_ADD);
    }
  }
  if (flag_cloth == 2)  // D483: solid, as the game's opaque meshes
    for (uint32_t i = 0; i < render_target_count; ++i) state.targets[i].blend_enable = 0;
  // D163: whether each color target's last draw blended.
  for (uint32_t i = 0; i < render_target_count; ++i) {
    if (render_target_views[i] && targets[i]) targets[i]->last_draw_blended = state.targets[i].blend_enable != 0;
  }
  bool created = false;
  profile.Mark(kStepPipeline);
  Pipeline* pipeline = pipelines_->Get(state, *vertex_shader, pixel_shader, &created);
  if (created) {
    if (pipeline) pipeline->delayed = g_stored_finished.load(std::memory_order_relaxed) != 0;  // stage 2's switch
    // Kept for the next run (D42), once it compiled (D402).
    if (storage_ && pipeline) {
      store_when_compiled_.push_back({pipeline, {vertex_shader->GetUcodeDataHash(), vertex_modification.value,
                                                 pixel_shader ? pixel_shader->GetUcodeDataHash() : 0,
                                                 pixel_modification_value, state}});
    }
    ++pipelines_unsaved_;
    frames_since_created_ = 0;
  }
  if (!pipeline) {
    NATIVE_X_RENDERER_WARN_ONCE("[native_x_renderer] pipeline creation failed (more failures are not logged)");
    ++stats_.failed;
    return false;
  }
  // D101: a draw into an offscreen target waits for its pipeline (DiligentCore's threads compile it).
  while (wait_for_pipelines_ && !pipeline->failed && !pipelines_->Ready(*pipeline) && may_wait()) {
    waited = true;
    std::this_thread::sleep_for(std::chrono::microseconds(200));
  }
  if (waited) {
    double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - wait_start).count();
    frame_waited_ms_ += ms;
    ++stats_.waited;
    stats_.waited_ms += ms;
    stats_.max_waited_ms = std::max(stats_.max_waited_ms, ms);
  }
  if (!pipelines_->Ready(*pipeline)) {
    // Still compiling (D28), or failed (logged): the draw is skipped.
    ++(pipeline->failed ? stats_.failed : stats_.compiling);
    return false;
  }

  profile.Mark(kStepViewport);
  // Viewport and scissor. DiligentCore's Vulkan backend flips Y with a negative viewport height, as
  // Direct3D does, so the translated shaders produce bottom-left-origin NDC (the SDK's D3D12 setting).
  // Both are computed in guest pixels and scaled when they are set (D37): the viewport's NDC transform is
  // relative to it, and Vulkan takes a fractional viewport.
  // Float24 depth keeps the guest's values (full_float24_in_0_to_1 false): the SDK halves it to move EDRAM
  // data through depth and doubles it back in its resolves, but here resolves copy host depth as it is,
  // and shaders compare sampled depth with depth they compute (shadow maps).
  draw_util::ViewportInfo viewport_info;
  draw_util::GetHostViewportInfo(regs, 1, 1, true, 16384, 16384, true, depth_control, false, false,
                                 pixel_shader && pixel_shader->IsDepthWritten(), viewport_info);
  if (!viewport_info.xy_extent[0] || !viewport_info.xy_extent[1]) return false;
  draw_util::Scissor scissor;
  draw_util::GetScissor(regs, scissor);
  if (!scissor.extent[0] || !scissor.extent[1]) return false;

  profile.Mark(kStepTextures);
  // Textures: loaded (or found up to date) before the vertex data, as the SDK does; the loads upload the
  // guest memory they read.
  uint32_t used_texture_mask = vertex_shader->GetUsedTextureMaskAfterTranslation() |
                               (pixel_shader ? pixel_shader->GetUsedTextureMaskAfterTranslation() : 0);
  guest_textures_->RequestTextures(used_texture_mask);

  // D419 (the Christmas event, piece 4: snowball explosions): a draw of the particles (its pixel shader samples the
  // level's particle atlas, emittertexturealpha, now that the textures are this draw's) with that shader made snow:
  // its colour a cold white of its own light, its alpha (shape, fading) the game's. Until the snow shader and its
  // pipeline are ready, the game's own colours. Nothing more is drawn: the same draw, its colour changed.
  // (D667: only with native_x_renderer_christmas_snow_bursts; the atlas is the muzzle's, the smoke's and the dust's too.)
  if (xmas_on_ && ChristmasSnowBursts() && pixel_shader && !weapon_draw_ && state.targets[0].blend_enable) {
    bool snow = false;
    for (const auto& b : pixel_shader->GetTextureBindingsAfterTranslation())
      if (ChristmasSnowKind(guest_textures_->ChristmasKind(b.fetch_constant))) {
        snow = true;
        break;
      }
    if (snow) {
      bool pending = false;
      if (IShader* snow_ps = shaders_->GetSnowShader(*pixel_shader, pixel_modification_value, pending)) {
        PipelineState snow_state = state;
        snow_state.pixel_shader = snow_ps;
        Pipeline* p = pipelines_->Get(snow_state, *vertex_shader, pixel_shader, nullptr);
        if (p && pipelines_->Ready(*p)) {
          pipeline = p;
          ++xmas_snow_draws_;
          static std::set<uint64_t> said;
          if (said.size() < 24 && said.insert(pixel_shader->GetUcodeDataHash()).second)
            REXLOG_INFO("[native_x_renderer] Christmas (D419): the particles' draws with PS {:016X} are snow",
                        pixel_shader->GetUcodeDataHash());
        }
      }
    }
  }

  profile.Mark(kStepVertices);
  // D533 (the owner: "Yeah that tint should be swapped when snow or dust is built up."): a draw of the grass drawn white
  // (D428's Beach_Grass_01_C; the ferns and bushes too while D449's dusting is off) with a pixel shader the profile
  // lists takes that shader with its tint (the undergrowth's colour map) taken toward a neutral of its own brightness
  // by soft_shadow[3]'s amount, so the white is not drawn through the lime. Until it is ready, the game's own shader.
  grass_tint_draw_ = false;
  if (snow_grass_on_ && grass_tint_[3] > 0.0f && pixel_shader && !weapon_draw_) {
    uint32_t tint_fetch = UINT32_MAX;
    for (const auto& t : grass_tint_shaders_)
      if (t.pixel_shader && t.pixel_shader == pixel_shader->GetUcodeDataHash()) tint_fetch = t.fetch_constant;
    if (tint_fetch != UINT32_MAX) {
      bool grass = false, tint_is_albedo = false;
      for (const auto& b : pixel_shader->GetTextureBindingsAfterTranslation()) {
        const uint8_t kind = guest_textures_->ChristmasKind(b.fetch_constant);
        if (kind == kSnowGrassPlant || (kind == kSnowUndergrowth && SnowUndergrowthWhite()) ||
            ((kind == kSnowFoliagePlant || kind == kSnowUndergrowth) && !grass_tint_foliage_dust_)) {
          grass = true;
          if (b.fetch_constant == tint_fetch) tint_is_albedo = true;
        }
      }
      if (tint_is_albedo) {
        NATIVE_X_RENDERER_WARN_ONCE("[native_x_renderer] grass tint (D533): PS {:016X}'s fetch constant {} is the "
                                    "grass's own texture, not its tint: not swapped",
                                    pixel_shader->GetUcodeDataHash(), tint_fetch);
      } else if (grass) {
        bool pending = false;
        if (IShader* tint_ps = shaders_->GetTintShader(*pixel_shader, pixel_modification_value, tint_fetch, pending)) {
          PipelineState tint_state = state;
          tint_state.pixel_shader = tint_ps;
          Pipeline* p = pipelines_->Get(tint_state, *vertex_shader, pixel_shader, nullptr);
          if (p && pipelines_->Ready(*p)) {
            pipeline = p;
            grass_tint_draw_ = true;
            // The translator decodes a gamma fetch after the sample the copy replaces: the target (linear) is then
            // given gamma encoded, so it is the shader's working value once decoded.
            const auto fetch = regs.GetTextureFetch(tint_fetch);
            const bool gamma = fetch.sign_x == xenos::TextureSign::kGamma;
            for (int i = 0; i < 4; ++i)
              grass_tint_row_[i] = gamma && i < 3 ? std::pow(std::max(grass_tint_[i], 0.0f), 1.0f / 2.2f) : grass_tint_[i];
            static bool told = false;
            if (!told) {
              told = true;
              REXLOG_INFO("[native_x_renderer] grass tint (D533): the tint's fetch constant {}: format {}, sign {} ({})",
                          tint_fetch, int(fetch.format), int(fetch.sign_x),
                          gamma ? "gamma: the target given encoded" : "not gamma: the target as it is");
            }
            static std::set<uint64_t> said;
            if (said.size() < 8 && said.insert(pixel_shader->GetUcodeDataHash()).second)
              REXLOG_INFO("[native_x_renderer] grass tint (D533): the white grass's draws with PS {:016X} take its tint "
                          "(fetch constant {}) toward neutral",
                          pixel_shader->GetUcodeDataHash(), tint_fetch);
          }
        }
      }
    }
  }

  // Vertex data: every vertex fetch constant the vertex shader uses.
  const rg::Shader::ConstantRegisterMap& vertex_constants = vertex_shader->GetConstantRegisterMap();
  {
    // A draw that fetches vertices through a constant that is not a vertex fetch (type 2, "invalid") is dropped, as
    // the SDK's command processors drop it (unless gpu_allow_invalid_fetch_constants): its data would not be in the
    // guest memory mirror, and the draw would take whatever vertices are there (Battlefield 1943's terrain patches: a
    // huge black mountain over the scene, which the Xenos path never drew).
    static const bool allow_invalid = rex::cvar::GetFlagByName("gpu_allow_invalid_fetch_constants") == "true";
    for (uint32_t i = 0; !allow_invalid && i < std::size(vertex_constants.vertex_fetch_bitmap); ++i) {
      uint32_t bits = vertex_constants.vertex_fetch_bitmap[i];
      uint32_t bit;
      while (rex::bit_scan_forward(bits, &bit)) {
        bits &= ~(1u << bit);
        if (regs.GetVertexFetch(i * 32 + bit).type != xenos::FetchConstantType::kVertex) {
          NATIVE_X_RENDERER_WARN_ONCE("[native_x_renderer] a draw fetches vertices through a fetch constant that is "
                                      "not a vertex fetch (constant {}): dropped, as the SDK drops it",
                                      i * 32 + bit);
          ++stats_.failed;
          return false;
        }
      }
    }
  }
  uint32_t first_vertex_address = 0;  // for the object motion's key (D48)
  for (uint32_t i = 0; i < std::size(vertex_constants.vertex_fetch_bitmap); ++i) {
    uint32_t bits = vertex_constants.vertex_fetch_bitmap[i];
    uint32_t bit;
    while (rex::bit_scan_forward(bits, &bit)) {
      bits &= ~(1u << bit);
      xenos::xe_gpu_vertex_fetch_t fetch = regs.GetVertexFetch(i * 32 + bit);
      if (fetch.type != xenos::FetchConstantType::kVertex) continue;
      if (!first_vertex_address) first_vertex_address = fetch.address;
      memory_->RequestRange(fetch.address << 2, fetch.size << 2);
      // D140: vertices fetched from guest memory a resolve wrote this frame (a game that computes vertex data on the GPU
      // and resolves it to memory: Battlefield 1943's particle lighting). Resolves stay on the host, so the mirror held
      // what guest memory held there (zeros: black smoke; later whatever the memory held before: very bright, flickering
      // smoke and fire). The texture is marked: from its next resolve on it is also written into the mirror.
      if (resolved_) {
        {  // NXR_D140_LOG (a diagnosis aid): each draw reading a resolve's memory as vertices, and how old its resolve is
          static const bool log = std::getenv("NXR_D140_LOG") != nullptr;
          if (log) {
            if (ResolvedTexture* t = resolved_->VertexSource(fetch.address << 2, fetch.size << 2))
              REXLOG_INFO("[native_x_renderer] D140: draw reads {:#x} (range {:#x} +{:#x}), vertex data {}",
                          t->address, fetch.address << 2, fetch.size << 2, t->vertex_data);
          }
        }
        if (ResolvedTexture* t = resolved_->VertexSource(fetch.address << 2, fetch.size << 2); t && !t->vertex_data) {
          t->vertex_data = true;
          // D155: its newest resolve into the mirror now, for this draw (from its next resolve on, the resolve writes
          // it): before, this frame read what the mirror held, one frame of old data each time a buffer was found.
          if (blit_ && t->last_layout.valid && t->last_layout.address == t->address && t->ArrayView()) {
            const ResolvedTexture::GuestLayout& l = t->last_layout;
            Blitter::MirrorWrite write;
            write.address = l.address, write.width = l.width, write.height = l.height, write.pitch = l.pitch;
            write.guest_format = l.guest_format, write.tiled = l.tiled, write.endian = l.endian;
            write.scale_x = l.scale_x, write.scale_y = l.scale_y, write.slice = l.slice;
            memory_->EnsureMirror(write.address, uint32_t(std::min<uint64_t>(uint64_t((write.pitch + 31) & ~31u) * ((write.height + 31) & ~31u) * 16, 0x20000000u)));  // D174
            uint32_t write_base = 0;  // a window of the mirror where it is bound in parts (GuestMemory::WriteView)
            IBufferView* write_view = memory_->WriteView(write.address, &write_base);
            write.address -= write_base;
            if (blit_->WriteToMirror(device_->context(), t->ArrayView(), memory_->buffer(), write_view, write)) {
              TargetsChanged();  // the compute pass bound its own
              REXLOG_INFO("[native_x_renderer] D155: the resolve at {:#x} written to the mirror before its first draw",
                          t->address);
            }
          }
          static uint32_t logged = 0;
          if (logged++ < 16)
            REXLOG_INFO("[native_x_renderer] D140: a draw reads the guest memory of a resolve's texture at {:#x} ({}x{}, "
                        "guest format {}, {} bytes) as vertices (VS {:016X}): its resolves are written to the guest "
                        "memory mirror from now on",
                        t->address, t->guest_width, t->guest_height, t->guest_format, t->guest_bytes,
                        vertex_shader->GetUcodeDataHash());
        }
      }
    }
  }
  // An inline draw's data, if the game reused its memory since the draw was captured (D71).
  for (const Copy& copy : copies) {
    if (memory_->WriteIfChanged(copy.address, copy.data, copy.size)) ++stats_.inline_restored;
  }
  if (primitives_->UploadConverted()) ++stats_.copies;
  // This draw's own data or textures copied, ending the render pass: the queued draws' data copied now too (D98).
  if (upload_ahead_ && memory_->copies() != copies_at_start) upload_ahead_();
  stats_.copies += memory_->TakeCopies();
  stats_.uploaded_bytes += memory_->TakeUploadedBytes();
  stats_.unchanged_bytes += memory_->TakeUnchangedBytes();
  stats_.unwatched_hashed_bytes += memory_->TakeUnwatchedHashedBytes();
  memory_->PrepareForRead();

  profile.Mark(kStepConstants);
  // Constants.
  // D263: the ground's depth-writing draws (the terrain's and the ground patches') overlap their partitions' bounds
  // (other draws as they are).
  const bool terrain_overlap =
      state.depth_enable && state.depth_write && !state.targets[0].blend_enable &&
      (TerrainHeightBinding(regs, *vertex_shader) || (pixel_shader && GroundKind(pixel_shader->GetUcodeDataHash())));
  DrawContext draw{&regs, &primitives, &viewport_info, polygonal, used_texture_mask, alpha_to_coverage_blended,
                   state.depth_enable && state.depth_write, terrain_overlap, flag_cloth != 0};
  profile.Mark(kStepConstSystem);
  FillSystemConstants(draw);
  HeldFrame();  // D551
  uploads_.count = 0;
  {
    MappedBuffer map(recorder, system_constants_buffer_, &uploads_);
    std::memcpy(map.data(), &system_constants_, sizeof(system_constants_));
  }
  const rg::SpirvShader* stage_shaders[2] = {vertex_shader, pixel_shader};
  // The vertex shader's are also kept for the object motion (D48); D252: both stages' for the planar reflection.
  vertex_constants_.clear();
  vertex_registers_.clear();
  draw_vertex_shader_ = vertex_shader ? vertex_shader->GetUcodeDataHash() : 0;  // D310
  // D551, D644: only a draw of the nearest depth range (the weapon's, 1 to about 0.013) can be one of the held flag's
  // kept below: its constants kept and searched (HeldMatch), no other's. Every draw's were, some 3000 a frame, and
  // holding the flag cost the render thread 4 ms a frame.
  const bool held_range = held_on_ && viewport_info.z_min > 0.99f && viewport_info.z_max < 0.05f;
  pixel_constants_.clear();
  for (uint32_t stage = 0; stage < 2; ++stage) {
    profile.Mark(kStepConstCheck);
    const rg::SpirvShader* shader = stage_shaders[stage];
    if (!shader || !shader->GetConstantRegisterMap().float_count) continue;
    MappedBuffer map(recorder, pipeline->float_constants[stage], &uploads_);
    uint8_t* out = map.data();
    const rg::Shader::ConstantRegisterMap& constants = shader->GetConstantRegisterMap();
    uint32_t first = stage ? rg::XE_GPU_REG_SHADER_CONSTANT_256_X : rg::XE_GPU_REG_SHADER_CONSTANT_000_X;
    bool keep = (!stage && (object_motion_on_ || camera_vote_on_ || tick_interpolation_ || model_lamp_counts_ ||
                            (hud_classify_ && aspect_box_))) ||
                planar_on_ || blocker_keep_ || held_range ||  // (D304: the blocker map's as the planar's; D551)
                (!stage && xmas_on_);           // D416: the Christmas look's draws drawn again
    ByteBuffer& kept_constants = stage ? pixel_constants_ : vertex_constants_;  // (D2108)
    uint8_t* const mapped_start = out;
    // A constant that holds the size of a resolved texture the shader samples, as the game wrote it for the guest
    // texture: its host size instead (D93).
    uint32_t sized_constant = UINT32_MAX;
    float host_size[4];
    for (const Profile::TextureSizeConstant& entry : texture_size_constants_) {
      if (entry.pixel_shader != (stage == 1) || entry.constant >= 256 || entry.fetch_constant >= 32 ||
          !(constants.float_bitmap[entry.constant >> 6] & (uint64_t(1) << (entry.constant & 63))) ||
          !(shader->GetUsedTextureMaskAfterTranslation() & (1u << entry.fetch_constant))) {
        continue;
      }
      const ResolvedTexture* texture = textures_->Resolved(regs.GetTextureFetch(entry.fetch_constant));
      if (!texture || (texture->width == texture->guest_width && texture->height == texture->guest_height)) continue;
      float game[4];
      std::memcpy(game, &regs[first + (entry.constant << 2)], sizeof(game));
      auto equal = [](float a, float b) { return std::abs(a - b) <= std::abs(b) * 1e-5f; };
      float guest_width = float(texture->guest_width), guest_height = float(texture->guest_height);
      if (!equal(game[0], guest_width) || !equal(game[1], guest_height) || !equal(game[2], 1.0f / guest_width) ||
          !equal(game[3], 1.0f / guest_height)) {
        continue;
      }
      sized_constant = entry.constant;
      host_size[0] = float(texture->width);
      host_size[1] = float(texture->height);
      host_size[2] = 1.0f / host_size[0];
      host_size[3] = 1.0f / host_size[1];
      static bool logged = false;
      if (!logged) {
        logged = true;
        REXLOG_INFO("[native_x_renderer] the {} shader's c{} holds the size of the texture at fetch constant {}: its "
                    "host size {}x{} instead of the game's {}x{} (D93)",
                    stage ? "pixel" : "vertex", entry.constant, entry.fetch_constant, texture->width, texture->height,
                    texture->guest_width, texture->guest_height);
      }
      break;
    }
    // Rendering plan stage 1b item 6 (5 Dec 2026): bad positions. A vertex shader that indexes its constants (a bone
    // palette: skinned soldiers, vehicles' moving parts) is checked for constants that are not numbers or infinite
    // before they are sent; counted per shader, the first cases written out in full. The guard of 30 Nov (nan_clip)
    // hides such vertices by removing their triangles: an invisible soldier.
    profile.Mark(kStepConstNan);
    bool maybe_bad = BadNumbersOld();
    if (!stage && constants.float_dynamic_addressing && !maybe_bad) {
      // (opt-win) Runs of consecutive registers, as the copy below takes them: the word by word pass only if one has
      // a bad number.
      const uint32_t* c = reinterpret_cast<const uint32_t*>(&regs[first]);
      for (uint32_t i = 0; i < 4 && !maybe_bad; ++i) {
        uint64_t bits = constants.float_bitmap[i];
        while (bits && !maybe_bad) {
          const uint32_t start = uint32_t(std::countr_zero(bits));
          const uint32_t count = uint32_t(std::countr_zero(~(bits >> start)));
          bits &= count >= 64 ? 0 : ~(((uint64_t(1) << count) - 1) << start);
          maybe_bad = HasBadNumber(c + ((i << 6) + start) * 4, size_t(count) * 4);
        }
      }
    }
    if (!stage && constants.float_dynamic_addressing && maybe_bad) {
      const uint32_t* c = reinterpret_cast<const uint32_t*>(&regs[first]);
      for (uint32_t i = 0; i < 4; ++i) {
        for (uint64_t bits = constants.float_bitmap[i]; bits; bits &= bits - 1) {
          const uint32_t r = (i << 6) + uint32_t(std::countr_zero(bits));
          const uint32_t* v = c + r * 4;
          // Only what float arithmetic makes of a bad number: an infinity, or the default NaN (x86's and PowerPC's,
          // either sign). Other NaN bit patterns are integer or packed data the game keeps in float registers (c205 in
          // many shaders holds such words: a first version of this check counted 55,000 draws a minute of them).
          auto bad = [](uint32_t x) {
            const uint32_t m = x & 0x7FFFFFFFu;
            return m == 0x7F800000u || m == 0x7FC00000u;
          };
          if (!bad(v[0]) && !bad(v[1]) && !bad(v[2]) && !bad(v[3])) continue;
          static uint32_t written = 0;
          static std::unordered_map<uint64_t, uint64_t> by_shader;
          const uint64_t hash = shader->GetUcodeDataHash();
          const uint64_t n = ++by_shader[hash];
          diag::NoteBadConstants();
          if (written < 8 || (n & (n - 1)) == 0) {
            ++written;
            float f[4];
            std::memcpy(f, v, sizeof(f));
            // Plan 3B1: where the constant was written from (the ring, or guest memory at an address: memory the
            // game may have used again for something else by the time the draw is processed).
            const uint32_t from = r < 256 ? regs.alu_constant_source[r] : 0;
            REXLOG_WARN("[native_x_renderer] bad positions: vertex shader {:016X} c{} = ({}, {}, {}, {}; bits {:08X} "
                        "{:08X} {:08X} {:08X}) infinite or not a number before its draw ({} times for this shader); "
                        "written from {}",
                        hash, r, f[0], f[1], f[2], f[3], v[0], v[1], v[2], v[3], n,
                        from ? fmt::format("guest memory at {:#010x}", from & ~1u) : std::string("the command ring"));
          }
          i = 4;  // one case a draw
          break;
        }
      }
    }
    profile.Mark(kStepConstCopy);
    // A run of consecutive constants at a time (the register file holds them in order): a shader's constants are
    // mostly whole ranges (matrices, bones, lights), and one copy per constant was a tenth of the renderer thread's
    // time in Kameo (D100).
    // D1703 (perf-ally-1218, 18 Dec 2026): with the constants kept (most draws: motion, the camera vote, planar...), each
    // run was copied twice (to the mapped buffer and, by a byte vector's insert, to the kept copy) and the register
    // list grown run by run: 0.73 us a draw on the ROG Ally (NXR_DRAW_PROFILE, 2,600 draws a frame), the largest step.
    // Now the kept copy and the register list are sized once, each run copied once into them, and the mapped buffer
    // (write-combined) written from the kept copy in one copy: the same bytes. NXR_AB_CONST_COPY=1: as before.
    static const bool const_copy_before = [] {
      const char* v = std::getenv("NXR_AB_CONST_COPY");
      return v && *v == '1';
    }();
    const bool const_copy_once = keep && !const_copy_before;
    if (const_copy_once) {
      uint32_t registers = 0;
      for (uint32_t i = 0; i < 4; ++i) registers += uint32_t(std::popcount(constants.float_bitmap[i]));
      const size_t kept = kept_constants.size(), total = size_t(registers) * 16;
      kept_constants.resize(kept + total);
      uint8_t* to = kept_constants.data() + kept;
      uint8_t* listed = nullptr;
      if (!stage) {
        const size_t had = vertex_registers_.size();
        vertex_registers_.resize(had + registers);
        listed = vertex_registers_.data() + had;
      }
      for (uint32_t i = 0; i < 4; ++i) {
        uint64_t bits = constants.float_bitmap[i];
        while (bits) {
          const uint32_t start = uint32_t(std::countr_zero(bits));
          const uint32_t count = uint32_t(std::countr_zero(~(bits >> start)));
          bits &= count >= 64 ? 0 : ~(((uint64_t(1) << count) - 1) << start);
          const uint32_t first_register = (i << 6) + start;
          const size_t bytes = size_t(count) * 16;
          std::memcpy(to, &regs[first + (first_register << 2)], bytes);
          if (sized_constant >= first_register && sized_constant < first_register + count)
            std::memcpy(to + size_t(sized_constant - first_register) * 16, host_size, 16);
          if (listed) std::iota(listed, listed + count, uint8_t(first_register)), listed += count;
          to += bytes;
        }
      }
      if (total) std::memcpy(out, kept_constants.data() + kept, total);
      out += total;
    }
    for (uint32_t i = 0; i < 4 && !const_copy_once; ++i) {
      uint64_t bits = constants.float_bitmap[i];
      while (bits) {
        uint32_t start = uint32_t(std::countr_zero(bits));
        uint32_t count = uint32_t(std::countr_zero(~(bits >> start)));
        bits &= count >= 64 ? 0 : ~(((uint64_t(1) << count) - 1) << start);
        uint32_t first_register = (i << 6) + start;
        size_t bytes = size_t(count) * 16;
        std::memcpy(out, &regs[first + (first_register << 2)], bytes);
        if (sized_constant >= first_register && sized_constant < first_register + count) {
          std::memcpy(out + size_t(sized_constant - first_register) * 16, host_size, 16);
        }
        if (keep) {
          // From the register file, not from `out`: the mapped buffer is write-combined memory, slow to read back
          // (with DLAA in a GH Metallica song, a sixth of the renderer thread's time, D120).
          size_t kept = kept_constants.size();
          const auto* source = reinterpret_cast<const uint8_t*>(&regs[first + (first_register << 2)]);
          kept_constants.insert(kept_constants.end(), source, source + bytes);
          if (sized_constant >= first_register && sized_constant < first_register + count) {
            std::memcpy(kept_constants.data() + kept + size_t(sized_constant - first_register) * 16, host_size, 16);
          }
          if (!stage) {
            size_t registers = vertex_registers_.size();
            vertex_registers_.resize(registers + count);
            std::iota(vertex_registers_.begin() + registers, vertex_registers_.end(), uint8_t(first_register));
          }
        }
        out += bytes;
      }
    }
    profile.Mark(kStepConstHooks);
    // D154: a model placed from another camera than the frame's, moved onto it (SetAttachedCameraMove).
    if (!stage) MoveAttached(reinterpret_cast<const uint32_t*>(&regs[0]), first, constants.float_bitmap, mapped_start);
    if (!stage) MoveWeaponLayer(reinterpret_cast<const uint32_t*>(&regs[0]), first, constants.float_bitmap, mapped_start);
    if (!stage) {
      ClassifyWeapon(reinterpret_cast<const uint32_t*>(&regs[0]), first, constants.float_bitmap, viewport_info.z_min,
                     viewport_info.z_max);
      // D217: a vehicle's body in the rain (the user, 19 Nov 2026: "I though we applied weapon the wetness shader to
      // vehicle externals too", then "just vehicles"): known by its draw's index count (the night lamps' models: the
      // jeeps' and the tanks' bodies, the landing boat's), drawn with the weapon's wet copies of its colour texture.
      vehicle_draw_ = snow_vehicle_draw_ = false;  // (D504: the latter known with snow lying, wet or not)
      wet_bake_view_ = nullptr, vehicle_world_register_ = ~0u, vehicle_clear_ = nullptr;  // D470, D482
      const bool wet_now = wet_count_ * wet_show_ >= 0.01f;
      if (wet_models_ && !weapon_draw_ && (wet_now || surface_mask_snow_vehicles_ || blocker_skip_vehicles_)) {
        const uint32_t n = primitives.guest_draw_vertex_count;
        for (size_t k = 0; k + 1 < wet_models_->size(); k += 2)
          if ((*wet_models_)[k] == n) {
            snow_vehicle_draw_ = true;
            if (!wet_now) continue;
            vehicle_draw_ = true, vehicle_world_register_ = (*wet_models_)[k + 1];
            if (wet_model_clears_ && k / 2 < wet_model_clears_->size()) vehicle_clear_ = &(*wet_model_clears_)[k / 2];
          }
      }
    }
    ApplyOutdoorLight(shader->GetUcodeDataHash(), stage, reinterpret_cast<const uint32_t*>(&regs[0]), first,
                      constants.float_bitmap, mapped_start);
    // D252: the planar reflection's copy lit the same (the hour's light, the night's): from the register file it held
    // the game's own afternoon, and at night the mirrored island shone bright under a dark one (run pl_night).
    if (planar_on_ && kept_constants.size() == size_t(out - mapped_start))
      ApplyOutdoorLight(shader->GetUcodeDataHash(), stage, reinterpret_cast<const uint32_t*>(&regs[0]), first,
                        constants.float_bitmap, kept_constants.data());
    // NXR_NEAR_DUMP=<seconds>,<frames> (a diagnosis aid): from that many seconds after the first draw, on that many
    // frames, every draw whose vertex shader's first perspective block is a near projection (near plane under half a
    // metre: first person models and the nearest scenery): its shader, the block's register and every float constant
    // it uses, as floats.
    if (!stage) {
      static const std::pair<double, int> near_dump = [] {
        const char* v = std::getenv("NXR_NEAR_DUMP");
        if (!v || !*v) return std::pair<double, int>(-1.0, 0);
        const char* comma = std::strchr(v, ',');
        return std::pair<double, int>(std::atof(v), comma ? std::atoi(comma + 1) : 4);
      }();
      if (near_dump.first >= 0) {
        static const auto since = std::chrono::steady_clock::now();
        static uint64_t first_frame = 0;
        const uint64_t now_frame = device_->frames_presented();
        if (std::chrono::duration<double>(std::chrono::steady_clock::now() - since).count() >= near_dump.first) {
          if (!first_frame) first_frame = now_frame;
          if (now_frame < first_frame + uint64_t(near_dump.second)) {
            std::vector<uint8_t> numbers, values;
            for (uint32_t i = 0; i < 4; ++i) {
              uint64_t bits = constants.float_bitmap[i];
              while (bits) {
                uint32_t bit = uint32_t(std::countr_zero(bits));
                bits &= bits - 1;
                uint32_t reg = (i << 6) + bit;
                numbers.push_back(uint8_t(reg));
                const auto* src = reinterpret_cast<const uint8_t*>(&regs[first + (reg << 2)]);
                values.insert(values.end(), src, src + 16);
              }
            }
            uint32_t index = 0;
            bool transposed = false;
            GtaoProjection projection;
            if (CameraVote::FindMatrix(values.data(), numbers.data(), uint32_t(numbers.size()), index, transposed) &&
                GtaoProjection::FromMatrix(CameraVote::MatrixAt(values.data(), index, transposed), projection) &&
                projection.near_plane() > 0.0f && projection.near_plane() < 0.5f) {
              std::string line = fmt::format("[native_x_renderer] near draw: frame {} vs {:016X} block c{}{} near {:.3f}:",
                                             now_frame, shader->GetUcodeDataHash(), numbers[index],
                                             transposed ? " (columns)" : "", projection.near_plane());
              for (size_t k = 0; k < numbers.size() && k < 40; ++k) {
                float f[4];
                std::memcpy(f, values.data() + k * 16, 16);
                line += fmt::format(" c{}=({:.4f} {:.4f} {:.4f} {:.4f})", numbers[k], f[0], f[1], f[2], f[3]);
              }
              REXLOG_INFO("{}", line);
            }
          }
        }
      }
    }
    // D138: the object's world-view-projection between its last two ticks, in the GPU's copy only.
    if (!stage && tick_interpolation_ && state.depth_write && !vertex_registers_.empty() && sized &&
        sized->guest_width == jitter_size_[0] && sized->guest_height == jitter_size_[1]) {
      uint32_t first_vertex = 0;
      for (uint32_t i = 0; i < std::size(vertex_constants.vertex_fetch_bitmap) && !first_vertex; ++i) {
        uint32_t bits = vertex_constants.vertex_fetch_bitmap[i];
        uint32_t bit;
        while (!first_vertex && rex::bit_scan_forward(bits, &bit)) {
          bits &= ~(1u << bit);
          xenos::xe_gpu_vertex_fetch_t fetch = regs.GetVertexFetch(i * 32 + bit);
          if (fetch.type == xenos::FetchConstantType::kVertex) first_vertex = fetch.address;
        }
      }
      struct {
        uint64_t vertex_shader;
        uint32_t vertex_address, index_address, vertex_count, index_type;
      } key{vertex_shader->GetUcodeDataHash(), first_vertex, regs[rg::XE_GPU_REG_VGT_DMA_BASE],
            primitives.guest_draw_vertex_count, uint32_t(primitives.index_buffer_type)};
      // The first perspective-looking block only: blending the others too (shadow and light projections) darkened
      // the whole frame (run vcam8).
      tick_trace_shader_ = vertex_shader->GetUcodeDataHash();
      TickInterpolate(XXH3_64bits(&key, sizeof(key)), vertex_constants_.data(), vertex_registers_.data(),
                      uint32_t(vertex_registers_.size()), mapped_start, 0);
    }
  }
  // The bool/loop constants: uploaded when they differ from the last upload of this frame (D81); they rarely
  // change. The fetch constants change with nearly every draw (its textures): compared, they cost more than the
  // upload they would save.
  profile.Mark(kStepConstFetch);
  uint64_t frame = device_->frames_presented();
  const auto* bool_loop = reinterpret_cast<const uint8_t*>(&regs[rg::XE_GPU_REG_SHADER_CONSTANT_BOOL_000_031]);
  if (uploaded_frame_ != frame || std::memcmp(uploaded_bool_loop_.data(), bool_loop, kBoolLoopConstantsSize)) {
    MappedBuffer map(recorder, bool_loop_constants_buffer_, &uploads_);
    std::memcpy(map.data(), bool_loop, kBoolLoopConstantsSize);
    std::memcpy(uploaded_bool_loop_.data(), bool_loop, kBoolLoopConstantsSize);
    uploaded_frame_ = frame;
  }
  {
    MappedBuffer map(recorder, fetch_constants_buffer_, &uploads_);
    std::memcpy(map.data(), &regs[rg::XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0], kFetchConstantsSize);
    // 13 Nov 2026 ("set a clamp on texture bias with Anisotropic Filtering enabled"): with anisotropic filtering
    // forced (anisotropic_override 2x and up), a texture's own negative LOD bias (its fetch constant's word 4, bits
    // 12 to 21, in 1/32 of a level; the translated shaders scale their gradients by it) is taken as none. A game sets
    // it to sharpen a trilinear picture at 720 lines; anisotropic filtering does that without the sparkle a sharper
    // level than the screen can show gives in motion. Only the constants this draw's shaders sample as textures: the
    // same registers hold vertex fetches.
    if (const int32_t forced = REXCVAR_GET(anisotropic_override); forced >= 2 && forced < 6) {
      auto* words = reinterpret_cast<uint32_t*>(map.data());
      for (uint32_t mask = used_texture_mask; mask; mask &= mask - 1) {
        uint32_t& word = words[std::countr_zero(mask) * 6 + 4];
        if (word & (1u << 21)) word &= ~(0x3FFu << 12);  // the field's sign bit: a negative bias
      }
    }
  }

  profile.Mark(kStepBindings);
  // Textures and samplers. Drawn at the reduced scale (D49), the samplers take the mip bias for it: log2 of
  // the reduced scale over the render scale, for the detail the upscaler brings back, and D836's -1 more (NVIDIA's
  // DLSS guide and AMD's FSR 3.1 guide: log2(render / display) - 1.0; -1.585 at Quality, -2 at Performance).
  float lod_bias = sized->reduced ? std::log2(sized->scale.x / scale_.x) +
                                        std::clamp(float(REXCVAR_GET(native_x_renderer_upscaler_mip_bias)), -2.0f, 0.0f)
                                  : 0.0f;
  // Each variable set only when its object changes (D82): in Kameo's first level 2 % of them do. With binding sets
  // (D111) the objects are listed instead, per stage the textures then the samplers, and the set for them found.
  bool bindings_changed = false;
  const bool binding_sets = pipeline->binding_sets_on;
  if (binding_sets) binding_objects_.clear();
  for (uint32_t stage = 0; stage < 2; ++stage) {
    const rg::SpirvShader* shader = stage_shaders[stage];
    if (!shader) continue;
    const auto& texture_bindings = shader->GetTextureBindingsAfterTranslation();
    for (size_t i = 0; i < texture_bindings.size() && i < pipeline->textures[stage].size(); ++i) {
      if (binding_sets) {
        IDeviceObject* view = nullptr;
        if (pipeline->textures[stage][i]) {
          const auto& binding = texture_bindings[i];
          view = textures_->View(binding.fetch_constant, regs.GetTextureFetch(binding.fetch_constant),
                                 binding.dimension, binding.is_signed);
          NoteShadowMap(stage, binding.fetch_constant, view);
        if (stage == 1 && weapon_draw_ && view && WeaponExportOn()) export_textures_.push_back({binding.fetch_constant, view});
        if (stage == 1 && !weapon_draw_ && skin_gun_address_ &&
            uint32_t(regs.GetTextureFetch(binding.fetch_constant).base_address) == skin_gun_address_)
          skin_3p_hit_ = true;
        view = SkinView(stage, binding.fetch_constant, view, *shader, regs);
        view = WetView(stage, binding.fetch_constant, view, *shader, regs);
        view = SeaSkyView(stage, binding.fetch_constant, view, *shader,
                          binding.dimension == rg::xenos::FetchOpDimension::kCube);
        if (stage == 1 && snow_grass_on_) {  // D428: the grass white while it snows (event or not)
          uint32_t loads = 0;
          const uint8_t kind = guest_textures_->ChristmasKind(binding.fetch_constant, &loads);
          if (SnowGrassKind(kind)) view = ChristmasRecolourView(view, kind, device_->frames_presented(), loads);  // (D604)
        }
        if (stage == 1 && xmas_on_) {
          XmasNote(binding.fetch_constant, *shader);
          uint32_t loads = 0;
          uint8_t kind = guest_textures_->ChristmasKind(binding.fetch_constant, &loads);  // D420
          if (kind == kXmasHutGrey) kind = XmasHutGrey(texture_bindings);  // D422
          if (ChristmasRecolourKind(kind) && (!ChristmasHutKind(kind) || XmasAtHut(regs)))
            view = ChristmasRecolourView(view, kind, device_->frames_presented(), loads);  // (D604: `loads`)
          if (ChristmasHutLog() && xmas_draw_key_n_ < 8) {
            uint32_t f = 0, w = 0, h = 0;
            xmas_draw_keys_[xmas_draw_key_n_] = guest_textures_->ChristmasKey(binding.fetch_constant, &f, &w, &h);
            xmas_draw_fwh_[xmas_draw_key_n_][0] = f, xmas_draw_fwh_[xmas_draw_key_n_][1] = w;
            xmas_draw_fwh_[xmas_draw_key_n_++][2] = h;
          }
          if (ChristmasHutLog() && XmasAtHut(regs)) {  // (tests: the textures drawn at the buildings with rooms, once)
            uint32_t f = 0, w = 0, h = 0;
            const uint64_t key = guest_textures_->ChristmasKey(binding.fetch_constant, &f, &w, &h);
            static std::set<uint64_t> told;
            if (key && told.size() < 160 && told.insert(key ^ (uint64_t(primitives.guest_draw_vertex_count) * 0x9E3779B97F4A7C15ull)).second)
              REXLOG_INFO("[native_x_renderer] Christmas huts (D422): drawn at a building: format {} {}x{} key {:016X}, "
                          "fetch {}, {} indices, kind {}", f, w, h, key, binding.fetch_constant,
                          primitives.guest_draw_vertex_count, ChristmasTextureName(kind));
          }
        }
        {  // NXR_WEAPON_LOG=2 (research): 95 s in, each pixel shader's textures with the draw's depth range, once
          static const bool log2 = [] {
            const char* v = std::getenv("NXR_WEAPON_LOG");
            return v && *v == '2';
          }();
          if (log2 && stage == 1 && view) {
            static const auto since = std::chrono::steady_clock::now();
            static std::set<uint64_t> said2;
            const auto f = regs.GetTextureFetch(binding.fetch_constant);
            if (std::chrono::duration<double>(std::chrono::steady_clock::now() - since).count() > 95.0 &&
                f.size_2d.width + 1 >= 256 && said2.size() < 400 &&
                said2.insert(shader->GetUcodeDataHash() * 131 + binding.fetch_constant * 7 + uint64_t(viewport_info.z_max * 1000)).second) {
              REXLOG_INFO("[native_x_renderer] tex: PS {:016X} z {:.4f} {:.4f} fetch {} format {} {}x{} base {:05X} cam0 {}",
                          shader->GetUcodeDataHash(), viewport_info.z_min, viewport_info.z_max, binding.fetch_constant,
                          uint32_t(f.format), f.size_2d.width + 1, f.size_2d.height + 1, uint32_t(f.base_address),
                          weapon_draw_ ? 1 : 0);
            }
          }
        }
        // NXR_WEAPON_LOG=1 (research for the wetness): the first person weapon's and hands' textures, each once.
        if (stage == 1 && weapon_draw_ && view) {
          static const bool log = [] {
            const char* v = std::getenv("NXR_WEAPON_LOG");
            return v && *v == '1';
          }();
          static std::set<uint64_t> said;
          const auto fetch = regs.GetTextureFetch(binding.fetch_constant);
          const uint64_t key = shader->GetUcodeDataHash() * 31 + binding.fetch_constant + (uint64_t(fetch.base_address) << 8);
          if (log && said.size() < 120 && said.insert(key).second) {
            const TextureDesc& d = static_cast<ITextureView*>(view)->GetTexture()->GetDesc();
            REXLOG_INFO("[native_x_renderer] weapon texture: PS {:016X} fetch {} guest format {} {}x{} base {:05X}; host "
                        "{}x{} format {} mips {} name {}", shader->GetUcodeDataHash(), binding.fetch_constant,
                        uint32_t(fetch.format), fetch.size_2d.width + 1, fetch.size_2d.height + 1,
                        uint32_t(fetch.base_address), d.Width, d.Height, int(d.Format), d.MipLevels, d.Name ? d.Name : "");
          }
        }
        }
        binding_objects_.push_back(view);
        continue;
      }
      if (IShaderResourceVariable* variable = pipeline->textures[stage][i]) {
        const auto& binding = texture_bindings[i];
        IDeviceObject* view = textures_->View(binding.fetch_constant, regs.GetTextureFetch(binding.fetch_constant),
                                              binding.dimension, binding.is_signed);
        NoteShadowMap(stage, binding.fetch_constant, view);
        if (stage == 1 && weapon_draw_ && view && WeaponExportOn()) export_textures_.push_back({binding.fetch_constant, view});
        if (stage == 1 && !weapon_draw_ && skin_gun_address_ &&
            uint32_t(regs.GetTextureFetch(binding.fetch_constant).base_address) == skin_gun_address_)
          skin_3p_hit_ = true;
        view = SkinView(stage, binding.fetch_constant, view, *shader, regs);
        view = WetView(stage, binding.fetch_constant, view, *shader, regs);
        view = SeaSkyView(stage, binding.fetch_constant, view, *shader,
                          binding.dimension == rg::xenos::FetchOpDimension::kCube);
        if (stage == 1 && snow_grass_on_) {  // D428: the grass white while it snows (event or not)
          uint32_t loads = 0;
          const uint8_t kind = guest_textures_->ChristmasKind(binding.fetch_constant, &loads);
          if (SnowGrassKind(kind)) view = ChristmasRecolourView(view, kind, device_->frames_presented(), loads);  // (D604)
        }
        if (stage == 1 && xmas_on_) {
          XmasNote(binding.fetch_constant, *shader);
          uint32_t loads = 0;
          uint8_t kind = guest_textures_->ChristmasKind(binding.fetch_constant, &loads);  // D420
          if (kind == kXmasHutGrey) kind = XmasHutGrey(texture_bindings);  // D422
          if (ChristmasRecolourKind(kind) && (!ChristmasHutKind(kind) || XmasAtHut(regs)))
            view = ChristmasRecolourView(view, kind, device_->frames_presented(), loads);  // (D604: `loads`)
          if (ChristmasHutLog() && xmas_draw_key_n_ < 8) {
            uint32_t f = 0, w = 0, h = 0;
            xmas_draw_keys_[xmas_draw_key_n_] = guest_textures_->ChristmasKey(binding.fetch_constant, &f, &w, &h);
            xmas_draw_fwh_[xmas_draw_key_n_][0] = f, xmas_draw_fwh_[xmas_draw_key_n_][1] = w;
            xmas_draw_fwh_[xmas_draw_key_n_++][2] = h;
          }
          if (ChristmasHutLog() && XmasAtHut(regs)) {  // (tests: the textures drawn at the buildings with rooms, once)
            uint32_t f = 0, w = 0, h = 0;
            const uint64_t key = guest_textures_->ChristmasKey(binding.fetch_constant, &f, &w, &h);
            static std::set<uint64_t> told;
            if (key && told.size() < 160 && told.insert(key ^ (uint64_t(primitives.guest_draw_vertex_count) * 0x9E3779B97F4A7C15ull)).second)
              REXLOG_INFO("[native_x_renderer] Christmas huts (D422): drawn at a building: format {} {}x{} key {:016X}, "
                          "fetch {}, {} indices, kind {}", f, w, h, key, binding.fetch_constant,
                          primitives.guest_draw_vertex_count, ChristmasTextureName(kind));
          }
        }
        {  // NXR_WEAPON_LOG=2 (research): 95 s in, each pixel shader's textures with the draw's depth range, once
          static const bool log2 = [] {
            const char* v = std::getenv("NXR_WEAPON_LOG");
            return v && *v == '2';
          }();
          if (log2 && stage == 1 && view) {
            static const auto since = std::chrono::steady_clock::now();
            static std::set<uint64_t> said2;
            const auto f = regs.GetTextureFetch(binding.fetch_constant);
            if (std::chrono::duration<double>(std::chrono::steady_clock::now() - since).count() > 95.0 &&
                f.size_2d.width + 1 >= 256 && said2.size() < 400 &&
                said2.insert(shader->GetUcodeDataHash() * 131 + binding.fetch_constant * 7 + uint64_t(viewport_info.z_max * 1000)).second) {
              REXLOG_INFO("[native_x_renderer] tex: PS {:016X} z {:.4f} {:.4f} fetch {} format {} {}x{} base {:05X} cam0 {}",
                          shader->GetUcodeDataHash(), viewport_info.z_min, viewport_info.z_max, binding.fetch_constant,
                          uint32_t(f.format), f.size_2d.width + 1, f.size_2d.height + 1, uint32_t(f.base_address),
                          weapon_draw_ ? 1 : 0);
            }
          }
        }
        // NXR_WEAPON_LOG=1 (research for the wetness): the first person weapon's and hands' textures, each once.
        if (stage == 1 && weapon_draw_ && view) {
          static const bool log = [] {
            const char* v = std::getenv("NXR_WEAPON_LOG");
            return v && *v == '1';
          }();
          static std::set<uint64_t> said;
          const auto fetch = regs.GetTextureFetch(binding.fetch_constant);
          const uint64_t key = shader->GetUcodeDataHash() * 31 + binding.fetch_constant + (uint64_t(fetch.base_address) << 8);
          if (log && said.size() < 120 && said.insert(key).second) {
            const TextureDesc& d = static_cast<ITextureView*>(view)->GetTexture()->GetDesc();
            REXLOG_INFO("[native_x_renderer] weapon texture: PS {:016X} fetch {} guest format {} {}x{} base {:05X}; host "
                        "{}x{} format {} mips {} name {}", shader->GetUcodeDataHash(), binding.fetch_constant,
                        uint32_t(fetch.format), fetch.size_2d.width + 1, fetch.size_2d.height + 1,
                        uint32_t(fetch.base_address), d.Width, d.Height, int(d.Format), d.MipLevels, d.Name ? d.Name : "");
          }
        }
        if (pipeline->texture_objects[stage][i] != view) {
          recorder.Do([variable, view](IDeviceContext*) { variable->Set(view); });
          pipeline->texture_objects[stage][i] = view;
          ++stats_.bindings_set;
          bindings_changed = true;
        }
        pipeline->textures_set = true;
      }
    }
    const auto& sampler_bindings = shader->GetSamplerBindingsAfterTranslation();
    for (size_t i = 0; i < sampler_bindings.size() && i < pipeline->samplers[stage].size(); ++i) {
      if (binding_sets) {
        binding_objects_.push_back(
            pipeline->samplers[stage][i]
                ? textures_->Sampler(regs.GetTextureFetch(sampler_bindings[i].fetch_constant), sampler_bindings[i],
                                     lod_bias)
                : nullptr);
        continue;
      }
      if (IShaderResourceVariable* variable = pipeline->samplers[stage][i]) {
        IDeviceObject* sampler =
            textures_->Sampler(regs.GetTextureFetch(sampler_bindings[i].fetch_constant), sampler_bindings[i], lod_bias);
        if (pipeline->sampler_objects[stage][i] != sampler) {
          recorder.Do([variable, sampler](IDeviceContext*) { variable->Set(sampler); });
          pipeline->sampler_objects[stage][i] = sampler;
          ++stats_.bindings_set;
          bindings_changed = true;
        }
      }
    }
  }

  // D423: the air raid's bombers, while the event is on: their places kept for Santa's sleigh (christmas_sleigh.cpp),
  // the planes not drawn once the sleigh can be (left out below, where the draw's viewport is known: the sleigh's
  // camera when no terrain is drawn); their parts drawn on their own (propellers, glass) and their shadows left out
  // with them, and their bombs: presents.
  bool xmas_hide = false;
  if (xmas_bomber_now_) {
    ChristmasBomberPlanes(reinterpret_cast<const float*>(&regs[rg::XE_GPU_REG_SHADER_CONSTANT_000_X]),
                          device_->frames_presented());
    if (ChristmasHutLog()) XmasRaidLog(regs, 0);  // (tests: the planes for the log of what is drawn near them)
    xmas_hide = ChristmasSleighReady();
  } else if (xmas_on_ && ChristmasSleighReady()) {
    const float* constants = reinterpret_cast<const float*>(&regs[rg::XE_GPU_REG_SHADER_CONSTANT_000_X]);
    if (xmas_bomb_now_) {
      xmas_hide = ChristmasBombPlace(constants, device_->frames_presented());
    } else {
      // D427: only a model's draw, by its vertex shader's world or bone registers (the matrix table's).
      static const bool old_way = std::getenv("NXR_XMAS_BOMBER_PART_OLD") != nullptr;
      uint8_t camera = 255, kind = 0, world = 255, bones = 255;
      const bool listed = CameraVote::ListedMatrices(draw_vertex_shader_, camera, kind, world, bones);
      if ((old_way || (listed && (world != 255 || bones != 255))) &&
          ChristmasBomberPart(constants, primitives.guest_draw_vertex_count, device_->frames_presented(),
                              draw_vertex_shader_, world, bones, old_way)) {
        return false;
      }
    }
  }

  // D111: the pipeline's binding set for these objects, created on first use.
  BindingSet* set = nullptr;
  if (binding_sets) {
    bool created = false;
    set = pipelines_->FindSet(*pipeline, binding_objects_, device_->frames_presented(), &created);
    if (!set) {
      ++stats_.failed;
      uploaded_frame_ = UINT64_MAX;
      return false;
    }
    if (created) ++stats_.binding_sets_created;
  }

  // D190: the picture just after the sea's last draw, taken before the next draw that is not the sea's.
  if (sea_after_due_ && !(pixel_shader && IsSeaShader(pixel_shader->GetUcodeDataHash()))) TakeSeaAfter();
  profile.Mark(kStepRecord);
  // D822: a sparse bind of the guest memory mirror since the last draw (D174: its first write into a 1 MB block, by
  // this draw's uploads or a resolve) flushed the context: the targets, viewport and shader resources are bound and
  // committed again. Skipped as unchanged (D30, D81, D82), a draw sharing the last one's binding set read its
  // descriptors through whatever the new command buffer held: a GPU page fault on the ROG Ally at about one FSR 3
  // spawn in five (radv "GPUVM fault ... SQC (data)", a draw of the game's after one that read its indices from the
  // mirror).
  if (memory_ && memory_->mirror_binds() != mirror_binds_seen_) {
    mirror_binds_seen_ = memory_->mirror_binds();
    TargetsChanged();
  }
  // Record the draw. The targets are bound only when they change (D30).
  std::array<ITextureView*, 5> views{render_target_views[0], render_target_views[1], render_target_views[2],
                                     render_target_views[3], depth_view};
  if (!bound_valid_ || bound_count_ != render_target_count || bound_ != views) {
    recorder.Do([views, count = render_target_count](IDeviceContext* context) mutable {
      context->SetRenderTargets(count, views.data(), views[4], RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    });
    bound_ = views;
    bound_count_ = render_target_count;
    bound_valid_ = true;
    viewport_valid_ = false;  // DiligentCore sets the viewport to the targets' size (D81)
    committed_ = nullptr;     // and the shader resources are committed again, transitioning what was a target (D82)
  }
  // D551: the held flag's draws, kept from the world's pass, drawn before the first person weapon's first draw (after
  // the game cleared the depth for it), so the hands and the flag hide each other.
  held_match_ = held_range ? HeldMatch() : -1;
  if (weapon_draw_ && held_on_) {
    // NXR_HELD_LOG=1: the weapon pass's draws on a few frames: depth state and target (whether the hands test against
    // the flag's depth).
    static const bool held_log = std::getenv("NXR_HELD_LOG") != nullptr;
    static uint64_t log_frame = 0;
    static int frames = 0, in_frame = 0;
    static const void* replay_depth = nullptr;
    const uint64_t f = device_->frames_presented();
    if (!held_draws_.empty()) replay_depth = bound_[4];
    if (held_log && frames < 3) {
      if (f != log_frame) log_frame = f, in_frame = 0, ++frames;
      if (in_frame++ < 24)
        REXLOG_INFO("[native_x_renderer] held flag (D551): weapon draw {} of frame {}: {} vertices, depth {} (write {}, "
                    "test {}), range {:.4f} to {:.4f}, {} depth target{}", in_frame, f, primitives.host_draw_vertex_count,
                    state.depth_enable ? "on" : "off", state.depth_write ? 1 : 0, int(state.depth_func), weapon_z_[0],
                    weapon_z_[1], bound_[4] == replay_depth ? "the replay's" : "another",
                    held_draws_.empty() ? "" : " (the flag drawn before it)");
    }
  }
  // (Not before one of its own draws: drawn with the arms' spread, they have the weapon's projection. The game draws
  // the arms first, then the world with the held pole, and the arms again after the depth is cleared: that is the
  // pass they are drawn again before. Run ctfreach6's trace.)
  if (weapon_draw_ && held_match_ < 0 && !held_draws_.empty()) DrawHeld(state);
  recorder.Do([pso = pipeline->pso.RawPtr(), uploads = uploads_](IDeviceContext* context) {
    for (uint32_t i = 0; i < uploads.count; ++i) Upload(context, uploads.list[i].buffer, uploads.list[i].size, uploads.list[i].data);
    context->SetPipelineState(pso);
  });
  // The shader resources are committed when something changed since the last draw committed them (D82): another
  // pipeline, a texture or sampler, the render targets, or a texture no longer readable (loaded, copied or drawn
  // into since). DiligentCore allocates and writes a descriptor set for the textures and samplers on every
  // commit; in Kameo's first level three draws in four have the last draw's pipeline and resources.
  if (set) {
    // D111: the set's binding, its variables written when it was created; committed when it is not the last
    // committed one, or one of its textures is no longer readable.
    // NXR_COMMIT_ALWAYS=1 (a diagnosis aid): every draw commits its set, whatever the last one was.
    static const bool commit_always = [] {
      const char* v = std::getenv("NXR_COMMIT_ALWAYS");
      return v && *v == '1';
    }();
    // Also when something used the context directly since the last commit: a pass of the renderer's that set its own
    // pipeline and committed its own resources without TargetsChanged. DiligentCore then unbinds the draw's set when
    // its pipeline comes back, and a draw ran with no descriptor set bound (VUID-vkCmdDrawIndexed-None-08600): a
    // GPU reads whatever is there; Mesa's lavapipe crashed (the port's Linux client, 25 Nov 2026).
    const uint64_t direct_uses = device_->recorder().direct_uses();
    const bool changed = committed_ != set || direct_uses != committed_direct_uses_ || commit_always;
    committed_direct_uses_ = direct_uses;
    recorder.Do([set, changed](IDeviceContext* context) {
      if (changed || !TexturesReadable(*set))
        context->CommitShaderResources(set->srb, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    });
    committed_ = set;
    if (changed) ++stats_.committed;
  } else if (IDeviceContext* context = device_->context();
             bindings_changed || committed_ != pipeline || !TexturesReadable(*pipeline)) {
    context->CommitShaderResources(pipeline->srb, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    committed_ = pipeline;
    ++stats_.committed;
  }
  pipeline->last_drawn = device_->frames_presented();
  // Guest pixels to host pixels: the target's scale per axis (the render scale, D37, D38; the reduced one,
  // D49); in a 2D layer kept at the game's aspect ratio (D43), the smaller of the two on both axes, and an
  // offset that centers the target's guest area in its host size.
  const RenderScale& target_scale = sized->scale;
  float scale_x = target_scale.x, scale_y = target_scale.y, offset_x = 0.0f, offset_y = 0.0f;
  // NXR_XHAIR_LOG=1 (a developer's, 24 Nov 2026: which of the crosshair sheet's draws is the hit marker, sprite 5 at
  // 180, 2, 32 x 32 on the sheet): each kind of HUD draw from the sheet, once: its vertex layout and first vertices.
  static const bool xhair_log = [] {
    const char* v = std::getenv("NXR_XHAIR_LOG");
    return v && *v == '1';
  }();
  if (xhair_log && !state.depth_enable && pixel_shader) {
    if (const uint32_t mask = pixel_shader->GetUsedTextureMaskAfterTranslation()) {
      uint32_t first = 0;
      while (!(mask & (1u << first))) ++first;
      const auto fetch = regs.GetTextureFetch(first);
      auto* kernel = rex::system::kernel_state();
      const auto& bindings = vertex_shader->GetVertexBindings();
      if (uint32_t(fetch.format) == 6 && fetch.size_2d.width + 1 == 256 && fetch.size_2d.height + 1 == 256 && kernel &&
          kernel->memory() && !bindings.empty()) {
        const auto& binding = bindings[0];
        const xenos::xe_gpu_vertex_fetch_t vf = regs.GetVertexFetch(binding.fetch_constant);
        const uint8_t* data = kernel->memory()->TranslatePhysical<const uint8_t*>(vf.address << 2);
        const uint32_t stride = binding.stride_words * 4, count = registers_->values[rg::XE_GPU_REG_VGT_DRAW_INITIATOR] >> 16;
        std::string layout, verts;
        for (const auto& attribute : binding.attributes) {
          const auto& a = attribute.fetch_instr.attributes;
          layout += fmt::format(" {}@{}", int(a.data_format), a.offset * 4);
        }
        for (uint32_t v = 0; v < std::min<uint32_t>(count, 6) && data && stride; ++v) {
          verts += " [";
          for (uint32_t w = 0; w < stride / 4 && w < 8; ++w) {
            uint32_t word;
            std::memcpy(&word, data + size_t(v) * stride + w * 4, 4);
            word = rex::byte_swap(word);
            float f;
            std::memcpy(&f, &word, 4);
            const uint16_t hi = uint16_t(word >> 16), lo = uint16_t(word);
            verts += fmt::format(" {:.4g}|{:04X}.{:04X}", f, hi, lo);
          }
          verts += " ]";
        }
        // The vertex shader's float constants it uses (the sprite's place on the sheet is a texture matrix there).
        {
          const auto& cm = vertex_shader->GetConstantRegisterMap();
          int shown = 0;
          verts += " consts";
          for (uint32_t r = 0; r < 256 && shown < 16; ++r) {
            if (!(cm.float_bitmap[r >> 6] & (uint64_t(1) << (r & 63)))) continue;
            float c[4];
            std::memcpy(c, &regs[rg::XE_GPU_REG_SHADER_CONSTANT_000_X + r * 4], sizeof(c));
            verts += fmt::format(" c{}=({:.4g} {:.4g} {:.4g} {:.4g})", r, c[0], c[1], c[2], c[3]);
            ++shown;
          }
        }
        static std::set<std::string> said;
        const std::string key = fmt::format("{:016X}{:016X}{}{}", vertex_program.hash, pixel_program.hash, count, layout);
        if (said.size() < 64 && said.insert(key + verts.substr(0, 60)).second)
          REXLOG_INFO("[native_x_renderer] crosshair sheet draw: vs {:016X} ps {:016X} {} vertices, stride {}, layout{}:{}",
                      vertex_program.hash, pixel_program.hash, count, stride, layout, verts);
      }
    }
  }
  // HideCrosshair: a HUD draw (no depth test) whose first texture is the crosshair sheet is left out, but for the hit
  // marker (the user, 24 Nov 2026: "we also hide the hit marker. We need to keep the hit marker shown"). The sheet's
  // sprites are quads in the movie's units with no texture coordinates; the vertex shader's c11 and c12 are the
  // texture matrix (u = c11.x x + c11.w, v = c12.y y + c12.w; run xh2): a quad that lands within the hit marker's
  // place on the sheet (sprite 5: 180, 2, 32 x 32 pixels; its quad 36 across) is drawn.
  if (!state.depth_enable && pixel_shader &&
      g_hide_crosshair_until.load(std::memory_order_relaxed) > std::chrono::steady_clock::now().time_since_epoch().count()) {
    if (const uint32_t mask = pixel_shader->GetUsedTextureMaskAfterTranslation()) {
      uint32_t first = 0;
      while (!(mask & (1u << first))) ++first;
      const auto fetch = regs.GetTextureFetch(first);
      if (uint32_t(fetch.format) == 6 && fetch.size_2d.width + 1 == 256 && fetch.size_2d.height + 1 == 256) {
        bool hit_marker = false;
        auto* kernel = rex::system::kernel_state();
        const auto& bindings = vertex_shader->GetVertexBindings();
        const uint32_t count = registers_->values[rg::XE_GPU_REG_VGT_DRAW_INITIATOR] >> 16;
        if (kernel && kernel->memory() && !bindings.empty() && count && count <= 64 && bindings[0].stride_words == 2) {
          const xenos::xe_gpu_vertex_fetch_t vf = regs.GetVertexFetch(bindings[0].fetch_constant);
          const uint8_t* data = kernel->memory()->TranslatePhysical<const uint8_t*>(vf.address << 2);
          float lo[2] = {1e30f, 1e30f}, hi[2] = {-1e30f, -1e30f};
          for (uint32_t v = 0; data && v < count; ++v)
            for (int i = 0; i < 2; ++i) {
              uint32_t word;
              std::memcpy(&word, data + size_t(v) * 8 + i * 4, 4);
              word = rex::byte_swap(word);
              float f;
              std::memcpy(&f, &word, 4);
              if (std::isfinite(f)) lo[i] = std::min(lo[i], f), hi[i] = std::max(hi[i], f);
            }
          float c11[4], c12[4];
          std::memcpy(c11, &regs[rg::XE_GPU_REG_SHADER_CONSTANT_000_X + 11 * 4], sizeof(c11));
          std::memcpy(c12, &regs[rg::XE_GPU_REG_SHADER_CONSTANT_000_X + 12 * 4], sizeof(c12));
          if (lo[0] <= hi[0] && lo[1] <= hi[1]) {
            // The quad's corners on the sheet, in its pixels.
            const float u0 = (c11[0] * lo[0] + c11[3]) * 256.0f, u1 = (c11[0] * hi[0] + c11[3]) * 256.0f;
            const float v0 = (c12[1] * lo[1] + c12[3]) * 256.0f, v1 = (c12[1] * hi[1] + c12[3]) * 256.0f;
            const float ul = std::min(u0, u1), ur = std::max(u0, u1), vt = std::min(v0, v1), vb = std::max(v0, v1);
            hit_marker = ul > 170.0f && ur < 222.0f && vt > -6.0f && vb < 42.0f && ur - ul > 8.0f;
          }
        }
        if (!hit_marker) {
          NoteRuleSkip("the crosshair while aiming (HideCrosshair)", pixel_shader->GetUcodeDataHash(),
                       vertex_shader->GetUcodeDataHash(), count, 0, 0, ~0u);  // D249
          return false;
        }
        static bool said = false;
        if (!said) {
          said = true;
          REXLOG_INFO("[native_x_renderer] crosshair hidden while aiming: the hit marker drawn");
        }
      }
    }
  }
  HudPlace place;
  place.align = aspect_align_;
  const bool hud_scaling = hud_scale_ != 1.0f || minimap_scale_ != 1.0f;
  bool hud_placed = false;
  uint32_t hud_pixel_mask = 0;
  if (hud_classify_ && ((aspect_box_ && target_scale.x != target_scale.y) || hud_scaling)) {
    hud_sheet_w_ = hud_sheet_h_ = hud_sheet_format_ = 0;
    if (const uint32_t pixel_mask = pixel_shader ? pixel_shader->GetUsedTextureMaskAfterTranslation() : 0) {
      hud_pixel_mask = pixel_mask;
      uint32_t first = 0;
      while (!(pixel_mask & (1u << first))) ++first;
      const auto fetch = regs.GetTextureFetch(first);
      hud_sheet_w_ = fetch.size_2d.width + 1, hud_sheet_h_ = fetch.size_2d.height + 1;
      hud_sheet_format_ = uint32_t(fetch.format);
    }
    place = ClassifyHudDraw(copies, vertex_program.hash), hud_placed = true;
  }
  // NXR_BOX_LOG=1 (a diagnosis aid, 19 Nov 2026: the loading screen's fade to black boxed at 16:9 on a wider screen):
  // each boxed draw whose viewport covers the whole canvas, with how it was placed.
  if (aspect_box_ && place.mode != HudMode::kStretch && target_scale.x != target_scale.y) {
    static const bool box_log = std::getenv("NXR_BOX_LOG") != nullptr;
    static std::set<uint64_t> box_said;  // once per shader, mode and extent (the same fade every frame filled the log)
    const uint64_t key = vertex_program.hash ^ pixel_program.hash ^ uint64_t(place.mode) << 56 ^
                         uint64_t(std::lround(place.lo * 20) & 0xFF) << 48 ^ uint64_t(std::lround(place.hi * 20) & 0xFF) << 40;
    if (box_log && box_said.size() < 400 && viewport_info.xy_extent[0] >= sized->guest_width &&
        viewport_info.xy_extent[1] >= sized->guest_height && box_said.insert(key).second) {
      REXLOG_INFO("[native_x_renderer] box log: vs {:016X} ps {:016X} textures {:X} mode {} placed {} classify {} menu {} "
                  "clip x {:.2f}..{:.2f} y {:.2f}..{:.2f}, {} vertices, {} copies, {} registers",
                  vertex_program.hash, pixel_program.hash, hud_pixel_mask, int(place.mode), hud_placed, hud_classify_,
                  hud_menu_, place.lo, place.hi, place.y_lo, place.y_hi,
                  registers_->values[rg::XE_GPU_REG_VGT_DRAW_INITIATOR] >> 16, copies.size(), vertex_registers_.size());
    }
  }
  if (aspect_box_ && place.mode != HudMode::kStretch && target_scale.x != target_scale.y) {
    float uniform = std::min(target_scale.x, target_scale.y);
    const float gw = float(sized->guest_width), gh = float(sized->guest_height);
    offset_x = gw * (target_scale.x - uniform) * place.align;
    offset_y = gh * (target_scale.y - uniform) * 0.5f;
    scale_x = scale_y = uniform;
    if (place.mode == HudMode::kPoint) {
      // Its centre where the full picture puts it (the game placed it from the widened camera), its size the box's:
      // across on a wider output, and down on a taller one (16:10, 4:3), where the box sits in the middle of the
      // height and a marker moved across only sat up to 5 percent of the height off its flag (the review of the
      // pull request, 13 Nov 2026).
      // Every piece of one marker moves by the marker's own place when it is known (13 Nov: a plane's gunsight, drawn
      // in several pieces around one projected point, came apart and shifted in flight).
      const double g_cx = place.point_x >= 0 ? place.point_x / 1280.0 * gw : ((place.lo + place.hi) * 0.5 + 1.0) * 0.5 * gw;
      const double g_cy = (1.0 - (place.y_lo + place.y_hi) * 0.5) * 0.5 * gh;
      offset_x = float(g_cx * (target_scale.x - uniform));
      offset_y = float(g_cy * (target_scale.y - uniform));
    }
    if (place.mode == HudMode::kExtendLeft || place.mode == HudMode::kExtendRight) {
      // From the screen's edge to where its inner edge is in the middle box: the guest's x to host x linearly.
      const float box_offset = gw * (target_scale.x - uniform) * 0.5f;
      // The canvas's edge (not a part off it) is pinned to the screen's: a menu's backing that starts off the canvas
      // (12 Nov 21:00: "Set to flag spawn") was cut by the scissor at a canvas edge mapped into the screen.
      const float g_lo = std::max(0.0f, float((place.lo + 1.0) * 0.5) * gw);
      const float g_hi = std::min(gw, float((place.hi + 1.0) * 0.5) * gw);
      if (g_hi - g_lo > 0.5f) {
        if (place.mode == HudMode::kExtendLeft) {
          scale_x = (box_offset + g_hi * uniform) / (g_hi - g_lo);
          offset_x = -g_lo * scale_x;
        } else {
          const float inner = box_offset + g_lo * uniform;
          scale_x = (gw * target_scale.x - inner) / (g_hi - g_lo);
          offset_x = inner - g_lo * scale_x;
        }
      }
    }
  }
  profile.Mark(kStepPlace);
  // The HUD's scale (draw.h SetHudScale): about the screen's point the draw's part of the HUD hangs on. Not a world
  // marker (13 Nov 2026: "do not change 3D Flag icons scaling": the flags' icons over the map keep the game's size),
  // not a menu's frames, nor what is stretched or reaches to an edge.
  if (hud_placed && hud_scaling && !hud_menu_ && place.mode == HudMode::kBox) {
    const float gw = float(sized->guest_width), gh = float(sized->guest_height);
    // With the HUD at the edges, a draw's side is its box's (align); with a centred HUD (every 16:9 screen) the box is
    // in the middle, so its side is where it sits on the canvas (anchor_x): there the minimap slider found no minimap
    // (the review of pull request 16).
    const float side = hud_edges_ ? place.align : place.anchor_x;
    const bool minimap = place.mode == HudMode::kBox && side == 0.0f && place.anchor_y == 1.0f;
    const float k = minimap ? minimap_scale_ : hud_scale_;
    if (k != 1.0f && k > 0.1f) {
      const float ax = side * gw, ay = place.anchor_y * gh;
      offset_x += ax * scale_x * (1.0f - k);
      offset_y += ay * scale_y * (1.0f - k);
      scale_x *= k, scale_y *= k;
    }
  }
  // As RenderScale::HostX/HostY outside a box.
  auto host_x = [&](int64_t x) { return int32_t(std::floor(double(offset_x) + double(x) * scale_x + 0.5)); };
  auto host_y = [&](int64_t y) { return int32_t(std::floor(double(offset_y) + double(y) * scale_y + 0.5)); };
  Viewport viewport;
  viewport.TopLeftX = offset_x + float(viewport_info.xy_offset[0]) * scale_x;
  viewport.TopLeftY = offset_y + float(viewport_info.xy_offset[1]) * scale_y;
  viewport.Width = float(viewport_info.xy_extent[0]) * scale_x;
  viewport.Height = float(viewport_info.xy_extent[1]) * scale_y;
  {
    float z[4] = {viewport_info.z_min, viewport_info.z_max, viewport_info.ndc_scale[2], viewport_info.ndc_offset[2]};
    PartitionOverlap(z, terrain_overlap);  // D263
    viewport.MinDepth = z[0], viewport.MaxDepth = z[1];
  }
  // The temporal antialiasing's jitter (D47): the main 3D view's image is shifted by a sub-pixel offset,
  // different every frame. The scissor stays. A view found from the draws (D119) starts at its first depth-writing
  // draw of that size with a perspective matrix.
  bool output_sized = sized->guest_width == jitter_size_[0] && sized->guest_height == jitter_size_[1];
  if (projection_vote_ && output_sized && state.depth_write && !vertex_registers_.empty() && projections_.size() < 64) {
    uint32_t matrix = 0;
    bool transposed = false;
    GtaoProjection p;
    if (CameraVote::FindCameraMatrix(draw_vertex_shader_, vertex_constants_.data(), vertex_registers_.data(),
                                     uint32_t(vertex_registers_.size()), matrix, transposed) &&
        GtaoProjection::FromMatrix(CameraVote::MatrixAt(vertex_constants_.data(), matrix, transposed), p)) {
      auto close = [](float a, float b) { return std::abs(a - b) <= 0.01f * std::max(std::abs(a), std::abs(b)); };
      bool found = false;
      for (auto& [q, n] : projections_) {
        if (close(q.px, p.px) && close(q.py, p.py) && close(q.near_plane(), p.near_plane()) &&
            close(q.far_plane(), p.far_plane())) {
          ++n, found = true;
          break;
        }
      }
      if (!found) projections_.push_back({p, 1}), projection_ranges_.push_back({viewport_info.z_min, viewport_info.z_max});
    }
  }
  if (waiting_for_scene_ && !jitter_on_ && output_sized && state.depth_write && !vertex_registers_.empty()) {
    uint32_t matrix = 0;
    bool transposed = false;
    if (CameraVote::FindCameraMatrix(draw_vertex_shader_, vertex_constants_.data(), vertex_registers_.data(),
                                     uint32_t(vertex_registers_.size()), matrix, transposed)) {
      jitter_on_ = jitter_scene_;
      waiting_for_scene_ = false;
      scene_started_ = true;
      scene_start_matrix_ = CameraVote::MatrixAt(vertex_constants_.data(), matrix, transposed);
    }
  }
  bool jittered = jitter_on_ && output_sized;
  if (jittered) {
    viewport.TopLeftX += jitter_[0];
    viewport.TopLeftY += jitter_[1];
    jittered_z_[0] = viewport_info.z_min;
    jittered_z_[1] = viewport_info.z_max;
  }
  Rect scissor_rect{host_x(scissor.offset[0]), host_y(scissor.offset[1]),
                    host_x(int64_t(scissor.offset[0]) + scissor.extent[0]),
                    host_y(int64_t(scissor.offset[1]) + scissor.extent[1])};
  // Never left of or above the target: a HUD draw reaching to a screen edge (HudMode::kExtendLeft, kExtendRight) maps
  // the canvas's x 0 to a negative host x (3440x1440, a quad from guest x 1000: about -1131), and Vulkan requires a
  // scissor's offset to be 0 or more (found in the review of the ultrawide pull request, 13 Nov 2026).
  auto on_target = [](Rect& r) {
    r.left = std::max(r.left, 0), r.top = std::max(r.top, 0);
    r.right = std::max(r.right, r.left), r.bottom = std::max(r.bottom, r.top);
  };
  on_target(scissor_rect);
  // A world marker moved into the wider picture (HudMode::kPoint: its icon, its name): the game's scissor is its 16:9
  // canvas, which mapped with the marker cut a name off at the canvas's edge, short of the screen's (1 Dec 2026,
  // 5120x1440: a name by the right edge cut mid word). Only a scissor of the whole canvas; the screen instead.
  if (hud_placed && place.mode == HudMode::kPoint && sized && scissor.offset[0] == 0 && scissor.offset[1] == 0 &&
      scissor.extent[0] >= sized->guest_width && scissor.extent[1] >= sized->guest_height)
    scissor_rect = Rect{0, 0, int32_t(std::lround(float(sized->guest_width) * target_scale.x)),
                        int32_t(std::lround(float(sized->guest_height) * target_scale.y))};
  // HudMode::kOversize: its first pass stretched with the 3D view (no box).
  const bool oversize = place.mode == HudMode::kOversize;
  Viewport stretched_viewport = viewport;
  Rect stretched_scissor = scissor_rect;
  if (oversize) {
    const float sx = target_scale.x, sy = target_scale.y;
    stretched_viewport.TopLeftX = float(viewport_info.xy_offset[0]) * sx;
    stretched_viewport.TopLeftY = float(viewport_info.xy_offset[1]) * sy;
    stretched_viewport.Width = float(viewport_info.xy_extent[0]) * sx;
    stretched_viewport.Height = float(viewport_info.xy_extent[1]) * sy;
    auto sxp = [&](int64_t x) { return int32_t(std::floor(double(x) * sx + 0.5)); };
    auto syp = [&](int64_t y) { return int32_t(std::floor(double(y) * sy + 0.5)); };
    stretched_scissor = Rect{sxp(scissor.offset[0]), syp(scissor.offset[1]),
                             sxp(int64_t(scissor.offset[0]) + scissor.extent[0]),
                             syp(int64_t(scissor.offset[1]) + scissor.extent[1])};
    on_target(stretched_scissor);
  }
  // D168: the sniper reticle cut to the picture in picture lens's square while the lens is drawn (SetScopeClip): its
  // pieces are the HUD sprite shaders' small quads stretched by their constants into lines across the screen (run
  // v41scope20: the 104th 2D draw, a 50 x 33 quad, drew the level line through the lens), so a piece is told by its
  // size in clip space: a quarter of the screen or more one way (2 is the screen's width). The HUD's pictures drawn
  // with them (flags, icons, ammo) are far smaller.
  if (scope_clip_.right > scope_clip_.left && output_sized && vertex_program.hash == 0xBCFA50F3EA22BAE7ull &&
      pixel_program.hash == 0x90AC5F14E9463FB2ull) {
    double e[4];
    const bool placed = HudClipExtent(copies, regs[rg::XE_GPU_REG_VGT_DRAW_INITIATOR] >> 16, e);
    const bool reticle = placed && std::max(e[1] - e[0], e[3] - e[2]) >= 0.5;
    if (scope_log_ && scope_logged_ <= 400)
      REXLOG_INFO("[native_x_renderer] scope research: a sprite quad{}{}",
                  placed ? fmt::format(" at clip x {:.2f}..{:.2f} y {:.2f}..{:.2f}", e[0], e[1], e[2], e[3])
                         : std::string(" not placed"),
                  reticle ? ": the reticle, cut to the lens" : "");
    if (reticle) {
      for (Rect* r : {&scissor_rect, &stretched_scissor}) {
        r->left = std::max(r->left, scope_clip_.left), r->top = std::max(r->top, scope_clip_.top);
        r->right = std::max(r->left, std::min(r->right, scope_clip_.right));
        r->bottom = std::max(r->top, std::min(r->bottom, scope_clip_.bottom));
      }
    }
  }
  // Set when they change (D81): DiligentCore records them on every call.
  if (!viewport_valid_ || std::memcmp(&viewport, &viewport_, sizeof(viewport))) {
    recorder.Do([viewport](IDeviceContext* context) { context->SetViewports(1, &viewport, 0, 0); });
    viewport_ = viewport;
  }
  if (!viewport_valid_ || scissor_rect != scissor_) {
    recorder.Do([scissor_rect](IDeviceContext* context) { context->SetScissorRects(1, &scissor_rect, 0, 0); });
    scissor_ = scissor_rect;
  }
  viewport_valid_ = true;
  const float blend_factors[4] = {regs.Get<float>(rg::XE_GPU_REG_RB_BLEND_RED), regs.Get<float>(rg::XE_GPU_REG_RB_BLEND_GREEN),
                                  regs.Get<float>(rg::XE_GPU_REG_RB_BLEND_BLUE), regs.Get<float>(rg::XE_GPU_REG_RB_BLEND_ALPHA)};
  // D169 research (NXR_SKY_PROBE=1, tests): each new shader pair drawn at the output's size, once, with its vertex
  // constants c12 to c15 (where the terrain's world-view-projection is), to find the sky dome's camera.
  if (output_sized && pixel_shader && render_target_count) {
    static const bool probe = std::getenv("NXR_SKY_PROBE") != nullptr;
    static std::set<uint64_t> seen;
    static const bool probe2 = probe && std::string(std::getenv("NXR_SKY_PROBE")) == "2";
    if (probe2 && hud_frame_ % 300 == 0 && hud_frame_ > 600 && !vertex_registers_.empty()) {
      static uint64_t last_frame = 0;
      static std::set<uint64_t> in_frame;
      if (last_frame != hud_frame_) last_frame = hud_frame_, in_frame.clear();
      if (in_frame.insert(vertex_shader->GetUcodeDataHash()).second) {
        uint32_t matrix = 0;
        bool transposed = false;
        const bool found = CameraVote::FindMatrix(vertex_constants_.data(), vertex_registers_.data(),
                                                  uint32_t(vertex_registers_.size()), matrix, transposed);
        Mat4d mm{};
        if (found) mm = CameraVote::MatrixAt(vertex_constants_.data(), matrix, transposed);
        const double* m = found ? mm.data() : nullptr;
        if (m)
          REXLOG_INFO("[native_x_renderer] sky probe2: frame {} VS {:016X} depth {}{} matrix c{}{} rows {:.3f} {:.3f} {:.3f} {:.1f} | "
                      "{:.3f} {:.3f} {:.3f} {:.1f} | {:.3f} {:.3f} {:.3f} {:.1f} | {:.3f} {:.3f} {:.3f} {:.1f}",
                      hud_frame_, vertex_shader->GetUcodeDataHash(), state.depth_enable ? "test" : "off",
                      state.depth_write ? "+write" : "", matrix, transposed ? " (transposed)" : "", m[0], m[1], m[2],
                      m[3], m[4], m[5], m[6], m[7], m[8], m[9], m[10], m[11], m[12], m[13], m[14], m[15]);
        else
          REXLOG_INFO("[native_x_renderer] sky probe2: frame {} VS {:016X} depth {}{} no matrix", hud_frame_,
                      vertex_shader->GetUcodeDataHash(), state.depth_enable ? "test" : "off", state.depth_write ? "+write" : "");
      }
    }
    if (probe && !probe2 && seen.size() < 400) {
      const uint64_t key = vertex_shader->GetUcodeDataHash() * 31 + pixel_shader->GetUcodeDataHash();
      if (seen.insert(key).second) {
        const float* c = reinterpret_cast<const float*>(&regs[rg::XE_GPU_REG_SHADER_CONSTANT_000_X]);
        REXLOG_INFO("[native_x_renderer] sky probe: VS {:016X} PS {:016X} depth {}{} frame {} c12 {:.3f} {:.3f} {:.3f} {:.3f} | "
                    "c13 {:.3f} {:.3f} {:.3f} {:.3f} | c14 {:.4f} {:.4f} {:.4f} {:.4f} | c15 {:.3f} {:.3f} {:.3f} {:.3f}",
                    vertex_shader->GetUcodeDataHash(), pixel_shader->GetUcodeDataHash(), state.depth_enable ? "test" : "off",
                    state.depth_write ? "+write" : "", hud_frame_, c[48], c[49], c[50], c[51], c[52], c[53], c[54], c[55],
                    c[56], c[57], c[58], c[59], c[60], c[61], c[62], c[63]);
      }
    }
  }
  if (xmas_hide) {  // D423 (above)
    if (output_sized && render_target_count && state.depth_enable)
      ChristmasRaidCamera(reinterpret_cast<const float*>(&regs[rg::XE_GPU_REG_SHADER_CONSTANT_000_X]), viewport,
                          scissor_rect, system_constants_.ndc_scale, system_constants_.ndc_offset, state.depth_func,
                          xmas_bomber_now_ ? 17 : 16, device_->frames_presented());
    return false;
  }
  // The main view's terrain draws (terrain.h).
  terrain_patch_ = false;  // D252 (CaptureTerrain sets it)
  if (terrain_ && output_sized && pixel_shader && render_target_count && state.depth_enable) {
    CaptureTerrain(regs, *vertex_shader, viewport, scissor_rect, state);
  }
  // D427: the main view's camera in each depth partition, for the Christmas pieces (SetXmasViewCapture).
  if (xmas_view_capture_ && output_sized && pixel_shader && render_target_count && state.depth_enable &&
      state.depth_write) {
    CaptureXmasView(regs, viewport, scissor_rect, state);
  }

  profile.Mark(kStepIssue);
  IBuffer* index_buffer = nullptr;
  uint64_t index_offset = 0;
  VALUE_TYPE index_type = primitives.host_index_format == xenos::IndexFormat::kInt16 ? VT_UINT16 : VT_UINT32;
  switch (primitives.index_buffer_type) {
    case rg::PrimitiveProcessor::ProcessedIndexBufferType::kNone:
      break;
    case rg::PrimitiveProcessor::ProcessedIndexBufferType::kGuestDMA:
      index_buffer = memory_->buffer();
      index_offset = primitives.guest_index_base;
      break;
    case rg::PrimitiveProcessor::ProcessedIndexBufferType::kHostConverted:
      index_buffer = primitives_->converted_buffer();
      index_offset = primitives_->ConvertedOffset(primitives.host_index_buffer_handle);
      break;
    case rg::PrimitiveProcessor::ProcessedIndexBufferType::kHostBuiltinForAuto:
    case rg::PrimitiveProcessor::ProcessedIndexBufferType::kHostBuiltinForDMA:
      index_buffer = primitives_->builtin_buffer();
      index_offset = Primitives::BuiltinOffset(primitives.host_index_buffer_handle);
      break;
    default:
      ++stats_.failed;
      return false;
  }
  // D229 (NXR_DEVICE_FAULT=1, a diagnosis aid): an indexed draw whose indices run past the end of their buffer (index
  // reads are not bounds checked like a shader's), logged (the first 20).
  {
    static const bool check = [] {
      const char* v = std::getenv("NXR_DEVICE_FAULT");
      return v && *v == '1';
    }();
    static int said = 0;
    if (check && index_buffer && said < 20) {
      const uint64_t size = index_buffer->GetDesc().Size;
      const uint64_t end = index_offset + uint64_t(primitives.host_draw_vertex_count) * (index_type == VT_UINT16 ? 2 : 4);
      if (end > size) {
        ++said;
        REXLOG_ERROR("[native_x_renderer] index read past its buffer: \"{}\" ({} bytes) from {:#x}, {} {}-bit indices "
                     "(to {:#x}), index buffer type {}, VS {:016X}",
                     index_buffer->GetDesc().Name ? index_buffer->GetDesc().Name : "?", size, index_offset,
                     primitives.host_draw_vertex_count, index_type == VT_UINT16 ? 16 : 32, end,
                     int(primitives.index_buffer_type), vertex_shader ? vertex_shader->GetUcodeDataHash() : 0);
      }
    }
  }
  // HudMode::kOversize: the stretched pass only outside the box (the bars at the sides, or above and below), so every
  // pixel is drawn once. Over the box as well, a part transparent draw covered the middle twice: the loading screen's
  // fade to black (a Flash rectangle from -1.5 to 1.5) went dark in the 16:9 middle first and the sides lagged (the
  // user, 22 Nov 2026, at 3440x1440: "the black fade transitions are still bound to 16:9"; run uw_b21: sides 30,
  // middle 9). A scope's mask looks as before: in the box its boxed pass drew over the stretched one anyway.
  std::array<Rect, 4> bars{};
  uint32_t bar_count = 0;
  if (oversize) {
    const Rect& s = stretched_scissor;
    const int32_t bl = host_x(0), br = host_x(sized->guest_width), bt = host_y(0), bb = host_y(sized->guest_height);
    auto add = [&](int32_t l, int32_t t, int32_t r, int32_t b) {
      Rect bar{std::max(l, s.left), std::max(t, s.top), std::min(r, s.right), std::min(b, s.bottom)};
      if (bar.right > bar.left && bar.bottom > bar.top) bars[bar_count++] = bar;
    };
    add(s.left, s.top, bl, s.bottom);                                // left of the box
    add(br, s.top, s.right, s.bottom);                               // right of it
    add(std::max(bl, s.left), s.top, std::min(br, s.right), bt);     // above it
    add(std::max(bl, s.left), bb, std::min(br, s.right), s.bottom);  // below it
  }
  // NXR_DRAW_TWICE=1 (a measuring aid, the planar reflection's cost): every depth-written draw of the main view's size
  // but the first person weapon's issued twice, as a second pass over the world would.
  static const bool draw_twice = [] {
    const char* v = std::getenv("NXR_DRAW_TWICE");
    return v && *v == '1';
  }();
  const int issues = draw_twice && output_sized && state.depth_write && !weapon_draw_ && !oversize ? 2 : 1;
  recorder.Do([index_buffer, index_offset, index_type, count = primitives.host_draw_vertex_count, oversize,
               stretched_viewport, bars, bar_count, viewport, scissor_rect, blend_factors, issues,
               stencil = state.stencil_enable, stencil_reference](IDeviceContext* context) {
    if (stencil) context->SetStencilRef(stencil_reference);
    context->SetBlendFactors(blend_factors);
    if (index_buffer) context->SetIndexBuffer(index_buffer, index_offset, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    auto issue = [&] {
      if (index_buffer) {
        DrawIndexedAttribs attribs{count, index_type, DRAW_FLAG_NONE};
        context->DrawIndexed(attribs);
      } else {
        DrawAttribs attribs{count, DRAW_FLAG_NONE};
        context->Draw(attribs);
      }
    };
    if (oversize) {
      // Stretched in the bars (its black reaches the screen's edges), then in the box (its hole round).
      context->SetViewports(1, &stretched_viewport, 0, 0);
      for (uint32_t i = 0; i < bar_count; ++i) {
        context->SetScissorRects(1, &bars[i], 0, 0);
        issue();
      }
      context->SetViewports(1, &viewport, 0, 0);
      context->SetScissorRects(1, &scissor_rect, 0, 0);
    }
    for (int i = 0; i < issues; ++i) issue();
  });
  profile.Mark(kStepAfter);
  // NXR_SKIN_3P_LOG=1 (a developer's): draws that are not the first person weapon's but have its colour texture:
  // another player's gun, or one on the ground. Each pair of shaders once, with its size and its first constants.
  {
    static const bool log_3p = [] {
      const char* v = std::getenv("NXR_SKIN_3P_LOG");
      return v && *v == '1';
    }();
    if (log_3p && skin_3p_hit_ && pixel_shader) {
      static std::set<uint64_t> said;
      const uint64_t key = vertex_shader->GetUcodeDataHash() * 31 + pixel_shader->GetUcodeDataHash() + primitives.guest_draw_vertex_count;
      if (said.size() < 40 && said.insert(key).second) {
        const float* c = reinterpret_cast<const float*>(&regs[rg::XE_GPU_REG_SHADER_CONSTANT_000_X]);
        std::string rows;
        for (int r : {12, 13, 14, 15, 17, 18, 19, 20, 21, 22})
          rows += fmt::format(" c{} {:.3f} {:.3f} {:.3f} {:.3f};", r, c[r * 4], c[r * 4 + 1], c[r * 4 + 2], c[r * 4 + 3]);
        REXLOG_INFO("[native_x_renderer] skin 3p: a draw with the first person gun's colour texture: VS {:016X} PS {:016X}, {} "
                    "indices, {} vertex constants, depth write {}, c255.x {:.1f};{}",
                    vertex_shader->GetUcodeDataHash(), pixel_shader->GetUcodeDataHash(), primitives.guest_draw_vertex_count,
                    vertex_registers_.size(), int(state.depth_write), c[255 * 4], rows);
      }
    }
  }
  // A developer's export of the first person weapons' models (weapon_export.h, NXR_WEAPON_EXPORT): this draw's
  // vertices and indices from the game's memory, its bones from its constants, its textures. Not the hands' (told as
  // SkinView tells them: a texture of 512 by 256, or three square DXT1 ones of 512).
  if (weapon_draw_ && pixel_shader && output_sized && state.depth_write && WeaponExportOn()) {
    bool hands = false;
    uint32_t squares = 0;
    std::vector<WeaponExportDraw::Texture> textures;
    for (const ExportTexture& t : export_textures_) {
      const auto f = regs.GetTextureFetch(t.fetch);
      const uint32_t width = f.size_2d.width + 1, height = f.size_2d.height + 1;
      if (width == 512 && height == 256) hands = true;
      if (f.format == xenos::TextureFormat::k_DXT1 && width == 512 && height == 512) ++squares;
      textures.push_back({t.fetch, width, height, uint32_t(f.format), static_cast<ITextureView*>(t.view)});
    }
    auto* kernel = rex::system::kernel_state();
    const auto& bindings = vertex_shader->GetVertexBindings();
    if (!hands && squares < 3 && kernel && kernel->memory() && !bindings.empty()) {
      const auto& binding = bindings[0];
      const xenos::xe_gpu_vertex_fetch_t fetch = regs.GetVertexFetch(binding.fetch_constant);
      WeaponExportDraw d;
      d.vs_hash = vertex_shader->GetUcodeDataHash();
      d.ps_hash = pixel_shader->GetUcodeDataHash();
      d.vs_constants = reinterpret_cast<const float*>(&regs[rg::XE_GPU_REG_SHADER_CONSTANT_000_X]);
      d.vertex_address = fetch.address << 2;
      d.vertices = kernel->memory()->TranslatePhysical<const uint8_t*>(d.vertex_address);
      d.vertex_bytes = fetch.size << 2;
      d.stride_bytes = binding.stride_words * 4;
      for (const auto& attribute : binding.attributes) {
        const auto& a = attribute.fetch_instr.attributes;
        const int at = a.offset * 4;
        if (a.data_format == xenos::VertexFormat::k_32_32_32_FLOAT && d.position < 0) d.position = at;
        else if (a.data_format == xenos::VertexFormat::k_16_16_FLOAT && d.uv < 0) d.uv = at;
        else if (a.data_format == xenos::VertexFormat::k_8_8_8_8 && a.is_integer && d.bone < 0) d.bone = at;
        // (Of the three packed vectors the vertex shader 574AF3705A349158 reads, the normal is the one a word
        // before the last: its tangents are at words 5 and 7.)
        else if (a.data_format == xenos::VertexFormat::k_10_11_11 && at == 24) d.normal = at;
      }
      d.index_count = primitives.guest_draw_vertex_count;
      d.index_32 = primitives.host_index_format != xenos::IndexFormat::kInt16;
      d.primitive = uint32_t(primitives.guest_primitive_type);
      if (primitives.index_buffer_type == rg::PrimitiveProcessor::ProcessedIndexBufferType::kGuestDMA) {
        d.index_address = primitives.guest_index_base;
        d.indices = kernel->memory()->TranslatePhysical<const uint8_t*>(d.index_address);
      }
      d.textures = textures.data();
      d.texture_count = uint32_t(textures.size());
      if (d.indices || primitives.index_buffer_type == rg::PrimitiveProcessor::ProcessedIndexBufferType::kNone)
        WeaponExportDrawNow(d);
    }
  }
  // D470: the mesh of a draw whose colour texture has a wet copy, baked into that texture's space (wet_bake.h): its
  // vertices and indices from the game's memory (as the weapon export's), the weapon's bones from its constants, a
  // vehicle's world matrix from its register (D217's pairs).
  if (wet_bake_view_ && output_sized && state.depth_write) {
    auto* kernel = rex::system::kernel_state();
    const auto& bindings = vertex_shader->GetVertexBindings();
    if (kernel && kernel->memory() && !bindings.empty()) {
      const auto& binding = bindings[0];
      const xenos::xe_gpu_vertex_fetch_t fetch = regs.GetVertexFetch(binding.fetch_constant);
      WetBakeDraw d;
      d.texture = wet_bake_view_;
      d.weapon = weapon_draw_;
      d.vs_constants = reinterpret_cast<const float*>(&regs[rg::XE_GPU_REG_SHADER_CONSTANT_000_X]);
      d.world_register = vehicle_world_register_;
      d.vertex_address = fetch.address << 2;
      d.vertices = kernel->memory()->TranslatePhysical<const uint8_t*>(d.vertex_address);
      d.vertex_bytes = fetch.size << 2;
      d.stride_bytes = binding.stride_words * 4;
      for (const auto& attribute : binding.attributes) {
        const auto& a = attribute.fetch_instr.attributes;
        const int at = a.offset * 4;
        if (a.data_format == xenos::VertexFormat::k_32_32_32_FLOAT && d.position < 0) d.position = at;
        // (D486: a vehicle's place in four halves: the landing boat's, the planes'. Not a weapon's, as before.)
        else if (a.data_format == xenos::VertexFormat::k_16_16_16_16_FLOAT && !weapon_draw_ && d.position < 0)
          d.position = at, d.position_half = true;
        else if (a.data_format == xenos::VertexFormat::k_16_16_FLOAT && d.uv < 0) d.uv = at;
        else if (a.data_format == xenos::VertexFormat::k_32_32_FLOAT && d.uv < 0) d.uv = at, d.uv_32 = true;
        else if (a.data_format == xenos::VertexFormat::k_8_8_8_8 && a.is_integer && d.bone < 0) d.bone = at;
      }
      if (!weapon_draw_ && vehicle_world_register_ > 253) d.bone = -1;  // (D482: a listed vehicle's parts by their bones)
      d.index_count = primitives.guest_draw_vertex_count;
      d.index_32 = primitives.host_index_format != xenos::IndexFormat::kInt16;
      d.primitive = uint32_t(primitives.guest_primitive_type);
      if (primitives.index_buffer_type == rg::PrimitiveProcessor::ProcessedIndexBufferType::kGuestDMA) {
        d.index_address = primitives.guest_index_base;
        d.indices = kernel->memory()->TranslatePhysical<const uint8_t*>(d.index_address);
      }
      d.sized = REXCVAR_GET(native_x_renderer_wet_item_sizes);  // D474
      d.clear = vehicle_clear_;  // D482
      if (d.indices || primitives.index_buffer_type == rg::PrimitiveProcessor::ProcessedIndexBufferType::kNone)
        WetBakeFeed(d);
      else {
        static int said = 0;
        if (said++ < 4) REXLOG_INFO("[native_x_renderer] wet bake (D470): a draw's indices not in the game's memory: not baked");
      }
    }
    wet_bake_view_ = nullptr;
  }
  // The player's weapon skin (weapon_skin.h): a draw that took a skinned copy is kept, to be drawn again with the
  // skin's light (DrawSkinOver). Not with MSAA (its target would have to be multisampled as the depth is).
  if (skin_tex_now_ && output_sized && state.depth_enable && state.samples <= 1 && !vertex_registers_.empty()) {
    KeepSkinDraw(*vertex_shader, vertex_modification.value, state, viewport, scissor_rect, index_buffer, index_offset,
                 index_type, primitives.host_draw_vertex_count);
  }
  // D416: a palm's trunk or crown (the Christmas look's texture there): kept, to be drawn again with its lights.
  if (xmas_kind_now_ && output_sized && state.depth_enable && state.depth_write && !weapon_draw_ &&
      state.render_target_count >= 1 && state.rtv_formats[0] && !vertex_registers_.empty()) {
    KeepXmasDraw(*vertex_shader, vertex_modification.value, state, viewport, scissor_rect, index_buffer, index_offset,
                 index_type, primitives.host_draw_vertex_count);
  }
  // D432: a draw kept out of the ambient occlusion (Battlefield 1943's undergrowth): kept, to mark where it is nearest.
  if (ao_keep_out_on_ && output_sized && state.depth_enable && !weapon_draw_ && !vertex_registers_.empty() &&
      ao_keep_out_vs_[0]) {
    const uint64_t vs = vertex_shader->GetUcodeDataHash();
    if (std::find(std::begin(ao_keep_out_vs_), std::end(ao_keep_out_vs_), vs) != std::end(ao_keep_out_vs_))
      KeepAoKeepOutDraw(*vertex_shader, vertex_modification.value, state, viewport, scissor_rect, index_buffer,
                        index_offset, index_type, primitives.host_draw_vertex_count);
  }
  // D647: the rest of a vehicle: its treads (a mesh of their own), its tyres and gun (other draws at the body's place).
  if ((surface_mask_snow_vehicles_ || blocker_skip_vehicles_) && output_sized && !weapon_draw_)
    snow_vehicle_draw_ = SnowVehicleDraw(vertex_shader->GetUcodeDataHash(), primitives.guest_draw_vertex_count,
                                         snow_vehicle_draw_);
  // D447, D448: a draw the surface weather's mask marks (foliage, roads, the white grass): kept, to mark where it is.
  if (surface_mask_on_ && output_sized && state.depth_enable && !weapon_draw_ && !vertex_registers_.empty() &&
      surface_mask_[0].hash) {
    const uint64_t vs = vertex_shader->GetUcodeDataHash();
    const uint64_t ps = pixel_shader ? pixel_shader->GetUcodeDataHash() : 0;
    uint8_t channels = 0;
    for (const auto& e : surface_mask_)
      if (e.hash && (e.by_pixel ? ps == e.hash : vs == e.hash)) channels |= e.channels;
    if (road_map_on_ && (channels & 2))  // D668
      KeepRoadDraw(*vertex_shader, vertex_modification.value, state, index_buffer, index_offset, index_type,
                   primitives.guest_draw_vertex_count, primitives.host_draw_vertex_count);
    if (road_map_on_) channels &= uint8_t(~2u);  // (the roads' own map in the mask's place)
    if (surface_mask_vehicles_ && vehicle_draw_) channels |= 8;  // (D481: a vehicle is not the ground)
    channels &= surface_mask_channels_;  // (D475; D485's 16, the cloth's)
    if (surface_mask_snow_vehicles_ && snow_vehicle_draw_) channels |= 32;  // (D504: a vehicle, no lying snow on it)
    if (surface_mask_snow_light_ && SnowLightDraw(vs, primitives.host_draw_vertex_count)) channels |= 64;  // D642
    if (channels)
      KeepSurfaceMaskDraw(*vertex_shader, vertex_modification.value, state, viewport, scissor_rect, index_buffer,
                          index_offset, index_type, primitives.host_draw_vertex_count, channels);
  }
  // D421: a soldier's head or kit drawn into the picture (with depth, not the first person's): where a hat sits on
  // it, from its own vertices (read as the weapon export reads them).
  if (xmas_head_now_ && output_sized && state.depth_enable && state.depth_write && !weapon_draw_ &&
      state.render_target_count >= 1 && state.rtv_formats[0]) {
    auto* kernel = rex::system::kernel_state();
    const auto& bindings = vertex_shader->GetVertexBindings();
    if (kernel && kernel->memory() && !bindings.empty()) {
      const auto& binding = bindings[0];
      const xenos::xe_gpu_vertex_fetch_t fetch = regs.GetVertexFetch(binding.fetch_constant);
      XmasHeadDraw head;
      head.constants = reinterpret_cast<const float*>(&regs[rg::XE_GPU_REG_SHADER_CONSTANT_000_X]);
      head.vertices = kernel->memory()->TranslatePhysical<const uint8_t*>(fetch.address << 2);
      head.stride = binding.stride_words * 4;
      head.vertex_count = head.stride ? (fetch.size << 2) / head.stride : 0;
      for (const auto& attribute : binding.attributes) {
        const auto& a = attribute.fetch_instr.attributes;
        if ((a.data_format == xenos::VertexFormat::k_32_32_32_FLOAT ||
             a.data_format == xenos::VertexFormat::k_16_16_16_16_FLOAT) && head.position < 0) {
          head.position = a.offset * 4;
          head.position_half = a.data_format == xenos::VertexFormat::k_16_16_16_16_FLOAT;
        }
        else if (a.data_format == xenos::VertexFormat::k_8_8_8_8 && head.bone < 0) head.bone = a.offset * 4;
        else if (a.data_format == xenos::VertexFormat::k_8_8_8_8 && head.weight < 0) head.weight = a.offset * 4;
      }
      static std::set<uint64_t> told_heads;  // (NXR_XMAS_HAT_LOG: each head shader's vertex layout logged once)
      static const bool tell_heads = std::getenv("NXR_XMAS_HAT_LOG") != nullptr;
      if (tell_heads && told_heads.size() < 8 && told_heads.insert(vertex_shader->GetUcodeDataHash()).second) {
        std::string layout;
        for (const auto& attribute : binding.attributes)
          layout += fmt::format(" {}@{}{}", int(attribute.fetch_instr.attributes.data_format),
                                attribute.fetch_instr.attributes.offset * 4,
                                attribute.fetch_instr.attributes.is_integer ? "i" : "");
        REXLOG_INFO("[native_x_renderer] Christmas hats (D421): head VS {:016X}, {} bindings, stride {}, vertices {}, "
                    "primitive {} index type {}:{}", vertex_shader->GetUcodeDataHash(), bindings.size(), head.stride,
                    head.vertex_count, int(primitives.guest_primitive_type), int(primitives.index_buffer_type), layout);
      }
      head.viewport = &viewport, head.scissor = &scissor_rect;
      head.ndc_scale = system_constants_.ndc_scale, head.ndc_offset = system_constants_.ndc_offset;
      head.depth_func = state.depth_func;
      head.index_count = primitives.guest_draw_vertex_count;
      head.index_32 = primitives.host_index_format != xenos::IndexFormat::kInt16;
      if (primitives.index_buffer_type == rg::PrimitiveProcessor::ProcessedIndexBufferType::kGuestDMA)
        head.indices = kernel->memory()->TranslatePhysical<const uint8_t*>(primitives.guest_index_base);
      if (head.indices || primitives.index_buffer_type == rg::PrimitiveProcessor::ProcessedIndexBufferType::kNone)
        ChristmasHatOnHead(head, xmas_head_now_, device_->frames_presented());
    }
  }
  // D163: a model with lamps (a jeep's body, by its index count): its world matrix for the night's lights, in the
  // registers given with it (rigid rows, the position in their fourth floats); taken only when rigid.
  if (model_lamp_counts_ && model_lamp_report_ && index_buffer && output_sized && state.depth_write) {
    const uint32_t n = primitives.guest_draw_vertex_count;
    uint32_t first = UINT32_MAX;
    for (size_t k = 0; k + 1 < model_lamp_counts_->size(); k += 2)
      if ((*model_lamp_counts_)[k] == n) first = (*model_lamp_counts_)[k + 1];
    if (first <= 253) {
      float w[12];
      std::memcpy(w, &regs[rg::XE_GPU_REG_SHADER_CONSTANT_000_X + first * 4], sizeof(w));
      static int dumped = 0;
      static const bool lamp_dump = std::getenv("NXR_MODEL_LAMP_DUMP") != nullptr;  // (read once, D247)
      if (dumped < 2 && lamp_dump) {
        ++dumped;
        std::string line;
        for (uint32_t r = 0; r < 40; ++r) {
          float q[4];
          std::memcpy(q, &regs[rg::XE_GPU_REG_SHADER_CONSTANT_000_X + r * 4], sizeof(q));
          line += fmt::format(" c{} {:.3f} {:.3f} {:.3f} {:.3f};", r, q[0], q[1], q[2], q[3]);
        }
        std::string used;
        for (uint8_t r : vertex_registers_) used += fmt::format(" {}", r);
        REXLOG_INFO("[native_x_renderer] model lamps test: {} indices, VS registers used:{}; constants:{}", n, used, line);
      }
      bool rigid = true;
      for (int r = 0; r < 3 && rigid; ++r) {
        for (int q = 0; q < 3 && rigid; ++q) {
          const float d = w[r * 4] * w[q * 4] + w[r * 4 + 1] * w[q * 4 + 1] + w[r * 4 + 2] * w[q * 4 + 2];
          rigid = std::abs(d - (r == q ? 1.0f : 0.0f)) < 0.02f;
        }
      }
      if (rigid && std::abs(w[3]) < 1e5f && std::abs(w[7]) < 1e5f && std::abs(w[11]) < 1e5f) {
        Mat4d m{};
        for (int k = 0; k < 12; ++k) m[k] = w[k];
        m[15] = 1.0;
        model_lamp_report_(n, m);
      }
    }
  }
  if (xmas_on_ && ChristmasHutLog()) XmasRaidLog(regs, primitives.guest_draw_vertex_count);  // D423
  // D222: a part drawn only while a building stands (its roof, by its index count): where it is, from the rigid
  // matrices among its vertex shader's constants (its world matrix's register is not known for every shader, so the
  // renderer matches the places against the level's buildings).
  if (intact_counts_ && intact_report_ && index_buffer && output_sized && state.depth_write &&
      (intact_all_ ||
       std::binary_search(intact_counts_->begin(), intact_counts_->end(), primitives.guest_draw_vertex_count))) {
    float found[12];
    uint32_t n = 0;
    for (uint32_t first = 16; first + 3 <= 48 && n < 4; ++first) {
      float w[12];
      std::memcpy(w, &regs[rg::XE_GPU_REG_SHADER_CONSTANT_000_X + first * 4], sizeof(w));
      bool rigid = true;
      for (int r = 0; r < 3 && rigid; ++r)
        for (int q = 0; q < 3 && rigid; ++q) {
          const float d = w[r * 4] * w[q * 4] + w[r * 4 + 1] * w[q * 4 + 1] + w[r * 4 + 2] * w[q * 4 + 2];
          rigid = std::abs(d - (r == q ? 1.0f : 0.0f)) < 0.02f;
        }
      if (!rigid || !(std::abs(w[3]) < 1e5f && std::abs(w[7]) < 1e5f && std::abs(w[11]) < 1e5f)) continue;
      found[n * 3] = w[3], found[n * 3 + 1] = w[7], found[n * 3 + 2] = w[11];
      ++n;
      first += 2;  // (its three rows)
    }
    if (n) intact_report_(primitives.guest_draw_vertex_count, found, n);
  }

  // Object motion (D48): the main view's draws that write depth, matched with the last frame's; those that
  // moved are kept to draw their motion. A vertex shader that samples textures is left to the camera's
  // motion (the motion pipeline binds none). The camera vote (D118): each matched draw with a perspective matrix in
  // its constants offers this frame's and the last frame's.
  if (jittered && (object_motion_on_ || camera_vote_on_) && state.depth_write && !vertex_registers_.empty()) {
    struct {
      uint64_t vertex_shader;
      uint32_t vertex_address, index_address, vertex_count, index_type;
    } key{vertex_shader->GetUcodeDataHash(), first_vertex_address, regs[rg::XE_GPU_REG_VGT_DMA_BASE],
          primitives.guest_draw_vertex_count, uint32_t(primitives.index_buffer_type)};
    // D819: matched and voted on the motion thread (ProcessMotion), from a copy.
    MotionJob job;
    job.key = XXH3_64bits(&key, sizeof(key));
    job.shader_hash = draw_vertex_shader_;
    job.vertex_shader = vertex_shader;
    job.vertex_modification = vertex_modification.value;
    job.count = uint32_t(vertex_registers_.size());
    job.no_textures = vertex_shader->GetTextureBindingsAfterTranslation().empty();
    job.z_min = viewport_info.z_min, job.z_max = viewport_info.z_max;
    job.jitter_size[0] = jitter_size_[0], job.jitter_size[1] = jitter_size_[1];
    job.state = state;
    job.viewport = viewport;
    job.scissor = scissor_rect;
    job.index_buffer = index_buffer;
    job.index_offset = index_offset;
    job.index_type = index_type;
    job.vertex_count = primitives.host_draw_vertex_count;
    // D1004: a key the motion thread will leave to the camera's motion unread (D812: drawn more than 16 times last
    // frame, plants and grass) is queued without its constants: only its key, for next frame's count. Classic on
    // Guadalcanal: 826 of a frame's 1320 such draws, each copied whole (up to 256 registers) on the render thread.
    // NXR_MOTION_CROWDED_CHECK=1 (tests): copied and matched whole as before, and each draw Crowded named checked
    // against Match's own D812 branch (the frame's end logs the count of disagreements).
    static const bool check_crowded = [] {
      const char* e = std::getenv("NXR_MOTION_CROWDED_CHECK");
      return e && *e == '1';
    }();
    if (object_motion_.Crowded(job.key)) {
      if (check_crowded) {
        job.crowded_check = true;
      } else {
        job.crowded = true;
        job.count = 0;
      }
    } else if (check_crowded) {
      job.crowded_check = false;
    }
    QueueMotion(job, uint32_t(sizeof(system_constants_)), reinterpret_cast<const uint8_t*>(&system_constants_),
                reinterpret_cast<const uint8_t*>(&regs[rg::XE_GPU_REG_SHADER_CONSTANT_BOOL_000_031]),
                reinterpret_cast<const uint8_t*>(&regs[rg::XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0]));
  }
  // NXR_SEA_TEX_LOG=1 (a diagnosis aid, the water's effects): each texture the sea's pixel shaders sample, once: the
  // fetch constant, format, size and address, and whether it is a resolve of the frame (its guest format, frame).
  {
    static const bool sea_tex_log = std::getenv("NXR_SEA_TEX_LOG") != nullptr;
    if (sea_tex_log && pixel_shader && IsSeaShader(pixel_shader->GetUcodeDataHash())) {
      static std::set<std::tuple<uint64_t, uint32_t, uint32_t, uint32_t>> said;
      for (uint32_t mask = pixel_shader->GetUsedTextureMaskAfterTranslation(); mask; mask &= mask - 1) {
        const uint32_t k = uint32_t(std::countr_zero(mask));
        const auto f = regs.GetTextureFetch(k);
        if (said.size() < 200 && said.insert({pixel_shader->GetUcodeDataHash(), k, uint32_t(f.base_address), uint32_t(f.format)}).second) {
          const ResolvedTexture* r = textures_->Resolved(f);
          REXLOG_INFO("[native_x_renderer] sea texture: PS {:016X} fetch {} format {} {}x{} at {:08X} dim {}; {}",
                      pixel_shader->GetUcodeDataHash(), k, uint32_t(f.format), uint32_t(f.size_2d.width) + 1,
                      uint32_t(f.size_2d.height) + 1, uint32_t(f.base_address), uint32_t(f.dimension),
                      r ? fmt::format("a resolve (guest format {}, {}x{}, host {}x{} format {}, last resolved frame {} of {}, "
                                      "packed {} shadow {})",
                                      r->guest_format, r->guest_width, r->guest_height, r->width, r->height, int(r->format),
                                      r->last_resolve_frame, device_->frames_presented(), r->read_packed, r->shadow)
                        : std::string("a guest texture"));
        }
      }
    }
  }
  // D190: the sea's draws, for its reflection's mask (flat ground at the sea's height is not the sea: Guadalcanal's
  // base shone as puddles from the plane alone, run glass_fac).
  // D837: kept for the upscaler's reactive mask as well (sea_mask_wanted_); the picture after it only for the reflection.
  if ((own_sea_reflection_ || sea_mask_wanted_) && pixel_shader) {
    if (IsSeaShader(pixel_shader->GetUcodeDataHash())) {
      static uint32_t seen = 0, skipped = 0;
      if (output_sized) sea_seen_ = true;  // D252
      if (output_sized && bound_[0] && own_sea_reflection_) {
        sea_after_due_ = true;
        sea_after_source_ = bound_[0]->GetTexture();
      }
      static uint64_t said_at = 0;
      ++seen;
      if (output_sized && vertex_shader->GetTextureBindingsAfterTranslation().empty())
        KeepGlassDraw(*vertex_shader, vertex_modification.value, state, viewport, scissor_rect, index_buffer, index_offset,
                      index_type, primitives.host_draw_vertex_count, true);
      else
        ++skipped;
      if (device_->frames_presented() >= said_at + 1800) {
        said_at = device_->frames_presented();
        REXLOG_INFO("[native_x_renderer] sea reflection: {} of the sea's draws seen, {} not kept (another size or vertex "
                    "textures)", seen, skipped);
        seen = skipped = 0;
      }
    }
  }
  // D551: the held flag's draws (any that test depth: the depth pre-pass's too, in order), drawn again in the weapon's pass.
  // NXR_HELD_TRACE=<seconds> (a diagnosis aid): one frame's draws of the view's size, that long after the flag is
  // first held, in order with the depth clears.
  if (held_on_) {
    static const double trace_at = [] {
      const char* v = std::getenv("NXR_HELD_TRACE");
      return v && *v ? std::atof(v) : -1.0;
    }();
    static std::chrono::steady_clock::time_point held_since{};
    static uint64_t trace_frame = 0;
    const uint64_t f = device_->frames_presented();
    if (trace_at >= 0) {
      if (held_since == std::chrono::steady_clock::time_point{}) held_since = std::chrono::steady_clock::now();
      if (!trace_frame && std::chrono::steady_clock::now() - held_since > std::chrono::duration<double>(trace_at))
        trace_frame = f;
      g_held_trace.store(trace_frame == f, std::memory_order_relaxed);
      if (trace_frame == f && output_sized)
        REXLOG_INFO("[native_x_renderer] held trace: {} vertices, depth {:.4f} to {:.4f} (test {} {}, write {}), {}, "
                    "VS {:016X}, depth target {}", primitives.host_draw_vertex_count, viewport.MinDepth,
                    viewport.MaxDepth, state.depth_enable ? "on" : "off", int(state.depth_func), state.depth_write ? 1 : 0,
                    weapon_draw_ ? "WEAPON" : "world", draw_vertex_shader_, static_cast<const void*>(bound_[4]));
    }
  }
  // (Only the nearest of the world's ranges, the weapon's own: its depth range is the weapon's, 1 to about 0.013.)
  if (held_match_ >= 0 && output_sized && state.depth_enable && viewport.MinDepth > 0.99f && viewport.MaxDepth < 0.05f)
    KeepHeldDraw(pipeline, binding_sets, state, viewport, scissor_rect, index_buffer, index_offset, index_type,
                 primitives.host_draw_vertex_count, blend_factors, state.stencil_enable, stencil_reference);
  // D252: the planar reflection's draws: the main view's that write depth, but the first person weapon's and the sea's.
  if (planar_on_ && output_sized && state.depth_enable && state.depth_write && !weapon_draw_ && binding_sets &&
      !(pixel_shader && IsSeaShader(pixel_shader->GetUcodeDataHash()))) {
    KeepPlanarDraw(*vertex_shader, pixel_shader, state, viewport, scissor_rect, index_buffer, index_offset, index_type,
                   primitives.host_draw_vertex_count, blend_factors);
  }
  // D304: the rain's and the snow's blocker map's: the same draws, but the terrain's patches (the ground is not a roof).
  if (blocker_keep_ && output_sized && state.depth_enable && state.depth_write && !weapon_draw_ && binding_sets &&
      !(pixel_shader && IsSeaShader(pixel_shader->GetUcodeDataHash()))) {
    if (terrain_patch_) ++blocker_terrain_;
    else if (!(blocker_skip_vehicles_ && snow_vehicle_draw_) &&  // (D507: no vehicle in it while it snows)
             !(blocker_skip_grass_ && ao_keep_out_vs_[0] &&       // (D647: nor the undergrowth)
               std::find(std::begin(ao_keep_out_vs_), std::end(ao_keep_out_vs_), vertex_shader->GetUcodeDataHash()) !=
                   std::end(ao_keep_out_vs_)))
      KeepBlockerDraw(*vertex_shader, pixel_shader, state, scissor_rect, index_buffer, index_offset, index_type,
                      primitives.host_draw_vertex_count, blend_factors);
  }
  // D191: the window glass (shaders_beach/glass/glass_t01's two shaders), for its reflection's mask.
  if (own_glass_reflection_ && pixel_shader &&
      (pixel_shader->GetUcodeDataHash() == 0xA98B19DAA168DDAEull || pixel_shader->GetUcodeDataHash() == 0x5FD03DF368EEF02Eull)) {
    static uint32_t seen = 0, not_sized = 0, vertex_textures = 0;
    static uint64_t said_at = 0;
    ++seen;
    if (!output_sized) ++not_sized;
    else if (!vertex_shader->GetTextureBindingsAfterTranslation().empty()) ++vertex_textures;
    else
      KeepGlassDraw(*vertex_shader, vertex_modification.value, state, viewport, scissor_rect, index_buffer, index_offset,
                    index_type, primitives.host_draw_vertex_count);
    if (device_->frames_presented() >= said_at + 1800) {
      said_at = device_->frames_presented();
      REXLOG_INFO("[native_x_renderer] glass reflection: {} panes' draws seen, {} not in the view's size, {} with vertex "
                  "textures; VS {:016X}, target {}x{}, view {}x{}; the camera at {:.1f} {:.1f} {:.1f}", seen, not_sized,
                  vertex_textures, vertex_shader->GetUcodeDataHash(), sized->guest_width, sized->guest_height,
                  jitter_size_[0], jitter_size_[1], world_camera_[0], world_camera_[1], world_camera_[2]);
      seen = not_sized = vertex_textures = 0;
    }
  }
  return true;
}

namespace {
// D191: the glass mask's pixel shader: the pane's depth.
RefCntAutoPtr<IShader> CreateGlassPixelShader(IRenderDevice* device) {
  // (NXR_GLASS_DEBUG=2: 1 wherever a pane is drawn, a check of its coverage.)
  const char* dbg = std::getenv("NXR_GLASS_DEBUG");
  std::string source = std::string("#version 450\n") + "layout(location = 0) out float out_depth;\n" +
                       (dbg && (*dbg == '2' || *dbg == '4') ? "void main() { out_depth = 1.0; }\n" : "void main() { out_depth = gl_FragCoord.z; }\n");
  RefCntAutoPtr<IShader> shader;
  std::vector<uint32_t> spirv = CompileGlsl(GlslStage::kPixel, source, "NativeXRenderer glass mask PS");
  if (spirv.empty()) return shader;
  ShaderCreateInfo info;
  info.Desc.Name = "NativeXRenderer glass mask PS";
  info.Desc.ShaderType = SHADER_TYPE_PIXEL;
  info.Desc.UseCombinedTextureSamplers = true;
  info.ByteCode = spirv.data();
  info.ByteCodeSize = spirv.size() * sizeof(uint32_t);
  device->CreateShader(info, &shader);
  return shader;
}
}  // namespace

void DrawPath::KeepGlassDraw(rg::SpirvShader& vertex_shader, uint64_t vertex_modification, const PipelineState& state,
                             const Viewport& viewport, const Rect& scissor, IBuffer* index_buffer, uint64_t index_offset,
                             VALUE_TYPE index_type, uint32_t vertex_count, bool sea) {
  std::vector<GlassDraw>& draws = sea ? sea_draws_ : glass_draws_;
  std::vector<uint8_t>& kept = sea ? sea_data_ : glass_data_;
  if (!glass_pixel_shader_ && !glass_pixel_shader_failed_) {
    glass_pixel_shader_ = CreateGlassPixelShader(device_->device());
    if (!glass_pixel_shader_) {
      glass_pixel_shader_failed_ = true;
      REXLOG_ERROR("[native_x_renderer] glass reflection: the mask's pixel shader could not be created");
    }
  }
  if (!glass_pixel_shader_ || draws.size() >= 4096) return;
  bool pending = false;
  IShader* mask_vertex_shader = shaders_->GetMotionShader(vertex_shader, vertex_modification, pending);
  static uint32_t no_vs = 0, not_ready = 0;
  static uint64_t said_at = 0;
  if (device_->frames_presented() >= said_at + 1800) {
    said_at = device_->frames_presented();
    REXLOG_INFO("[native_x_renderer] glass reflection: kept draws without a mask vertex shader {} (pending {}), "
                "pipeline not ready {}", no_vs, pending, not_ready);
    no_vs = not_ready = 0;
  }
  if (!mask_vertex_shader) {
    ++no_vs;
    return;
  }
  // Into the mask: no depth (the reflection's pass tests the pane against the world's depth: on foot the depth at the
  // view's end holds only the weapon), the nearest pane kept (the depth grows toward the camera: the largest).
  PipelineState mask = state;
  mask.vertex_shader = mask_vertex_shader;
  mask.pixel_shader = glass_pixel_shader_.RawPtr();
  std::fill(std::begin(mask.rtv_formats), std::end(mask.rtv_formats), uint16_t(0));
  mask.rtv_formats[0] = uint16_t(TEX_FORMAT_R32_FLOAT);
  mask.render_target_count = 1;
  mask.dsv_format = uint16_t(TEX_FORMAT_UNKNOWN);
  mask.samples = 1;
  mask.depth_enable = 0;
  mask.depth_write = 0;
  mask.depth_func = uint8_t(COMPARISON_FUNC_ALWAYS);
  if (sea) {
    // The sea: where its own depth is what the view's depth holds (the game's sea runs on under the island, its depth
    // test hiding it there: drawn untested, Guadalcanal's base was the sea, run seamask_a). Not with MSAA (the mask
    // would have to be multisampled too).
    if (state.samples > 1) return;
    // (Not equal alone: far off the depth drawn again missed what was kept by a rounding in scattered pixels, and the
    // horizon's sea showed the game's blue there, run shore_on2. At or a hair nearer: a bias of a few of the depth's
    // least steps toward the eye; the depth grows toward the camera.)
    mask.depth_enable = 1;
    mask.depth_func = uint8_t(COMPARISON_FUNC_GREATER_EQUAL);
    mask.depth_bias = 8;
    mask.slope_scaled_depth_bias = 0.0f;
    mask.dsv_format = state.dsv_format;
    mask.samples = state.samples;
  }
  // (NXR_GLASS_DEBUG=4: neither culled nor clipped by depth, a check of where its triangles land at all.)
  static const bool loose = [] {
    const char* v = std::getenv("NXR_GLASS_DEBUG");
    return v && *v == '4';
  }();
  if (loose && !sea) mask.cull_mode = uint8_t(CULL_MODE_NONE), mask.depth_clip = 0;
  mask.stencil_enable = 0;
  mask.stencil_read_mask = mask.stencil_write_mask = 0;
  std::memset(mask.stencil_front, 0, sizeof(mask.stencil_front));
  std::memset(mask.stencil_back, 0, sizeof(mask.stencil_back));
  std::memset(mask.targets, 0, sizeof(mask.targets));
  mask.targets[0].blend_enable = 1;
  mask.targets[0].src = mask.targets[0].src_alpha = uint8_t(BLEND_FACTOR_ONE);
  mask.targets[0].dst = mask.targets[0].dst_alpha = uint8_t(BLEND_FACTOR_ONE);
  mask.targets[0].op = mask.targets[0].op_alpha = uint8_t(BLEND_OPERATION_MAX);
  mask.targets[0].write_mask = uint8_t(COLOR_MASK_RED);
  bool created = false;
  Pipeline* pipeline = pipelines_->Get(mask, vertex_shader, nullptr, &created, true);
  if (created) ++pipelines_unsaved_, frames_since_created_ = 0;
  if (!pipeline || !pipelines_->Ready(*pipeline)) {
    ++not_ready;
    return;
  }
  GlassDraw draw{pipeline, kept.size(), uint32_t(vertex_constants_.size()), viewport, scissor,
                 index_buffer, index_offset, index_type, vertex_count};
  const rg::RegisterFile& regs = *registers_;
  const auto* system = reinterpret_cast<const uint8_t*>(&system_constants_);
  const auto* bool_loop = reinterpret_cast<const uint8_t*>(&regs[rg::XE_GPU_REG_SHADER_CONSTANT_BOOL_000_031]);
  const auto* fetch = reinterpret_cast<const uint8_t*>(&regs[rg::XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0]);
  kept.insert(kept.end(), vertex_constants_.begin(), vertex_constants_.end());
  kept.insert(kept.end(), system, system + sizeof(system_constants_));
  kept.insert(kept.end(), bool_loop, bool_loop + kBoolLoopConstantsSize);
  kept.insert(kept.end(), fetch, fetch + kFetchConstantsSize);
  draws.push_back(draw);
}

// D551: the held flag's world matrices (SetHeldFlagMatrices), from the game's thread.
namespace {
std::mutex g_held_mutex;
float g_held_matrix[2][16];
bool g_held_have[2] = {};
std::chrono::steady_clock::time_point g_held_until{};
std::atomic<bool> g_held_any{false};
}  // namespace
void RecordHeldFlagMatrices(const float* pole, const float* flag) {
  std::lock_guard lock(g_held_mutex);
  g_held_have[0] = pole != nullptr, g_held_have[1] = flag != nullptr;
  if (pole) std::memcpy(g_held_matrix[0], pole, sizeof(g_held_matrix[0]));
  if (flag) std::memcpy(g_held_matrix[1], flag, sizeof(g_held_matrix[1]));
  g_held_until = std::chrono::steady_clock::now() + std::chrono::milliseconds(250);
  g_held_any.store(pole || flag, std::memory_order_relaxed);
}

// D551: once a frame, whether the flag is held (SetHeldFlagMatrices) and its models' matrices; last frame's kept
// draws not drawn (no weapon pass) are dropped.
void DrawPath::HeldFrame() {
  const uint64_t frame = device_->frames_presented();
  if (frame == held_frame_) return;
  held_frame_ = frame;
  static const bool held_log = std::getenv("NXR_HELD_LOG") != nullptr;
  if (held_log && held_clears_at_) {
    static int said = 0;
    const uint64_t after = g_depth_clears.load(std::memory_order_relaxed) - held_clears_at_;
    if (said < 20 && after) {
      ++said;
      REXLOG_INFO("[native_x_renderer] held flag (D551): {} depth clear(s) after its draws last frame", after);
    }
    held_clears_at_ = 0;
  }
  held_draws_.clear(), held_data_.clear(), held_objects_.clear();
  held_on_ = false;
  if (!g_held_any.load(std::memory_order_relaxed)) return;
  std::lock_guard lock(g_held_mutex);
  if (std::chrono::steady_clock::now() > g_held_until) return;
  for (int i = 0; i < 2; ++i) {
    held_have_[i] = g_held_have[i];
    std::memcpy(held_matrix_[i], g_held_matrix[i], sizeof(held_matrix_[i]));
  }
  held_on_ = held_have_[0] || held_have_[1];
}

// D551: whether this draw is one of the held flag's: its world matrix (SetHeldFlagMatrices) among its vertex constants.
// 0 the pole's, 1 the flag's, -1 neither.
int DrawPath::HeldMatch() {
  if (!held_on_ || vertex_registers_.empty()) return -1;
  // Its world matrix among the packed vertex constants: three consecutive registers, the matrix's columns (each
  // register an axis' components across, the place fourth), within a millimetre-sized share.
  int which = -1;
  double best = 1e30;
  const uint32_t n = uint32_t(vertex_registers_.size());
  for (uint32_t i = 0; i + 3 <= n && which < 0; ++i) {
    if (vertex_registers_[i + 2] != vertex_registers_[i] + 2) continue;
    float r[3][4];
    std::memcpy(r, vertex_constants_.data() + size_t(i) * 16, sizeof(r));
    for (int k = 0; k < 2 && which < 0; ++k) {
      if (!held_have_[k]) continue;
      const float* m = held_matrix_[k];
      double off = 0;
      for (int row = 0; row < 3; ++row)
        for (int c = 0; c < 4; ++c) {
          const double want = m[c * 4 + row];
          off = std::max(off, std::abs(double(r[row][c]) - want) / (c == 3 ? 1.0 + 0.001 * std::abs(want) : 1.0));
        }
      best = std::min(best, off);
      if (off < 0.005) which = k;
    }
  }
  // NXR_HELD_LOG=1 (a diagnosis aid): each second, the nearest miss among the nearest range's draws.
  static const bool held_log = std::getenv("NXR_HELD_LOG") != nullptr;
  if (held_log && which < 0) {
    static auto said = std::chrono::steady_clock::time_point{};
    static double nearest = 1e30;
    nearest = std::min(nearest, best);
    if (std::chrono::steady_clock::now() - said > std::chrono::seconds(1)) {
      said = std::chrono::steady_clock::now();
      REXLOG_INFO("[native_x_renderer] held flag (D551): no draw with its matrix; the nearest {:.4f} off; the pole's "
                  "place {:.3f} {:.3f} {:.3f}", nearest, held_matrix_[0][12], held_matrix_[0][13], held_matrix_[0][14]);
      nearest = 1e30;
    }
  }
  return which;
}

// D551: a world draw of the held flag's (its world matrix as SetHeldFlagMatrices gave it among its constants), kept.
void DrawPath::KeepHeldDraw(Pipeline* pipeline, bool binding_sets, const PipelineState& state, const Viewport& viewport,
                            const Rect& scissor, IBuffer* index_buffer, uint64_t index_offset, VALUE_TYPE index_type,
                            uint32_t vertex_count, const float blend[4], bool stencil, uint32_t stencil_reference) {
  const int which = held_match_;
  if (!pipeline || !binding_sets || held_draws_.size() >= 32) return;
  if (which < 0) return;
  HeldDraw draw{pipeline, held_data_.size(), uint32_t(vertex_constants_.size()), uint32_t(pixel_constants_.size()),
                uint32_t(held_objects_.size()), uint32_t(binding_objects_.size()), viewport, scissor, index_buffer,
                index_offset, index_type, vertex_count, {blend[0], blend[1], blend[2], blend[3]}, stencil_reference,
                stencil, {state.rtv_formats[0], state.rtv_formats[1], state.rtv_formats[2], state.rtv_formats[3]},
                state.dsv_format, state.render_target_count, state.samples, bound_[4], which};
  const rg::RegisterFile& regs = *registers_;
  const auto* system = reinterpret_cast<const uint8_t*>(&system_constants_);
  const auto* bool_loop = reinterpret_cast<const uint8_t*>(&regs[rg::XE_GPU_REG_SHADER_CONSTANT_BOOL_000_031]);
  const auto* fetch = reinterpret_cast<const uint8_t*>(&regs[rg::XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0]);
  held_data_.insert(held_data_.end(), vertex_constants_.begin(), vertex_constants_.end());
  held_data_.insert(held_data_.end(), pixel_constants_.begin(), pixel_constants_.end());
  held_data_.insert(held_data_.end(), system, system + sizeof(system_constants_));
  held_data_.insert(held_data_.end(), bool_loop, bool_loop + kBoolLoopConstantsSize);
  held_data_.insert(held_data_.end(), fetch, fetch + kFetchConstantsSize);
  held_objects_.insert(held_objects_.end(), binding_objects_.begin(), binding_objects_.end());
  held_draws_.push_back(draw);
  ++held_kept_total_;
  static int said = 0;
  if (said < 4) {
    ++said;
    REXLOG_INFO("[native_x_renderer] held flag (D551): the {}'s draw kept for the weapon's pass ({} vertices, depth {:.4f} "
                "to {:.4f}, {} write)", which ? "flag" : "pole", vertex_count, viewport.MinDepth, viewport.MaxDepth,
                state.depth_write ? "depth" : "no depth");
  }
}

// D551: the kept draws, drawn now into the weapon's targets (bound for its first draw), each with its own pipeline,
// constants and textures; then the weapon's draw goes on as it was recorded (its own pipeline, viewport and resources
// set again, its bool/loop constants uploaded again).
void DrawPath::DrawHeld(const PipelineState& now) {
  Recorder& recorder = device_->recorder();
  const uint64_t frame = device_->frames_presented();
  const uint8_t* bool_loop_used = nullptr;
  static const bool held_log = std::getenv("NXR_HELD_LOG") != nullptr;
  if (held_log) {
    held_clears_at_ = g_depth_clears.load(std::memory_order_relaxed);
    static int said = 0;
    if (said < 12) {
      ++said;
      REXLOG_INFO("[native_x_renderer] held flag (D551): drawn before a weapon draw with depth {} (write {}, test {}), "
                  "range {:.4f} to {:.4f}, {} depth target as its own ({} draws), {} targets",
                  now.depth_enable ? "on" : "off", now.depth_write ? 1 : 0, int(now.depth_func), weapon_z_[0],
                  weapon_z_[1], held_draws_.front().depth_view == bound_[4] ? "the same" : "ANOTHER", held_draws_.size(),
                  int(now.render_target_count));
    }
  }
  for (const HeldDraw& draw : held_draws_) {
    bool same = draw.dsv_format == now.dsv_format && draw.render_target_count == now.render_target_count &&
                draw.samples == now.samples;
    for (int i = 0; i < 4 && same; ++i) same = draw.rtv_formats[i] == now.rtv_formats[i];
    if (!same) {
      ++held_mismatch_;
      continue;
    }
    Pipeline& pipeline = *draw.pipeline;
    const uint8_t* data = held_data_.data() + draw.data;
    auto upload = [&](IBuffer* buffer, size_t size) {
      if (buffer && size) {
        MappedBuffer map(recorder, buffer);
        std::memcpy(map.data(), data, size);
      }
      data += size;
    };
    upload(pipeline.float_constants[0], draw.vs_size);
    upload(pipeline.float_constants[1], draw.ps_size);
    upload(system_constants_buffer_, sizeof(system_constants_));
    bool_loop_used = data;
    upload(bool_loop_constants_buffer_, kBoolLoopConstantsSize);
    upload(fetch_constants_buffer_, kFetchConstantsSize);
    held_set_objects_.assign(held_objects_.begin() + draw.objects, held_objects_.begin() + draw.objects + draw.object_count);
    bool created = false;
    BindingSet* set = pipelines_->FindSet(pipeline, held_set_objects_, frame, &created);
    if (!set) continue;
    recorder.Do([pso = pipeline.pso.RawPtr(), srb = set->srb.RawPtr(), draw](IDeviceContext* context) {
      context->SetPipelineState(pso);
      context->CommitShaderResources(srb, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
      context->SetViewports(1, &draw.viewport, 0, 0);
      context->SetScissorRects(1, &draw.scissor, 0, 0);
      context->SetBlendFactors(draw.blend);
      if (draw.stencil) context->SetStencilRef(draw.stencil_reference);
      if (draw.index_buffer) {
        context->SetIndexBuffer(draw.index_buffer, draw.index_offset, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
        DrawIndexedAttribs attribs{draw.vertex_count, draw.index_type, DRAW_FLAG_NONE};
        context->DrawIndexed(attribs);
      } else {
        DrawAttribs attribs{draw.vertex_count, DRAW_FLAG_NONE};
        context->Draw(attribs);
      }
    });
    ++held_drawn_;
  }
  // The weapon's draw: its own bool/loop constants again where ours were left (it uploads them only when they change).
  if (bool_loop_used && std::memcmp(bool_loop_used, uploaded_bool_loop_.data(), kBoolLoopConstantsSize) &&
      uploads_.count < uploads_.list.size()) {
    MappedBuffer map(recorder, bool_loop_constants_buffer_, &uploads_);
    std::memcpy(map.data(), uploaded_bool_loop_.data(), kBoolLoopConstantsSize);
  }
  committed_ = nullptr;
  viewport_valid_ = false;
  static auto said = std::chrono::steady_clock::now();
  if (std::chrono::steady_clock::now() - said > std::chrono::seconds(10)) {
    said = std::chrono::steady_clock::now();
    REXLOG_INFO("[native_x_renderer] held flag (D551): {} draws kept, {} drawn in the weapon's pass, {} with other "
                "targets' formats (not drawn) since the last line", held_kept_total_, held_drawn_, held_mismatch_);
    held_kept_total_ = held_drawn_ = held_mismatch_ = 0;
  }
  held_draws_.clear(), held_data_.clear(), held_objects_.clear();
}

// D252: one of the main view's world draws, kept for the planar reflection: the mirrored pipeline (the draw's own
// shaders and state into one RGBA16F target with a depth target of its own, the triangles' winding turned round as a
// mirror turns it, depth tested and written as the view's: larger is nearer), its constants and its textures.
void DrawPath::KeepPlanarDraw(rg::SpirvShader& vertex_shader, const rg::SpirvShader* pixel_shader,
                              const PipelineState& state, const Viewport& viewport, const Rect& scissor,
                              IBuffer* index_buffer, uint64_t index_offset, VALUE_TYPE index_type, uint32_t vertex_count,
                              const float blend[4]) {
  if (planar_draws_.size() >= 8192 || vertex_registers_.empty()) return;
  // (Not the game's depth pre-pass, its draws without a pixel shader: the mirror's colour draws write its depth.)
  if (!pixel_shader) return;
  if (terrain_patch_ && PlanarPatchUnderWater()) {
    ++planar_under_;
    return;
  }
  uint32_t matrices[4] = {}, matrix_count = 0;
  bool transposed[4] = {};
  for (uint32_t start = 0, n = uint32_t(vertex_registers_.size()); start + 4 <= n && matrix_count < 4;) {
    uint32_t index = 0;
    bool t = false;
    if (!CameraVote::FindCameraMatrix(draw_vertex_shader_, vertex_constants_.data() + size_t(start) * 16,
                                      vertex_registers_.data() + start, n - start, index, t)) {
      break;
    }
    matrices[matrix_count] = start + index, transposed[matrix_count++] = t;
    start += index + 4;
  }
  if (!matrix_count) {
    ++planar_no_matrix_;
    return;
  }
  PipelineState mirror = state;
  std::fill(std::begin(mirror.rtv_formats), std::end(mirror.rtv_formats), uint16_t(0));
  mirror.rtv_formats[0] = uint16_t(TEX_FORMAT_RGBA16_FLOAT);
  mirror.render_target_count = 1;
  mirror.dsv_format = uint16_t(TEX_FORMAT_D32_FLOAT);
  mirror.samples = 1;
  mirror.front_counter_clockwise = state.front_counter_clockwise ? 0 : 1;
  mirror.depth_clip = 1;  // (the oblique near plane clips what is under the water)
  mirror.depth_enable = 1;
  mirror.depth_write = 1;
  mirror.depth_func = uint8_t(COMPARISON_FUNC_GREATER_EQUAL);
  mirror.stencil_enable = 0;
  mirror.stencil_read_mask = mirror.stencil_write_mask = 0;
  std::memset(mirror.stencil_front, 0, sizeof(mirror.stencil_front));
  std::memset(mirror.stencil_back, 0, sizeof(mirror.stencil_back));
  for (int i = 1; i < 4; ++i) mirror.targets[i] = PipelineState::Target{};
  if (!mirror.targets[0].write_mask) mirror.targets[0].write_mask = uint8_t(COLOR_MASK_ALL);
  bool created = false;
  Pipeline* pipeline = pipelines_->Get(mirror, vertex_shader, pixel_shader, &created);
  if (created) ++pipelines_unsaved_, frames_since_created_ = 0;
  if (!pipeline || !pipelines_->Ready(*pipeline) || !pipeline->binding_sets_on) {
    ++planar_not_ready_;
    return;
  }
  PlanarDraw draw{pipeline, planar_data_.size(), uint32_t(vertex_constants_.size()), uint32_t(pixel_constants_.size()),
                  {matrices[0], matrices[1], matrices[2], matrices[3]},
                  {transposed[0], transposed[1], transposed[2], transposed[3]}, matrix_count, uint32_t(planar_objects_.size()), uint32_t(binding_objects_.size()), viewport,
                  scissor, index_buffer, index_offset, index_type, vertex_count, {blend[0], blend[1], blend[2], blend[3]}};
  const rg::RegisterFile& regs = *registers_;
  const auto* system = reinterpret_cast<const uint8_t*>(&system_constants_);
  const auto* bool_loop = reinterpret_cast<const uint8_t*>(&regs[rg::XE_GPU_REG_SHADER_CONSTANT_BOOL_000_031]);
  const auto* fetch = reinterpret_cast<const uint8_t*>(&regs[rg::XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0]);
  planar_data_.insert(planar_data_.end(), vertex_constants_.begin(), vertex_constants_.end());
  planar_data_.insert(planar_data_.end(), pixel_constants_.begin(), pixel_constants_.end());
  planar_data_.insert(planar_data_.end(), system, system + sizeof(system_constants_));
  planar_data_.insert(planar_data_.end(), bool_loop, bool_loop + kBoolLoopConstantsSize);
  planar_data_.insert(planar_data_.end(), fetch, fetch + kFetchConstantsSize);
  planar_objects_.insert(planar_objects_.end(), binding_objects_.begin(), binding_objects_.end());
  planar_draws_.push_back(draw);
}

uint32_t DrawPath::DrawPlanar(ITextureView* color, ITextureView* depth, float sea, int debug,
                              const TerrainFrame* terrain, float scale) {
  uint32_t drawn = 0, no_partition = 0;
  const size_t kept = planar_draws_.size();
  if (color && depth && !planar_draws_.empty() && terrain && terrain->partition_count > 0 && std::isfinite(sea)) {
    // What takes a draw's world-view-projection A (= VP W) to the mirrored one: the x, y and w rows are VP M W, M the
    // reflection in y = sea; the depth row is the oblique near plane's, w - k h with h the real point's height over the
    // water (k 0.05: depth 1 at the water, a point's depth 1 - k h / its distance), so what is under the water (h < 0)
    // lies in front of the near plane and is clipped. The same depth row for every draw: the depth partitions are all
    // drawn into one depth range, [0, 1]. VP's x, y and w rows are the terrain's (one camera for every partition); its
    // depth row is the draw's own partition's, a w + b, read from the draw's matrix (its depth row is a times its w row
    // plus b in the fourth column, whatever its world matrix), so the near partition (0.1 to 7.5 m, where no terrain is
    // drawn) is mirrored too.
    constexpr double k = 0.05;
    Mat4d vp_terrain{};
    {
      const auto& part = terrain->partitions[0];
      for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) vp_terrain[r * 4 + c] = part.wvp[r][c];
    }
    const double scene_py = std::sqrt(vp_terrain[4] * vp_terrain[4] + vp_terrain[5] * vp_terrain[5] + vp_terrain[6] * vp_terrain[6]) /
                            std::max(1e-12, std::sqrt(vp_terrain[12] * vp_terrain[12] + vp_terrain[13] * vp_terrain[13] +
                                                      vp_terrain[14] * vp_terrain[14]));
    const Mat4d reflect{1, 0, 0, 0, 0, -1, 0, 2.0 * sea, 0, 0, 1, 0, 0, 0, 0, 1};
    Mat4d oblique = vp_terrain;
    for (int c = 0; c < 4; ++c) oblique[8 + c] = vp_terrain[12 + c];
    oblique[9] += k;
    oblique[11] -= k * sea;
    const Mat4d mirrored = Mat4dMultiply(oblique, reflect);
    struct Cached {
      double a = 0.0, b = 0.0;
      Mat4d r{};
      bool ok = false;
    } cached;
    auto mirror_for = [&](const Mat4d& a_matrix, Mat4d& r) {
      const double w2 = a_matrix[12] * a_matrix[12] + a_matrix[13] * a_matrix[13] + a_matrix[14] * a_matrix[14];
      if (!(w2 > 1e-20)) return false;
      const double a = (a_matrix[8] * a_matrix[12] + a_matrix[9] * a_matrix[13] + a_matrix[10] * a_matrix[14]) / w2;
      const double b = a_matrix[11] - a * a_matrix[15];
      if (cached.ok && cached.a == a && cached.b == b) {
        r = cached.r;
        return true;
      }
      Mat4d vp = vp_terrain;
      for (int c = 0; c < 4; ++c) vp[8 + c] = a * vp_terrain[12 + c];
      vp[11] += b;
      Mat4d inverse;
      if (!Mat4dInvert(vp, inverse)) return false;
      cached.a = a, cached.b = b, cached.r = Mat4dMultiply(mirrored, inverse), cached.ok = true;
      r = cached.r;
      return true;
    };
    Recorder& recorder = device_->recorder();
    recorder.Do([color, depth](IDeviceContext* context) mutable {
      context->SetRenderTargets(1, &color, depth, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    });
    TargetsChanged();
    uploaded_frame_ = UINT64_MAX;
    memory_->PrepareForRead();
    std::vector<uint8_t> vs;
    const uint64_t frame = device_->frames_presented();
    // NXR_PLANAR_MAX=<n> (a measuring aid): only the first n kept draws drawn (0: the pass with none).
    static const uint32_t planar_max = [] {
      const char* v = std::getenv("NXR_PLANAR_MAX");
      return v && *v ? uint32_t(std::atoi(v)) : ~0u;
    }();
    // NXR_PLANAR_LIST=1 (a measuring aid): the kept draws of one frame 70 s in, in order: shaders and vertices.
    static const bool planar_list = std::getenv("NXR_PLANAR_LIST") != nullptr;
    static const auto list_from = std::chrono::steady_clock::now();
    static bool listed = false;
    if (planar_list && !listed && std::chrono::steady_clock::now() - list_from > std::chrono::seconds(70)) {
      listed = true;
      uint32_t i = 0;
      for (const PlanarDraw& d : planar_draws_)
        REXLOG_INFO("[native_x_renderer] planar list {}: VS {:016X} PS {:016X} {} vertices, depth {:.4f}..{:.4f}", i++,
                    d.pipeline->shaders[0] ? d.pipeline->shaders[0]->GetUcodeDataHash() : 0,
                    d.pipeline->shaders[1] ? d.pipeline->shaders[1]->GetUcodeDataHash() : 0, d.vertex_count,
                    d.viewport.MinDepth, d.viewport.MaxDepth);
    }
    for (const PlanarDraw& draw : planar_draws_) {
      if (drawn >= planar_max) break;
      Pipeline& pipeline = *draw.pipeline;
      const uint8_t* data = planar_data_.data() + draw.data;
      vs.assign(data, data + draw.vs_size);
      // Which of its perspective blocks is the frame's camera's: the one whose field of view is the terrain's (the
      // length of its y row over its w row's, which a world matrix's scale leaves alone).
      uint32_t matrix = UINT32_MAX;
      bool transposed = false;
      for (uint32_t i = 0; i < draw.matrix_count && matrix == UINT32_MAX; ++i) {
        if (size_t(draw.matrices[i]) * 16 + 64 > vs.size()) continue;
        const Mat4d m = CameraVote::MatrixAt(vs.data(), draw.matrices[i], draw.transposed[i]);
        const double y = std::sqrt(m[4] * m[4] + m[5] * m[5] + m[6] * m[6]);
        const double w = std::sqrt(m[12] * m[12] + m[13] * m[13] + m[14] * m[14]);
        if (w > 1e-12 && std::abs(y / w - scene_py) < 0.03 * scene_py) matrix = draw.matrices[i], transposed = draw.transposed[i];
      }
      if (matrix == UINT32_MAX) {
        ++no_partition;
        continue;
      }
      if (debug != 1) {
        const Mat4d a = CameraVote::MatrixAt(vs.data(), matrix, transposed);
        Mat4d to_mirror;
        if (!mirror_for(a, to_mirror)) {
          ++no_partition;
          continue;
        }
        const Mat4d b = Mat4dMultiply(to_mirror, a);
        // D252: the GPU's cost here is the draws' own (about 1.7 us each on the RX 7900 XTX, the vertices and pixels
        // hardly count: runs pl_max0 to pl_max60), so a small model whose mirror image cannot be seen is not drawn:
        // its origin's mirror (the matrix's fourth column) behind the eye, far off the picture's sides or under its
        // bottom (more than 0.8 of the picture beyond the edge), or beyond 600 m. Large ones (terrain patches, ships,
        // buildings: 2,000 vertices or more) always are.
        // (Not a mesh in the world's own coordinates, terrain patches and the islands' rocks and props among them: its
        // matrix is the camera's own (x, y and w rows), its "origin" the world's, and its mirror far off the picture.)
        bool own_world = false;
        for (int r : {0, 1, 3})
          for (int c = 0; c < 4; ++c)
            if (std::abs(a[r * 4 + c] - vp_terrain[r * 4 + c]) > 1e-3 * (1.0 + std::abs(vp_terrain[r * 4 + c])))
              own_world = true;
        if (planar_cull_ && own_world && draw.vertex_count < 2000) {
          const double cx = b[3], cy = b[7], cw = b[15];
          const bool behind = cw <= 0.5;
          const bool off = !behind && (std::abs(cx / cw) > 1.8 || cy / cw < -1.8 || cy / cw > 1.8);
          const bool distant = !behind && cw > 600.0 && draw.vertex_count < 600;
          if (behind || off || distant) {
            ++planar_culled_;
            continue;
          }
        }
        // NXR_PLANAR_LOG=1 (a diagnosis aid): the first draws' matrices, before and after, every 1800 frames.
        static const bool planar_log = [] {
          const char* v = std::getenv("NXR_PLANAR_LOG");
          return v && *v == '1';
        }();
        static uint64_t logged_frame = 0;
        static int logged = 0;
        if (planar_log && (frame >= logged_frame + 1800 || (frame == logged_frame && logged < 6))) {
          if (frame != logged_frame) logged_frame = frame, logged = 0;
          ++logged;
          REXLOG_INFO("[native_x_renderer] planar: draw {} matrix at packed {} of {} ({}), {} vertices; A {:.4f} {:.4f} "
                      "{:.4f} {:.4f} / {:.4f} {:.4f} {:.4f} {:.4f} / {:.4f} {:.4f} {:.4f} {:.4f} / {:.4f} {:.4f} {:.4f} "
                      "{:.4f}; B row 1 {:.4f} {:.4f} {:.4f} {:.4f}",
                      logged, matrix, draw.vs_size / 16, transposed ? "transposed" : "rows",
                      draw.vertex_count, a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10], a[11],
                      a[12], a[13], a[14], a[15], b[4], b[5], b[6], b[7]);
        }
        float v[16];
        for (int r = 0; r < 4; ++r)
          for (int c = 0; c < 4; ++c) (transposed ? v[c * 4 + r] : v[r * 4 + c]) = float(b[r * 4 + c]);
        std::memcpy(vs.data() + size_t(matrix) * 16, v, sizeof(v));
      }
      if (draw.vs_size && pipeline.float_constants[0]) {
        MappedBuffer map(recorder, pipeline.float_constants[0]);
        std::memcpy(map.data(), vs.data(), draw.vs_size);
      }
      data += draw.vs_size;
      if (draw.ps_size && pipeline.float_constants[1]) {
        MappedBuffer map(recorder, pipeline.float_constants[1]);
        std::memcpy(map.data(), data, draw.ps_size);
      }
      data += draw.ps_size;
      auto upload = [&](IBuffer* buffer, size_t size) {
        MappedBuffer map(recorder, buffer);
        std::memcpy(map.data(), data, size);
        data += size;
      };
      upload(system_constants_buffer_, sizeof(system_constants_));
      upload(bool_loop_constants_buffer_, kBoolLoopConstantsSize);
      upload(fetch_constants_buffer_, kFetchConstantsSize);
      planar_set_objects_.assign(planar_objects_.begin() + draw.objects,
                                 planar_objects_.begin() + draw.objects + draw.object_count);
      bool created = false;
      BindingSet* set = pipelines_->FindSet(pipeline, planar_set_objects_, frame, &created);
      if (!set) continue;
      Viewport viewport = draw.viewport;
      if (debug != 1) viewport.MinDepth = 0.0f, viewport.MaxDepth = 1.0f;
      viewport.TopLeftX *= scale, viewport.TopLeftY *= scale, viewport.Width *= scale, viewport.Height *= scale;
      Rect scissor = draw.scissor;
      scissor.left = int32_t(std::floor(float(scissor.left) * scale));
      scissor.top = int32_t(std::floor(float(scissor.top) * scale));
      scissor.right = int32_t(std::ceil(float(scissor.right) * scale));
      scissor.bottom = int32_t(std::ceil(float(scissor.bottom) * scale));
      recorder.Do([pso = pipeline.pso.RawPtr(), srb = set->srb.RawPtr(), draw, viewport, scissor](IDeviceContext* context) {
        context->SetPipelineState(pso);
        context->CommitShaderResources(srb, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
        context->SetViewports(1, &viewport, 0, 0);
        context->SetScissorRects(1, &scissor, 0, 0);
        context->SetBlendFactors(draw.blend);
        if (draw.index_buffer) {
          context->SetIndexBuffer(draw.index_buffer, draw.index_offset, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
          DrawIndexedAttribs attribs{draw.vertex_count, draw.index_type, DRAW_FLAG_NONE};
          context->DrawIndexed(attribs);
        } else {
          DrawAttribs attribs{draw.vertex_count, DRAW_FLAG_NONE};
          context->Draw(attribs);
        }
      });
      ++drawn;
    }
    committed_ = nullptr;
  }
  static uint64_t said_at = 0;
  if (device_->frames_presented() >= said_at + 1800) {
    said_at = device_->frames_presented();
    REXLOG_INFO("[native_x_renderer] planar reflection (D252): {} draws kept, {} drawn, {} with no projection to mirror "
                "(the terrain's partitions {}), {} without a world-view-projection, {} pipelines not ready; the sea at "
                "{:.1f}; since the last line: terrain patches left out under the water {}, small models out of the "
                "mirror's sight {}",
                kept, drawn, no_partition, terrain ? terrain->partition_count : 0, planar_no_matrix_,
                planar_not_ready_, sea, planar_under_, planar_culled_);
    planar_no_matrix_ = planar_not_ready_ = planar_under_ = planar_culled_ = 0;
  }
  planar_draws_.clear();
  planar_data_.clear();
  planar_objects_.clear();
  return drawn;
}

// D304: one of the main view's world draws, kept for the rain's and the snow's blocker map: the draw's own shaders (its
// pixel shader cuts out what it cuts out: a palm's fronds, a fence's gaps) into the map's depth (larger is higher) and a
// colour target of one channel no one reads; no culling (a roof seen from above shows its inside to a view from below);
// its constants (the system's with no viewport transform: the map's matrix gives NDC itself) and its textures.
void DrawPath::KeepBlockerDraw(rg::SpirvShader& vertex_shader, const rg::SpirvShader* pixel_shader,
                               const PipelineState& state, const Rect& scissor, IBuffer* index_buffer,
                               uint64_t index_offset, VALUE_TYPE index_type, uint32_t vertex_count, const float blend[4]) {
  if (blocker_draws_.size() >= 8192 || vertex_registers_.empty()) return;
  // (Not the game's depth pre-pass, its draws without a pixel shader: the same models' colour draws are kept.)
  if (!pixel_shader) return;
  // D427: not what moves (TekRantGaming's playtest of 10 Dec 2026, the snow: "shadows on it look as if they update at a
  // low frame rate", "flickers in and out of existence in places"). The map is made over 8 frames and read whole, so a
  // soldier's or a vehicle's bare patch in the snow (what stands over the ground holds the snow off) stood a moment
  // behind it and jumped after it 7.5 times a second. Now a model (its shaders, vertex count and indices' place, with
  // its world matrix's place and heading, or its first bone's, as the matrix table names them) is kept only once it
  // has stood still at that place half a second; what has no matrix of its own (the world's fixed pieces) as before.
  // NXR_SNOW_MOVING_OLD=1: everything, as before.
  {
    static const bool old_way = std::getenv("NXR_SNOW_MOVING_OLD") != nullptr;
    uint8_t camera = 255, kind = 0, world = 255, bones = 255;
    const uint8_t at = !old_way && CameraVote::ListedMatrices(draw_vertex_shader_, camera, kind, world, bones)
                           ? (world != 255 ? world : bones)
                           : uint8_t(255);
    if (at != 255 && at + 3u <= 256u) {
      const float* c = reinterpret_cast<const float*>(&(*registers_)[rg::XE_GPU_REG_SHADER_CONSTANT_000_X]) + at * 4;
      auto q = [](float v, float step) { return int64_t(std::llround(double(v) / step)); };
      // D641: by its mesh and its place, not by its shaders: a muzzle flash or an explosion lights what is near it with
      // the game's other shaders for that frame, and the carrier's deck was a new model to this list, "moving" for half
      // a second: gone from the map, and its snow with it (snow off the terrain lies only where the map has a top).
      // (Indices made on the host have no place of their own: told apart by the shaders, as before.)
      auto still_key = [&](bool by_place) {
        uint64_t key = by_place && index_buffer == memory_->buffer()
                           ? 0x9E3779B97F4A7C15ull
                           : draw_vertex_shader_ * 0x9E3779B97F4A7C15ull ^ pixel_shader->GetUcodeDataHash();
        key = (key ^ (uint64_t(vertex_count) << 32 |
                      (index_buffer == memory_->buffer() ? (index_offset & 0xFFFFFFFFull) : 0ull))) * 0xBF58476D1CE4E5B9ull;
        for (int64_t v : {q(c[3], 0.05f), q(c[7], 0.05f), q(c[11], 0.05f), q(c[0], 0.02f), q(c[2], 0.02f), q(c[8], 0.02f)})
          key = (key ^ uint64_t(v)) * 0x94D049BB133111EBull, key ^= key >> 29;
        return key;
      };
      const uint64_t key = still_key(blocker_by_place_);
      const uint64_t frame = device_->frames_presented();
      if (blocker_still_.size() > 32768) {
        blocker_still_.Prune([frame](const BlockerStill& b) { return b.last + 120 >= frame; });
        if (blocker_still_.size() > 32768) blocker_still_.clear();
      }
      BlockerStill& s = blocker_still_[key];
      if (!s.last || s.last + 3 < frame) s.first = frame;  // (new here, or back after a while)
      s.last = frame;
      // D643: a model back in view at the very place it stood at rest (the view turned away from it and back) is at rest
      // at once: its snow was missing half a second.
      const bool moving = frame - s.first < 30 && !(blocker_by_place_ && s.rested);
      if (!moving) s.rested = true;
      // NXR_SNOW_STILL_TRACE=1 (a diagnosis aid): what D641 is about: a model at rest by its place and left out by its
      // shaders, one line for each pair of shaders it comes with.
      static const bool trace = std::getenv("NXR_SNOW_STILL_TRACE") != nullptr;
      if (trace) {
        static std::unordered_map<uint64_t, BlockerStill> places;
        static std::unordered_set<uint64_t> said;
        if (places.size() > 65536) places.clear();
        BlockerStill& p = places[still_key(true)];
        if (!p.last || p.last + 3 < frame) p.first = frame;
        p.last = frame;
        if (moving && frame - p.first >= 30 && said.size() < 4096 &&
            said.insert(draw_vertex_shader_ * 31 ^ pixel_shader->GetUcodeDataHash() ^ (uint64_t(vertex_count) << 40)).second)
          REXLOG_INFO("[native_x_renderer] blocker map: frame {}: at rest for {} frames at {:.1f} {:.1f} {:.1f}, but left out "
                      "as moving: VS {:016X} PS {:016X}, {} vertices", frame, frame - p.first, c[3], c[7], c[11],
                      draw_vertex_shader_, pixel_shader->GetUcodeDataHash(), vertex_count);
      }
      if (moving) {
        ++blocker_moving_;
        return;
      }
    }
  }
  // D306: only this frame's slice's (SetBlockerKeep). A model is its shaders, its vertex count and where its indices lie
  // in the guest's memory (the same every frame; indices made on the host have no such place, and models alike share a
  // slice); it keeps the slice it was given when first seen, the one with the fewest draws the frame before.
  if (blocker_slices_ > 1) {
    // (D641: by its mesh alone, so a frame lit by a flash does not move it to another slice, past or still to come.)
    uint64_t key = blocker_by_place_ && index_buffer == memory_->buffer()
                       ? 0x9E3779B97F4A7C15ull
                       : vertex_shader.GetUcodeDataHash() * 0x9E3779B97F4A7C15ull ^ pixel_shader->GetUcodeDataHash();
    key = (key ^ (uint64_t(vertex_count) << 32 | (index_buffer == memory_->buffer() ? (index_offset & 0xFFFFFFFFull) : 0ull))) *
          0xBF58476D1CE4E5B9ull;
    key ^= key >> 31;
    if (blocker_slice_of_.size() > 65536) blocker_slice_of_.clear();
    auto [slice_of, fresh] = blocker_slice_of_.FindOrInsert(key);
    if (fresh) {
      uint32_t lightest = 0;
      for (uint32_t s = 1; s < blocker_slices_; ++s)
        if (blocker_load_[1][s] + blocker_load_[0][s] < blocker_load_[1][lightest] + blocker_load_[0][lightest]) lightest = s;
      slice_of = uint8_t(lightest);
    }
    const uint32_t slice = slice_of % blocker_slices_;
    ++blocker_load_[0][slice];
    if (slice != blocker_slice_) {
      ++blocker_other_slices_;
      return;
    }
  }
  uint32_t matrices[4] = {}, matrix_count = 0;
  bool transposed[4] = {};
  for (uint32_t start = 0, n = uint32_t(vertex_registers_.size()); start + 4 <= n && matrix_count < 4;) {
    uint32_t index = 0;
    bool t = false;
    if (!CameraVote::FindCameraMatrix(draw_vertex_shader_, vertex_constants_.data() + size_t(start) * 16,
                                      vertex_registers_.data() + start, n - start, index, t)) {
      break;
    }
    matrices[matrix_count] = start + index, transposed[matrix_count++] = t;
    start += index + 4;
  }
  if (!matrix_count) {
    ++blocker_no_matrix_;
    return;
  }
  PipelineState map = state;
  std::fill(std::begin(map.rtv_formats), std::end(map.rtv_formats), uint16_t(0));
  map.rtv_formats[0] = uint16_t(TEX_FORMAT_R8_UNORM);
  map.render_target_count = 1;
  map.dsv_format = uint16_t(TEX_FORMAT_D32_FLOAT);
  map.samples = 1;
  map.cull_mode = uint8_t(CULL_MODE_NONE);
  map.wireframe = 0;
  map.depth_clip = 1;  // (what is over the map's top or under its bottom is not in it: a plane far overhead)
  map.depth_enable = 1;
  map.depth_write = 1;
  map.depth_func = uint8_t(COMPARISON_FUNC_GREATER_EQUAL);
  map.depth_bias = 0;
  map.slope_scaled_depth_bias = 0.0f;
  map.stencil_enable = 0;
  map.stencil_read_mask = map.stencil_write_mask = 0;
  std::memset(map.stencil_front, 0, sizeof(map.stencil_front));
  std::memset(map.stencil_back, 0, sizeof(map.stencil_back));
  std::memset(map.targets, 0, sizeof(map.targets));
  map.targets[0].src = map.targets[0].src_alpha = uint8_t(BLEND_FACTOR_ONE);
  map.targets[0].dst = map.targets[0].dst_alpha = uint8_t(BLEND_FACTOR_ZERO);
  map.targets[0].op = map.targets[0].op_alpha = uint8_t(BLEND_OPERATION_ADD);
  map.targets[0].write_mask = uint8_t(COLOR_MASK_RED);
  bool created = false;
  Pipeline* pipeline = pipelines_->Get(map, vertex_shader, pixel_shader, &created);
  if (created) ++pipelines_unsaved_, frames_since_created_ = 0;
  if (!pipeline || !pipelines_->Ready(*pipeline) || !pipeline->binding_sets_on) {
    ++blocker_not_ready_, ++blocker_missing_;
    return;
  }
  PlanarDraw draw{pipeline, blocker_data_.size(), uint32_t(vertex_constants_.size()), uint32_t(pixel_constants_.size()),
                  {matrices[0], matrices[1], matrices[2], matrices[3]},
                  {transposed[0], transposed[1], transposed[2], transposed[3]}, matrix_count,
                  uint32_t(blocker_objects_.size()), uint32_t(binding_objects_.size()), Viewport{},
                  scissor, index_buffer, index_offset, index_type, vertex_count, {blend[0], blend[1], blend[2], blend[3]}};
  // The system constants with no viewport transform (the main view's scale, its jitter and half a pixel's offset would
  // move the map's texels) and one sample.
  Translator::SystemConstants sys = system_constants_;
  for (int i = 0; i < 3; ++i) sys.ndc_scale[i] = 1.0f, sys.ndc_offset[i] = 0.0f;
  sys.flags &= ~(((1u << xenos::kMSAASamplesBits) - 1u) << Translator::kSysFlagMSAASamplesShift);
  const rg::RegisterFile& regs = *registers_;
  const auto* system = reinterpret_cast<const uint8_t*>(&sys);
  const auto* bool_loop = reinterpret_cast<const uint8_t*>(&regs[rg::XE_GPU_REG_SHADER_CONSTANT_BOOL_000_031]);
  const auto* fetch = reinterpret_cast<const uint8_t*>(&regs[rg::XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0]);
  blocker_data_.insert(blocker_data_.end(), vertex_constants_.begin(), vertex_constants_.end());
  blocker_data_.insert(blocker_data_.end(), pixel_constants_.begin(), pixel_constants_.end());
  blocker_data_.insert(blocker_data_.end(), system, system + sizeof(sys));
  blocker_data_.insert(blocker_data_.end(), bool_loop, bool_loop + kBoolLoopConstantsSize);
  blocker_data_.insert(blocker_data_.end(), fetch, fetch + kFetchConstantsSize);
  blocker_objects_.insert(blocker_objects_.end(), binding_objects_.begin(), binding_objects_.end());
  blocker_draws_.push_back(draw);
}

uint32_t DrawPath::DrawBlockers(ITextureView* color, ITextureView* depth, const double to_map[16], uint32_t size,
                                const TerrainFrame* terrain) {
  uint32_t drawn = 0, no_partition = 0, culled = 0;
  const size_t kept = blocker_draws_.size();
  if (color && depth && to_map && size && !blocker_draws_.empty() && terrain && terrain->partition_count > 0) {
    // A draw's world-view-projection A (= VP W) back to its world, W = VP^-1 A, with VP's x, y and w rows the terrain's
    // (one camera for every depth partition) and its depth row the draw's own partition's (a w + b, read from A), as
    // DrawPlanar works it out; then into the map: B = T VP^-1 A.
    Mat4d vp_terrain{};
    {
      const auto& part = terrain->partitions[0];
      for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) vp_terrain[r * 4 + c] = part.wvp[r][c];
    }
    const double scene_py = std::sqrt(vp_terrain[4] * vp_terrain[4] + vp_terrain[5] * vp_terrain[5] + vp_terrain[6] * vp_terrain[6]) /
                            std::max(1e-12, std::sqrt(vp_terrain[12] * vp_terrain[12] + vp_terrain[13] * vp_terrain[13] +
                                                      vp_terrain[14] * vp_terrain[14]));
    Mat4d to{};
    for (int i = 0; i < 16; ++i) to[i] = to_map[i];
    struct Cached {
      double a = 0.0, b = 0.0;
      Mat4d r{};
      bool ok = false;
    } cached[4];
    auto map_for = [&](const Mat4d& a_matrix, Mat4d& r) {
      const double w2 = a_matrix[12] * a_matrix[12] + a_matrix[13] * a_matrix[13] + a_matrix[14] * a_matrix[14];
      if (!(w2 > 1e-20)) return false;
      const double a = (a_matrix[8] * a_matrix[12] + a_matrix[9] * a_matrix[13] + a_matrix[10] * a_matrix[14]) / w2;
      const double b = a_matrix[11] - a * a_matrix[15];
      for (const Cached& c : cached)
        if (c.ok && c.a == a && c.b == b) {
          r = c.r;
          return true;
        }
      Mat4d vp = vp_terrain;
      for (int c = 0; c < 4; ++c) vp[8 + c] = a * vp_terrain[12 + c];
      vp[11] += b;
      Mat4d inverse;
      if (!Mat4dInvert(vp, inverse)) return false;
      r = Mat4dMultiply(to, inverse);
      // (The partitions are few: a ring of four.)
      static uint32_t next = 0;
      Cached& slot = cached[next++ % 4];
      slot.a = a, slot.b = b, slot.r = r, slot.ok = true;
      return true;
    };
    Recorder& recorder = device_->recorder();
    recorder.Do([color, depth](IDeviceContext* context) mutable {
      context->SetRenderTargets(1, &color, depth, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    });
    TargetsChanged();
    uploaded_frame_ = UINT64_MAX;
    memory_->PrepareForRead();
    std::vector<uint8_t> vs;
    const uint64_t frame = device_->frames_presented();
    Viewport viewport;
    viewport.TopLeftX = viewport.TopLeftY = 0.0f;
    viewport.Width = viewport.Height = float(size);
    viewport.MinDepth = 0.0f, viewport.MaxDepth = 1.0f;
    const Rect scissor{0, 0, int32_t(size), int32_t(size)};
    // NXR_BLOCKER_MAX=<n> (a measuring aid): only the first n kept draws drawn (0: the pass with none).
    static const uint32_t blocker_max = [] {
      const char* v = std::getenv("NXR_BLOCKER_MAX");
      return v && *v ? uint32_t(std::atoi(v)) : ~0u;
    }();
    // In the order of their pipelines (the map's depth test keeps the highest whatever the order): fewer changes of
    // pipeline (NXR_BLOCKER_UNSORTED=1: as kept, for a comparison).
    static const bool unsorted = std::getenv("NXR_BLOCKER_UNSORTED") != nullptr;
    std::vector<uint32_t> order(blocker_draws_.size());
    std::iota(order.begin(), order.end(), 0u);
    if (!unsorted)
      std::stable_sort(order.begin(), order.end(), [&](uint32_t x, uint32_t y) {
        return std::less<const Pipeline*>()(blocker_draws_[x].pipeline, blocker_draws_[y].pipeline);
      });
    for (const uint32_t index : order) {
      const PlanarDraw& draw = blocker_draws_[index];
      if (drawn >= blocker_max) break;
      Pipeline& pipeline = *draw.pipeline;
      const uint8_t* data = blocker_data_.data() + draw.data;
      vs.assign(data, data + draw.vs_size);
      uint32_t matrix = UINT32_MAX;
      bool transposed = false;
      for (uint32_t i = 0; i < draw.matrix_count && matrix == UINT32_MAX; ++i) {
        if (size_t(draw.matrices[i]) * 16 + 64 > vs.size()) continue;
        const Mat4d m = CameraVote::MatrixAt(vs.data(), draw.matrices[i], draw.transposed[i]);
        const double y = std::sqrt(m[4] * m[4] + m[5] * m[5] + m[6] * m[6]);
        const double w = std::sqrt(m[12] * m[12] + m[13] * m[13] + m[14] * m[14]);
        if (w > 1e-12 && std::abs(y / w - scene_py) < 0.03 * scene_py) matrix = draw.matrices[i], transposed = draw.transposed[i];
      }
      if (matrix == UINT32_MAX) {
        ++no_partition;
        continue;
      }
      const Mat4d a = CameraVote::MatrixAt(vs.data(), matrix, transposed);
      Mat4d to_world_map;
      if (!map_for(a, to_world_map)) {
        ++no_partition;
        continue;
      }
      const Mat4d b = Mat4dMultiply(to_world_map, a);
      // A small model (under 2,000 vertices, with a world matrix of its own) whose origin is well off the map is not
      // drawn: more than a third of the map's width past its side, or 60% of its height range over or under it. (A mesh
      // in the world's own coordinates has the world's origin for its own: always drawn, as the large ones.)
      bool own_world = false;
      for (int r : {0, 1, 3})
        for (int c = 0; c < 4; ++c)
          if (std::abs(a[r * 4 + c] - vp_terrain[r * 4 + c]) > 1e-3 * (1.0 + std::abs(vp_terrain[r * 4 + c])))
            own_world = true;
      // NXR_BLOCKER_LIST=1 (a measuring aid): one making's draws 70 s in: shaders, vertices, origin on the map.
      static const bool blocker_list = std::getenv("NXR_BLOCKER_LIST") != nullptr;
      static const auto list_from = std::chrono::steady_clock::now();
      static uint64_t list_frame = 0;
      if (blocker_list && (list_frame == 0 || list_frame == frame) &&
          std::chrono::steady_clock::now() - list_from > std::chrono::seconds(70)) {
        list_frame = frame;
        REXLOG_INFO("[native_x_renderer] blocker list: VS {:016X} PS {:016X} {} vertices, {}, origin {:.3f} {:.3f} {:.3f}",
                    pipeline.shaders[0] ? pipeline.shaders[0]->GetUcodeDataHash() : 0,
                    pipeline.shaders[1] ? pipeline.shaders[1]->GetUcodeDataHash() : 0, draw.vertex_count,
                    own_world ? "own world" : "the world's", b[3], b[7], b[11]);
      }
      if (own_world && draw.vertex_count < 2000) {
        const double cx = b[3], cy = b[7], cz = b[11];
        if (!(std::abs(cx) < 1.67 && std::abs(cy) < 1.67 && cz > -0.6 && cz < 1.6)) {
          ++culled;
          continue;
        }
      }
      float v[16];
      for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) (transposed ? v[c * 4 + r] : v[r * 4 + c]) = float(b[r * 4 + c]);
      std::memcpy(vs.data() + size_t(matrix) * 16, v, sizeof(v));
      if (draw.vs_size && pipeline.float_constants[0]) {
        MappedBuffer map(recorder, pipeline.float_constants[0]);
        std::memcpy(map.data(), vs.data(), draw.vs_size);
      }
      data += draw.vs_size;
      if (draw.ps_size && pipeline.float_constants[1]) {
        MappedBuffer map(recorder, pipeline.float_constants[1]);
        std::memcpy(map.data(), data, draw.ps_size);
      }
      data += draw.ps_size;
      auto upload = [&](IBuffer* buffer, size_t bytes) {
        MappedBuffer map(recorder, buffer);
        std::memcpy(map.data(), data, bytes);
        data += bytes;
      };
      upload(system_constants_buffer_, sizeof(system_constants_));
      upload(bool_loop_constants_buffer_, kBoolLoopConstantsSize);
      upload(fetch_constants_buffer_, kFetchConstantsSize);
      planar_set_objects_.assign(blocker_objects_.begin() + draw.objects,
                                 blocker_objects_.begin() + draw.objects + draw.object_count);
      bool created = false;
      BindingSet* set = pipelines_->FindSet(pipeline, planar_set_objects_, frame, &created);
      if (!set) continue;
      recorder.Do([pso = pipeline.pso.RawPtr(), srb = set->srb.RawPtr(), draw, viewport, scissor](IDeviceContext* context) {
        context->SetPipelineState(pso);
        context->CommitShaderResources(srb, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
        context->SetViewports(1, &viewport, 0, 0);
        context->SetScissorRects(1, &scissor, 0, 0);
        context->SetBlendFactors(draw.blend);
        if (draw.index_buffer) {
          context->SetIndexBuffer(draw.index_buffer, draw.index_offset, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
          DrawIndexedAttribs attribs{draw.vertex_count, draw.index_type, DRAW_FLAG_NONE};
          context->DrawIndexed(attribs);
        } else {
          DrawAttribs attribs{draw.vertex_count, DRAW_FLAG_NONE};
          context->Draw(attribs);
        }
      });
      ++drawn;
    }
    committed_ = nullptr;
  }
  blocker_culled_ += culled;
  static uint64_t said_at = 0;
  if (device_->frames_presented() >= said_at + 1800) {
    said_at = device_->frames_presented();
    std::string loads;  // (D306: the last frame's draws in each slice)
    for (uint32_t s = 0; s < blocker_slices_; ++s) loads += fmt::format("{}{}", s ? " " : "", blocker_load_[0][s]);
    REXLOG_INFO("[native_x_renderer] blocker map (D304): {} draws kept, {} drawn, {} with no projection to take back "
                "(the terrain's partitions {}); since the last line: {} terrain patches left out, {} small models off the "
                "map, {} without a world-view-projection, {} pipelines not ready; slice {} of {} (D306: draws a slice "
                "this frame {}; {} models known, {} draws left for their slice's frame; D427: {} left out as moving)",
                kept, drawn, no_partition, terrain ? terrain->partition_count : 0, blocker_terrain_, blocker_culled_,
                blocker_no_matrix_, blocker_not_ready_, blocker_slice_, blocker_slices_, loads, blocker_slice_of_.size(),
                blocker_other_slices_, blocker_moving_);
    blocker_terrain_ = blocker_culled_ = blocker_no_matrix_ = blocker_not_ready_ = blocker_other_slices_ = 0;
    blocker_moving_ = 0;
  }
  std::copy(std::begin(blocker_load_[0]), std::end(blocker_load_[0]), std::begin(blocker_load_[1]));
  std::fill(std::begin(blocker_load_[0]), std::end(blocker_load_[0]), 0u);
  blocker_draws_.clear();
  blocker_data_.clear();
  blocker_objects_.clear();
  return drawn;
}

// D252: whether this draw's terrain patch lies wholly under the water: its 16 x 16 grid (step c20.x metres) from its
// corner, the heightmap's cells it covers (with a cell's margin), their highest points all a metre or more under the
// sea. The cells are read from the heightmap in the game's memory (Xenos 2D tiled, 16-bit, the game's byte order) the
// first time a heightmap is seen; false while the sea's height is not known or the heightmap cannot be read.
bool DrawPath::PlanarPatchUnderWater() {
  if (!std::isfinite(sea_level_)) return false;
  const auto& f = terrain_patch_fetch_;
  const uint32_t width = f.size_2d.width + 1, height = f.size_2d.height + 1;
  const uint32_t address = uint32_t(f.base_address) << 12;
  if (width < 256 || height < 256 || width % 16 || height % 16) return false;
  if (address != planar_heights_address_ || planar_cell_top_.size() != size_t(width / 16) * (height / 16)) {
    planar_heights_address_ = address;
    planar_cell_top_.assign(size_t(width / 16) * (height / 16), std::numeric_limits<float>::infinity());
    auto* kernel = rex::system::kernel_state();
    const uint8_t* base = kernel && kernel->memory() ? kernel->memory()->TranslatePhysical<const uint8_t*>(address) : nullptr;
    if (!base) return false;
    const auto start = std::chrono::steady_clock::now();
    const bool is_float = f.format == xenos::TextureFormat::k_16_FLOAT;
    const uint32_t pitch = uint32_t(f.pitch) * 32;
    const uint32_t cells_across = width / 16;
    for (uint32_t y = 0; y < height; ++y) {
      for (uint32_t x = 0; x < width; ++x) {
        const size_t at = f.tiled ? size_t(rg::texture_util::GetTiledOffset2D(int32_t(x), int32_t(y), pitch, 1))
                                  : (size_t(y) * pitch + x) * 2;
        uint16_t raw;
        std::memcpy(&raw, base + at, 2);
        raw = xenos::GPUSwap(raw, xenos::Endian(f.endianness));
        float v;
        if (is_float) {
          // (Half to float.)
          const uint32_t sign = uint32_t(raw >> 15), e = (raw >> 10) & 0x1F, m = raw & 0x3FF;
          v = e == 0 ? std::ldexp(float(m), -24) : std::ldexp(float(m | 0x400), int(e) - 25);
          if (sign) v = -v;
        } else {
          v = float(raw) / 65535.0f;
        }
        const float h = v * terrain_patch_height_[0] + terrain_patch_height_[1];
        float& top = planar_cell_top_[size_t(y / 16) * cells_across + x / 16];
        top = std::isinf(top) ? h : std::max(top, h);
      }
    }
    planar_heights_size_ = width;
    REXLOG_INFO("[native_x_renderer] planar reflection (D252): the heightmap at {:08X} ({}x{}, {}) read in {:.1f} ms "
                "for the underwater test",
                address, width, height, f.tiled ? "tiled" : "linear",
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
  }
  // The patch's texels: its corner's (u, v times the size) across 16 grid steps (a texel a metre at step 1).
  const float step = std::max(terrain_patch_at_[2], 1e-3f);
  const float u0 = terrain_patch_at_[3] * float(width), v0 = terrain_patch_at_[4] * float(height), span = 16.0f * step;
  const int cx0 = std::max(0, int(std::floor((u0 - 16.0f) / 16.0f)));
  const int cy0 = std::max(0, int(std::floor((v0 - 16.0f) / 16.0f)));
  const int cx1 = std::min(int(width / 16) - 1, int(std::floor((u0 + span + 16.0f) / 16.0f)));
  const int cy1 = std::min(int(height / 16) - 1, int(std::floor((v0 + span + 16.0f) / 16.0f)));
  if (cx0 > cx1 || cy0 > cy1) return false;
  for (int cy = cy0; cy <= cy1; ++cy)
    for (int cx = cx0; cx <= cx1; ++cx)
      if (!(planar_cell_top_[size_t(cy) * (width / 16) + cx] < sea_level_ - 1.0f)) return false;
  return true;
}

ITexture* DrawPath::sea_after() const {
  return sea_after_ && sea_after_frame_ == device_->frames_presented() ? sea_after_.RawPtr() : nullptr;
}

void DrawPath::TakeSeaAfter() {
  sea_after_due_ = false;
  RefCntAutoPtr<ITexture> source = std::move(sea_after_source_);
  if (!source) return;
  const TextureDesc& d = source->GetDesc();
  if (d.SampleCount > 1) return;  // (as the sea's mask: not with MSAA)
  if (!sea_after_ || sea_after_->GetDesc().Width != d.Width || sea_after_->GetDesc().Height != d.Height ||
      sea_after_->GetDesc().Format != d.Format) {
    sea_after_.Release();
    TextureDesc copy;
    copy.Name = "NativeXRenderer the picture after the sea";
    copy.Type = RESOURCE_DIM_TEX_2D;
    copy.Width = d.Width, copy.Height = d.Height;
    copy.Format = d.Format;
    copy.BindFlags = BIND_SHADER_RESOURCE;
    device_->device()->CreateTexture(copy, nullptr, &sea_after_);
    if (!sea_after_) return;
  }
  device_->recorder().Do([source, to = sea_after_](IDeviceContext* context) {
    context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
    CopyTextureAttribs copy(source, RESOURCE_STATE_TRANSITION_MODE_TRANSITION, to, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    context->CopyTexture(copy);
  });
  TargetsChanged();
  sea_after_frame_ = device_->frames_presented();
}

uint32_t DrawPath::DrawGlassMask(ITextureView* mask, bool sea, ITextureView* depth) {
  std::vector<GlassDraw>& draws = sea ? sea_draws_ : glass_draws_;
  std::vector<uint8_t>& kept = sea ? sea_data_ : glass_data_;
  uint32_t drawn = 0;
  if (mask && !draws.empty()) {
    Recorder& recorder = device_->recorder();
    if (sea && !depth) {
      draws.clear();
      kept.clear();
      return 0;
    }
    recorder.Do([mask, depth = sea ? depth : nullptr](IDeviceContext* context) mutable {
      context->SetRenderTargets(1, &mask, depth, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    });
    TargetsChanged();
    uploaded_frame_ = UINT64_MAX;
    memory_->PrepareForRead();
    for (const GlassDraw& draw : draws) {
      const uint8_t* data = kept.data() + draw.data;
      Pipeline& pipeline = *draw.pipeline;
      {
        MappedBuffer map(recorder, pipeline.float_constants[0]);
        std::memcpy(map.data(), data, draw.constants_size);
      }
      {
        MappedBuffer map(recorder, pipeline.previous_float_constants);
        std::memcpy(map.data(), data, draw.constants_size);
      }
      data += draw.constants_size;
      auto upload = [&](IBuffer* buffer, size_t size) {
        MappedBuffer map(recorder, buffer);
        std::memcpy(map.data(), data, size);
        data += size;
      };
      upload(system_constants_buffer_, sizeof(system_constants_));
      upload(bool_loop_constants_buffer_, kBoolLoopConstantsSize);
      upload(fetch_constants_buffer_, kFetchConstantsSize);
      GlassDraw at = draw;
      static const bool loose = [] {
        const char* v = std::getenv("NXR_GLASS_DEBUG");
        return v && *v == '4';
      }();
      if (loose && !sea) {
        at.viewport.MinDepth = 0.0f, at.viewport.MaxDepth = 1.0f;
        at.scissor = Rect{0, 0, 16384, 16384};
      }
      recorder.Do([pso = pipeline.pso.RawPtr(), srb = pipeline.srb.RawPtr(), draw = at](IDeviceContext* context) {
        context->SetPipelineState(pso);
        context->CommitShaderResources(srb, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
        context->SetViewports(1, &draw.viewport, 0, 0);
        context->SetScissorRects(1, &draw.scissor, 0, 0);
        if (draw.index_buffer) {
          context->SetIndexBuffer(draw.index_buffer, draw.index_offset, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
          DrawIndexedAttribs attribs{draw.vertex_count, draw.index_type, DRAW_FLAG_NONE};
          context->DrawIndexed(attribs);
        } else {
          DrawAttribs attribs{draw.vertex_count, DRAW_FLAG_NONE};
          context->Draw(attribs);
        }
      });
      ++drawn;
    }
  }
  {
    static uint64_t said_at = 0;
    static const uint64_t every = std::getenv("NXR_GLASS_DEBUG") ? 240 : 1800;
    if (drawn && !sea && device_->frames_presented() >= said_at + every) {
      said_at = device_->frames_presented();
      REXLOG_INFO("[native_x_renderer] glass reflection: {} panes' draws in the mask this frame", drawn);
      if (std::getenv("NXR_GLASS_DEBUG") && !last_glass_.empty()) {  // (D191: where its first draw lands)
        const GlassDraw& g = last_glass_.front();
        REXLOG_INFO("[native_x_renderer] glass reflection: first draw's viewport {:.0f} {:.0f} {:.0f}x{:.0f} depth {:.3f}..{:.3f}, "
                    "scissor {} {} {} {}, {} vertices, indices {} at {}",
                    g.viewport.TopLeftX, g.viewport.TopLeftY, g.viewport.Width, g.viewport.Height, g.viewport.MinDepth,
                    g.viewport.MaxDepth, g.scissor.left, g.scissor.top, g.scissor.right, g.scissor.bottom, g.vertex_count,
                    g.index_buffer == memory_->buffer() ? "guest" : g.index_buffer ? "host" : "none", g.index_offset);
        if (!last_glass_data_.empty()) {
          const float* c = reinterpret_cast<const float*>(last_glass_data_.data());
          const size_t n = std::min<size_t>(g.constants_size / 4, 16);
          std::string row;
          for (size_t i = 0; i < n; ++i) row += fmt::format(" {:.3f}", c[i]);
          REXLOG_INFO("[native_x_renderer] glass reflection: {} bytes of vertex constants, the first:{}", g.constants_size, row);
        }
      }
    }
  }
  if (!sea && !draws.empty()) {
    last_glass_.assign(draws.begin(), draws.begin() + 1);
    last_glass_data_.assign(kept.begin() + draws[0].data, kept.begin() + draws[0].data + draws[0].constants_size);
  }
  draws.clear();
  kept.clear();
  return drawn;
}

bool DrawPath::EnsureMotionPixelShader() {
  if (motion_pixel_shader_) return true;
  if (motion_pixel_shader_failed_) return false;
  motion_pixel_shader_ = CreateMotionPixelShader(device_->device());
  if (!motion_pixel_shader_) {
    motion_pixel_shader_failed_ = true;
    REXLOG_ERROR("[native_x_renderer] object motion: the motion pixel shader could not be created");
    return false;
  }
  return true;
}

void DrawPath::QueueMotion(MotionJob job, uint32_t system_size, const uint8_t* system, const uint8_t* bool_loop,
                           const uint8_t* fetch) {
  if (!motion_thread_.joinable()) {
    motion_stop_ = false;
    motion_thread_ = std::thread([this] { MotionWorker(); });
  }
  if (!motion_filling_) {
    std::lock_guard<std::mutex> lock(motion_mutex_);
    if (!motion_free_.empty()) {
      motion_filling_ = std::move(motion_free_.back());
      motion_free_.pop_back();
    } else {
      motion_filling_ = std::make_unique<MotionBatch>();
    }
  }
  MotionBatch& batch = *motion_filling_;
  job.at = batch.data.size();
  ++stats_.motion_queued;
  if (job.crowded) {  // D1004: nothing of it copied
    ++stats_.motion_queued_crowded;
    batch.jobs.push_back(job);
    motion_queued_ = true;
    if (batch.jobs.size() >= 32) {
      std::lock_guard<std::mutex> lock(motion_mutex_);
      motion_queue_.push_back(std::move(motion_filling_));
      motion_wake_.notify_one();
    }
    return;
  }
  const size_t constants = 16 * size_t(job.count);
  // D839: the system, bool and loop, and fetch constants only for a draw that can get a motion draw (DrainMotion's
  // KeepMotionDraw reads them; ProcessMotion keeps only a draw whose vertex shader samples no textures, with object
  // motion on). Matching and the camera vote read the vertex constants and registers alone. 2590 draws a frame on
  // Guadalcanal copied about 1.5 KB more each for nothing.
  const bool extra = object_motion_on_ && job.no_textures;
  batch.data.resize(job.at + constants + job.count +
                    (extra ? system_size + kBoolLoopConstantsSize + kFetchConstantsSize : 0));
  stats_.motion_queue_bytes += batch.data.size() - job.at;
  uint8_t* out = batch.data.data() + job.at;
  std::memcpy(out, vertex_constants_.data(), constants), out += constants;
  std::memcpy(out, vertex_registers_.data(), job.count), out += job.count;
  if (extra) {
    std::memcpy(out, system, system_size), out += system_size;
    std::memcpy(out, bool_loop, kBoolLoopConstantsSize), out += kBoolLoopConstantsSize;
    std::memcpy(out, fetch, kFetchConstantsSize);
  }
  batch.jobs.push_back(job);
  motion_queued_ = true;
  // Given in batches of 32 (a lock and a wake a batch, not a draw).
  if (batch.jobs.size() >= 32) {
    std::lock_guard<std::mutex> lock(motion_mutex_);
    motion_queue_.push_back(std::move(motion_filling_));
    motion_wake_.notify_one();
  }
}

void DrawPath::MotionWorker() {
  std::unique_lock<std::mutex> lock(motion_mutex_);
  for (;;) {
    motion_wake_.wait(lock, [this] { return motion_stop_ || !motion_queue_.empty(); });
    if (motion_queue_.empty()) return;  // stopped
    std::unique_ptr<MotionBatch> batch = std::move(motion_queue_.front());
    motion_queue_.erase(motion_queue_.begin());
    motion_busy_ = true;
    lock.unlock();
    for (uint32_t i = 0; i < uint32_t(batch->jobs.size()); ++i) ProcessMotion(*batch, i);
    lock.lock();
    motion_done_.push_back(std::move(batch));
    motion_busy_ = false;
    if (motion_queue_.empty()) motion_idle_.notify_all();
  }
}

void DrawPath::DrainMotion() {
  if (!motion_queued_) return;
  motion_queued_ = false;
  std::vector<std::unique_ptr<MotionBatch>> done;
  const auto wait_start = std::chrono::steady_clock::now();
  {
    std::unique_lock<std::mutex> lock(motion_mutex_);
    if (motion_filling_ && !motion_filling_->jobs.empty()) {
      motion_queue_.push_back(std::move(motion_filling_));
      motion_wake_.notify_one();
    }
    motion_idle_.wait(lock, [this] { return motion_queue_.empty() && !motion_busy_; });
    done.swap(motion_done_);
  }
  const auto keep_start = std::chrono::steady_clock::now();
  stats_.motion_wait_ns += uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(keep_start - wait_start).count());
  // The worker is idle: what it found, read here; the moved draws' motion draws made on this thread, in order.
  stats_.motion_camera += motion_counts_.camera;
  stats_.motion_no_matrix += motion_counts_.no_matrix;
  stats_.motion_other_registers += motion_counts_.other_registers;
  stats_.motion_not_camera += motion_counts_.not_camera;
  stats_.motion_small_change += motion_counts_.small_change;
  motion_counts_ = {};
  for (const MotionKept& kept : motion_kept_) {
    const MotionJob& job = kept.batch->jobs[kept.job];
    const uint8_t* data = kept.batch->data.data() + job.at;
    KeepMotionDraw(*job.vertex_shader, job.vertex_modification, job.state, kept.previous, job.viewport, job.scissor,
                   job.index_buffer, job.index_offset, job.index_type, job.vertex_count,
                   kept.has_reprojection ? &kept.reprojection : nullptr, data, job.count,
                   data + 16 * size_t(job.count) + job.count);
  }
  motion_kept_.clear();
  stats_.motion_keep_ns += uint64_t(
      std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - keep_start).count());
  std::lock_guard<std::mutex> lock(motion_mutex_);
  for (auto& batch : done) {
    batch->jobs.clear();
    batch->data.clear();
    motion_free_.push_back(std::move(batch));
  }
}

void DrawPath::ProcessMotion(const MotionBatch& batch, uint32_t index) {
  const MotionJob& job = batch.jobs[index];
  if (job.crowded) {  // D1004: as Match's own D812 branch (no match, no vote, no motion draw)
    object_motion_.MatchCrowded(job.key);
    return;
  }
  const uint8_t* constants = batch.data.data() + job.at;
  const uint8_t* registers = constants + 16 * size_t(job.count);
  const uint32_t count = job.count;
  const uint8_t* matched = nullptr;
  const uint64_t crowded_before = object_motion_.CrowdedSoFar();
  const uint8_t* previous = object_motion_.Match(job.key, constants, registers, count, &matched);
  {  // D1004's check (NXR_MOTION_CROWDED_CHECK=1: every draw goes through Match): Crowded's answer against Match's
    static const bool check_crowded = std::getenv("NXR_MOTION_CROWDED_CHECK") && *std::getenv("NXR_MOTION_CROWDED_CHECK") == '1';
    if (check_crowded) {
      ++crowded_checked_;
      if (job.crowded_check != (object_motion_.CrowdedSoFar() != crowded_before)) ++crowded_wrong_;
    }
  }
  uint32_t matrix = 0;
  bool transposed = false;
  const Mat4d* reprojection = nullptr;
  // D310: the camera matrix the shader's own constant table names (FindMatrix for a shader the table does not list).
  // NXR_VOTE_LOG=<from view>,<views> (tests): each draw of those views' votes, what it offered.
  static const std::pair<uint64_t, uint64_t> vote_log = [] {
    unsigned long long from = 0, views = 0;
    const char* e = std::getenv("NXR_VOTE_LOG");
    if (e && std::sscanf(e, "%llu,%llu", &from, &views) == 2) return std::pair<uint64_t, uint64_t>{from, views};
    return std::pair<uint64_t, uint64_t>{0, 0};
  }();
  const bool log_vote = vote_log.second && vote_views_ >= vote_log.first && vote_views_ < vote_log.first + vote_log.second;
  const bool found = camera_vote_on_ && matched &&
                     CameraVote::FindCameraMatrix(job.shader_hash, constants, registers, count, matrix, transposed);
  if (log_vote && !found) {
    REXLOG_INFO("[native_x_renderer] vote {}: draw {:016X} vs {:016X}: {}", vote_views_, job.key, job.shader_hash,
                matched ? "no camera matrix" : "no match last frame");
  }
  if (found) {
    reprojection = camera_vote_.Offer(CameraVote::MatrixAt(constants, matrix, transposed),
                                      CameraVote::MatrixAt(matched, matrix, transposed));
    if (log_vote && reprojection) {
      const Mat4d& r = *reprojection;
      GtaoProjection pc, pp;
      const bool hc = GtaoProjection::FromMatrix(CameraVote::MatrixAt(constants, matrix, transposed), pc);
      const bool hp = GtaoProjection::FromMatrix(CameraVote::MatrixAt(matched, matrix, transposed), pp);
      REXLOG_INFO("[native_x_renderer] vote {}: draw {:016X} vs {:016X} c{}{} z {:.5f}-{:.5f}: r {:.4f} {:.4f} {:.4f} "
                  "{:.4f} | {:.4f} {:.4f} {:.4f} {:.4f} | {:.4f} {:.4f} {:.4f} {:.4f} | {:.4f} {:.4f} {:.4f} {:.4f}; "
                  "this a {:.6f} b {:.6f} px {:.5f} py {:.5f} far {:.1f}{}; last a {:.6f} b {:.6f} px {:.5f} py {:.5f} far {:.1f}{}",
                  vote_views_, job.key, job.shader_hash, matrix, transposed ? "t" : "", job.z_min, job.z_max, r[0],
                  r[1], r[2], r[3], r[4], r[5], r[6], r[7], r[8], r[9], r[10], r[11], r[12], r[13], r[14], r[15], pc.a,
                  pc.b, pc.px, pc.py, pc.far_plane(), hc ? "" : " (none)", pp.a, pp.b, pp.px, pp.py, pp.far_plane(),
                  hp ? "" : " (none)");
    }
    // The world's depth range (the motion blur's): of a draw far enough to be the world's (not the weapon's view).
    GtaoProjection offered;
    if (GtaoProjection::FromMatrix(CameraVote::MatrixAt(constants, matrix, transposed), offered)) {
      if (offered.far_plane() > 20.0f) {
        vote_z_[0] = job.z_min, vote_z_[1] = job.z_max;
        vote_projection_[0] = offered.a, vote_projection_[1] = offered.b;  // D827
        vote_projection_[2] = offered.px, vote_projection_[3] = offered.py;
      } else {
        weapon_vote_z_[0] = job.z_min, weapon_vote_z_[1] = job.z_max;
        weapon_projection_[0] = offered.a, weapon_projection_[1] = offered.b;
        weapon_projection_[2] = offered.px, weapon_projection_[3] = offered.py;
      }
    }
  }
  if (!object_motion_on_ || !previous || !job.no_textures) return;
  // D120: a draw that moved with the camera only (each object's own world-view-projection changes with the camera:
  // GH Metallica's) needs no motion draw: its constants changed only in its matrix (and the view's shared ones, not
  // in bones), and its matrix's reprojection is the camera's. Against the vote's leader now; the others against its
  // winner when drawn.
  // D813: without a perspective matrix of its own (the camera's in the view's shared registers) and changed in one or
  // two registers only, it is not an object that moved (a turning world matrix is 3 or 4 registers, a skeleton
  // dozens) but one whose value follows the camera (a distance, a fade): the camera's motion. 168 motion draws a
  // frame on Guadalcanal on the ROG Ally were such. Not a world matrix that only moved (D816: a vehicle driving
  // straight changes only its translation's one or two registers).
  if (!reprojection && object_motion_.ChangedLikeACameraValue(constants, previous)) {
    ++motion_counts_.small_change;
    ++motion_counts_.camera;
    return;
  }
  if (!reprojection) {
    ++motion_counts_.no_matrix;
  } else if (const int r = object_motion_.FirstChangedOutside(constants, previous, matrix, matrix + 4); r >= 0) {
    reprojection = nullptr;
    ++motion_counts_.other_registers;
    ++motion_register_counts_[size_t(r) & 255];
  }
  Mat4d leader;
  uint32_t votes = 0, offers = 0;
  if (reprojection && camera_vote_.Result(leader, votes, offers) && votes >= kLeaderVotes && votes * 2 >= offers &&
      CameraVote::WithinPx(*reprojection, leader, job.jitter_size[0], job.jitter_size[1], kCameraMotionPx)) {
    ++motion_counts_.camera;
    return;
  }
  if (reprojection) ++motion_counts_.not_camera;
  motion_kept_.push_back({&batch, index, previous, reprojection != nullptr, reprojection ? *reprojection : Mat4d{}});
}

void DrawPath::KeepMotionDraw(rg::SpirvShader& vertex_shader, uint64_t vertex_modification, const PipelineState& state,
                              const uint8_t* previous_constants, const Viewport& viewport, const Rect& scissor,
                              IBuffer* index_buffer, uint64_t index_offset, VALUE_TYPE index_type,
                              uint32_t vertex_count, const Mat4d* reprojection, const uint8_t* constants,
                              uint32_t register_count, const uint8_t* extra) {
  if (!EnsureMotionPixelShader()) return;
  // Made on a worker thread once the draw's own vertex shader is ready; until then, and for a shader it
  // cannot be made for, the draw keeps the camera's motion.
  bool pending = false;
  IShader* motion_vertex_shader = shaders_->GetMotionShader(vertex_shader, vertex_modification, pending);
  if (!motion_vertex_shader) return;
  // The draw's state, into the motion vectors: depth tested equal to what the draw wrote, not written; no
  // stencil, no blending.
  PipelineState motion = state;
  motion.vertex_shader = motion_vertex_shader;
  motion.pixel_shader = motion_pixel_shader_.RawPtr();
  std::fill(std::begin(motion.rtv_formats), std::end(motion.rtv_formats), uint16_t(0));
  motion.rtv_formats[0] = uint16_t(kMotionVectorFormat);
  motion.render_target_count = 1;
  motion.depth_write = 0;
  motion.depth_func = uint8_t(COMPARISON_FUNC_EQUAL);
  motion.stencil_enable = 0;
  motion.stencil_read_mask = motion.stencil_write_mask = 0;
  std::memset(motion.stencil_front, 0, sizeof(motion.stencil_front));
  std::memset(motion.stencil_back, 0, sizeof(motion.stencil_back));
  std::memset(motion.targets, 0, sizeof(motion.targets));
  motion.targets[0].write_mask = uint8_t(COLOR_MASK_RED | COLOR_MASK_GREEN);
  bool created = false;
  Pipeline* pipeline = pipelines_->Get(motion, vertex_shader, nullptr, &created, true);
  if (created) {
    // Stored with the others (D137, before only in DiligentCore's pipeline cache): the motion state itself, marked by
    // its pixel shader hash.
    if (storage_ && pipeline) {  // once it compiled (D402)
      store_when_compiled_.push_back(
          {pipeline, {vertex_shader.GetUcodeDataHash(), vertex_modification, PipelineStorage::kMotionPixelHash, 0,
                      motion}});
    }
    ++pipelines_unsaved_;
    frames_since_created_ = 0;
  }
  if (!pipeline || !pipelines_->Ready(*pipeline)) return;
  const uint32_t constants_size = 16 * register_count;
  MotionDraw draw{pipeline, motion_data_.size(), constants_size, viewport, scissor,
                  previous_constants, index_buffer, index_offset, index_type, vertex_count,
                  reprojection != nullptr, reprojection ? *reprojection : Mat4d{}};
  // (D819: as the draw had them, copied when it was queued: its float constants, then the system, bool/loop and fetch
  // constants.)
  motion_data_.insert(motion_data_.end(), constants, constants + constants_size);
  motion_data_.insert(motion_data_.end(), extra, extra + sizeof(system_constants_) + kBoolLoopConstantsSize + kFetchConstantsSize);
  motion_draws_.push_back(draw);
}

uint32_t DrawPath::DrawObjectMotion(ITextureView* motion, ITextureView* depth) {
  DrainMotion();  // D819
  const auto started = std::chrono::steady_clock::now();
  uint32_t drawn = 0;
  if (motion && depth && !motion_draws_.empty()) {
    Recorder& recorder = device_->recorder();
    recorder.Do([motion, depth](IDeviceContext* context) mutable {
      context->SetRenderTargets(1, &motion, depth, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    });
    TargetsChanged();
    uploaded_frame_ = UINT64_MAX;  // its own bool/loop and fetch constants go into the draws' buffers (D81)
    memory_->PrepareForRead();
    // D821: the buffers every motion draw shares (system, bool/loop, fetch and the motion constants) are mapped again
    // only when a draw's differ from the last motion draw's (each map is a dynamic allocation and a recorded command:
    // 1.2 ms a frame for about 240 motion draws on the ROG Ally). The first motion draw maps them all: the scene's
    // draws used the same buffers.
    std::vector<uint8_t>& last = motion_shared_last_;
    const size_t shared_size = sizeof(system_constants_) + kBoolLoopConstantsSize + kFetchConstantsSize + 16;
    last.assign(shared_size, 0);
    bool first = true;
    for (const MotionDraw& draw : motion_draws_) {
      // D120: it moved with the camera only, the vote's winner.
      if (draw.has_reprojection && camera_winner_valid_ &&
          CameraVote::WithinPx(draw.reprojection, camera_winner_, jitter_size_[0], jitter_size_[1], kCameraMotionPx)) {
        ++stats_.motion_camera;
        continue;
      }
      const uint8_t* data = motion_data_.data() + draw.data;
      Pipeline& pipeline = *draw.pipeline;
      auto upload = [&](IBuffer* buffer, size_t size) {
        MappedBuffer map(recorder, buffer);
        std::memcpy(map.data(), data, size);
        data += size;
      };
      upload(pipeline.float_constants[0], draw.constants_size);
      {
        MappedBuffer map(recorder, pipeline.previous_float_constants);
        std::memcpy(map.data(), draw.previous_constants, draw.constants_size);
      }
      size_t at = 0;
      auto shared = [&](IBuffer* buffer, const void* bytes, size_t size) {
        if (first || std::memcmp(last.data() + at, bytes, size) != 0) {
          MappedBuffer map(recorder, buffer);
          std::memcpy(map.data(), bytes, size);
          std::memcpy(last.data() + at, bytes, size);
        }
        at += size;
      };
      shared(system_constants_buffer_, data, sizeof(system_constants_)), data += sizeof(system_constants_);
      shared(bool_loop_constants_buffer_, data, kBoolLoopConstantsSize), data += kBoolLoopConstantsSize;
      shared(fetch_constants_buffer_, data, kFetchConstantsSize), data += kFetchConstantsSize;
      const float ndc_to_pixels[4] = {0.5f * draw.viewport.Width, -0.5f * draw.viewport.Height, 0.0f, 0.0f};
      shared(motion_constants_buffer_, ndc_to_pixels, sizeof(ndc_to_pixels));
      first = false;
      recorder.Do([pso = pipeline.pso.RawPtr(), srb = pipeline.srb.RawPtr(), draw](IDeviceContext* context) {
        context->SetPipelineState(pso);
        context->CommitShaderResources(srb, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
        context->SetViewports(1, &draw.viewport, 0, 0);
        context->SetScissorRects(1, &draw.scissor, 0, 0);
        if (draw.index_buffer) {
          context->SetIndexBuffer(draw.index_buffer, draw.index_offset, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
          DrawIndexedAttribs attribs{draw.vertex_count, draw.index_type, DRAW_FLAG_NONE};
          context->DrawIndexed(attribs);
        } else {
          DrawAttribs attribs{draw.vertex_count, DRAW_FLAG_NONE};
          context->Draw(attribs);
        }
      });
      ++drawn;
    }
  }
  stats_.motion_drawn += drawn;
  stats_.motion_draw_ns +=
      uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - started).count());
  motion_draws_.clear();
  motion_data_.clear();
  return drawn;
}

void DrawPath::KeepSkinDraw(rg::SpirvShader& vertex_shader, uint64_t vertex_modification, const PipelineState& state,
                            const Viewport& viewport, const Rect& scissor, IBuffer* index_buffer, uint64_t index_offset,
                            VALUE_TYPE index_type, uint32_t vertex_count) {
  if (skin_over_failed_ || skin_draws_.size() >= 64) return;
  if (!skin_over_shader_) {
    skin_over_shader_ = CreateWeaponSkinOverShader(device_->device());
    SamplerDesc linear;
    linear.MinFilter = linear.MagFilter = linear.MipFilter = FILTER_TYPE_LINEAR;
    linear.AddressU = linear.AddressV = linear.AddressW = TEXTURE_ADDRESS_WRAP;
    device_->device()->CreateSampler(linear, &skin_sampler_);
    if (!skin_over_shader_ || !skin_sampler_) {
      skin_over_failed_ = true;
      REXLOG_ERROR("[native_x_renderer] weapon skin: the mesh pass's pixel shader could not be created; no light of its own");
      return;
    }
  }
  ITextureView* plain = WeaponSkinPlainView(skin_tex_now_);
  if (!plain) return;
  // The gun's place from its own bones (the vertex shader 574AF3705A349158: a bone's rows are c[17 + 3 * bone] and the
  // two after, in the world's space; c12 to c15 its view-projection).
  {
    const float* c = reinterpret_cast<const float*>(&(*registers_)[rg::XE_GPU_REG_SHADER_CONSTANT_000_X]);
    const float step = c[255 * 4];
    const int first = 17 + int(std::lround(step * float(WeaponSkinBodyBone())));
    const int magazine = 17 + int(std::lround(step * float(WeaponSkinMagazineBone())));
    double view_move[16];
    const bool moved = WeaponLayerMoveNow(view_move);
    if (step > 0.5f && step < 8.5f && first + 2 < 255 && magazine + 2 < 255)
      WeaponSkinGunFrame(c + first * 4, c + magazine * 4, c + 12 * 4, weapon_px_, weapon_py_, moved ? view_move : nullptr);
  }
  // The draw's own vertex shader (the motion pass's copy of it: it gives the same positions and the game's own
  // interpolators), the skin's pixel shader; depth tested equal to what the draw wrote, not written; no stencil, no
  // blending; one target.
  bool pending = false;
  IShader* own_vertex_shader = shaders_->GetMotionShader(vertex_shader, vertex_modification, pending);
  if (!own_vertex_shader) return;
  PipelineState over = state;
  over.vertex_shader = own_vertex_shader;
  over.pixel_shader = skin_over_shader_.RawPtr();
  std::fill(std::begin(over.rtv_formats), std::end(over.rtv_formats), uint16_t(0));
  over.rtv_formats[0] = uint16_t(TEX_FORMAT_RGBA16_FLOAT);
  over.render_target_count = 1;
  over.depth_write = 0;
  over.depth_func = uint8_t(COMPARISON_FUNC_EQUAL);
  over.stencil_enable = 0;
  over.stencil_read_mask = over.stencil_write_mask = 0;
  std::memset(over.stencil_front, 0, sizeof(over.stencil_front));
  std::memset(over.stencil_back, 0, sizeof(over.stencil_back));
  std::memset(over.targets, 0, sizeof(over.targets));
  over.targets[0].write_mask = uint8_t(COLOR_MASK_ALL);
  Pipeline* pipeline = pipelines_->Get(over, vertex_shader, nullptr, nullptr, true);
  if (!pipeline || !pipelines_->Ready(*pipeline)) return;
  const TextureDesc& size = plain->GetTexture()->GetDesc();
  SkinDraw draw{pipeline, skin_data_.size(), uint32_t(vertex_constants_.size()), viewport, scissor, index_buffer, index_offset,
                index_type, vertex_count, RefCntAutoPtr<ITextureView>(plain), float(size.Width), float(size.Height)};
  const rg::RegisterFile& regs = *registers_;
  const auto* system = reinterpret_cast<const uint8_t*>(&system_constants_);
  const auto* bool_loop = reinterpret_cast<const uint8_t*>(&regs[rg::XE_GPU_REG_SHADER_CONSTANT_BOOL_000_031]);
  const auto* fetch = reinterpret_cast<const uint8_t*>(&regs[rg::XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0]);
  skin_data_.insert(skin_data_.end(), vertex_constants_.begin(), vertex_constants_.end());
  skin_data_.insert(skin_data_.end(), system, system + sizeof(system_constants_));
  skin_data_.insert(skin_data_.end(), bool_loop, bool_loop + kBoolLoopConstantsSize);
  skin_data_.insert(skin_data_.end(), fetch, fetch + kFetchConstantsSize);
  skin_draws_.push_back(std::move(draw));
  static bool said = false;
  if (!said) {
    said = true;
    REXLOG_INFO("[native_x_renderer] weapon skin: the gun's draws are drawn again with the storm's light (VS {:016X})",
                vertex_shader.GetUcodeDataHash());
  }
}

uint32_t DrawPath::DrawSkinOver(ITextureView* target, ITextureView* depth) {
  uint32_t drawn = 0;
  if (target) {
    Recorder& recorder = device_->recorder();
    // (A multisampled depth cannot be bound with the target: none kept then, the target only cleared.)
    const bool tested = depth && depth->GetTexture()->GetDesc().SampleCount <= 1 &&
                        depth->GetTexture()->GetDesc().Width == target->GetTexture()->GetDesc().Width &&
                        depth->GetTexture()->GetDesc().Height == target->GetTexture()->GetDesc().Height;
    recorder.Do([target, depth, tested](IDeviceContext* context) mutable {
      context->SetRenderTargets(1, &target, tested ? depth : nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
      const float none[4] = {0.0f, 0.0f, 0.0f, 0.0f};
      context->ClearRenderTarget(target, none, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    });
    TargetsChanged();
    if (tested && !skin_draws_.empty()) {
      uploaded_frame_ = UINT64_MAX;  // its own bool/loop and fetch constants go into the draws' buffers (D81)
      memory_->PrepareForRead();
      for (const SkinDraw& draw : skin_draws_) {
        const uint8_t* data = skin_data_.data() + draw.data;
        Pipeline& pipeline = *draw.pipeline;
        auto upload = [&](IBuffer* buffer, size_t size) {
          MappedBuffer map(recorder, buffer);
          std::memcpy(map.data(), data, size);
          data += size;
        };
        {
          MappedBuffer map(recorder, pipeline.previous_float_constants);  // (the motion copy's: not used by the skin)
          std::memcpy(map.data(), data, draw.constants_size);
        }
        upload(pipeline.float_constants[0], draw.constants_size);
        upload(system_constants_buffer_, sizeof(system_constants_));
        upload(bool_loop_constants_buffer_, kBoolLoopConstantsSize);
        upload(fetch_constants_buffer_, kFetchConstantsSize);
        {
          float k[16] = {};
          WeaponSkinOverConstants(k + 4, draw.width, draw.height);
          MappedBuffer map(recorder, motion_constants_buffer_);
          std::memcpy(map.data(), k, sizeof(k));
        }
        recorder.Do([pso = pipeline.pso.RawPtr(), srb = pipeline.srb.RawPtr(), viewport = draw.viewport, scissor = draw.scissor,
                     index_buffer = draw.index_buffer, index_offset = draw.index_offset, index_type = draw.index_type,
                     vertex_count = draw.vertex_count, texture = draw.texture.RawPtr(),
                     sampler = skin_sampler_.RawPtr()](IDeviceContext* context) {
          // skinTex is a combined image and sampler (kOverPS): no "skinTex_sampler" variable, and the pipeline (the
          // game's draws' cache) has no immutable sampler, so its sampler is the view's own. Without one the
          // descriptor's sampler was null, and NVIDIA's Vulkan driver read through it as the resources were committed
          // (TekRantGaming, 26 Nov 2026: "When it's equipped, my game crashes immediately when loading in with that
          // class"; his dump and run skin_crash1: nvoglv64.dll, a read of 0xf0, from here; other drivers let it pass).
          // NXR_TEST_SKIN_NO_SAMPLER=1 (test): leave the view without one, to see DiligentCore patch 0012's fallback
          // sampler take its place (a warning in the log, no crash).
          static const bool no_sampler = [] { const char* v = std::getenv("NXR_TEST_SKIN_NO_SAMPLER"); return v && *v == '1'; }();
          if (!no_sampler && texture->GetSampler() != sampler) texture->SetSampler(sampler);
          if (auto* v = srb->GetVariableByName(SHADER_TYPE_PIXEL, "skinTex")) v->Set(texture);
          if (auto* v = srb->GetVariableByName(SHADER_TYPE_PIXEL, "skinTex_sampler")) v->Set(sampler);
          context->SetPipelineState(pso);
          context->CommitShaderResources(srb, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
          context->SetViewports(1, &viewport, 0, 0);
          context->SetScissorRects(1, &scissor, 0, 0);
          if (index_buffer) {
            context->SetIndexBuffer(index_buffer, index_offset, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
            DrawIndexedAttribs attribs{vertex_count, index_type, DRAW_FLAG_NONE};
            context->DrawIndexed(attribs);
          } else {
            DrawAttribs attribs{vertex_count, DRAW_FLAG_NONE};
            context->Draw(attribs);
          }
        });
        ++drawn;
      }
    }
    recorder.Do([](IDeviceContext* context) { context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE); });
  }
  // (Kept until the textures' references are let go on the recorder's side: the draws above hold raw pointers.)
  recorder_skin_done_.swap(skin_draws_);
  skin_draws_.clear();
  skin_data_.clear();
  return drawn;
}

// D416: the Christmas look's textures this draw's pixel shader samples. For a palm's trunk or crown, the interpolator
// its place on the texture comes in: the fetch's coordinate register, when it is one the shader starts with (Xenos
// pixel shaders begin with r0 to rN holding interpolators 0 to N), and which of its components are u and v.
void DrawPath::XmasNote(uint32_t fetch_constant, const rg::SpirvShader& pixel_shader) {
  const uint8_t kind = guest_textures_->ChristmasKind(fetch_constant);
  if (kind == kXmasBomberUS || kind == kXmasBomberJP) {  // D418: the air raid's planes, for the event's sounds
    ChristmasNoteBomber();
    xmas_bomber_now_ = kind;
    return;
  }
  if (kind == kXmasBomb) {  // D423: a bomb of the raid's, a present
    xmas_bomb_now_ = true;
    return;
  }
  if (ChristmasHatKind(kind)) {  // D421: a soldier's head or kit, for its hat (D427: while the hats are on)
    if (ChristmasHeadsWanted()) xmas_head_now_ = kind;
    return;
  }
  // D421 (run xl60): the Japanese helmet is drawn with the uniform's texture (its round piece, the star on it), not a
  // kit's: that draw a kit too, so the elf's hat sits on the helmet, not inside it.
  if (kind == kXmasUniformJP && !xmas_head_now_ && ChristmasHeadsWanted()) xmas_head_now_ = kXmasKitJP;
  if (kind != kXmasPalmBark && kind != kXmasPalmTop) return;
  for (const auto& b : pixel_shader.GetTextureBindings()) {
    if (b.fetch_constant != fetch_constant || b.fetch_instr.operand_count < 1) continue;
    const auto& coord = b.fetch_instr.operands[0];
    if (coord.storage_source != rg::InstructionStorageSource::kRegister || coord.storage_index >= 16 ||
        coord.storage_addressing_mode != rg::InstructionStorageAddressingMode::kAbsolute)
      continue;
    const uint32_t u = uint32_t(coord.GetComponent(0)), v = uint32_t(coord.GetComponent(1));
    if (u > 3 || v > 3) continue;
    xmas_kind_now_ = kind;
    xmas_location_ = uint8_t(coord.storage_index), xmas_u_ = uint8_t(u), xmas_v_ = uint8_t(v);
    return;
  }
}

void DrawPath::KeepXmasDraw(rg::SpirvShader& vertex_shader, uint64_t vertex_modification, const PipelineState& state,
                            const Viewport& viewport, const Rect& scissor, IBuffer* index_buffer, uint64_t index_offset,
                            VALUE_TYPE index_type, uint32_t vertex_count) {
  // D539: a trunk's place, for its bulbs' light (XmasPalmPlaces): its world matrix's origin and up axis, if the matrix
  // table names the draw's worldMatrix. The same palm drawn again (another depth partition): once.
  if (xmas_kind_now_ == kXmasPalmBark && xmas_palm_places_.size() < 6 * 256) {
    uint8_t camera = 255, kind = 0, world = 255, bones = 255;
    const bool listed = CameraVote::ListedMatrices(draw_vertex_shader_, camera, kind, world, bones);
    const float* c = reinterpret_cast<const float*>(&(*registers_)[rg::XE_GPU_REG_SHADER_CONSTANT_000_X]);
    if (listed && world <= 252) {
      const float p[6] = {c[world * 4 + 3], c[(world + 1) * 4 + 3], c[(world + 2) * 4 + 3],
                          c[world * 4 + 1], c[(world + 1) * 4 + 1], c[(world + 2) * 4 + 1]};
      bool again = false;
      for (size_t i = 0; i + 5 < xmas_palm_places_.size() && !again; i += 6)
        again = std::abs(xmas_palm_places_[i] - p[0]) < 0.3f && std::abs(xmas_palm_places_[i + 2] - p[2]) < 0.3f;
      if (!again) xmas_palm_places_.insert(xmas_palm_places_.end(), p, p + 6);
    }
    static std::atomic<int> said{0};
    if (said.fetch_add(1) < 6)
      REXLOG_INFO("[native_x_renderer] Christmas palms (D539): a trunk's draw, VS {:016X} listed {} camera c{} kind {} "
                  "world c{} bones c{}, {} indices; its world's origin {:.2f} {:.2f} {:.2f} up {:.3f} {:.3f} {:.3f}",
                  draw_vertex_shader_, listed, camera, kind, world, bones, vertex_count,
                  listed && world <= 252 ? c[world * 4 + 3] : 0.0f, listed && world <= 252 ? c[(world + 1) * 4 + 3] : 0.0f,
                  listed && world <= 252 ? c[(world + 2) * 4 + 3] : 0.0f, listed && world <= 252 ? c[world * 4 + 1] : 0.0f,
                  listed && world <= 252 ? c[(world + 1) * 4 + 1] : 0.0f, listed && world <= 252 ? c[(world + 2) * 4 + 1] : 0.0f);
  }
  // NXR_XMAS_PALM_REDRAW=0 (tests, hotfix 0.4.8.11): the palms' bulbs not drawn again on their trunks (their lights
  // in the night pass stay), to time what keeping and drawing them costs.
  static const bool redraw = [] {
    const char* v = std::getenv("NXR_XMAS_PALM_REDRAW");
    return !(v && *v == '0');
  }();
  if (!redraw || xmas_draws_.size() >= 512 || (xmas_palm_failed_ >> xmas_location_) & 1) return;
  const auto kept_start = std::chrono::steady_clock::now();
  struct KeptTime {
    std::chrono::steady_clock::time_point start;
    double& into;
    ~KeptTime() { into += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count(); }
  } kept_time{kept_start, xmas_keep_ms_};
  RefCntAutoPtr<IShader>& ps = xmas_palm_ps_[xmas_location_];
  if (!ps) {
    ps = CreateChristmasPalmShader(device_->device(), xmas_location_);
    if (!ps) {
      xmas_palm_failed_ |= 1u << xmas_location_;
      REXLOG_ERROR("[native_x_renderer] Christmas look: the palms' lights shader (interpolator {}) could not be created",
                   xmas_location_);
      return;
    }
  }
  // The draw's own vertex shader (the motion pass's copy: the same positions and the game's own interpolators), the
  // lights' pixel shader; depth tested equal to what the draw wrote, not written; no stencil; added to the colour.
  bool pending = false;
  IShader* own_vertex_shader = shaders_->GetMotionShader(vertex_shader, vertex_modification, pending);
  if (!own_vertex_shader) return;
  PipelineState over = state;
  over.vertex_shader = own_vertex_shader;
  over.pixel_shader = ps.RawPtr();
  const uint16_t format = state.rtv_formats[0];
  std::fill(std::begin(over.rtv_formats), std::end(over.rtv_formats), uint16_t(0));
  over.rtv_formats[0] = format;
  over.render_target_count = 1;
  over.depth_write = 0;
  over.depth_func = uint8_t(COMPARISON_FUNC_EQUAL);
  over.stencil_enable = 0;
  over.stencil_read_mask = over.stencil_write_mask = 0;
  std::memset(over.stencil_front, 0, sizeof(over.stencil_front));
  std::memset(over.stencil_back, 0, sizeof(over.stencil_back));
  std::memset(over.targets, 0, sizeof(over.targets));
  over.targets[0].blend_enable = 1;
  over.targets[0].src = uint8_t(BLEND_FACTOR_ONE), over.targets[0].dst = uint8_t(BLEND_FACTOR_ONE);
  over.targets[0].op = uint8_t(BLEND_OPERATION_ADD);
  over.targets[0].src_alpha = uint8_t(BLEND_FACTOR_ZERO), over.targets[0].dst_alpha = uint8_t(BLEND_FACTOR_ONE);
  over.targets[0].op_alpha = uint8_t(BLEND_OPERATION_ADD);
  over.targets[0].write_mask = uint8_t(COLOR_MASK_RGB);
  bool created = false;
  Pipeline* pipeline = pipelines_->Get(over, vertex_shader, nullptr, &created, true);
  if (created) ++pipelines_unsaved_, frames_since_created_ = 0;
  if (!pipeline || !pipelines_->Ready(*pipeline)) return;
  XmasDraw draw{pipeline, xmas_data_.size(), uint32_t(vertex_constants_.size()), viewport, scissor, index_buffer,
                index_offset, index_type, vertex_count, format, state.samples, {}};
  ChristmasPalmConstants(draw.constants, xmas_kind_now_, xmas_u_, xmas_v_);
  const rg::RegisterFile& regs = *registers_;
  const auto* system = reinterpret_cast<const uint8_t*>(&system_constants_);
  const auto* bool_loop = reinterpret_cast<const uint8_t*>(&regs[rg::XE_GPU_REG_SHADER_CONSTANT_BOOL_000_031]);
  const auto* fetch = reinterpret_cast<const uint8_t*>(&regs[rg::XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0]);
  xmas_data_.insert(xmas_data_.end(), vertex_constants_.begin(), vertex_constants_.end());
  xmas_data_.insert(xmas_data_.end(), system, system + sizeof(system_constants_));
  xmas_data_.insert(xmas_data_.end(), bool_loop, bool_loop + kBoolLoopConstantsSize);
  xmas_data_.insert(xmas_data_.end(), fetch, fetch + kFetchConstantsSize);
  xmas_draws_.push_back(draw);
  static std::atomic<uint32_t> said{0};
  if (!(said.fetch_or(1u << xmas_kind_now_) & (1u << xmas_kind_now_)))
    REXLOG_INFO("[native_x_renderer] Christmas look: the {} draws get their lights (VS {:016X}, place in interpolator "
                "{} components {} {})",
                ChristmasTextureName(xmas_kind_now_), vertex_shader.GetUcodeDataHash(), xmas_location_, xmas_u_, xmas_v_);
}

bool DrawPath::HasXmasPalms() const { return !xmas_draws_.empty(); }

// D432: the keep-out mask's pixel shader: 1 wherever the draw is drawn (its depth tested equal to what it wrote).
static const char* const kKeepOutPs = R"(#version 450
layout(set = 0, binding = 0) uniform XeMotionConstants {
  vec4 ndc_to_pixels;  // (the motion pass's; not used)
  vec4 k[3];
};
layout(location = 0) out vec4 out_color;
void main() { out_color = vec4(1.0, 0.0, 0.0, 1.0) + k[0] * 0.0; }
)";

void DrawPath::KeepAoKeepOutDraw(rg::SpirvShader& vertex_shader, uint64_t vertex_modification,
                                 const PipelineState& state, const Viewport& viewport, const Rect& scissor,
                                 IBuffer* index_buffer, uint64_t index_offset, VALUE_TYPE index_type,
                                 uint32_t vertex_count) {
  if (keep_out_failed_ || keep_out_draws_.size() >= 4096) return;
  if (!keep_out_ps_) {
    std::vector<uint32_t> spirv = CompileGlsl(GlslStage::kPixel, kKeepOutPs, "NativeXRenderer AO keep-out PS");
    if (!spirv.empty()) {
      ShaderCreateInfo info;
      info.Desc.Name = "NativeXRenderer AO keep-out PS";
      info.Desc.ShaderType = SHADER_TYPE_PIXEL;
      info.Desc.UseCombinedTextureSamplers = true;
      info.ByteCode = spirv.data();
      info.ByteCodeSize = spirv.size() * sizeof(uint32_t);
      device_->device()->CreateShader(info, &keep_out_ps_);
    }
    if (!keep_out_ps_) {
      keep_out_failed_ = true;
      REXLOG_ERROR("[native_x_renderer] ambient occlusion: the keep-out shader could not be created (D432 off)");
      return;
    }
  }
  // The draw's own vertex shader (the motion pass's copy), the mask's pixel shader; one sample, depth tested equal to
  // what the draw wrote (the main view's one-sample depth), not written; no stencil; red written.
  bool pending = false;
  IShader* own_vertex_shader = shaders_->GetMotionShader(vertex_shader, vertex_modification, pending);
  if (!own_vertex_shader) return;
  PipelineState over = state;
  over.vertex_shader = own_vertex_shader;
  over.pixel_shader = keep_out_ps_.RawPtr();
  std::fill(std::begin(over.rtv_formats), std::end(over.rtv_formats), uint16_t(0));
  over.rtv_formats[0] = uint16_t(TEX_FORMAT_R8_UNORM);
  over.render_target_count = 1;
  over.samples = 1;
  over.depth_write = 0;
  over.depth_func = uint8_t(COMPARISON_FUNC_EQUAL);
  over.stencil_enable = 0;
  over.stencil_read_mask = over.stencil_write_mask = 0;
  std::memset(over.stencil_front, 0, sizeof(over.stencil_front));
  std::memset(over.stencil_back, 0, sizeof(over.stencil_back));
  std::memset(over.targets, 0, sizeof(over.targets));
  over.targets[0].write_mask = uint8_t(COLOR_MASK_RED);
  bool created = false;
  Pipeline* pipeline = pipelines_->Get(over, vertex_shader, nullptr, &created, true);
  if (created) ++pipelines_unsaved_, frames_since_created_ = 0;
  if (!pipeline || !pipelines_->Ready(*pipeline)) return;
  XmasDraw draw{pipeline, keep_out_data_.size(), uint32_t(vertex_constants_.size()), viewport, scissor, index_buffer,
                index_offset, index_type, vertex_count, uint16_t(TEX_FORMAT_R8_UNORM), 1, {}};
  const rg::RegisterFile& regs = *registers_;
  const auto* system = reinterpret_cast<const uint8_t*>(&system_constants_);
  const auto* bool_loop = reinterpret_cast<const uint8_t*>(&regs[rg::XE_GPU_REG_SHADER_CONSTANT_BOOL_000_031]);
  const auto* fetch = reinterpret_cast<const uint8_t*>(&regs[rg::XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0]);
  keep_out_data_.insert(keep_out_data_.end(), vertex_constants_.begin(), vertex_constants_.end());
  keep_out_data_.insert(keep_out_data_.end(), system, system + sizeof(system_constants_));
  keep_out_data_.insert(keep_out_data_.end(), bool_loop, bool_loop + kBoolLoopConstantsSize);
  keep_out_data_.insert(keep_out_data_.end(), fetch, fetch + kFetchConstantsSize);
  keep_out_draws_.push_back(draw);
  static std::atomic<bool> said{false};
  if (!said.exchange(true))
    REXLOG_INFO("[native_x_renderer] ambient occlusion: draws of VS {:016X} kept out of it (D432; depth write {}, "
                "function {}, {} samples)",
                vertex_shader.GetUcodeDataHash(), state.depth_write, state.depth_func, state.samples);
}

bool DrawPath::HasAoKeepOut() const { return !keep_out_draws_.empty(); }

void DrawPath::ClearAoKeepOut() {
  keep_out_draws_.clear();
  keep_out_data_.clear();
}

uint32_t DrawPath::DrawAoKeepOut(ITextureView* mask, ITextureView* depth) {
  uint32_t drawn = 0;
  if (mask && depth && !keep_out_draws_.empty()) {
    Recorder& recorder = device_->recorder();
    const TextureDesc& md = mask->GetTexture()->GetDesc();
    const TextureDesc& dd = depth->GetTexture()->GetDesc();
    if (md.Width == dd.Width && md.Height == dd.Height && dd.SampleCount <= 1) {
      recorder.Do([mask, depth](IDeviceContext* context) mutable {
        context->SetRenderTargets(1, &mask, depth, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
      });
      TargetsChanged();
      uploaded_frame_ = UINT64_MAX;  // its own bool/loop and fetch constants go into the draws' buffers (D81)
      memory_->PrepareForRead();
      for (const XmasDraw& draw : keep_out_draws_) {
        const uint8_t* data = keep_out_data_.data() + draw.data;
        Pipeline& pipeline = *draw.pipeline;
        auto upload = [&](IBuffer* buffer, size_t size) {
          MappedBuffer map(recorder, buffer);
          std::memcpy(map.data(), data, size);
          data += size;
        };
        {
          MappedBuffer map(recorder, pipeline.previous_float_constants);  // (the motion copy's: not used here)
          std::memcpy(map.data(), data, draw.constants_size);
        }
        upload(pipeline.float_constants[0], draw.constants_size);
        upload(system_constants_buffer_, sizeof(system_constants_));
        upload(bool_loop_constants_buffer_, kBoolLoopConstantsSize);
        upload(fetch_constants_buffer_, kFetchConstantsSize);
        recorder.Do([pso = pipeline.pso.RawPtr(), srb = pipeline.srb.RawPtr(), viewport = draw.viewport,
                     scissor = draw.scissor, index_buffer = draw.index_buffer, index_offset = draw.index_offset,
                     index_type = draw.index_type, vertex_count = draw.vertex_count](IDeviceContext* context) {
          context->SetPipelineState(pso);
          context->CommitShaderResources(srb, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
          context->SetViewports(1, &viewport, 0, 0);
          context->SetScissorRects(1, &scissor, 0, 0);
          if (index_buffer) {
            context->SetIndexBuffer(index_buffer, index_offset, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
            DrawIndexedAttribs attribs{vertex_count, index_type, DRAW_FLAG_NONE};
            context->DrawIndexed(attribs);
          } else {
            DrawAttribs attribs{vertex_count, DRAW_FLAG_NONE};
            context->Draw(attribs);
          }
        });
        ++drawn;
      }
      recorder.Do([](IDeviceContext* context) { context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE); });
    }
  }
  ClearAoKeepOut();
  return drawn;
}

// D447, D448: the surface weather's mask's pixel shader: 1 in every channel (the pipeline's write mask picks them).
constexpr const char* kSurfaceMaskPs = R"(#version 450
layout(set = 0, binding = 0) uniform XeMotionConstants {
  vec4 ndc_to_pixels;  // (the motion pass's; not used)
  vec4 k[3];
};
layout(location = 0) out vec4 out_color;
void main() { out_color = vec4(1.0) + k[0] * 0.0; }
)";
// D504: a vehicle's (channel 32): 0.8 in alpha (not the ground, as D481's 1; and a vehicle, for the snow).
constexpr const char* kSurfaceMaskVehiclePs = R"(#version 450
layout(set = 0, binding = 0) uniform XeMotionConstants {
  vec4 ndc_to_pixels;  // (the motion pass's; not used)
  vec4 k[3];
};
layout(location = 0) out vec4 out_color;
void main() { out_color = vec4(1.0, 1.0, 1.0, 0.8) + k[0] * 0.0; }
)";
// D642: what the snow only speckles (channel 64): 0.2 in alpha (under what D481 and D485 read as not the ground or cloth).
constexpr const char* kSurfaceMaskSnowLightPs = R"(#version 450
layout(set = 0, binding = 0) uniform XeMotionConstants {
  vec4 ndc_to_pixels;  // (the motion pass's; not used)
  vec4 k[3];
};
layout(location = 0) out vec4 out_color;
void main() { out_color = vec4(1.0, 1.0, 1.0, 0.2) + k[0] * 0.0; }
)";
// D485: the cloth's (channel 16): a half in alpha (the wet's darkening only, no run-off or puddle), 1 elsewhere.
constexpr const char* kSurfaceMaskClothPs = R"(#version 450
layout(set = 0, binding = 0) uniform XeMotionConstants {
  vec4 ndc_to_pixels;  // (the motion pass's; not used)
  vec4 k[3];
};
layout(location = 0) out vec4 out_color;
void main() { out_color = vec4(1.0, 1.0, 1.0, 0.5) + k[0] * 0.0; }
)";

// D642: whether this draw is a part of a model the snow only speckles: one drawn at the place of a listed model (the
// carrier's hull; its deck and its other parts are small draws of their own with the hull's world matrix, whose counts
// alone could be another thing's). The places are the last two frames' (a part may be drawn before the hull).
bool DrawPath::SnowLightDraw(uint64_t vs, uint32_t vertex_count) {
  uint8_t camera = 255, kind = 0, world = 255, bones = 255;
  if (!CameraVote::ListedMatrices(vs, camera, kind, world, bones)) return false;
  const uint8_t at = world != 255 ? world : bones;  // (its first bone's, as the blocker map's, D427)
  if (at == 255 || at + 3u > 256u) return false;
  const float* c = reinterpret_cast<const float*>(&(*registers_)[rg::XE_GPU_REG_SHADER_CONSTANT_000_X]) + at * 4;
  const uint64_t frame = device_->frames_presented();
  for (const auto& e : snow_light_models_) {
    if (!e.vertex_count || e.vertex_count != vertex_count || (e.vertex_shader && e.vertex_shader != vs)) continue;
    static std::set<std::pair<uint64_t, uint32_t>> said;
    if (said.size() < 32 && said.insert({vs, vertex_count}).second)
      REXLOG_INFO("[native_x_renderer] light snow (D642): a listed model: VS {:016X}, {} vertices, at {:.2f} {:.2f} {:.2f}",
                  vs, vertex_count, c[3], c[7], c[11]);
    SnowLightPlace* place = nullptr;
    for (auto& p : snow_light_places_)
      if (p.at[0] == c[3] && p.at[1] == c[7] && p.at[2] == c[11]) place = &p;
    if (!place)
      place = std::min_element(std::begin(snow_light_places_), std::end(snow_light_places_),
                               [](const SnowLightPlace& a, const SnowLightPlace& b) { return a.frame < b.frame; });
    *place = {{c[3], c[7], c[11]}, frame + 1};
    return true;
  }
  for (const auto& p : snow_light_places_)
    // (D668: a listed model does not move: its place is known for good, not only while it was drawn a moment ago.)
    if (p.frame && (snow_in_world_ || p.frame + 2 >= frame) && std::abs(p.at[0] - c[3]) < 0.01f && std::abs(p.at[1] - c[7]) < 0.01f &&
        std::abs(p.at[2] - c[11]) < 0.01f)
      return true;
  return false;
}

bool DrawPath::SnowVehicleDraw(uint64_t vs, uint32_t vertex_count, bool body) {
  for (const auto& e : snow_bare_models_)
    if (e.vertex_count && e.vertex_count == vertex_count && (!e.vertex_shader || e.vertex_shader == vs)) {
      static std::set<uint32_t> said;
      if (said.insert(vertex_count).second)
        REXLOG_INFO("[native_x_renderer] snow off vehicles (D647): a listed part: VS {:016X}, {} vertices", vs, vertex_count);
      return true;
    }
  uint8_t camera = 255, kind = 0, world = 255, bones = 255;
  if (!CameraVote::ListedMatrices(vs, camera, kind, world, bones)) return body;
  const uint8_t at = world != 255 ? world : bones;
  if (at == 255 || at + 3u > 256u) return body;
  const float* c = reinterpret_cast<const float*>(&(*registers_)[rg::XE_GPU_REG_SHADER_CONSTANT_000_X]) + at * 4;
  const uint64_t frame = device_->frames_presented() + 1;
  for (const auto& p : snow_vehicle_places_)
    if (p.frame == frame && p.at[0] == c[3] && p.at[1] == c[7] && p.at[2] == c[11]) return true;
  // NXR_SNOW_STILL_TRACE=1: where each vehicle stands, when it is first drawn there (to the metre).
  static const bool trace = std::getenv("NXR_SNOW_STILL_TRACE") != nullptr;
  if (trace && body) {
    static std::set<std::array<int, 4>> told;
    if (told.size() < 256 && told.insert({int(vertex_count), int(c[3]), int(c[7]), int(c[11])}).second)
      REXLOG_INFO("[native_x_renderer] snow off vehicles (D647): a body of {} vertices at {:.1f} {:.1f} {:.1f}", vertex_count,
                  c[3], c[7], c[11]);
  }
  if (body) snow_vehicle_places_[snow_vehicle_place_next_++ % std::size(snow_vehicle_places_)] = {{c[3], c[7], c[11]}, frame};
  return body;
}

void DrawPath::KeepSurfaceMaskDraw(rg::SpirvShader& vertex_shader, uint64_t vertex_modification,
                                   const PipelineState& state, const Viewport& viewport, const Rect& scissor,
                                   IBuffer* index_buffer, uint64_t index_offset, VALUE_TYPE index_type,
                                   uint32_t vertex_count, uint8_t channels) {
  if (surface_failed_ || surface_draws_.size() >= 8192) return;
  const bool vehicle = (channels & 32) != 0;  // D504 (before the cloth's: a vehicle is not cloth)
  const bool cloth = !vehicle && (channels & 16) != 0;  // D485
  const bool snow_light = !vehicle && !cloth && (channels & 64) != 0;  // D642
  const uint8_t asked = channels;
  if (cloth || vehicle || snow_light) channels = uint8_t((channels | 8) & 15);
  RefCntAutoPtr<IShader>& ps = vehicle ? surface_vehicle_ps_ : cloth ? surface_cloth_ps_
                               : snow_light ? surface_snow_light_ps_ : surface_ps_;
  if (!ps) {
    const char* name = vehicle ? "NativeXRenderer surface mask vehicle PS"
                       : cloth ? "NativeXRenderer surface mask cloth PS"
                       : snow_light ? "NativeXRenderer surface mask light snow PS"
                               : "NativeXRenderer surface mask PS";
    std::vector<uint32_t> spirv = CompileGlsl(
        GlslStage::kPixel, vehicle ? kSurfaceMaskVehiclePs : cloth ? kSurfaceMaskClothPs
                            : snow_light ? kSurfaceMaskSnowLightPs : kSurfaceMaskPs, name);
    if (!spirv.empty()) {
      ShaderCreateInfo info;
      info.Desc.Name = name;
      info.Desc.ShaderType = SHADER_TYPE_PIXEL;
      info.Desc.UseCombinedTextureSamplers = true;
      info.ByteCode = spirv.data();
      info.ByteCodeSize = spirv.size() * sizeof(uint32_t);
      device_->device()->CreateShader(info, &ps);
    }
    if (!ps) {
      surface_failed_ = true;
      REXLOG_ERROR("[native_x_renderer] surface weather mask: its shader could not be created (D447, D448 off)");
      return;
    }
  }
  // The draw's own vertex shader (the motion pass's copy), the mask's pixel shader; one sample; a draw that wrote
  // depth tested equal to it (its alpha cut out as the game cut it), one that did not (a decal) by its own test; depth
  // not written, no stencil; its channels written.
  bool pending = false;
  IShader* own_vertex_shader = shaders_->GetMotionShader(vertex_shader, vertex_modification, pending);
  if (!own_vertex_shader) return;
  PipelineState over = state;
  over.vertex_shader = own_vertex_shader;
  over.pixel_shader = ps.RawPtr();
  std::fill(std::begin(over.rtv_formats), std::end(over.rtv_formats), uint16_t(0));
  over.rtv_formats[0] = uint16_t(TEX_FORMAT_RGBA8_UNORM);
  over.render_target_count = 1;
  over.samples = 1;
  if (state.depth_write) over.depth_func = uint8_t(COMPARISON_FUNC_EQUAL);
  // D527: at or a hair nearer than what the draw wrote, as the sea's mask (run shore_on2 there: equal alone missed
  // scattered pixels far off by a rounding of the depth drawn again; a bias of 8 of the depth's least steps toward
  // the eye). Equal alone left the white grass's and the foliage's edges far off unmarked: their lime showed there.
  const bool reversed = state.depth_func == COMPARISON_FUNC_GREATER || state.depth_func == COMPARISON_FUNC_GREATER_EQUAL;
  const bool forward = state.depth_func == COMPARISON_FUNC_LESS || state.depth_func == COMPARISON_FUNC_LESS_EQUAL;
  if (state.depth_write && surface_mask_near_ && (reversed || forward)) {
    over.depth_func = uint8_t(reversed ? COMPARISON_FUNC_GREATER_EQUAL : COMPARISON_FUNC_LESS_EQUAL);
    over.depth_bias = state.depth_bias + (reversed ? 8 : -8);
  }
  over.depth_write = 0;
  over.stencil_enable = 0;
  over.stencil_read_mask = over.stencil_write_mask = 0;
  std::memset(over.stencil_front, 0, sizeof(over.stencil_front));
  std::memset(over.stencil_back, 0, sizeof(over.stencil_back));
  std::memset(over.targets, 0, sizeof(over.targets));
  over.targets[0].write_mask = uint8_t(channels & 15);
  bool created = false;
  Pipeline* pipeline = pipelines_->Get(over, vertex_shader, nullptr, &created, true);
  if (created) ++pipelines_unsaved_, frames_since_created_ = 0;
  if (!pipeline || !pipelines_->Ready(*pipeline)) return;
  XmasDraw draw{pipeline, surface_data_.size(), uint32_t(vertex_constants_.size()), viewport, scissor, index_buffer,
                index_offset, index_type, vertex_count, uint16_t(TEX_FORMAT_RGBA8_UNORM), 1, {}};
  const rg::RegisterFile& regs = *registers_;
  const auto* system = reinterpret_cast<const uint8_t*>(&system_constants_);
  const auto* bool_loop = reinterpret_cast<const uint8_t*>(&regs[rg::XE_GPU_REG_SHADER_CONSTANT_BOOL_000_031]);
  const auto* fetch = reinterpret_cast<const uint8_t*>(&regs[rg::XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0]);
  surface_data_.insert(surface_data_.end(), vertex_constants_.begin(), vertex_constants_.end());
  surface_data_.insert(surface_data_.end(), system, system + sizeof(system_constants_));
  surface_data_.insert(surface_data_.end(), bool_loop, bool_loop + kBoolLoopConstantsSize);
  surface_data_.insert(surface_data_.end(), fetch, fetch + kFetchConstantsSize);
  surface_draws_.push_back(draw);
  static std::atomic<uint32_t> said{0};
  if ((said.fetch_or(asked) & asked) != asked)
    REXLOG_INFO("[native_x_renderer] surface weather mask: draws of VS {:016X} into channels {} (D447, D448; depth "
                "write {}, function {})",
                vertex_shader.GetUcodeDataHash(), asked, state.depth_write, state.depth_func);
}

// A kept draw of the surface mask's (or the roads' map's) recorded again with its own constants.
void DrawPath::ReplayMaskDraw(const XmasDraw& draw, const uint8_t* data) {
  Recorder& recorder = device_->recorder();
  Pipeline& pipeline = *draw.pipeline;
  auto upload = [&](IBuffer* buffer, size_t size) {
    MappedBuffer map(recorder, buffer);
    std::memcpy(map.data(), data, size);
    data += size;
  };
  {
    MappedBuffer map(recorder, pipeline.previous_float_constants);  // (the motion copy's: not used here)
    std::memcpy(map.data(), data, draw.constants_size);
  }
  upload(pipeline.float_constants[0], draw.constants_size);
  upload(system_constants_buffer_, sizeof(system_constants_));
  upload(bool_loop_constants_buffer_, kBoolLoopConstantsSize);
  upload(fetch_constants_buffer_, kFetchConstantsSize);
  recorder.Do([pso = pipeline.pso.RawPtr(), srb = pipeline.srb.RawPtr(), viewport = draw.viewport,
               scissor = draw.scissor, index_buffer = draw.index_buffer, index_offset = draw.index_offset,
               index_type = draw.index_type, vertex_count = draw.vertex_count](IDeviceContext* context) {
    context->SetPipelineState(pso);
    context->CommitShaderResources(srb, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    context->SetViewports(1, &viewport, 0, 0);
    context->SetScissorRects(1, &scissor, 0, 0);
    if (index_buffer) {
      context->SetIndexBuffer(index_buffer, index_offset, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
      DrawIndexedAttribs attribs{vertex_count, index_type, DRAW_FLAG_NONE};
      context->DrawIndexed(attribs);
    } else {
      DrawAttribs attribs{vertex_count, DRAW_FLAG_NONE};
      context->Draw(attribs);
    }
  });
}

// D668 (the owner: "The snow should exist in-world, not as a screen-space effect, which makes carrier decks and road
// paths glitch in and out"): the level's roads seen from above, for the fog pass's lying snow. D450 to D456 blurred the
// picture's own mask of the road decals, so the gun, a soldier or the picture's edge cut into the road's clearing and
// it moved with them. Now each road's draw (Battlefield 1943's are meshes in the world's own coordinates) is drawn
// once, whole, into a map over the heightmap's square, when it is first seen; nothing more until another is.
void DrawPath::KeepRoadDraw(rg::SpirvShader& vertex_shader, uint64_t vertex_modification, const PipelineState& state,
                            IBuffer* index_buffer, uint64_t index_offset, VALUE_TYPE index_type, uint32_t guest_count,
                            uint32_t vertex_count) {
  if (surface_failed_ || !surface_ps_ || road_draws_.size() >= 1024) return;
  const rg::RegisterFile& regs = *registers_;
  struct {
    uint64_t vertex_shader;
    uint32_t vertex_address, index_address, vertex_count, zero;
  } id{vertex_shader.GetUcodeDataHash(), 0, regs[rg::XE_GPU_REG_VGT_DMA_BASE], guest_count, 0};
  if (!vertex_shader.GetVertexBindings().empty())
    id.vertex_address = regs.GetVertexFetch(vertex_shader.GetVertexBindings()[0].fetch_constant).address;
  const uint64_t key = XXH3_64bits(&id, sizeof(id));
  if (road_seen_.count(key)) return;
  uint32_t matrix = 0;
  bool transposed = false;
  if (!CameraVote::FindCameraMatrix(draw_vertex_shader_, vertex_constants_.data(), vertex_registers_.data(),
                                    uint32_t(vertex_registers_.size()), matrix, transposed))
    return;
  bool pending = false;
  IShader* own_vertex_shader = shaders_->GetMotionShader(vertex_shader, vertex_modification, pending);
  if (!own_vertex_shader) return;
  PipelineState over = state;
  over.vertex_shader = own_vertex_shader;
  over.pixel_shader = surface_ps_.RawPtr();
  std::fill(std::begin(over.rtv_formats), std::end(over.rtv_formats), uint16_t(0));
  over.rtv_formats[0] = uint16_t(TEX_FORMAT_R8_UNORM);
  over.render_target_count = 1;
  over.dsv_format = 0;
  over.samples = 1;
  over.cull_mode = uint8_t(CULL_MODE_NONE);
  over.wireframe = 0;
  over.depth_clip = 0;
  over.depth_enable = over.depth_write = 0;
  over.depth_func = uint8_t(COMPARISON_FUNC_ALWAYS);
  over.depth_bias = 0;
  over.slope_scaled_depth_bias = 0.0f;
  over.stencil_enable = 0;
  over.stencil_read_mask = over.stencil_write_mask = 0;
  std::memset(over.stencil_front, 0, sizeof(over.stencil_front));
  std::memset(over.stencil_back, 0, sizeof(over.stencil_back));
  std::memset(over.targets, 0, sizeof(over.targets));
  over.targets[0].write_mask = uint8_t(COLOR_MASK_RED);
  bool created = false;
  Pipeline* pipeline = pipelines_->Get(over, vertex_shader, nullptr, &created, true);
  if (created) ++pipelines_unsaved_, frames_since_created_ = 0;
  if (!pipeline || !pipelines_->Ready(*pipeline)) return;  // (asked for again at its next draw)
  XmasDraw draw{pipeline, road_data_.size(), uint32_t(vertex_constants_.size()), Viewport{}, Rect{}, index_buffer,
                index_offset, index_type, vertex_count, uint16_t(TEX_FORMAT_R8_UNORM), 1, {}};
  Translator::SystemConstants sys = system_constants_;  // (no viewport transform: the map's matrix gives NDC itself)
  for (int i = 0; i < 3; ++i) sys.ndc_scale[i] = 1.0f, sys.ndc_offset[i] = 0.0f;
  sys.flags &= ~(((1u << xenos::kMSAASamplesBits) - 1u) << Translator::kSysFlagMSAASamplesShift);
  const auto* system = reinterpret_cast<const uint8_t*>(&sys);
  const auto* bool_loop = reinterpret_cast<const uint8_t*>(&regs[rg::XE_GPU_REG_SHADER_CONSTANT_BOOL_000_031]);
  const auto* fetch = reinterpret_cast<const uint8_t*>(&regs[rg::XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0]);
  road_data_.insert(road_data_.end(), vertex_constants_.begin(), vertex_constants_.end());
  road_data_.insert(road_data_.end(), system, system + sizeof(sys));
  road_data_.insert(road_data_.end(), bool_loop, bool_loop + kBoolLoopConstantsSize);
  road_data_.insert(road_data_.end(), fetch, fetch + kFetchConstantsSize);
  road_draws_.push_back(draw);
  road_keys_.push_back({key, matrix, transposed});
}

uint32_t DrawPath::DrawRoadMap(ITextureView* map, const float to_map[16]) {
  uint32_t drawn = 0;
  if (map && to_map && !road_draws_.empty()) {
    const float size = float(map->GetTexture()->GetDesc().Width);
    device_->recorder().Do([map](IDeviceContext* context) mutable {
      context->SetRenderTargets(1, &map, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    });
    TargetsChanged();
    uploaded_frame_ = UINT64_MAX;
    memory_->PrepareForRead();
    for (size_t i = 0; i < road_draws_.size(); ++i) {
      XmasDraw& draw = road_draws_[i];
      const RoadKey& key = road_keys_[i];
      if (!road_seen_.insert(key.key).second) continue;
      draw.viewport = Viewport{};
      draw.viewport.Width = draw.viewport.Height = size;
      draw.viewport.MaxDepth = 1.0f;
      draw.scissor = Rect{0, 0, int32_t(size), int32_t(size)};
      uint8_t* data = road_data_.data() + draw.data;
      if (size_t(key.matrix) * 16 + 64 > draw.constants_size) continue;
      float m[16];
      for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) m[key.transposed ? c * 4 + r : r * 4 + c] = to_map[r * 4 + c];
      std::memcpy(data + size_t(key.matrix) * 16, m, sizeof(m));
      ReplayMaskDraw(draw, data);
      ++drawn;
    }
    device_->recorder().Do([](IDeviceContext* context) {
      context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
    });
    static uint32_t said = 0;
    if (drawn && said++ < 16)
      REXLOG_INFO("[native_x_renderer] roads' map (D668): {} more roads drawn into it, {} in all", drawn, road_seen_.size());
  }
  road_draws_.clear();
  road_data_.clear();
  road_keys_.clear();
  return drawn;
}

uint32_t DrawPath::DrawSurfaceMask(ITextureView* mask, ITextureView* depth) {
  uint32_t drawn = 0;
  if (mask && depth && !surface_draws_.empty()) {
    Recorder& recorder = device_->recorder();
    const TextureDesc& md = mask->GetTexture()->GetDesc();
    const TextureDesc& dd = depth->GetTexture()->GetDesc();
    if (md.Width == dd.Width && md.Height == dd.Height && dd.SampleCount <= 1) {
      recorder.Do([mask, depth](IDeviceContext* context) mutable {
        context->SetRenderTargets(1, &mask, depth, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
      });
      TargetsChanged();
      uploaded_frame_ = UINT64_MAX;  // its own bool/loop and fetch constants go into the draws' buffers (D81)
      memory_->PrepareForRead();
      for (const XmasDraw& draw : surface_draws_) {
        ReplayMaskDraw(draw, surface_data_.data() + draw.data);
        ++drawn;
      }
      recorder.Do([](IDeviceContext* context) { context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE); });
    }
  }
  surface_draws_.clear();
  surface_data_.clear();
  return drawn;
}

uint32_t DrawPath::DrawXmasPalms(ITextureView* color, ITextureView* depth) {
  uint32_t drawn = 0;
  const auto draw_start = std::chrono::steady_clock::now();
  const size_t kept_bytes = xmas_data_.size(), kept_draws = xmas_draws_.size();
  if (color && depth && !xmas_draws_.empty()) {
    Recorder& recorder = device_->recorder();
    const TextureDesc& cd = color->GetTexture()->GetDesc();
    const TextureDesc& dd = depth->GetTexture()->GetDesc();
    if (cd.Width == dd.Width && cd.Height == dd.Height && cd.SampleCount == dd.SampleCount) {
      recorder.Do([color, depth](IDeviceContext* context) mutable {
        context->SetRenderTargets(1, &color, depth, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
      });
      TargetsChanged();
      uploaded_frame_ = UINT64_MAX;  // its own bool/loop and fetch constants go into the draws' buffers (D81)
      memory_->PrepareForRead();
      for (const XmasDraw& draw : xmas_draws_) {
        if (draw.format != uint16_t(color->GetDesc().Format) || draw.samples != std::max<uint32_t>(1, cd.SampleCount))
          continue;
        const uint8_t* data = xmas_data_.data() + draw.data;
        Pipeline& pipeline = *draw.pipeline;
        auto upload = [&](IBuffer* buffer, size_t size) {
          MappedBuffer map(recorder, buffer);
          std::memcpy(map.data(), data, size);
          data += size;
        };
        {
          MappedBuffer map(recorder, pipeline.previous_float_constants);  // (the motion copy's: not used here)
          std::memcpy(map.data(), data, draw.constants_size);
        }
        upload(pipeline.float_constants[0], draw.constants_size);
        upload(system_constants_buffer_, sizeof(system_constants_));
        upload(bool_loop_constants_buffer_, kBoolLoopConstantsSize);
        upload(fetch_constants_buffer_, kFetchConstantsSize);
        {
          float k[16] = {};
          std::memcpy(k + 4, draw.constants, sizeof(draw.constants));
          MappedBuffer map(recorder, motion_constants_buffer_);
          std::memcpy(map.data(), k, sizeof(k));
        }
        recorder.Do([pso = pipeline.pso.RawPtr(), srb = pipeline.srb.RawPtr(), viewport = draw.viewport,
                     scissor = draw.scissor, index_buffer = draw.index_buffer, index_offset = draw.index_offset,
                     index_type = draw.index_type, vertex_count = draw.vertex_count](IDeviceContext* context) {
          context->SetPipelineState(pso);
          context->CommitShaderResources(srb, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
          context->SetViewports(1, &viewport, 0, 0);
          context->SetScissorRects(1, &scissor, 0, 0);
          if (index_buffer) {
            context->SetIndexBuffer(index_buffer, index_offset, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
            DrawIndexedAttribs attribs{vertex_count, index_type, DRAW_FLAG_NONE};
            context->DrawIndexed(attribs);
          } else {
            DrawAttribs attribs{vertex_count, DRAW_FLAG_NONE};
            context->Draw(attribs);
          }
        });
        ++drawn;
      }
      recorder.Do([](IDeviceContext* context) { context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE); });
    }
  }
  xmas_draws_.clear();
  xmas_data_.clear();
  // Hotfix 0.4.8.11: what the palms' bulbs cost the render thread, every 600 frames they are drawn: the draws kept
  // and drawn a frame, the constants copied for them, and the CPU time keeping (KeepXmasDraw) and drawing them took.
  xmas_stat_ms_ += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - draw_start).count();
  xmas_stat_kept_ += kept_draws, xmas_stat_drawn_ += drawn, xmas_stat_bytes_ += kept_bytes;
  if (++xmas_stat_frames_ >= 600) {
    const double n = double(xmas_stat_frames_);
    REXLOG_INFO("[native_x_renderer] Christmas palm lights: {:.1f} draws kept and {:.1f} drawn a frame, {:.0f} KB of "
                "their constants copied a frame; the render thread's time {:.3f} ms a frame keeping them, {:.3f} ms "
                "drawing them (over {} frames)",
                double(xmas_stat_kept_) / n, double(xmas_stat_drawn_) / n, double(xmas_stat_bytes_) / n / 1024.0,
                xmas_keep_ms_ / n, xmas_stat_ms_ / n, xmas_stat_frames_);
    xmas_stat_frames_ = 0, xmas_stat_kept_ = xmas_stat_drawn_ = xmas_stat_bytes_ = 0;
    xmas_stat_ms_ = xmas_keep_ms_ = 0.0;
  }
  return drawn;
}

// VulkanCommandProcessor::UpdateSystemConstantValues, for the host render target path (no fragment shader
// interlock) at resolution scale 1. Fields that do not apply to a draw keep their last value, as there.
void DrawPath::FillSystemConstants(const DrawContext& draw) {
  const rg::RegisterFile& regs = *draw.regs;
  const auto& primitives = *draw.primitives;
  const auto& viewport = *draw.viewport;
  Translator::SystemConstants& c = system_constants_;
  using PIBT = rg::PrimitiveProcessor::ProcessedIndexBufferType;

  auto vte_cntl = regs.Get<reg::PA_CL_VTE_CNTL>();
  auto clip_cntl = regs.Get<reg::PA_CL_CLIP_CNTL>();
  auto colorcontrol = regs.Get<reg::RB_COLORCONTROL>();
  auto draw_initiator = regs.Get<reg::VGT_DRAW_INITIATOR>();

  uint32_t flags = 0;
  if (primitives.index_buffer_type == PIBT::kHostBuiltinForDMA || primitives.index_buffer_type == PIBT::kGuestDMA ||
      primitives.index_buffer_type == PIBT::kHostConverted) {
    flags |= Translator::kSysFlagComputeOrPrimitiveVertexIndexLoad;
    if (draw_initiator.index_size == xenos::IndexFormat::kInt32) {
      flags |= Translator::kSysFlagComputeOrPrimitiveVertexIndexLoad32Bit;
    }
    if (primitives.host_primitive_reset_enabled &&
        primitives.host_vertex_shader_type != rg::Shader::HostVertexShaderType::kPointListAsTriangleStrip &&
        primitives.host_vertex_shader_type != rg::Shader::HostVertexShaderType::kRectangleListAsTriangleStrip) {
      flags |= Translator::kSysFlagComputeOrPrimitiveVertexIndexReset;
    }
  }
  if (vte_cntl.vtx_xy_fmt) flags |= Translator::kSysFlagXYDividedByW;
  if (vte_cntl.vtx_z_fmt) flags |= Translator::kSysFlagZDividedByW;
  if (vte_cntl.vtx_w0_fmt) flags |= Translator::kSysFlagWNotReciprocal;
  if (draw.polygonal) flags |= Translator::kSysFlagPrimitivePolygonal;
  if (draw_util::IsPrimitiveLine(regs)) flags |= Translator::kSysFlagPrimitiveLine;
  flags |= uint32_t(regs.Get<reg::RB_SURFACE_INFO>().msaa_samples) << Translator::kSysFlagMSAASamplesShift;
  if (regs.Get<reg::RB_DEPTH_INFO>().depth_format == xenos::DepthRenderTargetFormat::kD24FS8) {
    flags |= Translator::kSysFlagDepthFloat24;
  }
  xenos::CompareFunction alpha_test =
      colorcontrol.alpha_test_enable ? colorcontrol.alpha_func : xenos::CompareFunction::kAlways;
  float alpha_reference = regs.Get<float>(rg::XE_GPU_REG_RB_ALPHA_REF);
  if ((draw.alpha_to_coverage_blended || draw.cut_half) && draw.depth_write) {
    // D69: depth where the alpha is at least 0.5, or where the game's own test is stricter.
    if (alpha_test == xenos::CompareFunction::kAlways) {
      alpha_test = xenos::CompareFunction::kGreaterEqual;
      alpha_reference = 0.5f;
    } else if (alpha_test == xenos::CompareFunction::kGreater || alpha_test == xenos::CompareFunction::kGreaterEqual) {
      alpha_reference = std::max(alpha_reference, 0.5f);
    }
  }
  flags |= uint32_t(alpha_test) << Translator::kSysFlagAlphaPassIfLessShift;
  // Gamma render targets are 8-bit here (targets.cpp): the shader writes gamma-encoded values.
  reg::RB_COLOR_INFO color_infos[4];
  for (uint32_t i = 0; i < 4; ++i) {
    color_infos[i] = regs.Get<reg::RB_COLOR_INFO>(reg::RB_COLOR_INFO::kRTRegisterIndices[i]);
    if (color_infos[i].color_format == xenos::ColorRenderTargetFormat::k_8_8_8_8_GAMMA) {
      flags |= Translator::kSysFlagConvertColor0ToGamma << i;
    }
  }
  c.flags = flags;

  if (flags & Translator::kSysFlagComputeOrPrimitiveVertexIndexLoad) {
    c.vertex_index_load_address = primitives.guest_index_base;
  }
  c.vertex_index_reset = (flags & Translator::kSysFlagComputeOrPrimitiveVertexIndexReset)
                             ? regs.Get<reg::VGT_MULTI_PRIM_IB_RESET_INDX>().reset_indx
                             : 0;
  c.compute_memexport_vertex_count = 0;
  // The endian the processed indices need (the SDK uses the guest's whenever the shader may load indices,
  // which differs only for pre-swapped converted indices).
  c.vertex_index_endian = primitives.host_shader_index_endian;
  c.line_loop_closing_index = primitives.line_loop_closing_index;
  c.vertex_base_index = regs.Get<int32_t>(rg::XE_GPU_REG_VGT_INDX_OFFSET);
  c.vertex_index_min = regs.Get<uint32_t>(rg::XE_GPU_REG_VGT_MIN_VTX_INDX);
  c.vertex_index_max = regs.Get<uint32_t>(rg::XE_GPU_REG_VGT_MAX_VTX_INDX);

  // User clip planes: none on this device (the modification says 0 planes).
  (void)clip_cntl;

  c.tessellation_factor_range_min = regs.Get<float>(rg::XE_GPU_REG_VGT_HOS_MIN_TESS_LEVEL) + 1.0f;
  c.tessellation_factor_range_max = regs.Get<float>(rg::XE_GPU_REG_VGT_HOS_MAX_TESS_LEVEL) + 1.0f;

  for (uint32_t i = 0; i < 3; ++i) {
    c.ndc_scale[i] = viewport.ndc_scale[i];
    c.ndc_offset[i] = viewport.ndc_offset[i];
  }
  {
    float z[4] = {viewport.z_min, viewport.z_max, c.ndc_scale[2], c.ndc_offset[2]};
    PartitionOverlap(z, draw.terrain_overlap);  // D263: as the draw's viewport
    c.ndc_scale[2] = z[2], c.ndc_offset[2] = z[3];
  }

  if (draw_initiator.prim_type == xenos::PrimitiveType::kPointList) {
    auto point_minmax = regs.Get<reg::PA_SU_POINT_MINMAX>();
    auto point_size = regs.Get<reg::PA_SU_POINT_SIZE>();
    c.point_vertex_diameter_min = float(point_minmax.min_size) * (2.0f / 16.0f);
    c.point_vertex_diameter_max = float(point_minmax.max_size) * (2.0f / 16.0f);
    c.point_constant_diameter[0] = float(point_size.width) * (2.0f / 16.0f);
    c.point_constant_diameter[1] = float(point_size.height) * (2.0f / 16.0f);
    c.point_screen_diameter_to_ndc_radius[0] = 1.0f / float(std::max(viewport.xy_extent[0], uint32_t(1)));
    c.point_screen_diameter_to_ndc_radius[1] = 1.0f / float(std::max(viewport.xy_extent[1], uint32_t(1)));
  }

  // Texture signs and swizzles (the swizzle is applied in the shader: the views are RGBA).
  uint32_t remaining = draw.used_texture_mask;
  uint32_t index;
  while (rex::bit_scan_forward(remaining, &index)) {
    remaining &= ~(1u << index);
    uint32_t swizzle;
    uint8_t signs;
    textures_->HostSwizzle(index, regs.GetTextureFetch(index), swizzle, signs);
    uint32_t& signs_word = c.texture_swizzled_signs[index >> 2];
    uint32_t signs_shift = 8 * (index & 3);
    signs_word = (signs_word & ~(0xFFu << signs_shift)) | (uint32_t(signs) << signs_shift);
    uint32_t& swizzle_word = c.texture_swizzles[index >> 1];
    uint32_t swizzle_shift = 12 * (index & 1);
    swizzle_word = (swizzle_word & ~(0xFFFu << swizzle_shift)) | (swizzle << swizzle_shift);
  }
  // Resolve results are at the render scale: the shaders revert it in texel offsets and weights (D37).
  c.textures_resolution_scaled = 0;
  if (scale_.scaled()) {
    uint32_t used = draw.used_texture_mask;
    while (rex::bit_scan_forward(used, &index)) {
      used &= ~(1u << index);
      if (textures_->IsResolved(index, regs.GetTextureFetch(index))) c.textures_resolution_scaled |= 1u << index;
    }
  }

  c.alpha_test_reference = alpha_reference;
  c.alpha_to_mask = colorcontrol.alpha_to_mask_enable && !draw.alpha_to_coverage_blended
                        ? (colorcontrol.value >> 24) | (1u << 8)
                        : 0;

  // Color exponent bias. 16-bit fixed-point targets (k_16_16, k_16_16_16_16) are half floats here and hold the
  // guest's values as they are (D130): no extra bias. Targets in a host format wider than the guest's have their bias
  // given negative, which has the shader keep the color (the blending source) within the guest format's range in
  // edram_rt_clamp, NaN as 0, as the Xenos does (D139: Battlefield 1943's smoke and fire, very bright and flickering
  // late in a match; one fragment of an explosion wrote 70 into its 7e3 scene target, whose top is 31.875).
  for (uint32_t i = 0; i < 4; ++i) {
    int32_t bias = color_infos[i].color_exp_bias;
    uint32_t bits = 0x3F800000u + (uint32_t(bias) << 23);
    float range[4];  // low color, low alpha, high color, high alpha
    if (GuestColorRange(uint32_t(color_infos[i].color_format), range)) {
      bits |= 0x80000000u;
      std::memcpy(c.edram_rt_clamp[i], range, sizeof(range));
    }
    std::memcpy(&c.color_exp_bias[i], &bits, sizeof(bits));
  }
  // D197: the soft shadows' numbers (0 with them off: the game's own filter).
  // D258: not on the game's alpha tested draws, unless asked for.
  if (colorcontrol.alpha_test_enable && !REXCVAR_GET(native_x_renderer_soft_shadows_alpha_tested))
    std::memset(c.soft_shadow, 0, sizeof(c.soft_shadow));
  else
    std::memcpy(c.soft_shadow, soft_shadow_, sizeof(c.soft_shadow));
  // D533: the grass's tint swap (hue, amount) in the reserved row, for its pixel shader only.
  for (int i = 0; i < 4; ++i) c.soft_shadow[3][i] = grass_tint_draw_ ? grass_tint_row_[i] : 0.0f;
}

uint32_t DrawPath::TakePackedRead() { return textures_->TakePackedRead(); }

// D154: the frames' cameras (position), the cameras their models were placed from (placed) and the moves between, the
// last 16, from the game's thread.
namespace {
struct AttachedMove {
  float position[3] = {};
  float placed[3] = {};
  Mat4d move{};
  std::chrono::steady_clock::time_point at{};
};
std::mutex g_attached_mutex;
std::array<AttachedMove, 16> g_attached{};
uint32_t g_attached_next = 0;
std::atomic<bool> g_attached_any{false};
// perf-04861: the newest record's time (steady clock ns). FindAttachedMove takes no record older than 500 ms, so with
// none newer no draw can be moved: MoveAttached returns before its matrix search (on foot, after any vehicle or deploy
// camera ever set g_attached_any, every draw near the eye was searched for nothing: MoveAttached and
// CameraVote::FindMatrix 6.8% of the render thread's samples on foot, run p1_gdawn_z1_0486).
std::atomic<int64_t> g_attached_newest_ns{0};
// perf-1219 (D2104): bumped with each record, so MoveAttached reads the clock again only when there is a newer record
// or, while one is recent, once a frame (it read the clock at every draw: 0.5% of the render thread, run pc_reborn).
std::atomic<uint64_t> g_attached_records{0};
bool AttachedRecent() {
  const int64_t now = std::chrono::duration_cast<std::chrono::nanoseconds>(
                          std::chrono::steady_clock::now().time_since_epoch()).count();
  return now - g_attached_newest_ns.load(std::memory_order_relaxed) <= 500'000'000;
}

// The record whose frame camera is the draw's eye (within 5 mm) and whose placed camera the model holds (in its own
// space, `world_inverse`: within half a metre, as a model placed from that camera does; D156).
bool FindAttachedMove(const double eye[3], const Mat4d& world_inverse, Mat4d& move) {
  std::lock_guard lock(g_attached_mutex);
  const auto now = std::chrono::steady_clock::now();
  double best = 0.005 * 0.005;  // within 5 mm
  bool found = false;
  for (const AttachedMove& m : g_attached) {
    if (now - m.at > std::chrono::milliseconds(500)) continue;
    double d2 = 0, o2 = 0;
    for (int c = 0; c < 3; ++c) d2 += (eye[c] - m.position[c]) * (eye[c] - m.position[c]);
    if (d2 > best) continue;
    for (int r = 0; r < 3; ++r) {
      const double v = world_inverse[r * 4] * m.placed[0] + world_inverse[r * 4 + 1] * m.placed[1] +
                       world_inverse[r * 4 + 2] * m.placed[2] + world_inverse[r * 4 + 3];
      o2 += v * v;
    }
    if (o2 <= 0.5 * 0.5) best = d2, move = m.move, found = true;
  }
  return found;
}

// The records' frame cameras, all 16, taken under the lock once (D248): FindAttachedMove takes no record more than
// 5 mm from the eye, so a world matrix whose eye is near none of them needs no other check (MoveAttached).
void AttachedPositions(double out[16][3]) {
  std::lock_guard lock(g_attached_mutex);
  for (size_t i = 0; i < g_attached.size(); ++i)
    for (int c = 0; c < 3; ++c) out[i][c] = g_attached[i].position[c];
}
}  // namespace

void RecordAttachedCameraMove(const float* position, const float* move, const float* placed) {
  std::lock_guard lock(g_attached_mutex);
  AttachedMove& m = g_attached[g_attached_next++ % g_attached.size()];
  std::memcpy(m.position, position, sizeof(m.position));
  std::memcpy(m.placed, placed, sizeof(m.placed));
  for (int i = 0; i < 16; ++i) m.move[i] = move[i];
  m.at = std::chrono::steady_clock::now();
  g_attached_newest_ns.store(std::chrono::duration_cast<std::chrono::nanoseconds>(m.at.time_since_epoch()).count(),
                             std::memory_order_relaxed);
  g_attached_records.fetch_add(1, std::memory_order_release);
  g_attached_any.store(true, std::memory_order_relaxed);
}

// The first person weapon's picture moved in the view (SetWeaponLayerMove): the move, and until when it holds (the
// game sets it each frame it applies; a quarter second without one ends it).
namespace {
std::mutex g_weapon_move_mutex;
double g_weapon_move[16];
std::atomic<float> g_weapon_move_py{0.0f};  // 1 / tan(half the weapon view's vertical field of view)
std::chrono::steady_clock::time_point g_weapon_move_until{};
std::atomic<bool> g_weapon_move_on{false};
}  // namespace
// The move as it holds now (a view space 4 x 4, rows first), for what is drawn with the weapon but not by its own
// draws (the weapon skin's cloud): false without one.
bool WeaponLayerMoveNow(double out[16]) {
  if (!g_weapon_move_on.load(std::memory_order_relaxed)) return false;
  std::lock_guard lock(g_weapon_move_mutex);
  if (std::chrono::steady_clock::now() > g_weapon_move_until) return false;
  for (int i = 0; i < 16; ++i) out[i] = g_weapon_move[i];
  return true;
}
void RecordWeaponLayerMove(const float* move, float fov_degrees) {
  std::lock_guard lock(g_weapon_move_mutex);
  if (!move) {
    g_weapon_move_on.store(false, std::memory_order_relaxed);
    return;
  }
  for (int i = 0; i < 16; ++i) g_weapon_move[i] = move[i];
  g_weapon_move_py.store(1.0f / std::tan(std::clamp(fov_degrees, 1.0f, 170.0f) * 0.5f * 3.14159265f / 180.0f), std::memory_order_relaxed);
  g_weapon_move_until = std::chrono::steady_clock::now() + std::chrono::milliseconds(250);
  g_weapon_move_on.store(true, std::memory_order_relaxed);
}
namespace {
// NXR_WEAPON_DUMP (ApplyOutdoorLight): the seconds after the first draw at which to log the weapon's draws; -1 off.
double WeaponDumpAt() {
  static const double at = [] {
    const char* v = std::getenv("NXR_WEAPON_DUMP");
    return v && *v ? std::atof(v) : -1.0;
  }();
  return at;
}
// Where each of Battlefield 1943's shaders takes its outdoor light from (tools/light_constants.py).
struct LightRegisters {
  uint64_t hash;
  uint8_t pixel, dir, hemisphere_dir, top, bottom, key, specular, camera, shadow;
  uint8_t envmap;  // 1: it samples outdoorLightReflectionEnvmap, times the specular constant's w
};
constexpr LightRegisters kLightRegisters[] = {
#include "bf_lights.inc"
};
// D241: the pixel shaders that draw the ground, the terrain's and the ground patches' (tools/ground_shaders.py).
struct GroundEntry {
  uint64_t hash;
  uint8_t kind;  // 1 the terrain's (heightmap), 2 a ground patch's
};
constexpr GroundEntry kGroundShaders[] = {
#include "bf_ground.inc"
};
// 0: not the ground's; 1: the terrain's; 2: a ground patch's, or the terrain's tyre-track pass (D243: 0365AC9437C0240E
// and 0A7847F161DA00A7, the same samplers on another level), which the game's own sun lights (D244).
uint8_t GroundKind(uint64_t hash) {
  if (hash == 0x0365AC9437C0240Eull || hash == 0x0A7847F161DA00A7ull) return 2;
  const GroundEntry* end = std::end(kGroundShaders);
  const GroundEntry* it = std::lower_bound(std::begin(kGroundShaders), end, hash,
                                           [](const GroundEntry& e, uint64_t h) { return e.hash < h; });
  return it != end && it->hash == hash ? it->kind : 0;
}
// D182: what is left of a reflected day's sky at this hour: the painted sky's factor (the same picture of an
// afternoon), its luminance; 1 at noon, about 0.09 at night. NXR_SKY_REFLECTION_KEEP=1 (tests): 1, as the game has it.
float SkyReflectionLeft(const float* painted) {
  static const bool keep = [] {
    const char* v = std::getenv("NXR_SKY_REFLECTION_KEEP");
    return v && *v == '1';
  }();
  return keep ? 1.0f : std::max(0.0f, 0.2126f * painted[0] + 0.7152f * painted[1] + 0.0722f * painted[2]);
}
}  // namespace

// D264: the ground's pixel shaders fetch textures in branches (steep ground's, flat ground's), and where a 2x2 quad
// of pixels took both their mips were from undefined derivatives: dotted lines along the heightmap's grid. Their
// predication is the console's mask (SetQuadPredication). NXR_QUAD_PREDICATION=0 (tests): branches as before.
bool QuadPredication(uint64_t pixel_shader_hash) {
  // NXR_QUAD_PREDICATION (tests): 0 none, 2 every pixel shader (D922's A/B: the textures fetched in predicated code
  // anywhere, not only the ground's), else the ground's.
  static const char mode = [] {
    const char* v = std::getenv("NXR_QUAD_PREDICATION");
    return v && (*v == '0' || *v == '2') ? *v : '1';
  }();
  if (mode == '2') return true;
  // Wake Island's far terrain has one pixel shader of its own, not among the ground's (D241).
  return mode != '0' && (GroundKind(pixel_shader_hash) != 0 || pixel_shader_hash == 0x0CA42FB2B62FA692ull);
}

namespace {
// The rotation's basis for a direction: its columns the direction itself (toward the light), the horizontal to its
// right and the third.
void LightBasis(double azimuth, double elevation, double out[3][3]) {
  const double ce = std::cos(elevation), se = std::sin(elevation), ca = std::cos(azimuth), sa = std::sin(azimuth);
  const double f[3] = {ce * sa, se, ce * ca}, r[3] = {ca, 0.0, -sa}, u[3] = {-se * sa, ce, -se * ca};
  for (int i = 0; i < 3; ++i) out[i][0] = f[i], out[i][1] = r[i], out[i][2] = u[i];
}
bool Invert3(const double a[3][3], double inv[3][3]) {
  const double det = a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1]) - a[0][1] * (a[1][0] * a[2][2] - a[1][2] * a[2][0]) +
                     a[0][2] * (a[1][0] * a[2][1] - a[1][1] * a[2][0]);
  if (std::abs(det) < 1e-30) return false;
  inv[0][0] = (a[1][1] * a[2][2] - a[1][2] * a[2][1]) / det;
  inv[0][1] = (a[0][2] * a[2][1] - a[0][1] * a[2][2]) / det;
  inv[0][2] = (a[0][1] * a[1][2] - a[0][2] * a[1][1]) / det;
  inv[1][0] = (a[1][2] * a[2][0] - a[1][0] * a[2][2]) / det;
  inv[1][1] = (a[0][0] * a[2][2] - a[0][2] * a[2][0]) / det;
  inv[1][2] = (a[0][2] * a[1][0] - a[0][0] * a[1][2]) / det;
  inv[2][0] = (a[1][0] * a[2][1] - a[1][1] * a[2][0]) / det;
  inv[2][1] = (a[0][1] * a[2][0] - a[0][0] * a[2][1]) / det;
  inv[2][2] = (a[0][0] * a[1][1] - a[0][1] * a[1][0]) / det;
  return true;
}
// Battlefield 1943's shadow pass (runs shad1 and shad2, Wake Island): a 1024 x 1024 depth target with no colour.
bool IsShadowPass(const uint32_t* regs) {
  return regs[0x2082] == 0x04000400 && (regs[0x2000] & 0x3FFF) == 0x410 && regs[0x2001] == 0;
}
}  // namespace

void DrawPath::SetOutdoorLight(const OutdoorLight& light) {
  outdoor_light_ = light;
  // The turn once a frame, before its first draw: within a frame the casters and what receives their shadows must
  // get the same one (this is called before every draw).
  const uint64_t frame = device_->frames_presented();
  if (frame == shadow_turn_frame_ && shadow_turn_frame_valid_) return;
  shadow_turn_frame_ = frame, shadow_turn_frame_valid_ = true;
  LatchShadowTurn();
}

// The game's shadows turned to another sun (14 Nov 2026, "Yes, move the sun"). What the game does (run shad2): three
// cascades (on Wake Island 28, 79 and 370 m wide), each drawn in turn into the shadow pass's target with a clip
// matrix L (world to clip, orthographic, in the casters' c0 to c3, as it is or times the object's world matrix), and
// what receives shadows gets diag(0.5, -0.5, 1) L of each in its vertex shader. Its shadows fall from a steeper sun
// than the one it shades with (Wake Island: 63 degrees up against 35).
//
// For a sun elsewhere the world is turned about a pivot p near the camera before the game's matrix: L' = L M with
// M x = p + R (x - p), R taking the new direction of the light to the game's. In clip space that is one matrix for
// a cascade, C = T(q) A R A^-1 T(-q) with A the linear part of L and q = L p, so L' = C L: with the pivot chosen by
// its clip coordinates (the cascade's middle, at the camera's depth of the last frame) C needs nothing of this
// frame's, and the casters' matrices (C times theirs) and the receivers' (diag C diag^-1 times theirs) stay each
// other's exactly. The game still chooses what casts shadows for its own sun: what it leaves out casts none.
// D239: the sky's sun given to the game's own shadow setup (ShadowSourceDirection, the game side's hook): what it needs
// of the latched light, and until when the game is being fed (the turn then stays off).
namespace {
std::mutex g_sun_source_mutex;
struct SunSource {
  bool valid = false;
  double sun_azimuth = 0, sun_elevation = 0, steep = 0, light_azimuth = 0, light_elevation = 0;
} g_sun_source;
std::atomic<int64_t> g_sun_source_fed_until{0};
int64_t SunSourceNow() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
}  // namespace

bool ShadowSourceDirection(const float game_ray[3], float out_ray[3]) {
  SunSource s;
  {
    std::lock_guard lock(g_sun_source_mutex);
    s = g_sun_source;
  }
  if (!s.valid) return false;
  const double kPi = 3.14159265358979;
  // The game's own shadow ray points from the sun to the ground: its sun is the other way.
  const double from[3] = {-game_ray[0], -game_ray[1], -game_ray[2]};
  const double len = std::sqrt(from[0] * from[0] + from[1] * from[1] + from[2] * from[2]);
  if (!(len > 1e-6)) return false;
  const double shadow_elevation = std::asin(std::clamp(from[1] / len, -1.0, 1.0));
  const double shadow_azimuth = std::atan2(from[0], from[2]);
  // As the turn did (D181): the shadows keep the game's lead over its light, between 40 and 75 degrees up, steep in rain;
  // round to the sky's sun.
  double elevation = std::clamp(shadow_elevation + (s.sun_elevation - s.light_elevation), 40.0 * kPi / 180.0, 75.0 * kPi / 180.0);
  elevation += (80.0 * kPi / 180.0 - elevation) * std::clamp(s.steep, 0.0, 1.0);
  const double azimuth = shadow_azimuth + std::remainder(s.sun_azimuth - s.light_azimuth, 2.0 * kPi);
  const double ce = std::cos(elevation);
  out_ray[0] = float(-ce * std::sin(azimuth));
  out_ray[1] = float(-std::sin(elevation));
  out_ray[2] = float(-ce * std::cos(azimuth));
  g_sun_source_fed_until.store(SunSourceNow() + 500, std::memory_order_relaxed);
  return true;
}

void DrawPath::LatchShadowTurn() {
  shadow_turn_.on = false;
  shadow_turn_.dir[3] = 0.0f;  // 1 once the direction is set
  const OutdoorLight& light = outdoor_light_;
  {  // D239: what the game's shadow setup needs for the sky's sun (ShadowSourceDirection)
    std::lock_guard lock(g_sun_source_mutex);
    g_sun_source.valid = light.on && light.turn && game_light_dir_valid_ && REXCVAR_GET(native_x_renderer_sun_source);
    if (g_sun_source.valid) {
      const double d[3] = {game_light_dir_[0], game_light_dir_[1], game_light_dir_[2]};
      const double len = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
      g_sun_source.valid = len > 1e-9;
      if (g_sun_source.valid) {
        g_sun_source.light_elevation = std::asin(std::clamp(d[1] / len, -1.0, 1.0));
        g_sun_source.light_azimuth = std::atan2(d[0], d[2]);
        g_sun_source.sun_azimuth = light.azimuth, g_sun_source.sun_elevation = light.elevation;
        g_sun_source.steep = light.steep;
      }
    }
  }
  // While the game is fed the sky's sun its shadows fall from it already: nothing to turn, only the light's direction.
  if (light.on && light.turn && SunSourceNow() < g_sun_source_fed_until.load(std::memory_order_relaxed)) {
    const double ce = std::cos(light.elevation);
    shadow_turn_.dir[0] = float(ce * std::sin(light.azimuth));
    shadow_turn_.dir[1] = float(std::sin(light.elevation));
    shadow_turn_.dir[2] = float(ce * std::cos(light.azimuth));
    shadow_turn_.dir[3] = 1.0f;
    return;
  }
  if (!light.on || !light.turn || !seen_shadow_valid_ || !seen_camera_valid_ || !game_light_dir_valid_) return;
  const double kPi = 3.14159265358979;
  auto angles = [](const double d[3], double& azimuth, double& elevation) {
    const double len = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    if (len < 1e-12) return false;
    elevation = std::asin(std::clamp(d[1] / len, -1.0, 1.0));
    azimuth = std::atan2(d[0], d[2]);
    return true;
  };
  double clip[3][3][4];
  for (int i = 0; i < 3; ++i)
    for (int c = 0; c < 4; ++c) {
      clip[i][0][c] = 2.0 * seen_shadow_[i][0][c];
      clip[i][1][c] = -2.0 * seen_shadow_[i][1][c];
      clip[i][2][c] = seen_shadow_[i][2][c];
    }
  // Where the game's shadows fall from: what the first cascade's x and y do not see.
  const double* x = clip[0][0];
  const double* y = clip[0][1];
  double from[3] = {x[1] * y[2] - x[2] * y[1], x[2] * y[0] - x[0] * y[2], x[0] * y[1] - x[1] * y[0]};
  if (from[1] < 0.0) from[0] = -from[0], from[1] = -from[1], from[2] = -from[2];
  const double game_light[3] = {game_light_dir_[0], game_light_dir_[1], game_light_dir_[2]};
  double shadow_az, shadow_el, light_az, light_el;
  if (!angles(from, shadow_az, shadow_el) || !angles(game_light, light_az, light_el)) return;
  {  // NXR_SHADOW_LOG: the game's own shadow and light directions, every 600 frames (D239 research)
    static uint64_t dir_said_at = 0;
    static const bool log = std::getenv("NXR_SHADOW_LOG") != nullptr;
    if (log && device_->frames_presented() >= dir_said_at + 600) {
      dir_said_at = device_->frames_presented();
      REXLOG_INFO("[native_x_renderer] shadow log: the game's shadows from {:.1f} up, azimuth {:.1f}; its light from {:.1f}, "
                  "{:.1f}", shadow_el * 57.29578, shadow_az * 57.29578, light_el * 57.29578, light_az * 57.29578);
    }
  }
  double turn_az = std::remainder(double(light.azimuth) - light_az, 2.0 * kPi);
  double turn_el = double(light.elevation) - light_el;
  // D218: from 60 to 150 m over the ground or the sea the turn fades out, and higher up the shadows fall as the game
  // casts them (the user, 19 Nov 2026, from a Corsair's chase view a few hundred metres over Wake Island: "the ground
  // shadows dislocate from their objects and follow the plane camera"; not reproduced from parked or gliding
  // cameras on the four maps, runs hs_* and vote_*). The game chooses what casts shadows, and fits its cascades, for
  // its own sun; seen from high up, its own direction is the one that always matches them. The light on what is lit
  // stays the sky's sun's. On foot, on a deck or a roof and in low flight nothing changes.
  {
    double keep = 1.0;
    if (!std::isnan(sea_level_)) {
      float floor_height = sea_level_, ground_here = 0.0f;
      if (native_x_renderer::CameraGround(seen_camera_[0], seen_camera_[2], &ground_here))
        floor_height = std::max(floor_height, ground_here);
      const double t = std::clamp((double(seen_camera_[1] - floor_height) - 60.0) / 90.0, 0.0, 1.0);
      keep = 1.0 - t * t * (3.0 - 2.0 * t);
    }
    turn_az *= keep, turn_el *= keep;
    shadow_turn_keep_ = float(keep);
  }
  // The shading's direction always; the shadows only when they are turned at all (the game's own hour stays the
  // game's own picture to the last bit).
  const double ce = std::cos(light.elevation);
  shadow_turn_.dir[0] = float(ce * std::sin(light.azimuth));
  shadow_turn_.dir[1] = float(std::sin(light.elevation));
  shadow_turn_.dir[2] = float(ce * std::cos(light.azimuth));
  shadow_turn_.dir[3] = 1.0f;
  if (std::abs(turn_az) < 0.002 && std::abs(turn_el) < 0.002) return;
  // The shadows keep their lead over the light, but not flatter than 40 degrees (the cascades are only so deep)
  // and not steeper than 75 (at noon nothing would cast a shadow to see).
  double new_el = std::clamp(shadow_el + turn_el, 40.0 * kPi / 180.0, 75.0 * kPi / 180.0);
  new_el += (80.0 * kPi / 180.0 - new_el) * std::clamp(double(light.steep), 0.0, 1.0);
  double game_basis[3][3], new_basis[3][3], rotation[3][3];
  LightBasis(shadow_az, shadow_el, game_basis);
  LightBasis(shadow_az + turn_az, new_el, new_basis);
  for (int r = 0; r < 3; ++r)
    for (int c = 0; c < 3; ++c)
      rotation[r][c] = game_basis[r][0] * new_basis[c][0] + game_basis[r][1] * new_basis[c][1] + game_basis[r][2] * new_basis[c][2];
  const double d[3] = {0.5, -0.5, 1.0};
  // D205: the ground under the camera (the terrain's height map, asked a few frames ago, terrain.h): the pivot a metre
  // over it, never above the camera. Without an answer (no terrain seen, a level loading) the camera's depth as before.
  // NXR_SHADOW_PIVOT_CAMERA=1 (a diagnosis aid): the camera's depth, as before.
  static const bool pivot_camera = std::getenv("NXR_SHADOW_PIVOT_CAMERA") != nullptr;
  float ground = 0.0f;
  // Never under the sea (the height map is the terrain's, the sea floor too: 187.7 m under the US carrier's deck at
  // 230, run sh_dusk_ground), so a sea level must be known.
  const bool have_ground = !pivot_camera && !std::isnan(sea_level_) &&
                           native_x_renderer::CameraGround(seen_camera_[0], seen_camera_[2], &ground);
  // Within 20 m of the ground (on foot, on a deck or a roof, the ground under a deck being the sea 17 m down) the
  // camera's depth as before; from 20 to 40 m up it moves to the ground.
  const float floor_height = std::max(ground, sea_level_);
  const float up = seen_camera_[1] - floor_height;
  const float to_ground = std::clamp((up - 20.0f) / 20.0f, 0.0f, 1.0f);
  const float pivot_height = std::min(floor_height + 1.0f, seen_camera_[1]);
  const bool use_ground = have_ground && to_ground > 0.0f;
  {
    static uint64_t said_at = 0;
    static const bool log = std::getenv("NXR_SHADOW_LOG") != nullptr;
    if (log && device_->frames_presented() >= said_at + 600) {
      said_at = device_->frames_presented();
      REXLOG_INFO("[native_x_renderer] shadow log: the turn's pivot {} (the camera at {:.1f} {:.1f} {:.1f}); the turn kept "
                  "{:.2f} (D218)",
                  use_ground ? fmt::format("toward the ground, {:.1f} m, by {:.2f}", pivot_height, to_ground)
                             : std::string("at the camera's depth"),
                  seen_camera_[0], seen_camera_[1], seen_camera_[2], shadow_turn_keep_);
    }
  }
  for (int i = 0; i < 3; ++i) {
    double a[3][3], inv[3][3], ar[3][3], g[3][3];
    for (int r = 0; r < 3; ++r)
      for (int c = 0; c < 3; ++c) a[r][c] = clip[i][r][c];
    if (!Invert3(a, inv)) return;
    for (int r = 0; r < 3; ++r)
      for (int c = 0; c < 3; ++c) ar[r][c] = a[r][0] * rotation[0][c] + a[r][1] * rotation[1][c] + a[r][2] * rotation[2][c];
    for (int r = 0; r < 3; ++r)
      for (int c = 0; c < 3; ++c) g[r][c] = ar[r][0] * inv[0][c] + ar[r][1] * inv[1][c] + ar[r][2] * inv[2][c];
    double depth = clip[i][2][0] * seen_camera_[0] + clip[i][2][1] * seen_camera_[1] + clip[i][2][2] * seen_camera_[2] +
                   clip[i][2][3];
    // D205: the pivot on the ground, where the cascade's middle line meets it, not at the camera's depth (the user,
    // 19 Nov 2026: flying over buildings "their shadows gets skewed or stuck to the players camera ... and project over
    // the terrain as you fly"). From a plane the camera's depth is a point in the air: the turned cascades then cover
    // other ground than the game chose its casters for, and the buildings cast nothing (run sh_fly_true: the airfield's
    // houses without shadows 60 m up, with them as the game turns them, sh_fly_false). On the ground the two are a
    // metre or two apart. The middle line is clip x = y = 0; its height at clip depth z is linear in z.
    if (use_ground) {
      const double t0 = clip[i][0][3], t1 = clip[i][1][3], t2 = clip[i][2][3];
      if (std::abs(inv[1][2]) > 1e-9) {
        const double at = t2 + (double(pivot_height) + inv[1][0] * t0 + inv[1][1] * t1) / inv[1][2];
        if (std::isfinite(at)) depth += (at - depth) * double(to_ground);
      }
    }
    // The turned depth is put about the map's middle and halved (D181): the game keeps the camera near the far end of
    // each cascade's depth (Wake Island's deck: 0.93 of the first's 167 m), where its own sun needs no more, and the
    // turn tilts the depth across the map (up to a third of the range in the widest cascade): the ground and what
    // stands on it then left the map's depth on one side of the view or another, and its shadows went or all of it
    // was in shadow, by where the camera looked. The casters' and the receivers' depths get the same change.
    const double kDepthScale = 0.5;
    for (int c = 0; c < 3; ++c) g[2][c] *= kDepthScale;
    for (int r = 0; r < 3; ++r) {
      const double move = (r == 2 ? 0.5 : 0.0) - g[r][2] * depth;
      for (int c = 0; c < 3; ++c) {
        shadow_turn_.caster[i][r][c] = float(g[r][c]);
        shadow_turn_.receiver[i][r][c] = float(g[r][c] * d[r] / d[c]);
        shadow_turn_.inverse[i][r][c] = float(inv[r][c]);
      }
      shadow_turn_.caster[i][r][3] = float(move);
      shadow_turn_.receiver[i][r][3] = float(move * d[r]);
    }
  }
  shadow_turn_.on = true;
  {
    static const bool log = std::getenv("NXR_SHADOW_LOG") != nullptr;
    static uint64_t said_at = 0;
    if (log && device_->frames_presented() >= said_at + 1200) {
      said_at = device_->frames_presented();
      for (int i = 0; i < 3; ++i) {
        auto norm = [&](int r) { return std::sqrt(clip[i][r][0] * clip[i][r][0] + clip[i][r][1] * clip[i][r][1] + clip[i][r][2] * clip[i][r][2]); };
        const double cz = clip[i][2][0] * seen_camera_[0] + clip[i][2][1] * seen_camera_[1] + clip[i][2][2] * seen_camera_[2] + clip[i][2][3];
        const double cx = clip[i][0][0] * seen_camera_[0] + clip[i][0][1] * seen_camera_[1] + clip[i][0][2] * seen_camera_[2] + clip[i][0][3];
        const double cy = clip[i][1][0] * seen_camera_[0] + clip[i][1][1] * seen_camera_[1] + clip[i][1][2] * seen_camera_[2] + clip[i][1][3];
        REXLOG_INFO("[native_x_renderer] shadow log: cascade {}: {:.1f} m across, {:.1f} m high, {:.1f} m deep; the camera at clip "
                    "{:.3f} {:.3f} {:.3f}; turned z row {:.4f} {:.4f} {:.4f}", i, 2.0 / norm(0), 2.0 / norm(1), 1.0 / norm(2), cx, cy, cz,
                    shadow_turn_.caster[i][2][0], shadow_turn_.caster[i][2][1], shadow_turn_.caster[i][2][2]);
      }
    }
  }
  static bool said = false;
  if (!said) {
    said = true;
    REXLOG_INFO("[native_x_renderer] outdoor light: the game's shadows fall from {:.1f} degrees up, azimuth {:.1f}; its "
                "light from {:.1f}, {:.1f}; turned by {:.1f} around and {:.1f} up",
                shadow_el * 180.0 / kPi, shadow_az * 180.0 / kPi, light_el * 180.0 / kPi, light_az * 180.0 / kPi,
                turn_az * 180.0 / kPi, turn_el * 180.0 / kPi);
  }
}

// The outdoor light's constants of a draw's shader, changed in its uploaded constants (SetOutdoorLight): the
// colours multiplied, the direction replaced, the shadow pass's and the shadow receivers' matrices turned. The
// values are read from the register file: the mapped buffer is slow to read back.
void DrawPath::ApplyOutdoorLight(uint64_t shader_hash, uint32_t stage, const uint32_t* regs, uint32_t first,
                                 const uint64_t* float_bitmap, uint8_t* mapped) {
  auto used = [&](uint32_t reg) { return reg < 255 && (float_bitmap[reg >> 6] & (uint64_t(1) << (reg & 63))); };
  if (!stage) draw_shadow_valid_ = false;
  // perf-1219 (D2106): what this function asks of the shader's hash, found once a shader and stage: which of the special
  // cases' lists below it is in, and its row of the light table (1,042 rows, a binary search). Each draw asked again,
  // up to four times (both stages, and the planar copy's): some forty compares and the search, 2% of the render
  // thread (run pi_reborn). The tests below are the same, in the same order, on these bits.
  enum : uint32_t {
    kFactRow = 0xFFFFu,  // the light table's row + 1 (0: not listed for this stage)
    kFactGlass = 1u << 16,
    kFactSkyTint = 1u << 17,
    kFactFlash = 1u << 18,
    kFactParticle = 1u << 19,
    kFactWash = 1u << 20,
    kFactSea = 1u << 21,
  };
  uint32_t facts;
  {
    auto [slot, fresh] = light_facts_[stage ? 1 : 0].FindOrInsert(shader_hash);
    if (fresh) {
      const uint64_t h = shader_hash;
      uint32_t f = 0;
      if (h == 0xA98B19DAA168DDAEull || h == 0x5FD03DF368EEF02Eull) f |= kFactGlass;
      if (h == 0x8ABF56776060E64Cull || h == 0xE059F66662ECF0A4ull || h == 0x471C5A0705715DB7ull ||
          h == 0x10FA030CD9308DE2ull || h == 0xE20CB2628975A77Dull || h == 0x1CE8C9384750D860ull ||
          h == 0x062964B870D68445ull || h == 0x1106AB346E573399ull)
        f |= kFactSkyTint;
      if (h == 0x0F79C07341B8A6DAull || h == 0x2787E655836200FEull || h == 0x56764E04420DC7EFull ||
          h == 0x66C95D39154FF344ull || h == 0x92E4718A17BA7DE8ull || h == 0xCB44050787464809ull ||
          h == 0xDE60E17F72CE8181ull || h == 0xE20CB2628975A77Dull)
        f |= kFactParticle | kFactFlash;
      if (h == 0x1AA831CDF5B75782ull || h == 0xCECF4C44CCC81788ull) f |= kFactFlash;
      if (h == 0xEE301688055DFECBull || h == 0x3206097F1E8CC042ull) f |= kFactWash;
      if (h == 0x60BD629ABC6BFCFCull || h == 0xBEAD02FECCE1E2EAull || h == 0x2715129AEB1C7AE7ull ||
          h == 0xED75062BA2E66F5Dull || h == 0xC7F420106FAD9628ull || h == 0xFEFCD04010C7CA86ull ||
          h == 0x1139C2856EADF277ull || h == 0xF819F26C2C47D01Bull)
        f |= kFactSea;
      const LightRegisters* end = std::end(kLightRegisters);
      const LightRegisters* row = std::lower_bound(std::begin(kLightRegisters), end, h,
                                                   [](const LightRegisters& a, uint64_t x) { return a.hash < x; });
      if (row != end && row->hash == h && row->pixel == stage) f |= uint32_t(row - std::begin(kLightRegisters)) + 1;
      static_assert(std::size(kLightRegisters) < kFactRow, "the light table's rows fit the facts' low bits");
      slot = f;
    }
    facts = slot;
  }
  // NXR_WEAPON_DUMP=<seconds> (a diagnosis aid, 19 Nov 2026: do the shadows and the day's light reach the first
  // person arms and gun?): on two frames from that many seconds after the first draw, each stage of every draw
  // ClassifyWeapon takes for the weapon's: its shader, its light table row, and the float constants c0 to c11 (where
  // the game's shadow receivers keep their three cascades' transforms).
  if (WeaponDumpAt() >= 0.0 && weapon_draw_) {
    static const auto since = std::chrono::steady_clock::now();
    static uint64_t first_frame = 0;
    const uint64_t now_frame = device_->frames_presented();
    if (std::chrono::duration<double>(std::chrono::steady_clock::now() - since).count() >= WeaponDumpAt()) {
      if (!first_frame) first_frame = now_frame;
      if (now_frame < first_frame + 2) {
        const LightRegisters* end = std::end(kLightRegisters);
        const LightRegisters* row = std::lower_bound(std::begin(kLightRegisters), end, shader_hash,
                                                     [](const LightRegisters& a, uint64_t h) { return a.hash < h; });
        const bool listed = row != end && row->hash == shader_hash && row->pixel == stage;
        std::string line = fmt::format("[native_x_renderer] weapon draw: frame {} {} {:016X} table {}", now_frame,
                                       stage ? "PS" : "VS", shader_hash,
                                       listed ? fmt::format("dir {} key {} shadow {}", row->dir, row->key, row->shadow)
                                              : std::string("none"));
        for (uint32_t reg = 0; reg < 12; ++reg) {
          if (!used(reg)) continue;
          float f[4];
          std::memcpy(f, &regs[first + (reg << 2)], sizeof(f));
          line += fmt::format(" c{}=({:.4f} {:.4f} {:.4f} {:.2f})", reg, f[0], f[1], f[2], f[3]);
        }
        REXLOG_INFO("{}", line);
      }
    }
  }
  auto at = [&](uint32_t reg) {
    uint32_t index = uint32_t(std::popcount(float_bitmap[reg >> 6] & ((uint64_t(1) << (reg & 63)) - 1)));
    for (uint32_t i = 0; i < (reg >> 6); ++i) index += uint32_t(std::popcount(float_bitmap[i]));
    return mapped + size_t(index) * 16;
  };
  // Three rows of a matrix (three registers from `reg`) multiplied from the left by a 3 x 4 one, its fourth row
  // 0, 0, 0, 1 as the rows' own.
  auto turn = [&](uint32_t reg, const float by[3][4]) {
    float rows[3][4], out[4];
    std::memcpy(rows, &regs[first + (reg << 2)], sizeof(rows));
    for (uint32_t r = 0; r < 3; ++r) {
      if (!used(reg + r)) continue;
      for (int c = 0; c < 4; ++c) out[c] = by[r][0] * rows[0][c] + by[r][1] * rows[1][c] + by[r][2] * rows[2][c];
      out[3] += by[r][3];
      std::memcpy(at(reg + r), out, sizeof(out));
    }
  };
  // A caster in the shadow pass: its clip matrix is in c0 to c3 (viewProjMatrix or worldViewProjMatrix in every
  // shader of the pass). Its cascade is the one whose linear part leaves a rotation with one scale of the matrix's.
  if (!stage && shadow_turn_.on && IsShadowPass(regs) && used(0) && used(1) && used(2)) {
    float rows[3][4];
    std::memcpy(rows, &regs[first], sizeof(rows));
    int best = -1;
    float best_error = 0.05f;
    for (int i = 0; i < 3; ++i) {
      float w[3][3], scale = 0.0f, error = 0.0f;
      for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) {
          w[r][c] = shadow_turn_.inverse[i][r][0] * rows[0][c] + shadow_turn_.inverse[i][r][1] * rows[1][c] +
                    shadow_turn_.inverse[i][r][2] * rows[2][c];
          scale += w[r][c] * w[r][c];
        }
      scale /= 3.0f;
      if (scale < 1e-12f) continue;
      for (int r = 0; r < 3; ++r)
        for (int c = r; c < 3; ++c) {
          const float dot = (w[r][0] * w[c][0] + w[r][1] * w[c][1] + w[r][2] * w[c][2]) / scale;
          error = std::max(error, std::abs(dot - (r == c ? 1.0f : 0.0f)));
        }
      if (error < best_error) best_error = error, best = i;
    }
    if (best >= 0) turn(0, shadow_turn_.caster[best]);
    {  // NXR_SHADOW_LOG (a developer's check): the casters no cascade was found for (they are drawn unturned)
      static const bool log = std::getenv("NXR_SHADOW_LOG") != nullptr;
      static std::map<uint64_t, uint32_t> missed;
      static uint64_t turned = 0, said_at = 0;
      if (log) {
        if (best < 0) ++missed[shader_hash];
        else ++turned;
        const uint64_t frame = device_->frames_presented();
        if (frame >= said_at + 1200) {
          said_at = frame;
          std::string line;
          for (const auto& [h, n] : missed) line += fmt::format(" {:016X}x{}", h, n);
          REXLOG_INFO("[native_x_renderer] shadow log: {} casters turned; not turned:{}", turned, line.empty() ? " none" : line);
          REXLOG_INFO("[native_x_renderer] shadow log: last unmatched rows {:.4f} {:.4f} {:.4f} {:.2f} | {:.4f} {:.4f} {:.4f} {:.2f} | "
                      "{:.4f} {:.4f} {:.4f} {:.2f}", last_miss_[0], last_miss_[1], last_miss_[2], last_miss_[3], last_miss_[4],
                      last_miss_[5], last_miss_[6], last_miss_[7], last_miss_[8], last_miss_[9], last_miss_[10], last_miss_[11]);
          missed.clear(), turned = 0;
        }
        if (best < 0) std::memcpy(last_miss_, rows, sizeof(last_miss_));
      }
    }
    return;
  }
  // The game's painted sky by the hour: its dome, the dome's half size copy, the tint over it and its cloud sprites
  // (the shaders SetSkipGameSky names) each scale their colour by colorScale, pixel constant 0.
  // The breakable window glass (the material shaders_beach/glass/glass_t01: the air tower, guard towers, factory,
  // warehouse, lighthouse; the user, 17 Nov 2026: "any building with a breakable glass window" reflects daylight at
  // night): its two shaders take no outdoor light at all. Each reflects a cube map of a day's sky (sampler_Texture19)
  // with a dirt texture and multiplies the colour by colorScale.x, pixel constant 0, and nothing else (the
  // disassembly of A98B19DAA168DDAE; alpha, the pane's see-through, is not scaled): that x dimmed as D182's.
  if (stage && outdoor_light_.on && (facts & kFactGlass) && used(0)) {
    float v[4];
    std::memcpy(v, &regs[first], sizeof(v));
    // D191: none of the day's cube map while the renderer reflects on the glass itself (its colour is that alone).
    v[0] *= own_glass_reflection_ ? 0.0f : SkyReflectionLeft(outdoor_light_.painted);
    std::memcpy(at(0), v, sizeof(v));
    return;
  }
  // D912: and the other maps' tints (D179, D201): Guadalcanal's 1CE8C9384750D860 and its variant on frames with an
  // effect 062964B870D68445, Iwo Jima's and Coral Sea's 1106AB346E573399. Each draws the whole sky over the dome,
  // opaque, its colour times colorScale.x (their disassembly, run gsky4: mul oC0.xyz1, r0.xyzz, c0.xxxx), as the dome
  // does. Left out, with the renderer's sky off and day and night on (a server's Weather off, D254), the dome was
  // dimmed for the night under them and those maps showed a daylit painted sky over the dark ground at 23 h.
  if (stage && outdoor_light_.on && outdoor_light_.game_sky && (facts & kFactSkyTint) && used(0)) {
    float v[4];
    std::memcpy(v, &regs[first], sizeof(v));
    v[0] *= outdoor_light_.painted[0], v[1] *= outdoor_light_.painted[1], v[2] *= outdoor_light_.painted[2];
    std::memcpy(at(0), v, sizeof(v));
    return;
  }
  // D1201 (Reduce flashing lights): what the effects add, their own light (muzzle flashes, explosions' fire and flash,
  // tracers, sparks), at 55% (Reduced) or 30% (Minimal). The particle shaders of D195 below with additive blending, the
  // muzzle flash on foot (1AA831CDF5B75782) and a plane's guns (CECF4C44CCC81788, D834). What they blend over the
  // picture (smoke, dust) is left to D195. Off: one compare per draw.
  if (stage && (facts & kFactFlash) && used(0) && FlashLevel() > 0) {
    const uint32_t blend = regs[rg::XE_GPU_REG_RB_BLENDCONTROL0];
    if (((blend >> 8) & 0x1F) == 1) {  // ONE: light of its own
      float v[4];
      std::memcpy(v, &regs[first], sizeof(v));
      const float k = FlashLevel() == 2 ? 0.30f : 0.55f;
      v[0] *= k, v[1] *= k, v[2] *= k;
      std::memcpy(at(0), v, sizeof(v));
      return;
    }
  }
  // D195: the effects (the user, 18 Nov 2026: "Explosion, bullet, water traversal (running through the water) and
  // smoke effects are lit from the map's default lighting, resulting in them looking blinding white at night and in
  // the storm"). The game's particle shaders take no outdoor light: their light is in their colour, made for the day.
  // They are the pixel shaders with colorScale (c0) and the depth buffer (soft particles) and no outdoor light, the
  // same on every level (tools/light_constants.py's tables; the sky's dome, its half size copy and the painted cloud
  // sprites, which share the signature, are dealt with above). What they blend over the picture (smoke, dust, spray)
  // takes the light the sky gives now: colorScale's colour times a mix of the sun's (a third) and the sky's (two
  // thirds) light; what they add (fire, flashes, tracers: their own light) is left as it is.
  // D672: the renderer's own sky is about three times as bright as the game's (native_x_renderer_sky_exposure), so the
  // smoke the game made white against its sky was as bright as ours and the trails ended a short way from the gun. By
  // day it is brightened with it; by night, when that sky is dark, not. Not at the output's size: the boats' wakes
  // (D311) share E20CB2628975A77D.
  const bool with_sky = skip_game_sky_ && !draw_output_sized_;
  if (stage && (outdoor_light_.on || with_sky) && (facts & kFactParticle) && used(0)) {
    const uint32_t blend = regs[rg::XE_GPU_REG_RB_BLENDCONTROL0];
    const uint32_t src = blend & 0x1F, dst = (blend >> 8) & 0x1F;
    const bool adds = dst == 1;                 // ONE: light of its own
    const bool over = !(src == 1 && dst == 0);  // blended at all
    if (over && !adds) {
      float v[4];
      std::memcpy(v, &regs[first], sizeof(v));
      float light[3] = {1.0f, 1.0f, 1.0f};
      if (outdoor_light_.on)
        for (int c = 0; c < 3; ++c)
          light[c] = std::clamp(0.35f * outdoor_light_.key[c] + 0.65f * outdoor_light_.sky[c], 0.0f, 1.5f);
      float gain = 1.0f;
      if (with_sky) {  // whole from a third of the day's light up (chosen)
        const float day = std::clamp((0.2126f * light[0] + 0.7152f * light[1] + 0.0722f * light[2]) * 3.0f, 0.0f, 1.0f);
        gain += (float(REXCVAR_GET(native_x_renderer_effects_sky_light)) - 1.0f) * day;
      }
      for (int c = 0; c < 3; ++c) v[c] *= light[c] * gain;
      std::memcpy(at(0), v, sizeof(v));
    }
    return;
  }
  // D313: the beach's wash (D312: EE301688055DFECB on Wake Island and Guadalcanal, 3206097F1E8CC042 on Iwo Jima and
  // Coral Sea) takes no outdoor light either: its colour is colorScale (c0) times its foam sheets, made for the day,
  // so at night it was a bright line on the dark sand (the user, 7 Dec 2026: "the wakes are too bright at night").
  // It is the sea's foam washed up the sand, so it takes the sea's light (D245, D295: one factor, 1 by day, the hour's
  // and the clouds' below), the foam out on the water's; with the sea's own light off, the effects' mix above.
  if (stage && outdoor_light_.on && (facts & kFactWash) && used(0)) {
    float by[3];
    if (REXCVAR_GET(native_x_renderer_sea_game_light)) {
      const float* k = outdoor_light_.key;
      by[0] = by[1] = by[2] = outdoor_light_.sea >= 0.0f
                                  ? std::min(outdoor_light_.sea, 1.0f)
                                  : std::clamp(0.2126f * k[0] + 0.7152f * k[1] + 0.0722f * k[2], 0.0f, 1.0f);
    } else {
      for (int c = 0; c < 3; ++c)
        by[c] = std::clamp(0.35f * outdoor_light_.key[c] + 0.65f * outdoor_light_.sky[c], 0.0f, 1.5f);
    }
    float v[4];
    std::memcpy(v, &regs[first], sizeof(v));
    v[0] *= by[0], v[1] *= by[1], v[2] *= by[2];
    std::memcpy(at(0), v, sizeof(v));
    return;
  }
  const bool listed = (facts & kFactRow) != 0;
  const LightRegisters* r = listed ? &kLightRegisters[(facts & kFactRow) - 1] : nullptr;
  // D218: a vertex shader the light table does not list (its runtime name cannot be made from the game's files, only
  // recorded in a run: those seen only from the air were missing) that receives the sun's shadows still gets the
  // turn. The user, 19 Nov 2026: "the ground shadows dislocate from their objects and follow the plane camera" (from a
  // plane over Wake Island: the island's shadows out on the sea). Such a receiver read the turned map with the game's
  // own transforms, so what it showed of it was in the wrong place, and moved as the cascades follow the camera. Every
  // receiver of a frame gets the same three transforms: this frame's, as a listed receiver got them, are looked for
  // among its constants (the exact values, all three cascades' rows at +0, +4, +8); where they are is kept for that
  // shader, and turned from then on (the turn is in the cascades' clip space, right with an object's own matrix in
  // them too).
  static const bool unlisted_off = std::getenv("NXR_SHADOW_UNLISTED_OFF") != nullptr;  // (a diagnosis aid: as before)
  if (!stage && shadow_turn_.on && !(listed && r->shadow < 245) && !unlisted_off) {
    uint32_t reg = 255;
    if (auto it = unlisted_receivers_.find(shader_hash); it != unlisted_receivers_.end()) {
      reg = it->second;
    } else if (frame_shadow_frame_ == device_->frames_presented()) {
      for (uint32_t q = 0; q + 10 < 255 && reg == 255; ++q) {
        if (!used(q) || std::memcmp(&regs[first + (q << 2)], frame_shadow_[0][0], 16) != 0) continue;
        bool all = true;
        for (uint32_t i = 0; i < 3 && all; ++i)
          for (uint32_t row = 0; row < 3 && all; ++row)
            all = used(q + 4 * i + row) && std::memcmp(&regs[first + ((q + 4 * i + row) << 2)], frame_shadow_[i][row], 16) == 0;
        if (all) reg = q;
      }
      if (reg != 255) {
        unlisted_receivers_[shader_hash] = reg;
        REXLOG_INFO("[native_x_renderer] shadows: a receiver the light table does not list, vertex shader {:016X}: its "
                    "cascades' transforms at c{}, turned from now on (D218)", shader_hash, reg);
      }
    }
    if (reg != 255 && used(reg) && used(reg + 8u))
      for (uint32_t i = 0; i < 3; ++i) turn(reg + 4 * i, shadow_turn_.receiver[i]);
  }
  if (!listed) return;
  if (stage && used(r->dir)) {
    std::memcpy(game_light_dir_, &regs[first + (uint32_t(r->dir) << 2)], sizeof(game_light_dir_));
    game_light_dir_valid_ = true;
    // NXR_SHADOW_LOG: the game's light direction as its shader got it, its bits (research, D239: where the game keeps
    // it, to give it the sky's sun at the source).
    // (Read once: getenv walks the environment block, and this runs at every lit draw: 14 % of the renderer's thread
    // while unset, D247.)
    static const bool shadow_log = std::getenv("NXR_SHADOW_LOG") != nullptr;
    static bool said_dir = false;
    if (!said_dir && shadow_log) {
      said_dir = true;
      uint32_t bits[3];  // the direction's three floats (it read a fourth past the array before)
      static_assert(sizeof(bits) == sizeof(game_light_dir_));
      std::memcpy(bits, game_light_dir_, sizeof(bits));
      REXLOG_INFO("[native_x_renderer] shadow log: the game's light direction {:.5f} {:.5f} {:.5f} (bits {:08X} {:08X} "
                  "{:08X})", game_light_dir_[0], game_light_dir_[1], game_light_dir_[2], bits[0], bits[1], bits[2]);
    }
  }
  // The cascades' transforms and the camera's place are taken together from one draw (its vertex shader's and its
  // pixel shader's): the first person weapon's are in a space of its own with the camera at 0, and a pair from
  // two spaces put the pivot hundreds of metres off (runs sun3 to sun8: the shadows gone).
  // The camera's place in the world, from any lit draw of the world's (not the first person weapon's, whose camera is
  // at 0): kept for a view with no terrain in it (WorldCamera).
  if (stage && used(r->camera)) {
    float eye[3];
    std::memcpy(eye, &regs[first + (uint32_t(r->camera) << 2)], sizeof(eye));
    if (std::abs(eye[0]) + std::abs(eye[1]) + std::abs(eye[2]) > 1.0f && std::isfinite(eye[0] + eye[1] + eye[2])) {
      std::memcpy(world_camera_, eye, sizeof(world_camera_));
      world_camera_frame_ = device_->frames_presented(), world_camera_valid_ = true;
    }
  }
  if (stage && used(r->camera) && draw_shadow_valid_) {
    std::memcpy(seen_camera_, &regs[first + (uint32_t(r->camera) << 2)], sizeof(seen_camera_));
    std::memcpy(seen_shadow_, draw_shadow_, sizeof(seen_shadow_));
    seen_camera_valid_ = seen_shadow_valid_ = true;
    // The shadow map for the rain's cover, once a frame, from a draw of the world's (its camera is not at 0): the
    // transforms as this draw's vertex shader got them (turned, if the shadows are), the view when it is bound.
    const uint64_t frame = device_->frames_presented();
    if (shadow_map_.frame != frame &&
        std::abs(seen_camera_[0]) + std::abs(seen_camera_[1]) + std::abs(seen_camera_[2]) > 1.0f) {
      for (int i = 0; i < 3; ++i)
        for (int row = 0; row < 3; ++row)
          for (int col = 0; col < 4; ++col) {
            float v = draw_shadow_[i][row][col];
            if (shadow_turn_.on) {
              const float (*by)[4] = shadow_turn_.receiver[i];
              v = by[row][0] * draw_shadow_[i][0][col] + by[row][1] * draw_shadow_[i][1][col] +
                  by[row][2] * draw_shadow_[i][2][col] + (col == 3 ? by[row][3] : 0.0f);
            }
            shadow_map_.cascades[i][row][col] = v;
          }
      shadow_map_pending_ = true;
      UpdateSoftShadows();  // D197
    }
  }
  // What receives shadows: the three cascades' transforms, three rows each.
  if (!stage && r->shadow < 245 && used(r->shadow) && used(r->shadow + 4u) && used(r->shadow + 8u)) {
    for (uint32_t i = 0; i < 3; ++i)
      std::memcpy(draw_shadow_[i], &regs[first + ((uint32_t(r->shadow) + 4 * i) << 2)], sizeof(draw_shadow_[i]));
    draw_shadow_valid_ = true;
    std::memcpy(frame_shadow_, draw_shadow_, sizeof(frame_shadow_));  // D218
    frame_shadow_frame_ = device_->frames_presented();
    if (shadow_turn_.on)
      for (uint32_t i = 0; i < 3; ++i) turn(uint32_t(r->shadow) + 4 * i, shadow_turn_.receiver[i]);
  }
  // The wet weapon shines ("almost glass-like"): the sun's specular colour its shaders get is made stronger by how
  // wet it is (up to three times), on top of what the day's light makes of it.
  auto wet_shine = [&] {
    if (!stage || !(weapon_draw_ || vehicle_draw_) || !used(r->specular) || wet_count_ * wet_show_ <= 0.01f) return;
    float v[4];
    std::memcpy(v, at(r->specular), sizeof(v));
    const float more = 1.0f + 2.0f * wet_count_ * wet_show_;
    v[0] *= more, v[1] *= more, v[2] *= more;
    std::memcpy(at(r->specular), v, sizeof(v));
  };
  if (!outdoor_light_.on) {
    wet_shine();
    return;
  }
  auto scale = [&](uint8_t reg, const float* by) {
    if (!used(reg)) return;
    float v[4];
    std::memcpy(v, &regs[first + (uint32_t(reg) << 2)], sizeof(v));
    v[0] *= by[0], v[1] *= by[1], v[2] *= by[2];
    std::memcpy(at(reg), v, sizeof(v));
  };
  // D245: the sea as the game lights it (the user, 24 Nov 2026: "tune the water color closer to the SDK look at the
  // same time of day", then "I thought we already agreed on the game's sun for this"): Wake Island's open sea at 10:30
  // was (71, 125, 191) under the hour's light and reflected sky, the SDK's (18, 76, 109), and with the game's painted
  // sky alone (49, 103, 152) (runs sea4_w_ours, sea4_w_sdk, sea2_seasky0). Its light keeps the game's direction and
  // colours, all scaled by one factor, how bright the hour's sun is (its key colour's luminance, at most 1), and it
  // reflects the game's own painted sky as dimmed for the hour (SkyReflectionLeft).
  const bool sea_game = stage && IsSeaShader(shader_hash) && REXCVAR_GET(native_x_renderer_sea_game_light);
  float sea_by[3] = {1.0f, 1.0f, 1.0f};
  if (sea_game) {
    const float* k = outdoor_light_.key;
    // (D295: under the clouds as SkyLightUnderClouds has it: the sun's share and the sky's, not the key's alone.)
    const float g = outdoor_light_.sea >= 0.0f ? std::min(outdoor_light_.sea, 1.0f)
                                                : std::clamp(0.2126f * k[0] + 0.7152f * k[1] + 0.0722f * k[2], 0.0f, 1.0f);
    sea_by[0] = sea_by[1] = sea_by[2] = g;
  }
  scale(r->key, sea_game ? sea_by : outdoor_light_.key);
  scale(r->specular, sea_game ? sea_by : outdoor_light_.key);
  // Window glass, water and shiny metal reflect a cube map of a day's sky, times the specular constant's w (the
  // user, 17 Nov 2026: "Building windows with glass are reflecting daylight when it's night"): that w dimmed as the
  // game's painted sky is (the same picture of an afternoon), about a tenth of it left at night.
  if (r->envmap && used(r->specular)) {
    float v[4];
    std::memcpy(v, at(r->specular), sizeof(v));
    // D190: the sea's shaders (their water textures, sampler_Diffuse_Water2 with the depth and a distortion: two a
    // level) reflect nothing of the cube map while the renderer's own reflection is on (the fog pass's).
    const bool sea = (facts & kFactSea) != 0;  // (D2106: the eight sea shaders' hashes, in the facts)
    // D240: without it, the sea's cube map is the renderer's sky of the hour (SeaSkyView), already as dark as the
    // hour's sky: not dimmed for the hour, but 0.6 of it (whole, the sea by day was a pale glare of the horizon's
    // colour: run hz_after_1050).
    const float was = v[3], by = sea && own_sea_reflection_ ? 0.0f
                               : sea && sea_game           ? SkyReflectionLeft(outdoor_light_.painted)  // D245
                               : sea && own_sea_sky_       ? 0.6f
                                                           : SkyReflectionLeft(outdoor_light_.painted);
    v[3] *= by;
    std::memcpy(at(r->specular), v, sizeof(v));
    static uint64_t said_at = 0;
    if (device_->frames_presented() >= said_at + 3000) {
      said_at = device_->frames_presented();
      REXLOG_INFO("[native_x_renderer] a sky reflection (PS {:016X}): its strength {:.3f} times {:.3f}", shader_hash, was, by);
    }
  }
  wet_shine();
  scale(r->top, sea_game ? sea_by : outdoor_light_.sky);
  scale(r->bottom, sea_game ? sea_by : outdoor_light_.ground);
  if (shadow_turn_.dir[3] != 0.0f && used(r->dir) && !sea_game) {
    float v[4];
    std::memcpy(v, &regs[first + (uint32_t(r->dir) << 2)], sizeof(v));
    v[0] = shadow_turn_.dir[0], v[1] = shadow_turn_.dir[1], v[2] = shadow_turn_.dir[2];
    // D241: the ground's relief. Its tyre ruts, footprints and ripples are in its normal maps, drawn for the game's
    // own low sun (Wake Island: 35 degrees up); under the sky's sun at noon (65 degrees at 10:30) they flattened into
    // soft patches (the report: "certain terrain texture layers, like the vehicle tracks, disappear from the player
    // camera view"; RenderDoc, 24 Nov 2026: the SDK's frame and ours drew flag C's ground with the same textures,
    // samplers and constants but this one, and with the game's light ours had the ruts too). The ground's shaders
    // (the terrain's and the ground patches', bf_ground.inc) get a sun lower toward the game's light, at its own
    // azimuth, halfway down to it by default (native_x_renderer_ground_relief_strength), and its key colour stronger
    // by as much as flat ground lost: flat ground is lit as before. Its shadows stay the sky's sun's.
    const uint8_t ground_kind = stage && used(r->key) && REXCVAR_GET(native_x_renderer_ground_relief) ? GroundKind(shader_hash) : 0;
    if (ground_kind) {
      constexpr float kDeg = 0.0174532925f;
      const float up = std::clamp(v[1], -1.0f, 1.0f), across = std::sqrt(v[0] * v[0] + v[2] * v[2]);
      float cap = 35.0f * kDeg;
      if (game_light_dir_valid_)
        cap = std::clamp(std::asin(std::clamp(game_light_dir_[1], -1.0f, 1.0f)), 25.0f * kDeg, 50.0f * kDeg);
      const float elevation = std::asin(up);
      const float strength = std::clamp(float(REXCVAR_GET(native_x_renderer_ground_relief_strength)), 0.0f, 1.0f);
      // D244: the game's own sun the whole way, the terrain's hills too: their slopes turned from it darker, as in the
      // SDK (the user, 24 Nov 2026: "I liked the hills dark, it looks closer to the SDK renderer"; half way for the
      // terrain, native_x_renderer_ground_relief_terrain_weight 0.5, they were a tenth darker, runs gs2_w05, gs3_w05).
      const bool game_sun = REXCVAR_GET(native_x_renderer_ground_relief_game_sun) && game_light_dir_valid_;
      if (game_sun && elevation > cap) {
        // The game's own light that way, blended in over 15 degrees above its height (dawn and dusk keep the hour's),
        // the key colour stronger by as much as flat ground lost, as below.
        const float w = std::clamp((elevation - cap) / (15.0f * kDeg), 0.0f, 1.0f) *
                        std::clamp(float(ground_kind == 2 ? REXCVAR_GET(native_x_renderer_ground_relief_game_sun_weight)
                                                          : REXCVAR_GET(native_x_renderer_ground_relief_terrain_weight)),
                                   0.0f, 1.0f);
        float g[3] = {game_light_dir_[0], game_light_dir_[1], game_light_dir_[2]};
        const float gl = std::sqrt(g[0] * g[0] + g[1] * g[1] + g[2] * g[2]);
        if (gl > 1e-4f && g[1] / gl > 0.05f) {
          float d[3];
          for (int i = 0; i < 3; ++i) d[i] = v[i] + (g[i] / gl - v[i]) * w;
          const float dl = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
          if (dl > 1e-4f && d[1] / dl > 0.05f) {
            for (int i = 0; i < 3; ++i) v[i] = d[i] / dl;
            const float more = up / v[1];
            float key[4];
            std::memcpy(key, at(r->key), sizeof(key));
            key[0] *= more, key[1] *= more, key[2] *= more;
            std::memcpy(at(r->key), key, sizeof(key));
          }
        }
      } else if (elevation > cap && across > 1e-4f && strength > 0.0f) {
        // Halfway down by default: the whole way, slopes of the terrain turned from the sun went much darker (a 30
        // degree slope's light a quarter of the sky's at 65 degrees; runs rel1_true, rel2_true); halfway, 30%
        // less, and the ruts' contrast 1.8 times the sky's sun's (2.5 the whole way).
        const float lit = elevation - strength * (elevation - cap);
        v[0] = v[0] / across * std::cos(lit), v[1] = std::sin(lit), v[2] = v[2] / across * std::cos(lit);
        const float more = up / std::sin(lit);
        float key[4];
        std::memcpy(key, at(r->key), sizeof(key));
        key[0] *= more, key[1] *= more, key[2] *= more;
        std::memcpy(at(r->key), key, sizeof(key));
      }
    }
    std::memcpy(at(r->dir), v, sizeof(v));
  }
}

// Whether this draw is the first person weapon's or hands' (for their wetness). Battlefield 1943 draws what is
// within 7.5 m in a depth range of its own (the viewport's 1 to 0.0133: run wlog2), the weapon and the hands among
// it, with a field of view of their own. The world's field of view is taken once a frame from a draw of a farther
// range; a draw of the nearest range whose own differs from it by 2% or more is the weapon's.
void DrawPath::ClassifyWeapon(const uint32_t* regs, uint32_t first, const uint64_t* float_bitmap, float z_min, float z_max) {
  weapon_draw_ = false;
  skin_tex_now_ = nullptr;
  skin_3p_hit_ = false;
  export_textures_.clear();
  if (wet_tint_ < 0 && wet_count_ * wet_show_ < 0.01f && WeaponDumpAt() < 0.0 && !WeaponSkinNow() && !WeaponExportOn() &&
      !held_on_)
    return;  // nothing to be wet, skinned or exported, and no flag held (D551)
  const bool nearest = z_min > 0.99f && z_max > 0.005f && z_max < 0.05f;
  const uint64_t frame = device_->frames_presented();
  const bool farther = !nearest && z_max < z_min && z_min < 0.05f && world_py_frame_ != frame;
  // NXR_SKIN_AIM_LOG=1 (a diagnosis aid, 28 Nov 2026, the user: the weapon skin "disappearing when a player ADSs with
  // iron sights"): while the skin is worn and the aim is in, each distinct depth range, projection and outcome once.
  static const bool aim_log = std::getenv("NXR_SKIN_AIM_LOG") != nullptr;
  const bool log_aim = aim_log && AdsBlendNow() > 0.5f;
  auto say_aim = [&](const char* outcome, float py) {
    static std::set<std::tuple<int, int, int, std::string>> said;
    if (!log_aim || said.size() >= 120) return;
    if (said.insert({int(z_min * 1000), int(z_max * 1000), int(py * 50), outcome}).second)
      REXLOG_INFO("[native_x_renderer] skin aim: depth {:.4f} to {:.4f}, py {:.3f} (the world's {:.3f}): {}", z_min, z_max,
                  py, world_py_, outcome);
  };
  if (!nearest && !farther) return say_aim("neither range", 0.0f);
  uint8_t numbers[256];
  uint32_t n = 0;
  for (uint32_t i = 0; i < 4; ++i) {
    uint64_t bits = float_bitmap[i];
    while (bits) {
      numbers[n++] = uint8_t((i << 6) + uint32_t(std::countr_zero(bits)));
      bits &= bits - 1;
    }
  }
  if (n < 4) return say_aim(nearest ? "nearest, too few constants" : "farther, too few constants", 0.0f);
  std::array<uint8_t, 256 * 16> values;
  for (uint32_t k = 0; k < n; ++k) std::memcpy(values.data() + k * 16, &regs[first + (uint32_t(numbers[k]) << 2)], 16);
  uint32_t index = 0;
  bool transposed = false;
  if (!CameraVote::FindCameraMatrix(draw_vertex_shader_, values.data(), numbers, n, index, transposed))
    return say_aim(nearest ? "nearest, no matrix" : "farther, no matrix", 0.0f);
  GtaoProjection p;
  // (A field of view between 19 and 147 degrees: other matrices are found too, run chk3. The weapon's own range down to
  // 6 degrees: aimed in, a rifle's view narrows to 10 to 12 (the M1 Garand, py 9 to 11.4, run aim_rifle), and its draws
  // were no longer the weapon's: the user, 28 Nov 2026, "The Wetness shader on the weapons when it's raining should also
  // still show when zooming or ADSing for all weapons too".)
  const float most_py = nearest ? 20.0f : 6.0f;
  if (!GtaoProjection::FromMatrix(CameraVote::MatrixAt(values.data(), index, transposed), p) || !(p.py > 0.3f && p.py < most_py)) {
    return say_aim(nearest ? "nearest, no projection in range" : "farther, no projection in range", p.py);
  }
  if (farther) {
    world_py_ = p.py, world_py_frame_ = frame;
    return;
  }
  weapon_draw_ = world_py_ > 0.0f && std::abs(p.py - world_py_) > 0.02f * world_py_;
  weapon_z_[0] = z_min, weapon_z_[1] = z_max;
  say_aim(weapon_draw_ ? "nearest: the weapon's" : "nearest: as the world's (not taken)", p.py);
  weapon_constants_ = n;
  if (weapon_draw_) weapon_px_ = std::abs(p.px), weapon_py_ = std::abs(p.py), NoteFirstPersonWeaponDrawn();
  static int said = 0;
  if (weapon_draw_ && said < 2) {
    ++said;
    REXLOG_INFO("[native_x_renderer] wetness: a weapon's draw (its view's py {:.3f}, the world's {:.3f})", p.py, world_py_);
  }
}

void DrawPath::MoveWeaponLayer(const uint32_t* regs, uint32_t first, const uint64_t* float_bitmap, uint8_t* mapped) {
  if (!g_weapon_move_on.load(std::memory_order_relaxed)) return;
  static std::atomic<uint32_t> s_calls{0}, s_few{0}, s_nomatrix{0}, s_noproj{0};
  {
    static auto at = std::chrono::steady_clock::now();
    if (std::chrono::steady_clock::now() - at > std::chrono::seconds(3)) {
      at = std::chrono::steady_clock::now();
      REXLOG_INFO("[native_x_renderer] weapon layer: {} draws looked at, {} with under 4 constants, {} without a perspective matrix, {} not a projection",
                  s_calls.exchange(0), s_few.exchange(0), s_nomatrix.exchange(0), s_noproj.exchange(0));
    }
  }
  ++s_calls;
  uint8_t numbers[256];
  uint32_t n = 0;
  for (uint32_t i = 0; i < 4; ++i) {
    uint64_t bits = float_bitmap[i];
    while (bits) {
      numbers[n++] = uint8_t((i << 6) + uint32_t(std::countr_zero(bits)));
      bits &= bits - 1;
    }
  }
  if (n < 4) {
    ++s_few;
    return;
  }
  std::array<uint8_t, 256 * 16> values;
  for (uint32_t k = 0; k < n; ++k) std::memcpy(values.data() + k * 16, &regs[first + (uint32_t(numbers[k]) << 2)], 16);
  uint32_t index = 0;
  bool transposed = false;
  if (!CameraVote::FindCameraMatrix(draw_vertex_shader_, values.data(), numbers, n, index, transposed)) {
    ++s_nomatrix;
    return;
  }
  const Mat4d w = CameraVote::MatrixAt(values.data(), index, transposed);
  GtaoProjection p;
  if (!GtaoProjection::FromMatrix(w, p)) {
    ++s_noproj;
    return;
  }
  const float near_plane = p.near_plane(), far_plane = p.far_plane();
  // The weapon's view by its field of view (the world's camera reads near 0.1 and far 7.5 here too: its depth is
  // mapped into a sliver of the range, so the planes do not tell them apart).
  const float want_py = g_weapon_move_py.load(std::memory_order_relaxed);
  if (!(std::abs(p.py - want_py) <= 0.01f * want_py) || !(near_plane > 0.0f && near_plane < 1.0f) || std::abs(p.b) < 1e-9f) {
    static std::mutex said_mutex;
    static std::set<int> said;  // each field of view once
    std::lock_guard lock(said_mutex);
    if (said.size() < 60 && said.insert(int(p.py * 40.0f) * 1000 + int(std::min(near_plane, 99.0f) * 10.0f)).second)
      REXLOG_INFO("[native_x_renderer] weapon layer: not the weapon's (py {:.3f}, the weapon's {:.3f}; near {:.4f}, far {:.2f}, px {:.3f})",
                  p.py, want_py, near_plane, far_plane, p.px);
    return;
  }
  Mat4d move;
  {
    std::lock_guard lock(g_weapon_move_mutex);
    if (std::chrono::steady_clock::now() > g_weapon_move_until) {
      g_weapon_move_on.store(false, std::memory_order_relaxed);
      return;
    }
    for (int i = 0; i < 16; ++i) move[i] = g_weapon_move[i];
  }
  // clip = P x view, with clip w = view z: P and its inverse from the projection's terms; the draw's matrix becomes
  // P x move x P^-1 x itself (the move happens in the view's space, between the view and the projection).
  const double px = p.px, py = p.py, cx = p.cx, cy = p.cy, a = p.a, b = p.b;
  const Mat4d proj = {px, 0, cx, 0, 0, py, cy, 0, 0, 0, a, b, 0, 0, 1, 0};
  const Mat4d inv = {1 / px, 0, 0, -cx / px, 0, 1 / py, 0, -cy / py, 0, 0, 0, 1, 0, 0, 1 / b, -a / b};
  auto mul = [](const Mat4d& l, const Mat4d& r) {
    Mat4d o{};
    for (int i = 0; i < 4; ++i)
      for (int j = 0; j < 4; ++j)
        for (int k = 0; k < 4; ++k) o[i * 4 + j] += l[i * 4 + k] * r[k * 4 + j];
    return o;
  };
  const Mat4d moved = mul(mul(mul(proj, move), inv), w);
  float out[16];
  for (int r = 0; r < 4; ++r)
    for (int c = 0; c < 4; ++c) out[transposed ? c * 4 + r : r * 4 + c] = float(moved[r * 4 + c]);
  std::memcpy(mapped + size_t(index) * 16, out, sizeof(out));
  {
    static auto at = std::chrono::steady_clock::now() - std::chrono::seconds(60);
    if (std::chrono::steady_clock::now() - at > std::chrono::seconds(10)) {
      at = std::chrono::steady_clock::now();
      REXLOG_INFO("[native_x_renderer] weapon layer: a draw moved (near {:.3f}, far {:.2f}, px {:.3f}, py {:.3f}, block c{}{})",
                  near_plane, far_plane, p.px, p.py, numbers[index], transposed ? ", columns" : "");
    }
  }
}

void DrawPath::MoveAttached(const uint32_t* regs, uint32_t first, const uint64_t* float_bitmap, uint8_t* mapped) {
  // NXR_GUN_TRACE=<seconds>:<lines> (a diagnosis aid, D201): from that many seconds after the first draw at the eye,
  // on each frame, the screen place of the first three bones of the first six skinned models at the eye (eight or more bone
  // matrices: the first person arms and gun), to see whether it steps with the game's tick on screen.
  static const std::pair<double, int> gun_trace = [] {
    const char* v = std::getenv("NXR_GUN_TRACE");
    if (!v || !*v) return std::pair<double, int>{-1.0, 0};
    const char* colon = std::strchr(v, ':');
    return std::pair<double, int>{std::atof(v), colon ? std::atoi(colon + 1) : 2000};
  }();
  if (!g_attached_any.load(std::memory_order_relaxed) && gun_trace.first < 0) return;
  if (gun_trace.first < 0) {  // perf-04861: nothing it could be moved by
    // D2104: a record older than 500 ms only gets older, so "none recent" holds until the next record.
    const uint64_t records = g_attached_records.load(std::memory_order_acquire);
    const uint64_t frame = device_->frames_presented();
    if (records != attached_records_seen_ || (attached_recent_ && frame != attached_checked_frame_)) {
      attached_recent_ = AttachedRecent();
      attached_records_seen_ = records, attached_checked_frame_ = frame;
    }
    if (!attached_recent_) return;
  }
  // The used registers in order: the mapped buffer holds them so, 16 bytes each.
  uint8_t numbers[256];
  uint32_t n = 0;
  for (uint32_t i = 0; i < 4; ++i) {
    uint64_t bits = float_bitmap[i];
    while (bits) {
      numbers[n++] = uint8_t((i << 6) + uint32_t(std::countr_zero(bits)));
      bits &= bits - 1;
    }
  }
  if (n < 7) return;
  auto at = [&](uint32_t k) { return reinterpret_cast<const uint8_t*>(&regs[first + (uint32_t(numbers[k]) << 2)]); };
  uint32_t index = 0, found = 0;
  bool transposed = false;
  uint8_t named = 255, named_kind = 0;
  if (CameraVote::NamedCameraRegister(draw_vertex_shader_, named, named_kind)) {  // D310: the shader names it
    while (index + 4 <= n && numbers[index] != named) ++index;
    if (index + 4 <= n && !CameraVote::FindMatrix(at(index), numbers + index, 4, found, transposed)) index = n;
  } else {
    while (index + 4 <= n && !CameraVote::FindMatrix(at(index), numbers + index, 4, found, transposed)) ++index;
  }
  if (index + 4 > n) return;
  const Mat4d a = CameraVote::MatrixAt(at(index), 0, transposed);
  GtaoProjection projection;
  if (!GtaoProjection::FromMatrix(a, projection) || !(projection.near_plane() > 0.0f) ||
      projection.near_plane() >= 0.5f) {
    return;
  }
  // The eye in the object's space: where clip x, y and w are 0.
  const double m3[3][3] = {{a[0], a[1], a[2]}, {a[4], a[5], a[6]}, {a[12], a[13], a[14]}};
  const double rhs[3] = {-a[3], -a[7], -a[15]};
  const double det = m3[0][0] * (m3[1][1] * m3[2][2] - m3[1][2] * m3[2][1]) -
                     m3[0][1] * (m3[1][0] * m3[2][2] - m3[1][2] * m3[2][0]) +
                     m3[0][2] * (m3[1][0] * m3[2][1] - m3[1][1] * m3[2][0]);
  if (std::abs(det) < 1e-12) return;
  double eye[3];
  for (int c = 0; c < 3; ++c) {
    double m[3][3];
    for (int r = 0; r < 3; ++r)
      for (int k = 0; k < 3; ++k) m[r][k] = k == c ? rhs[r] : m3[r][k];
    eye[c] = (m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
              m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0])) /
             det;
  }
  // Models near the eye (in their own units: a model may be drawn scaled); which of them were placed from a recorded
  // camera is decided with their world matrix below (D156: they hold that camera, however far the frame's is).
  if (eye[0] * eye[0] + eye[1] * eye[1] + eye[2] * eye[2] > 25.0 * 25.0) return;
  if (gun_trace.first >= 0) {
    static const auto first_at = std::chrono::steady_clock::now();
    static uint64_t traced_frame = ~0ull;
    static int lines = 0, in_frame = 0;
    const uint64_t frame = device_->frames_presented();
    if (frame != traced_frame) in_frame = 0;
    if (in_frame < 6 && lines < gun_trace.second &&
        std::chrono::duration<double>(std::chrono::steady_clock::now() - first_at).count() >= gun_trace.first) {
      double ndc[3][2] = {};
      int bones = 0;
      for (uint32_t k = 0; k + 2 < n; ++k) {
        if (numbers[k + 2] != numbers[k] + 2 || (k + 2 >= index && k <= index + 3)) continue;
        float r[3][4];
        for (int i = 0; i < 3; ++i) std::memcpy(r[i], at(k + i), 16);
        const double len = std::sqrt(double(r[0][0]) * r[0][0] + double(r[0][1]) * r[0][1] + double(r[0][2]) * r[0][2]);
        if (!(len > 0.01 && len < 100.0)) continue;
        k += 2;  // the next bone starts after this one's three rows
        if (bones < 3) {
          const double p[4] = {r[0][3], r[1][3], r[2][3], 1.0};
          const double cx = a[0] * p[0] + a[1] * p[1] + a[2] * p[2] + a[3];
          const double cy = a[4] * p[0] + a[5] * p[1] + a[6] * p[2] + a[7];
          const double cw = a[12] * p[0] + a[13] * p[1] + a[14] * p[2] + a[15];
          if (std::abs(cw) > 1e-6) ndc[bones][0] = cx / cw, ndc[bones][1] = cy / cw;
        }
        ++bones;
      }
      if (bones >= 8) {
        traced_frame = frame;
        ++lines, ++in_frame;
        REXLOG_INFO("[native_x_renderer] gun trace: frame {} draw {} py {:.4f} near {:.4f} bones {} at {:.5f} {:.5f}, "
                    "{:.5f} {:.5f}, {:.5f} {:.5f}",
                    frame, in_frame, projection.py, projection.near_plane(), bones, ndc[0][0], ndc[0][1], ndc[1][0],
                    ndc[1][1], ndc[2][0], ndc[2][1]);
      }
    }
  }
  if (!g_attached_any.load(std::memory_order_relaxed)) return;
  ++attached_seen_;
  {  // every 10 s while any are seen: how many were moved
    static auto at = std::chrono::steady_clock::now();
    if (std::chrono::steady_clock::now() - at > std::chrono::seconds(10)) {
      at = std::chrono::steady_clock::now();
      REXLOG_INFO("[native_x_renderer] D154: draws of models at the eye {}, moved onto the frame's camera {}",
                  attached_seen_, attached_moved_);
      attached_seen_ = attached_moved_ = 0;
    }
  }
  // A world matrix: three consecutive registers out of the projection's, rigid rows with the position in the fourth
  // floats, that put the eye at a recorded camera.
  // D248: the eye such rows put in the world is tested against the records first, which rejects nearly all of them
  // (a soldier's bones, every triplet of every model near the eye: their checks, a 4 x 4 inverse, a lock and a clock
  // read each, were 1.5 to 2 % of the renderer's thread). FindAttachedMove still decides, as before.
  double recorded[16][3];
  AttachedPositions(recorded);
  for (uint32_t k = 0; k + 2 < n; ++k) {
    if (numbers[k + 2] != numbers[k] + 2) continue;
    if (k + 2 >= index && k <= index + 3) continue;
    float r[3][4];
    for (int i = 0; i < 3; ++i) std::memcpy(r[i], at(k + i), 16);
    // As rows of world = W x position (column form), the eye in the world.
    double world_eye[3];
    for (int i = 0; i < 3; ++i) world_eye[i] = r[i][0] * eye[0] + r[i][1] * eye[1] + r[i][2] * eye[2] + r[i][3];
    bool near_record = false;
    for (const double* p : recorded) {
      const double dx = world_eye[0] - p[0], dy = world_eye[1] - p[1], dz = world_eye[2] - p[2];
      if (dx * dx + dy * dy + dz * dz <= 0.005 * 0.005) {
        near_record = true;
        break;
      }
    }
    if (!near_record) continue;
    double len[3];
    bool rigid = true;
    for (int i = 0; i < 3 && rigid; ++i) {
      len[i] = std::sqrt(double(r[i][0]) * r[i][0] + double(r[i][1]) * r[i][1] + double(r[i][2]) * r[i][2]);
      rigid = len[i] > 0.01 && len[i] < 100.0;
    }
    if (!rigid) continue;
    auto dot = [&](int i, int j) {
      return (double(r[i][0]) * r[j][0] + double(r[i][1]) * r[j][1] + double(r[i][2]) * r[j][2]) / (len[i] * len[j]);
    };
    if (std::abs(dot(0, 1)) > 0.05 || std::abs(dot(0, 2)) > 0.05 || std::abs(dot(1, 2)) > 0.05) continue;
    const Mat4d w = {r[0][0], r[0][1], r[0][2], r[0][3], r[1][0], r[1][1], r[1][2], r[1][3],
                     r[2][0], r[2][1], r[2][2], r[2][3], 0.0,     0.0,     0.0,     1.0};
    Mat4d w_inverse;
    if (!Mat4dInvert(w, w_inverse)) return;
    Mat4d move;
    if (!FindAttachedMove(world_eye, w_inverse, move)) continue;
    const Mat4d w2 = Mat4dMultiply(move, w);
    const Mat4d a2 = Mat4dMultiply(Mat4dMultiply(a, w_inverse), w2);
    // Into the GPU's copy: the projection block as it was laid out, and the world matrix.
    float out[16];
    for (int rr = 0; rr < 4; ++rr)
      for (int c = 0; c < 4; ++c) out[transposed ? c * 4 + rr : rr * 4 + c] = float(a2[rr * 4 + c]);
    std::memcpy(mapped + size_t(index) * 16, out, sizeof(out));
    for (int i = 0; i < 3; ++i) {
      float row[4];
      for (int c = 0; c < 4; ++c) row[c] = float(w2[i * 4 + c]);
      std::memcpy(mapped + size_t(k + i) * 16, row, sizeof(row));
    }
    ++attached_moved_;
    return;
  }
}

uint32_t DrawPath::TickInterpolate(uint64_t key, const uint8_t* constants, const uint8_t* registers, uint32_t count,
                                   uint8_t* mapped, uint32_t from) {
  uint32_t index = 0;
  bool transposed = false;
  if (from >= count ||
      !CameraVote::FindCameraMatrix(draw_vertex_shader_, constants + size_t(from) * 16, registers + from, count - from,
                                    index, transposed)) {
    ++tick_why_[7];
    // NXR_TICK_TRACE=3: the vertex shaders of the main view's draws with no perspective-looking block, once each.
    static const bool trace3 = [] {
      const char* v = std::getenv("NXR_TICK_TRACE");
      return v && *v == '3';
    }();
    if (trace3) {
      static std::unordered_set<uint64_t> seen;
      if (seen.size() < 64 && seen.insert(tick_trace_shader_).second) {
        REXLOG_INFO("[native_x_renderer] tick trace: vertex shader {:016x} draws with no perspective block in its {} "
                    "registers (first c{})",
                    tick_trace_shader_, count, count ? registers[0] : 0);
        for (uint32_t r = 0; r < std::min(count, 8u); ++r) {
          float v[4];
          std::memcpy(v, constants + size_t(r) * 16, 16);
          REXLOG_INFO("[native_x_renderer] tick trace:   c{} = {:.5f} {:.5f} {:.5f} {:.5f}", registers[r], v[0], v[1], v[2],
                      v[3]);
        }
      }
    }
    return UINT32_MAX;
  }
  index += from;
  TickBlock(key, constants, index, transposed, mapped);
  return index;
}

void DrawPath::TickBlock(uint64_t key, const uint8_t* constants, uint32_t index, bool transposed, uint8_t* mapped) {
  float now[16];
  std::memcpy(now, constants + size_t(index) * 16, sizeof(now));
  // The objects drawn with this key (instances of one mesh: trees, rocks, fences). A draw is the object drawn with the
  // same matrix earlier this frame (another pass: the same output), else the closest of those drawn last frame (D48's
  // rule; the game culls on several threads, so their order changes from frame to frame), else a new one.
  std::vector<TickEntry>& list = tick_entries_[key];
  for (TickEntry& c : list) {
    if (c.frame == tick_frame_ && !std::memcmp(c.raw, now, sizeof(now))) {
      if (c.blended_now) std::memcpy(mapped + size_t(index) * 16, c.out, sizeof(c.out)), ++tick_blended_frame_;
      return;
    }
  }
  size_t best = list.size();
  float best_d = 0;
  for (size_t k = 0; k < list.size(); ++k) {
    const TickEntry& c = list[k];
    if (c.frame + 1 != tick_frame_) continue;  // drawn last frame and not taken yet this frame
    float d = 0;
    for (int i = 0; i < 16; ++i) d += std::abs(now[i] - c.cur[i]);
    if (best == list.size() || d < best_d) best = k, best_d = d;
  }
  if (best == list.size()) {
    // Reuse an entry not drawn for two seconds, else a new one.
    for (size_t k = 0; k < list.size() && best == list.size(); ++k)
      if (tick_frame_ - list[k].frame > 120) best = k;
    if (best == list.size()) list.emplace_back(), best = list.size() - 1;
    list[best] = TickEntry{};
  }
  TickEntry& e = list[best];
  const bool continued = e.frame && e.frame + 1 == tick_frame_;
  if (continued) e.phase += frame_seconds_;
  e.frame = tick_frame_;
  e.blended_now = false;
  std::memcpy(e.raw, now, sizeof(now));
  if (!continued) {
    e.have_prev = false, e.stepped = false, e.unchanged = 0, e.phase = 0;
    std::memcpy(e.cur, now, sizeof(now));
  } else if ([&] {
               // Changed beyond a ten thousandth of its largest entry (a drift that small on the frames between the
               // ticks, 0.0002 against tick steps of 0.04 in run vcam4, is not a step of its own).
               float d = 0, m = 1;
               for (int i = 0; i < 16; ++i) d = std::max(d, std::abs(now[i] - e.cur[i])), m = std::max(m, std::abs(now[i]));
               return d > 1e-4f * m;
             }()) {
    // NXR_TICK_TRACE=2: up to 8 draws a frame that changed two frames running, with their largest entry change.
    static const bool trace2 = [] {
      const char* v = std::getenv("NXR_TICK_TRACE");
      return v && *v == '2';
    }();
    if (trace2 && e.unchanged == 0) {
      if (tick_trace_frame_ != tick_frame_) tick_trace_frame_ = tick_frame_, tick_trace_count_ = 0;
      if (tick_trace_count_++ < 8) {
        float d = 0, m = 0;
        int at = 0;
        for (int i = 0; i < 16; ++i) {
          if (std::abs(now[i] - e.cur[i]) > d) d = std::abs(now[i] - e.cur[i]), at = i;
          m = std::max(m, std::abs(now[i]));
        }
        REXLOG_INFO("[native_x_renderer] tick trace: frame {} key {:016x} changed again: largest change {:.7f} at "
                    "entry {} (largest entry {:.3f}); block at register index {}",
                    tick_frame_, key, d, at, m, index);
      }
    }
    // A change: in the tick's rhythm when the matrix stayed for a frame or more before it (a camera that moves every
    // frame, on foot, changes the matrix every frame: not stepped, not touched).
    e.stepped = e.unchanged >= 1;
    std::memcpy(e.prev, e.cur, sizeof(now));
    std::memcpy(e.cur, now, sizeof(now));
    e.have_prev = true;
    e.unchanged = 0;
    constexpr double kTick = 1.0 / 30.0;
    e.phase = e.phase > 2 * kTick ? 0.0 : std::max(0.0, e.phase - kTick);  // a hitch: start again (look.cpp's rule)
  } else {
    ++e.unchanged;
  }
  // A draw that is not blended in a view that moves in the tick (a new one, or a jump): the camera's blend of the
  // tick, so it stays with its blended neighbours (run vcam5: unblended terrain left a grey wedge on a hill).
  auto with_camera = [&](uint32_t why) {
    ++tick_why_[why];
    if (tick_blended_last_ < 50 || tick_f_ < 0 || tick_f_ >= 1) return;
    const TickCandidate* best = nullptr;
    for (const TickCandidate& c : tick_candidates_)
      if (c.votes >= 2 && (!best || c.votes > best->votes)) best = &c;
    Mat4d d;
    if (best) {
      for (int i = 0; i < 16; ++i) d[i] = best->sum[i] / best->votes;
    } else if (tick_d_last_valid_) {
      d = tick_d_last_;
    } else {
      return;
    }
    Mat4d c;
    for (int i = 0; i < 16; ++i) c[i] = (1 - tick_f_) * d[i] + tick_f_ * ((i % 5) == 0 ? 1.0 : 0.0);
    const Mat4d m = Mat4dMultiply(c, CameraVote::MatrixAt(constants, index, transposed));
    float out[16];
    for (int r = 0; r < 4; ++r)
      for (int k = 0; k < 4; ++k) out[transposed ? k * 4 + r : r * 4 + k] = float(m[r * 4 + k]);
    std::memcpy(mapped + size_t(index) * 16, out, sizeof(out));
    std::memcpy(e.out, out, sizeof(out));  // a second pass of it this frame takes the same
    e.blended_now = true;
    ++tick_corrected_;
  };
  if (!e.have_prev) return with_camera(1);
  if (!e.stepped) return void(++tick_why_[2]);
  if (e.unchanged > 3) return void(++tick_why_[3]);
  if (frame_seconds_ <= 0 || frame_seconds_ > 0.025) return void(++tick_why_[4]);  // at 40 FPS and below: the frames
  const double f = std::clamp(e.phase * 30.0, 0.0, 1.0);
  if (f >= 1) return void(++tick_why_[5]);
  // A jump (a respawn, a teleport, a camera cut, or a value that is not a matrix's): not blended. Each entry may move by
  // a quarter of its own size, or of its row's largest entry (a rotation's entries pass zero).
  for (int r = 0; r < 4; ++r) {
    float row = 0;
    for (int c = 0; c < 4; ++c) row = std::max(row, std::max(std::abs(e.cur[r * 4 + c]), std::abs(e.prev[r * 4 + c])));
    for (int c = 0; c < 4; ++c) {
      const int i = r * 4 + c;
      const float d = std::abs(e.cur[i] - e.prev[i]);
      if (!(d <= 0.25f * std::max(std::abs(e.cur[i]), std::abs(e.prev[i])) + 0.1f * row)) return with_camera(6);
    }
  }
  for (int i = 0; i < 16; ++i) e.out[i] = float(e.prev[i] + (e.cur[i] - e.prev[i]) * f);
  e.blended_now = true;
  if (tick_f_ < 0) tick_f_ = f;
  // Its tick step in clip space offered to the camera's vote (up to 48 a frame): the static majority agree.
  if (tick_offers_ < 48) {
    ++tick_offers_;
    Mat4d prev, cur, inverse;
    for (int r = 0; r < 4; ++r)
      for (int k = 0; k < 4; ++k) {
        prev[r * 4 + k] = e.prev[transposed ? k * 4 + r : r * 4 + k];
        cur[r * 4 + k] = e.cur[transposed ? k * 4 + r : r * 4 + k];
      }
    if (Mat4dInvert(cur, inverse)) {
      const Mat4d d = Mat4dMultiply(prev, inverse);
      bool joined = false;
      for (TickCandidate& c : tick_candidates_) {
        double diff = 0;
        for (int i = 0; i < 16; ++i) diff = std::max(diff, std::abs(d[i] - c.first[i]));
        if (diff < 2e-3) {
          for (int i = 0; i < 16; ++i) c.sum[i] += d[i];
          ++c.votes;
          joined = true;
          break;
        }
      }
      if (!joined && tick_candidates_.size() < 8) {
        TickCandidate c;
        c.first = d;
        c.sum = d;
        c.votes = 1;
        tick_candidates_.push_back(c);
      }
    }
  }
  std::memcpy(mapped + size_t(index) * 16, e.out, sizeof(e.out));
  // NXR_TICK_TRACE=1: the first blended draw of each frame, the fraction and the last column.
  static const bool trace = [] {
    const char* v = std::getenv("NXR_TICK_TRACE");
    return v && *v == '1';
  }();
  if (trace && !tick_blended_frame_) {
    REXLOG_INFO("[native_x_renderer] tick trace: frame {} key {:016x} f {:.3f} dt {:.1f} ms out {:.4f} {:.4f} {:.4f} "
                "{:.4f} prev {:.4f} cur {:.4f}",
                tick_frame_, key, f, frame_seconds_ * 1000, e.out[3], e.out[7], e.out[11], e.out[15], e.prev[3],
                e.cur[3]);
  }
  ++tick_blended_frame_;
}

void DrawPath::EndFrame() {
  // D138: the frame's time, and the entries of objects not drawn for two seconds dropped.
  {
    const auto now = std::chrono::steady_clock::now();
    frame_seconds_ = last_end_frame_.time_since_epoch().count()
                         ? std::chrono::duration<double>(now - last_end_frame_).count()
                         : 0.0;
    last_end_frame_ = now;
    ++tick_frame_;
    {
      const TickCandidate* best = nullptr;
      for (const TickCandidate& c : tick_candidates_)
        if (c.votes >= 2 && (!best || c.votes > best->votes)) best = &c;
      if (best) {
        for (int i = 0; i < 16; ++i) tick_d_last_[i] = best->sum[i] / best->votes;
        tick_d_last_valid_ = true;
      }
      tick_candidates_.clear();
      tick_offers_ = 0;
      tick_f_ = -1;
      tick_blended_last_ = tick_blended_frame_;
    }
    tick_blended_ += tick_blended_frame_;
    tick_blended_frame_ = 0;
    if (tick_frame_ % 600 == 0) {
      size_t objects = 0;
      for (auto it = tick_entries_.begin(); it != tick_entries_.end();) {
        auto& list = it->second;
        list.erase(std::remove_if(list.begin(), list.end(), [&](const TickEntry& t) { return tick_frame_ - t.frame > 120; }),
                   list.end());
        objects += list.size();
        it = list.empty() ? tick_entries_.erase(it) : std::next(it);
      }
      if (tick_interpolation_) {
        REXLOG_INFO("[native_x_renderer] tick interpolation (D138): {:.1f} draws a frame blended between ticks; {} "
                    "objects followed; per frame not blended: {:.1f} instances, {:.1f} new, {:.1f} changing every "
                    "frame, {:.1f} still, {:.1f} at a low frame rate, {:.1f} a tick late, {:.1f} jumps; {:.1f} given "
                    "the camera's blend; {:.1f} with no matrix found",
                    double(tick_blended_) / 600.0, objects, tick_why_[0] / 600.0, tick_why_[1] / 600.0,
                    tick_why_[2] / 600.0, tick_why_[3] / 600.0, tick_why_[4] / 600.0, tick_why_[5] / 600.0,
                    tick_why_[6] / 600.0, double(tick_corrected_) / 600.0, tick_why_[7] / 600.0);
        tick_corrected_ = 0;
        for (double& w : tick_why_) w = 0;
      }
      tick_blended_ = 0;
    }
  }
  // The stored pipelines (D42): created as their shaders get ready; new records written; the pipeline
  // cache saved, on a thread of its own (D45), once nothing new was compiled for 10 s (at 60 FPS), and at
  // most every 5 minutes (D52): new areas bring pipelines every few seconds, and each save writes tens of
  // MB. What is not saved yet is in the records, compiled again at the next start.
  PrepareStored();
  if (storage_) PublishStoredProgress();
  if (storage_) {
    StoreCompiled();
    storage_->Flush();
  }
  if (save_failed_.exchange(false)) {
    pipelines_unsaved_ = std::max(pipelines_unsaved_, 1u);  // try again in 600 frames
    frames_since_created_ = 0;
    frames_since_saved_ = UINT32_MAX / 2;
  }
  ++frames_since_saved_;
  if (pipelines_unsaved_ && ++frames_since_created_ >= 600 && frames_since_saved_ >= 18000 && stored_.empty() &&
      stored_compiling_.empty()) {
    SavePipelineCache();
    frames_since_saved_ = 0;
  }
  // D173: DiligentCore's pipeline cache let go once the stored pipelines are compiled and nothing is left unsaved: it
  // holds the driver's binaries of every stored pipeline (80 MB for Battlefield 1943's 2,200) for the whole run, while
  // the drivers keep caches of their own on disk (a start with no cache at all: the same 0.6 s). It is still read at
  // the next start, for a driver without one. Compilations in flight hold their own reference to it.
  if (pipeline_cache_ && !REXCVAR_GET(native_x_renderer_keep_pipeline_cache) && stored_.empty() &&
      stored_compiling_.empty() && !pipelines_unsaved_ && !saving_) {
    if (save_thread_.joinable()) save_thread_.join();
    pipelines_->SetCache(nullptr);
    pipeline_cache_.Release();
    REXLOG_INFO("[native_x_renderer] pipeline cache: let go after the stored pipelines (D173); the pipelines new in "
                "play compile without it");
  }
  if (primitives_) primitives_->EndFrame();
  if (memory_) memory_->EndFrame();
  if (guest_textures_) guest_textures_->BeginFrame(device_->frames_presented() + 1, device_->frames_completed());
  if (textures_) textures_->BeginFrame();
  // Object motion (D48): what DLAA did not draw (no main view this frame) is dropped.
  DrainMotion();  // D819
  if (crowded_checked_ && device_->frames_presented() % 600 == 0) {
    REXLOG_INFO("[native_x_renderer] object motion: D1004 check: {} draws, the crowded answer differed from Match's in {}",
                crowded_checked_, crowded_wrong_);
  }
  object_motion_.EndFrame();
  motion_draws_.clear();
  motion_data_.clear();
  skin_draws_.clear();  // (not drawn again this frame: the skin's overlay did not run)
  skin_data_.clear();
  xmas_draws_.clear();  // D416: not drawn again this frame
  xmas_data_.clear();
  xmas_palm_places_last_.swap(xmas_palm_places_);  // D539
  xmas_palm_places_.clear();
  {  // D419: the most particle draws made snow in a frame, every 1800 frames that had any
    static uint32_t most = 0, frames = 0;
    most = std::max(most, xmas_snow_draws_);
    if (++frames >= 1800) {
      if (most) REXLOG_INFO("[native_x_renderer] Christmas (D419): up to {} particle draws a frame made snow", most);
      most = frames = 0;
    }
    xmas_snow_draws_ = 0;
  }
  glass_draws_.clear();  // D191: not drawn into a mask this frame
  glass_data_.clear();
  planar_draws_.clear();  // D252
  planar_data_.clear();
  planar_objects_.clear();
  blocker_draws_.clear();  // D304
  blocker_data_.clear();
  blocker_objects_.clear();
  sea_seen_ = false;
  sea_draws_.clear();
  sea_data_.clear();
  sea_after_due_ = false;
  sea_after_source_.Release();
  // Every 600 frames, the pipelines not drawn in the last 600 let go of their textures (D55), now that the
  // motion draws, which commit the bindings of the frame's draws again, are done.
  uint64_t frame = device_->frames_presented();
  // D111: a game making new texture views all the time would make new binding sets as fast, each holding its
  // textures: past 16384 sets, those not used in the last 8 frames are dropped at once (the frames in flight
  // release their descriptor sets in DiligentCore).
  if (pipelines_ && pipelines_->binding_set_count() > 16384) {
    uint32_t dropped = pipelines_->ReleaseSets(frame, 8);
    committed_ = nullptr;
    if (dropped && !many_sets_logged_) {
      many_sets_logged_ = true;
      REXLOG_WARN("[native_x_renderer] frame {}: over 16384 binding sets kept; {} not used in 8 frames dropped (D111, "
                  "logged once)",
                  frame, dropped);
    }
  }
  if (pipelines_ && frame % 600 == 0) {
    PipelineCache::Released released = pipelines_->ReleaseTextures(frame, 600);
    if (released.sets) committed_ = nullptr;  // the last committed set may be gone (D111)
    if (released.pipelines || released.sets) {
      REXLOG_INFO("[native_x_renderer] frame {}: {} pipelines not drawn in 600 frames let go of their textures, {} "
                  "binding sets not used in 600 frames dropped (D111); {} textures only they held freed ({} MB)",
                  frame, released.pipelines, released.sets, released.textures, released.bytes >> 20);
    }
  }
}

DrawPath::Stats DrawPath::TakeStats() {
  DrainMotion();  // D819
  Stats stats = stats_;
  stats_ = {};
  frame_waited_ms_ = 0.0;
  if (compile_boosted_) {  // D266: the frame that waited is over
    compile_boosted_ = false;
    SetCompileThreadsBoost(false);
  }
  if (memory_) {
    stats.unwatched_pages = memory_->unwatched_pages();
    stats.unwatched_copy_bytes = memory_->copy_committed_bytes();
  }
  if (pipelines_) {
    stats.bindings_set += pipelines_->TakeSetVariables();
    stats.binding_sets_kept = pipelines_->binding_set_count();
  }
  if (textures_) {
    Textures::Stats textures = textures_->TakeStats();
    stats.textures_resolved = textures.resolved;
    stats.textures_guest = textures.guest;
    stats.textures_other_dimension = textures.other_dimension;
    stats.textures_placeholder = textures.placeholders;
  }
  if (shaders_) {
    ShaderCache::Times times = shaders_->TakeTimes();
    stats.analyses = times.analysis;
    stats.translations = times.translation;
  }
  if (pipelines_) stats.pipelines = pipelines_->TakeTime(), pipelines_->PollPending();
  ObjectMotion::Stats motion = object_motion_.TakeStats();
  stats.motion_matched = motion.matched;
  stats.motion_moved = motion.moved;
  stats.motion_candidates = motion.candidates;
  stats.motion_summarized = motion.summarized;
  stats.motion_crowded = motion.crowded;
  stats.motion_match_ns = motion.match_ns;
  stats.motion_longest_key = motion.longest_key;
  return stats;
}

size_t DrawPath::shader_count() const { return shaders_ ? shaders_->count() : 0; }
size_t DrawPath::pipeline_count() const { return pipelines_ ? pipelines_->count() : 0; }
uint64_t DrawPath::texture_loads() const { return guest_textures_ ? guest_textures_->stats().loads : 0; }
uint64_t DrawPath::texture_loaded_bytes() const { return guest_textures_ ? guest_textures_->stats().loaded_bytes : 0; }
uint64_t DrawPath::texture_loads_unchanged() const {
  return guest_textures_ ? guest_textures_->stats().unchanged : 0;
}
uint64_t DrawPath::textures_unsupported() const { return guest_textures_ ? guest_textures_->stats().unsupported : 0; }
uint64_t DrawPath::texture_count() const { return guest_textures_ ? guest_textures_->stats().textures : 0; }
uint64_t DrawPath::texture_host_bytes() const { return guest_textures_ ? guest_textures_->stats().host_bytes : 0; }

// The game's shadow map's view (ShadowMap): outdoorLightShadowmapTexture is the pixel shader's texture 0 in every
// shader that has it (tools/light_constants.py's tables).
void DrawPath::NoteShadowMap(uint32_t stage, uint32_t fetch_constant, IDeviceObject* view) {
  if (!shadow_map_pending_ || stage != 1 || fetch_constant != 0 || !view) return;
  shadow_map_pending_ = false;
  shadow_map_.view = static_cast<ITextureView*>(view);
  shadow_map_.frame = device_->frames_presented();
  static int said = 0;
  if (said < 2) {
    ++said;
    const TextureDesc& d = shadow_map_.view->GetTexture()->GetDesc();
    const TextureViewDesc& v = shadow_map_.view->GetDesc();
    REXLOG_INFO("[native_x_renderer] shadow map: texture type {} {}x{}x{} format {}, view dimension {} slices {} from {}; "
                "cascade 0 rows {:.5f} {:.5f} {:.5f} {:.3f} | {:.5f} {:.5f} {:.5f} {:.3f} | {:.5f} {:.5f} {:.5f} {:.3f}",
                int(d.Type), d.Width, d.Height, d.ArraySize, int(d.Format), int(v.TextureDim), v.NumArraySlices,
                v.FirstArraySlice, shadow_map_.cascades[0][0][0], shadow_map_.cascades[0][0][1],
                shadow_map_.cascades[0][0][2], shadow_map_.cascades[0][0][3], shadow_map_.cascades[0][1][0],
                shadow_map_.cascades[0][1][1], shadow_map_.cascades[0][1][2], shadow_map_.cascades[0][1][3],
                shadow_map_.cascades[0][2][0], shadow_map_.cascades[0][2][1], shadow_map_.cascades[0][2][2],
                shadow_map_.cascades[0][2][3]);
  }
}

// The wet copy of a texture of the first person weapon's (draw.h), or the texture itself: only in a weapon's draw,
// only its colour texture (or the developer's tinted one), only a DXT1 texture of 512 texels or more (a draw taken
// for the weapon's by mistake has other things there).
void DrawPath::SetSeaSky(const float zenith[3], const float horizon[3]) {
  for (int i = 0; i < 3; ++i) {
    if (std::abs(zenith[i] - sea_sky_[0][i]) > 0.004f || std::abs(horizon[i] - sea_sky_[1][i]) > 0.004f) sea_sky_dirty_ = true;
    sea_sky_[0][i] = zenith[i], sea_sky_[1][i] = horizon[i];
  }
}

// D190: Wake Island's and Coral Sea's sea shaders also take a day sky's cube map of their own (sampler_Texture19, fetch
// 6: the same picture as the window glass's, D182), blended into the water's colour, strongest at a grazing look; the
// game's blue sky stayed in the sea under any sky (the user, 17 Nov 2026: "isn't taking into account our sky, which
// makes it look much more blue like it's reflecting the original skybox"). While the renderer's own reflection is on,
// that cube is a small one of the renderer's sky: its zenith above, its horizon around (both as the view shows them,
// greyed by the clouds' cover), darker below.
IDeviceObject* DrawPath::SeaSkyView(uint32_t stage, uint32_t fetch_constant, IDeviceObject* view,
                                    const rg::SpirvShader& shader, bool cube) {
  // D240: with or without the renderer's own reflection, every cube map the sea's shaders take (the day sky's
  // outdoorLightReflectionEnvmap of all the maps' seas too) is this one, so the water takes the hour's sky.
  if (stage != 1 || (fetch_constant != 6 && !cube) || !own_sea_sky_ || !view || !IsSeaShader(shader.GetUcodeDataHash()) ||
      REXCVAR_GET(native_x_renderer_sea_game_light))  // D245: the game's own painted sky
    return view;
  constexpr uint32_t n = 4;
  if (!sea_sky_cube_) {
    TextureDesc d;
    d.Name = "NativeXRenderer the sea's sky cube";
    d.Type = RESOURCE_DIM_TEX_CUBE;
    d.Width = d.Height = n;
    d.ArraySize = 6;
    d.MipLevels = 1;
    d.Format = TEX_FORMAT_RGBA32_FLOAT;
    d.BindFlags = BIND_SHADER_RESOURCE;
    device_->device()->CreateTexture(d, nullptr, &sea_sky_cube_);
    if (!sea_sky_cube_) return view;
    sea_sky_dirty_ = true;
  }
  if (sea_sky_dirty_) {
    sea_sky_dirty_ = false;
    std::array<std::vector<float>, 6> faces;
    const float* z = sea_sky_[0];
    const float* h = sea_sky_[1];
    for (uint32_t f = 0; f < 6; ++f) {
      faces[f].resize(n * n * 4);
      for (uint32_t y = 0; y < n; ++y)
        for (uint32_t x = 0; x < n; ++x) {
          // +Y (2) up, -Y (3) down; the sides from the zenith's way at their top to under the horizon at their foot.
          const float up = f == 2 ? 1.0f : f == 3 ? -1.0f : 0.75f - 0.5f * (float(y) + 0.5f) / float(n) * 2.0f;
          const float t = std::clamp(up, 0.0f, 1.0f), below = up < 0.0f ? 1.0f + 0.4f * up : 1.0f;
          float* p = &faces[f][(y * n + x) * 4];
          for (int c = 0; c < 3; ++c) p[c] = (h[c] + (z[c] - h[c]) * std::sqrt(t)) * below;
          p[3] = 1.0f;
        }
    }
    device_->recorder().Do([tex = sea_sky_cube_, faces = std::move(faces)](IDeviceContext* context) {
      for (uint32_t f = 0; f < 6; ++f) {
        TextureSubResData data{faces[f].data(), n * 4 * sizeof(float)};
        Box box{0, n, 0, n};
        context->UpdateTexture(tex, 0, f, box, data, RESOURCE_STATE_TRANSITION_MODE_TRANSITION,
                               RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
      }
    });
    static bool said = false;
    if (!said) {
      said = true;
      REXLOG_INFO("[native_x_renderer] sea reflection: the sea's own sky cube is the renderer's sky now (zenith {:.2f} "
                  "{:.2f} {:.2f}, horizon {:.2f} {:.2f} {:.2f})", z[0], z[1], z[2], h[0], h[1], h[2]);
    }
  }
  return sea_sky_cube_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
}

// The player's own weapon skin (weapon_skin.h): in a first person weapon's draw (not a vehicle's, not the hands'),
// its colour texture drawn with the skinned copy. The hands' material is told as WetView tells it.
IDeviceObject* DrawPath::SkinView(uint32_t stage, uint32_t fetch_constant, IDeviceObject* view,
                                  const rg::SpirvShader& shader, const rg::RegisterFile& regs) {
  if (stage != 1 || !weapon_draw_ || vehicle_draw_ || !view || !WeaponSkinNow()) return view;
  uint32_t squares = 0;
  bool hands = false;
  // Its colour texture: the largest DXT1 one (the guns' shaders also have a DXT5 map as large, their surface's relief
  // and shine, which skinned turned the Type 100 red and patchy: run skinB2), the highest numbered of equals.
  int colour = -1;
  uint32_t colour_width = 0;
  for (const auto& b : shader.GetTextureBindingsAfterTranslation()) {
    const auto f = regs.GetTextureFetch(b.fetch_constant);
    if (f.size_2d.width + 1 == 512 && f.size_2d.height + 1 == 256) hands = true;
    if (f.format == xenos::TextureFormat::k_DXT1 && f.size_2d.width + 1 == 512 && f.size_2d.height + 1 == 512) ++squares;
    if (f.format == xenos::TextureFormat::k_DXT1 && f.size_2d.width + 1 >= 256 &&
        (f.size_2d.width + 1 > colour_width || (f.size_2d.width + 1 == colour_width && int(b.fetch_constant) > colour))) {
      colour = int(b.fetch_constant), colour_width = f.size_2d.width + 1;
    }
  }
  {  // each pixel shader of the weapon's draws once: its textures, and whether it was taken for the hands'
    static std::set<uint64_t> said;
    if (said.size() < 24 && said.insert(shader.GetUcodeDataHash()).second) {
      std::string list;
      for (const auto& b : shader.GetTextureBindingsAfterTranslation()) {
        const auto f = regs.GetTextureFetch(b.fetch_constant);
        list += fmt::format(" {}:{}x{}/{}", b.fetch_constant, f.size_2d.width + 1, f.size_2d.height + 1, int(f.format));
      }
      REXLOG_INFO("[native_x_renderer] weapon skin: a weapon draw's pixel shader {:016X} ({} vertex constants{}), textures{}",
                  shader.GetUcodeDataHash(), weapon_constants_, hands || squares >= 3 ? ", the hands'" : "", list);
    }
  }
  if (int(fetch_constant) != colour) return view;
  if (!(hands || squares >= 3)) skin_gun_address_ = uint32_t(regs.GetTextureFetch(uint32_t(colour)).base_address);
  IDeviceObject* skinned = WeaponSkinView(view, hands || squares >= 3, device_->frames_presented());
  if (skinned != view) skin_tex_now_ = skinned;  // (the mesh pass draws this draw again, KeepSkinDraw)
  return skinned;
}

IDeviceObject* DrawPath::WetView(uint32_t stage, uint32_t fetch_constant, IDeviceObject* view,
                                 const rg::SpirvShader& shader, const rg::RegisterFile& regs) {
  if (stage != 1 || !(weapon_draw_ || vehicle_draw_) || !view || !seen_camera_valid_) return view;  // (D217: vehicles too)
  vehicle_relief_ = false;
  const bool tint = wet_tint_ >= 0;
  // Which texture: not by its number (the weapon's shaders differ: in some texture 2 is a small tiled detail, run
  // chk5) but by what it is: the one of 1024 texels or more, mapped once over the model. (The developer's check with
  // a number under 90 takes that texture whatever it is.)
  const bool by_number = tint && wet_tint_ < 90;
  if (by_number && fetch_constant != uint32_t(wet_tint_)) return view;
  if (!tint && wet_count_ * wet_show_ < 0.01f) return view;
  auto* original = static_cast<ITextureView*>(view);
  const TextureDesc& d = original->GetTexture()->GetDesc();
  static bool said = false;
  if (!said) {
    said = true;
    REXLOG_INFO("[native_x_renderer] wetness: the weapon's texture {}: type {} {}x{}x{} format {}", fetch_constant,
                int(d.Type), d.Width, d.Height, d.ArraySize, int(d.Format));
  }
  if ((d.Type != RESOURCE_DIM_TEX_2D && !(d.Type == RESOURCE_DIM_TEX_2D_ARRAY && d.ArraySize == 1)) ||
      d.Width < (by_number ? 32u : 256u) || d.Height < (by_number ? 32u : 256u) ||
      (d.Format != TEX_FORMAT_BC1_UNORM && d.Format != TEX_FORMAT_BC3_UNORM && !IsWeaponSkinCopy(view))) {
    return view;
  }
  if (d.Format == TEX_FORMAT_RGBA16_FLOAT) {  // the player's weapon skin's copy: the wetness drawn over it
    static bool said_skin = false;
    if (!said_skin) {
      said_skin = true;
      REXLOG_INFO("[native_x_renderer] wetness: over the weapon skin's copy (texture {}, {}x{})", fetch_constant, d.Width, d.Height);
    }
  }
  // The hands' draws, whose texture gets no drops: their material has a 512 x 256 texture among its others, the
  // weapons' have none (runs wet1 and wlog2). (Not by the shader: a hosted match draws them with others, run mrg3.)
  const uint64_t pixel_shader = shader.GetUcodeDataHash();
  bool skin_shader = false;
  // (In a hosted match their material is another: there it has four 512 x 512 DXT1 textures, its colour among them,
  // where the weapon's has one: runs wlog3, slot1 to slot4 and bump2.)
  uint32_t squares = 0;
  for (const auto& b : shader.GetTextureBindingsAfterTranslation()) {
    const auto f = regs.GetTextureFetch(b.fetch_constant);
    if (f.size_2d.width + 1 == 512 && f.size_2d.height + 1 == 256) skin_shader = true;
    if (f.format == xenos::TextureFormat::k_DXT1 && f.size_2d.width + 1 == 512 && f.size_2d.height + 1 == 512) ++squares;
  }
  if (squares >= 3) skin_shader = true;
  if (vehicle_draw_) {
    skin_shader = false;  // D217: a vehicle's textures get drops
    // Only its colour: the highest numbered of its DXT1 textures of 1024 texels or more (the Sherman's shader
    // 63E723B912B04D74: texture 4, its colour; texture 1, as large, another map, which drawn wet left the tank nearly
    // black: runs vwet1, vtint1 and vtint4).
    int colour = -1;
    for (const auto& b : shader.GetTextureBindingsAfterTranslation()) {
      const auto f = regs.GetTextureFetch(b.fetch_constant);
      if (f.format == xenos::TextureFormat::k_DXT1 && f.size_2d.width + 1 >= 1024) colour = std::max(colour, int(b.fetch_constant));
    }
    // Its other large textures only for their relief (D217, the user: "Is the wetness not bump shaded anymore?"): the
    // drop shader raises drops in one it finds a normal map and leaves any other as it is.
    if (int(fetch_constant) != colour) {
      const auto f = regs.GetTextureFetch(fetch_constant);
      if (f.size_2d.width + 1 < 512) return view;
      vehicle_relief_ = true;
    }
  }
  {
    static std::set<uint64_t> said_shaders;
    if (said_shaders.size() < 16 && said_shaders.insert(pixel_shader ^ (uint64_t(fetch_constant) << 60)).second)
      REXLOG_INFO("[native_x_renderer] wetness: the weapon's pixel shader {:016X} texture {} ({}x{}){}; its vertex "
                  "shader takes {} constants", pixel_shader, fetch_constant, d.Width, d.Height, skin_shader ? ", skin" : "",
                  weapon_constants_);
  }
  // D470: its colour (not the hands', not a vehicle's other maps) is baked with this draw's mesh after it.
  if (wet_surface_model_ && !tint && !skin_shader && !vehicle_relief_) wet_bake_view_ = original;
  // D2203: the original's data loads so far (a copy of an earlier load is made again, and its class found again).
  uint32_t loads = 0;
  if (guest_textures_) guest_textures_->ChristmasKind(fetch_constant, &loads);
  for (WetCopy& w : wet_copies_) {
    if (w.original != original) continue;
    w.used = device_->frames_presented();
    if (skin_shader && !w.skin) w.skin = true, w.asked = true, w.timeless = -1;  // a texture any skin shader draws with is skin's
    if (w.loads != loads) {
      w.loads = loads, w.timeless = -1, w.asked = true;
      w.relief = std::make_shared<WetRelief>();
    }
    // D2203: a copy that is the same at any time is made again only when the wetness it was made with changed (to the
    // last bit: while it builds or dries that is every frame, as before); the others as D217 has it.
    if (!w.asked && (!w.copy ||
                     (w.timeless == 1 ? w.count != wet_count_ || w.show != wet_show_
                                      : std::abs(w.count - wet_count_) > 0.02f || std::abs(w.show - wet_show_) > 0.03f ||
                                            std::abs(wet_seconds_ - w.seconds) > 0.0165))) {  // (D217: 60 times a second, 15 before: "The wetness shaders should all animate at a smooth 60fps")
      w.asked = true;
    }
    static int used = 0;
    if (w.copy && used < 2) {
      ++used;
      REXLOG_INFO("[native_x_renderer] wetness: a wet copy drawn with (texture {})", fetch_constant);
    }
    return w.copy ? static_cast<IDeviceObject*>(w.copy.RawPtr()) : view;
  }
  // At the most 64 textures have a copy; one not drawn with for five seconds is let go (TakeWetRequests). (At first
  // twelve, and when a thirteenth came all were dropped and made again: with a kit's several weapons that was every
  // frame, and the graphics memory ran out: run covJ.)
  if (wet_copies_.size() >= 64) return view;
  WetCopy w;
  w.original = original;
  w.vehicle = vehicle_draw_;  // D217
  w.relief_only = vehicle_draw_ && vehicle_relief_;
  w.used = device_->frames_presented();
  // The hands' skin shaders (Battlefield 1943: runs wet1 and wlog2), whose texture gets no drops.
  w.skin = skin_shader;
  w.asked = true;
  w.loads = loads;                              // D2203
  w.relief = std::make_shared<WetRelief>();     // D2203
  wet_copies_.push_back(std::move(w));
  return view;
}
bool DrawPath::TakeWetRequests(std::vector<WetRequest>& out) {
  out.clear();
  const uint64_t frame = device_->frames_presented();
  std::erase_if(wet_copies_, [frame](const WetCopy& w) { return frame > w.used + 300; });
  for (WetCopy& w : wet_copies_) {
    if (!w.asked) continue;
    w.asked = false;
    out.push_back({w.original, w.copy, w.skin, w.vehicle, w.relief_only, w.relief});
  }
  return !out.empty();
}
void DrawPath::SetWetCopy(ITextureView* original, ITextureView* copy, int timeless) {
  for (WetCopy& w : wet_copies_) {
    if (w.original != original) continue;
    w.copy = copy;
    w.count = wet_count_, w.show = wet_show_, w.seconds = wet_seconds_;
    w.timeless = int8_t(timeless);  // D2203
  }
}

bool DrawPath::WorldCamera(float eye[3], uint64_t* frame) const {
  if (!world_camera_valid_) return false;
  std::memcpy(eye, world_camera_, sizeof(world_camera_));
  if (frame) *frame = world_camera_frame_;
  return true;
}

bool DrawPath::DomeCamera(float m[4][4]) const {
  if (dome_frame_ != device_->frames_presented()) return false;
  std::memcpy(m, dome_m_, sizeof(dome_m_));
  return true;
}

uint64_t DrawPath::PixelShaderHash(const StateTracker::Program& program) {
  if (program.ucode.empty()) return 0;
  bool new_failure = false;
  rg::SpirvShader* shader = FindShader(xenos::ShaderType::kPixel, program, &new_failure);
  return shader ? shader->GetUcodeDataHash() : 0;
}

bool DrawPath::TakeProjection(GtaoProjection& out, float& z_min, float& z_max) {
  static uint32_t calls = 0;
  if (++calls % 1200 == 600) {
    for (size_t i = 0; i < projections_.size(); ++i) {
      const auto& [p, n] = projections_[i];
      REXLOG_INFO("[native_x_renderer] ambient occlusion's camera vote: {} draws: near {:.4f} far {:.1f} px {:.4f} py {:.4f} "
                  "cx {:.4f} cy {:.4f} depth range {:.4f} {:.4f}", n, p.near_plane(), p.far_plane(), p.px, p.py, p.cx,
                  p.cy, projection_ranges_[i].first, projection_ranges_[i].second);
    }
  }
  uint32_t best = 0;
  for (size_t i = 0; i < projections_.size(); ++i) {
    if (projections_[i].second > best) {
      best = projections_[i].second, out = projections_[i].first;
      z_min = projection_ranges_[i].first, z_max = projection_ranges_[i].second;
    }
  }
  projections_.clear();
  projection_ranges_.clear();
  return best >= 3;
}

// The frame's terrain (terrain.h): a terrain draw is one whose vertex shader's only texture is a 2D k_16_FLOAT texture
// of at least 1024 texels across (Battlefield 1943's heightmap, 2048 x 2048). The first one a frame is kept.
// A terrain draw: its vertex shader's only texture is a 2D k_16_FLOAT or k_16 texture of at least 1024 texels across
// (Battlefield 1943's heightmap, 2048 x 2048). The texture's binding, or null.
const rg::SpirvShader::TranslatedTextureBinding* TerrainHeightBinding(const rg::RegisterFile& regs, const rg::SpirvShader& vertex_shader) {
  // One fetch constant (the translator may bind it twice: as a 2D array and as a 3D texture).
  const auto& bindings = vertex_shader.GetTextureBindingsAfterTranslation();
  if (bindings.empty()) return nullptr;
  const auto* chosen = &bindings[0];
  for (const auto& b : bindings) {
    if (b.fetch_constant != bindings[0].fetch_constant) return nullptr;
    if (b.dimension != xenos::FetchOpDimension::k3DOrStacked && b.dimension != xenos::FetchOpDimension::kCube) chosen = &b;
  }
  const xenos::xe_gpu_texture_fetch_t fetch = regs.GetTextureFetch(chosen->fetch_constant);
  if (fetch.type != xenos::FetchConstantType::kTexture || (fetch.format != xenos::TextureFormat::k_16_FLOAT && fetch.format != xenos::TextureFormat::k_16) ||
      fetch.dimension != xenos::DataDimension::k2DOrStacked || fetch.size_2d.width + 1 < 1024) {
    return nullptr;
  }
  return chosen;
}

void DrawPath::CaptureXmasView(const rg::RegisterFile& regs, const Viewport& viewport, const Rect& scissor,
                               const PipelineState& state) {
  uint8_t camera = 255, kind = 0, world = 255, bones = 255;
  if (!CameraVote::ListedMatrices(draw_vertex_shader_, camera, kind, world, bones) || camera != 12) return;
  if (kind != 2 && !(kind == 1 && world == 16)) return;
  const uint64_t frame = device_->frames_presented();
  if (xmas_view_now_.frame != frame) {
    if (xmas_view_now_.band_count) xmas_view_last_ = xmas_view_now_;
    xmas_view_now_.frame = frame;
    xmas_view_now_.band_count = 0;
    xmas_view_now_.depth_func = 0;
  }
  // (the depth test of the first that tests nearer or further: not an equal one's, after a depth-only pass)
  if (!xmas_view_now_.depth_func && (state.depth_func == COMPARISON_FUNC_LESS ||
                                     state.depth_func == COMPARISON_FUNC_LESS_EQUAL ||
                                     state.depth_func == COMPARISON_FUNC_GREATER ||
                                     state.depth_func == COMPARISON_FUNC_GREATER_EQUAL))
    xmas_view_now_.depth_func = state.depth_func;
  // The candidates: c12 to c15 (rows: clip = row . (place, 1)); with a world at c16 (rows, and 0 0 0 1) also c12 to c15
  // times that world's inverse, the camera if c12 to c15 hold the object's world-view-projection. A view-projection
  // the table names counts four draws, either reading of the other one (whichever many objects agree on is the camera).
  const float* c = reinterpret_cast<const float*>(&regs[rg::XE_GPU_REG_SHADER_CONSTANT_000_X]);
  std::array<float, 16> cams[2];
  uint32_t weight[2] = {kind == 2 ? 4u : 1u, 1u};
  uint32_t n = 0;
  std::memcpy(cams[n++].data(), c + 12 * 4, 64);
  if (kind == 1) {
    Mat4d w{}, inverse{};
    for (int r = 0; r < 3; ++r)
      for (int k = 0; k < 4; ++k) w[r * 4 + k] = c[(16 + r) * 4 + k];
    w[15] = 1.0;
    if (Mat4dInvert(w, inverse)) {
      for (int r = 0; r < 4; ++r)
        for (int k = 0; k < 4; ++k) {
          double sum = 0.0;
          for (int j = 0; j < 4; ++j) sum += double(c[(12 + r) * 4 + j]) * inverse[j * 4 + k];
          cams[n][r * 4 + k] = float(sum);
        }
      ++n;
    }
  }
  XmasViewFrame& f = xmas_view_now_;
  uint32_t b = 0;
  while (b < f.band_count && (f.bands[b].part.viewport.MinDepth != viewport.MinDepth ||
                              f.bands[b].part.viewport.MaxDepth != viewport.MaxDepth))
    ++b;
  if (b == f.band_count) {
    if (b >= f.bands.size()) return;
    XmasViewBand& nb = f.bands[f.band_count++];
    nb.part = TerrainFrame::Partition{};
    nb.part.viewport = viewport;
    nb.part.scissor = scissor;
    for (int i = 0; i < 3; ++i) {
      nb.part.ndc_scale[i] = system_constants_.ndc_scale[i];
      nb.part.ndc_offset[i] = system_constants_.ndc_offset[i];
    }
    nb.count = 0;
    nb.votes.fill(0);
  }
  XmasViewBand& band = f.bands[b];
  for (uint32_t i = 0; i < n; ++i) {
    const std::array<float, 16>& m = cams[i];
    bool usable = true;
    for (float v : m) usable &= std::isfinite(v);
    if (!usable || !(m[12] * m[12] + m[13] * m[13] + m[14] * m[14] > 1e-10f)) continue;  // (a perspective's w row)
    uint32_t same = band.count;
    for (uint32_t k = 0; k < band.count && same == band.count; ++k) {
      bool close = true;
      for (int r = 0; r < 4 && close; ++r) {
        const float* x = &band.cams[k][r * 4];
        const float* y = &m[r * 4];
        const float scale = std::sqrt(y[0] * y[0] + y[1] * y[1] + y[2] * y[2]) + 1e-6f;
        for (int j = 0; j < 3; ++j) close &= std::abs(x[j] - y[j]) <= 2e-3f * scale;
        close &= std::abs(x[3] - y[3]) <= 2e-3f * std::max(std::abs(y[3]), scale) + 1e-3f * scale;
      }
      if (close) same = k;
    }
    if (same < band.count) {
      band.votes[same] += weight[i];
      continue;
    }
    if (band.count < band.cams.size()) {
      band.cams[band.count] = m;
      band.votes[band.count++] = weight[i];
      continue;
    }
    uint32_t least = 0;
    for (uint32_t k = 1; k < band.count; ++k)
      if (band.votes[k] < band.votes[least]) least = k;
    if (band.votes[least] <= 1) band.cams[least] = m, band.votes[least] = weight[i];
  }
}

bool XmasCameraEye(const float (*wvp)[4], double eye[3]) {
  const float* a = wvp[0];
  const float* b = wvp[1];
  const float* c = wvp[3];
  const double det = a[0] * (double(b[1]) * c[2] - double(b[2]) * c[1]) - a[1] * (double(b[0]) * c[2] - double(b[2]) * c[0]) +
                     a[2] * (double(b[0]) * c[1] - double(b[1]) * c[0]);
  if (!std::isfinite(det) || std::abs(det) < 1e-12) return false;
  const double r0 = -a[3], r1 = -b[3], r2 = -c[3];
  eye[0] = (r0 * (double(b[1]) * c[2] - double(b[2]) * c[1]) - a[1] * (r1 * c[2] - double(b[2]) * r2) +
            a[2] * (r1 * c[1] - double(b[1]) * r2)) / det;
  eye[1] = (a[0] * (r1 * c[2] - double(b[2]) * r2) - r0 * (double(b[0]) * c[2] - double(b[2]) * c[0]) +
            a[2] * (double(b[0]) * r2 - r1 * c[0])) / det;
  eye[2] = (a[0] * (double(b[1]) * r2 - r1 * c[1]) - a[1] * (double(b[0]) * r2 - r1 * c[0]) +
            r0 * (double(b[0]) * c[1] - double(b[1]) * c[0])) / det;
  return std::isfinite(eye[0]) && std::isfinite(eye[1]) && std::isfinite(eye[2]);
}

const DrawPath::XmasViewFrame* DrawPath::XmasViewFrameAt(uint64_t frame) const {
  const XmasViewFrame* f = xmas_view_now_.frame == frame && xmas_view_now_.band_count ? &xmas_view_now_ : nullptr;
  if (!f && xmas_view_now_.frame + 1 == frame && xmas_view_now_.band_count) f = &xmas_view_now_;
  if (!f && xmas_view_last_.frame + 1 >= frame && xmas_view_last_.frame != ~0ull && xmas_view_last_.band_count)
    f = &xmas_view_last_;
  return f;
}

uint32_t DrawPath::XmasViewCameras(uint64_t frame, std::array<float, 16>* out, uint32_t max) const {
  const XmasViewFrame* f = XmasViewFrameAt(frame);
  uint32_t n = 0;
  for (uint32_t b = 0; f && b < f->band_count; ++b)
    for (uint32_t k = 0; k < f->bands[b].count && n < max; ++k) out[n++] = f->bands[b].cams[k];
  return n;
}

bool DrawPath::XmasViewNow(TerrainFrame* out, uint64_t frame, const XmasPick& pick) const {
  const XmasViewFrame* f = XmasViewFrameAt(frame);
  if (!f) return false;
  out->valid = false;
  out->partition_count = 0;
  out->depth_func = f->depth_func;
  for (uint32_t b = 0; b < f->band_count && out->partition_count < out->partitions.size(); ++b) {
    const XmasViewBand& band = f->bands[b];
    if (!band.count) continue;
    uint32_t best = band.count;
    float best_cam[4][4];
    for (uint32_t k = 0; k < band.count; ++k) {
      if (best < band.count && band.votes[k] <= band.votes[best]) continue;
      float cam[4][4], use[4][4];
      std::memcpy(cam, band.cams[k].data(), sizeof(cam));
      std::memcpy(use, cam, sizeof(use));
      if (pick && !pick(cam, use)) continue;  // D605
      best = k;
      std::memcpy(best_cam, use, sizeof(best_cam));
    }
    if (best == band.count) continue;
    TerrainFrame::Partition& p = out->partitions[out->partition_count++];
    p = band.part;
    std::memcpy(p.wvp, best_cam, sizeof(p.wvp));
    p.draws = band.votes[best];
    p.only_model = -1;
  }
  out->valid = out->partition_count != 0;
  return out->valid;
}

void DrawPath::CaptureTerrain(const rg::RegisterFile& regs, const rg::SpirvShader& vertex_shader,
                              const Viewport& viewport, const Rect& scissor, const PipelineState& state) {
  const auto* chosen = TerrainHeightBinding(regs, vertex_shader);
  if (!chosen) return;
  const auto& binding = *chosen;
  const xenos::xe_gpu_texture_fetch_t fetch = regs.GetTextureFetch(binding.fetch_constant);
  TerrainFrame& t = *terrain_;
  ++t.draws;
  {  // D252: this patch, for the planar reflection's underwater test.
    const float* c = reinterpret_cast<const float*>(&regs[rg::XE_GPU_REG_SHADER_CONSTANT_000_X]);
    terrain_patch_ = true;
    terrain_patch_at_[0] = c[21 * 4], terrain_patch_at_[1] = c[21 * 4 + 2], terrain_patch_at_[2] = c[20 * 4];
    terrain_patch_at_[3] = c[22 * 4 + 2], terrain_patch_at_[4] = c[22 * 4 + 3];
    terrain_patch_height_[0] = c[20 * 4 + 1], terrain_patch_height_[1] = c[21 * 4 + 1];
    terrain_patch_fetch_ = fetch;
  }
  {  // NXR_TERRAIN_PATCH_LOG=1 (a diagnosis aid, D252): one frame's terrain draws, 60 s in: c20 to c24 and the counts.
    static const bool patch_log = std::getenv("NXR_TERRAIN_PATCH_LOG") != nullptr;
    static const auto started = std::chrono::steady_clock::now();
    static uint64_t frame = 0;
    static int n = 0;
    if (patch_log && n < 80 && std::chrono::steady_clock::now() - started > std::chrono::seconds(60)) {
      const uint64_t now = device_->frames_presented();
      if (!frame) frame = now;
      if (now == frame) {
        ++n;
        const float* c = reinterpret_cast<const float*>(&regs[rg::XE_GPU_REG_SHADER_CONSTANT_000_X]);
        std::string line;
        for (uint32_t r = 16; r < 28; ++r)
          line += fmt::format(" c{}=({:.3f} {:.3f} {:.3f} {:.3f})", r, c[r * 4], c[r * 4 + 1], c[r * 4 + 2], c[r * 4 + 3]);
        REXLOG_INFO("[native_x_renderer] terrain patch {}: {} vertices{}", n,
                    regs.values[rg::XE_GPU_REG_VGT_DRAW_INITIATOR] >> 16, line);
      }
    }
  }
  const uint32_t* c = &regs[rg::XE_GPU_REG_SHADER_CONSTANT_000_X];
  auto get = [&](uint32_t reg, float* out) { std::memcpy(out, &c[reg * 4], 16); };
  // Its depth partition (by the viewport's depth range).
  {
    uint32_t p = 0;
    while (p < t.partition_count && (t.partitions[p].viewport.MinDepth != viewport.MinDepth ||
                                     t.partitions[p].viewport.MaxDepth != viewport.MaxDepth)) {
      ++p;
    }
    if (p == t.partition_count && p < t.partitions.size()) {
      TerrainFrame::Partition& n = t.partitions[t.partition_count++];
      for (uint32_t r = 0; r < 4; ++r) get(12 + r, n.wvp[r]);
      n.viewport = viewport;
      n.scissor = scissor;
      for (uint32_t i = 0; i < 3; ++i) {
        n.ndc_scale[i] = system_constants_.ndc_scale[i];
        n.ndc_offset[i] = system_constants_.ndc_offset[i];
      }
      n.draws = 0;
    }
    if (p < t.partition_count) ++t.partitions[p].draws;
  }
  if (t.valid) return;
  for (uint32_t r = 0; r < 4; ++r) get(12 + r, t.wvp[r]);
  get(20, t.scale);
  get(21, t.offset);
  get(22, t.uv);
  for (uint32_t i = 0; i < 3; ++i) {
    t.ndc_scale[i] = system_constants_.ndc_scale[i];
    t.ndc_offset[i] = system_constants_.ndc_offset[i];
  }
  t.viewport = viewport;
  t.scissor = scissor;
  t.depth_func = state.depth_func;
  t.depth_clip = state.depth_clip != 0;
  t.height = textures_->View(binding.fetch_constant, fetch, binding.dimension, binding.is_signed);
  t.height_size = fetch.size_2d.width + 1;
  t.height_unorm = fetch.format == xenos::TextureFormat::k_16;
  t.vertex_shader = vertex_shader.GetUcodeDataHash();
  t.valid = t.height != nullptr;
  // Research for puddles in craters ("have it create puddles during rainfall where craters form on the map",
  // 14 Nov 2026): does the terrain's height texture change when a crater forms? Once a second its data in the game's
  // memory is looked over in 256 parts, and a change is logged: how many parts, and how the heights there moved.
  {
    static uint64_t last_frame = 0;
    const uint64_t frame = device_->frames_presented();
    auto* kernel = rex::system::kernel_state();
    if (frame >= last_frame + 60 && kernel && kernel->memory()) {
      last_frame = frame;
      const uint32_t width = fetch.size_2d.width + 1, height = fetch.size_2d.height + 1;
      const size_t bytes = size_t(width) * height * 2;
      const uint8_t* data = kernel->memory()->TranslatePhysical<const uint8_t*>(uint32_t(fetch.base_address) << 12);
      static std::vector<uint64_t> seen;
      static uint32_t seen_base = 0;
      static int said = 0;
      if (data && bytes >= 4096 && bytes <= (64u << 20)) {
        const size_t part = bytes / 256;
        std::vector<uint64_t> now(256);
        for (size_t i = 0; i < 256; ++i) now[i] = XXH3_64bits(data + i * part, part);
        if (seen.size() == 256 && seen_base == uint32_t(fetch.base_address)) {
          uint32_t changed = 0, first = 256;
          for (uint32_t i = 0; i < 256; ++i)
            if (now[i] != seen[i]) ++changed, first = std::min(first, i);
          if (changed && said < 200) {
            ++said;
            REXLOG_INFO("[native_x_renderer] crater research: the terrain's heights changed in {} of 256 parts (the first: "
                        "part {}); {}x{} texels at {:05X}", changed, first, width, height, uint32_t(fetch.base_address));
          }
        } else {
          REXLOG_INFO("[native_x_renderer] crater research: watching the terrain's heights, {}x{} texels (format {}) at "
                      "{:05X}", width, height, uint32_t(fetch.format), uint32_t(fetch.base_address));
        }
        seen = std::move(now), seen_base = uint32_t(fetch.base_address);
      }
    }
  }
  static uint32_t logged = 0;
  if (logged++ < 3)
    REXLOG_INFO("[native_x_renderer] terrain: terrain draw VS {:016X}, heightmap fetch {} ({} texels, view {})",
                t.vertex_shader, binding.fetch_constant, t.height_size, t.valid ? "found" : "missing");
}

// SetHudClassify: one boxed draw's place. Its inline vertices' first two floats (big endian) are a quad's corners in the
// quad's own space (Battlefield 1943: -1..1, run 12 Nov 20:17); the vertex shader places it with its constants. Tried
// in turn: each pair of consecutive used registers as rows (x' = r.(x, y, 0, 1), y' = (r+1).(x, y, 0, 1)), then each
// four as a column major matrix (x' = r.x x + (r+1).x y + (r+3).x). The first that puts every corner in clip space
// (within 1.5) is the draw's place. Unknown: boxed in the middle.
bool DrawPath::HudClipExtent(std::span<const Copy> copies, uint32_t count, double out[4]) const {
  float e[4];
  if (!InlineExtent(copies, count, e)) return false;
  const float cx[4] = {e[0], e[1], e[0], e[1]}, cy[4] = {e[2], e[2], e[3], e[3]};
  const size_t used = std::min(vertex_registers_.size(), vertex_constants_.size() / 16);
  auto reg = [&](size_t i) { return reinterpret_cast<const float*>(vertex_constants_.data() + i * 16); };
  auto place = [&](auto&& fx, auto&& fy) {
    double l = 1e30, h = -1e30, yl = 1e30, yh = -1e30;
    for (int k = 0; k < 4; ++k) {
      const double x = fx(cx[k], cy[k]), y = fy(cx[k], cy[k]);
      if (!std::isfinite(x) || !std::isfinite(y) || std::fabs(x) > 6.0 || std::fabs(y) > 6.0) return false;
      l = std::min(l, x), h = std::max(h, x), yl = std::min(yl, y), yh = std::max(yh, y);
    }
    if (h - l < 1e-4 || yh - yl < 1e-4) return false;
    out[0] = l, out[1] = h, out[2] = yl, out[3] = yh;
    return true;
  };
  for (size_t i = 0; i + 1 < used; ++i) {
    if (vertex_registers_[i + 1] != vertex_registers_[i] + 1) continue;
    const float *a = reg(i), *b = reg(i + 1);
    if (place([&](float x, float y) { return double(a[0]) * x + a[1] * y + a[3]; },
              [&](float x, float y) { return double(b[0]) * x + b[1] * y + b[3]; }))
      return true;
  }
  for (size_t i = 0; i + 3 < used; ++i) {
    if (vertex_registers_[i + 3] != vertex_registers_[i] + 3) continue;
    const float *a = reg(i), *b = reg(i + 1), *d = reg(i + 3);
    if (place([&](float x, float y) { return double(a[0]) * x + b[0] * y + d[0]; },
              [&](float x, float y) { return double(a[1]) * x + b[1] * y + d[1]; }))
      return true;
  }
  return false;
}

DrawPath::HudPlace DrawPath::ClassifyHudDraw(std::span<const Copy> copies, uint64_t vertex_shader) {
  HudPlace place;
  HudTally& t = hud_tally_;
  ++t.draws;
  const uint32_t initiator = registers_->values[rg::XE_GPU_REG_VGT_DRAW_INITIATOR];
  const uint32_t count = initiator >> 16;
  float cx[4] = {}, cy[4] = {};  // the quad's extent's corners
  bool have_quad = false;
  if (copies.size() == 1 && count && copies[0].data) {
    const uint32_t stride = copies[0].size / count;
    if (stride >= 8) {
      float lo_x = 1e30f, hi_x = -1e30f, lo_y = 1e30f, hi_y = -1e30f;
      for (uint32_t v = 0; v < count; ++v) {
        float xy[2];
        for (int i = 0; i < 2; ++i) {
          uint32_t word;
          std::memcpy(&word, copies[0].data + size_t(v) * stride + i * 4, 4);
          word = rex::byte_swap(word);
          std::memcpy(&xy[i], &word, 4);
        }
        if (!std::isfinite(xy[0]) || !std::isfinite(xy[1])) continue;
        lo_x = std::min(lo_x, xy[0]), hi_x = std::max(hi_x, xy[0]);
        lo_y = std::min(lo_y, xy[1]), hi_y = std::max(hi_y, xy[1]);
      }
      if (lo_x <= hi_x) {
        const float xs[4] = {lo_x, hi_x, lo_x, hi_x}, ys[4] = {lo_y, lo_y, hi_y, hi_y};
        std::memcpy(cx, xs, sizeof(cx)), std::memcpy(cy, ys, sizeof(cy));
        have_quad = true;
      }
    }
  }
  auto reg = [&](size_t i) {  // the i-th used register's four floats
    const float* f = reinterpret_cast<const float*>(vertex_constants_.data() + i * 16);
    return f;
  };
  const size_t used = std::min(vertex_registers_.size(), vertex_constants_.size() / 16);
  double lo = 1e30, hi = -1e30, y_lo = 1e30, y_hi = -1e30;  // the placed quad's extent in clip space
  enum class How { kNone, kRows, kColumns } how = How::kNone;  // worded only for the debug log (once a draw before)
  uint32_t how_register = 0;
  auto try_place = [&](auto&& fx, auto&& fy) {
    double l = 1e30, h = -1e30, yl = 1e30, yh = -1e30;
    for (int k = 0; k < 4; ++k) {
      const double x = fx(cx[k], cy[k]), y = fy(cx[k], cy[k]);
      if (!std::isfinite(x) || !std::isfinite(y) || std::fabs(x) > 6.0 || std::fabs(y) > 6.0) return false;
      l = std::min(l, x), h = std::max(h, x), yl = std::min(yl, y), yh = std::max(yh, y);
    }
    // A quad of some size placed by it (a row with no x or y term, such as (0, 0, 1, 0), puts every corner at one
    // point: not a transform, 12 Nov 20:40's text batches).
    if (h - l < 1e-4 || yh - yl < 1e-4) return false;
    lo = l, hi = h, y_lo = yl, y_hi = yh;
    return true;
  };
  if (have_quad) {
    for (size_t i = 0; i + 1 < used && how == How::kNone; ++i) {
      if (vertex_registers_[i + 1] != vertex_registers_[i] + 1) continue;
      const float *a = reg(i), *b = reg(i + 1);
      if (try_place([&](float x, float y) { return double(a[0]) * x + a[1] * y + a[3]; },
                    [&](float x, float y) { return double(b[0]) * x + b[1] * y + b[3]; }))
        how = How::kRows, how_register = vertex_registers_[i];
    }
    for (size_t i = 0; i + 3 < used && how == How::kNone; ++i) {
      if (vertex_registers_[i + 3] != vertex_registers_[i] + 3) continue;
      const float *a = reg(i), *b = reg(i + 1), *d = reg(i + 3);
      if (try_place([&](float x, float y) { return double(a[0]) * x + b[0] * y + d[0]; },
                    [&](float x, float y) { return double(a[1]) * x + b[1] * y + d[1]; }))
        how = How::kColumns, how_register = vertex_registers_[i];
    }
  }
  const char* result = "middle";
  HudPrev& prev = hud_prev_;
  // A mesh from vertex buffers with a 3D matrix (its third row not the 2D layer's (0, 0, 1, 0)): an overlay projected by
  // the game's camera, which the ultrawide hook already widened (12 Nov 21:10: the sniper scope's black mask, drawn
  // after the composite, boxed as "unknown"): drawn as the 3D view is, not boxed.
  bool mesh_3d = false;
  if (!have_quad && used >= 3) {
    const float* r2 = reg(2);
    mesh_3d = std::fabs(r2[0]) > 1e-4f || std::fabs(r2[1]) > 1e-4f || std::fabs(r2[3]) > 1e-3f;
  }
  if (how == How::kNone && mesh_3d) {
    ++t.stretched, result = "3D mesh, as the view";
    place.mode = HudMode::kStretch;
    hud_mesh_ = true;
  } else if (how == How::kNone) {
    // Not placed by a transform we know (a text batch): as the draw before it in this frame, the rest of its widget.
    ++t.unknown, result = "unknown";
    if (prev.valid && prev.place.mode == HudMode::kBox) place = prev.place, result = "unknown, as the last";
  } else if (double label_x = -1;
             // A name tag (a world marker's label): a line of text from a font sheet (format 2, 8 bit: the game's
             // glyph atlases in every language), drawn whole, placed by its marker's projected point as the marker's
             // icon is (below), before the edge rules (1 Dec 2026, a 5120x1440 screen, NXR_HUD_MARKER_LOG: names near
             // the sides were taken as drawn from a screen edge and stretched to it; the others, too wide for the
             // icon test, stayed in the 16:9 box and drifted off their soldiers outside the middle). Every logged name
             // sat one of two ways to its point, within 12 canvas px: its left edge 12 px right of the point (the
             // icon's centre, the name after it on its line), or its centre on the point. Only those two, within
             // 16 px, so no other marker's point is taken. Sizes in canvas px (the HUD's 1280x720 at any resolution).
             // Still short: a name past the canvas's own edge (x < 0 or > 1280) loses its glyphs, or all of it, near
             // the screen's sides while its icon stays (the game drops them before they reach the renderer). The
             // better fix, still to be researched (the function not yet found), is in the game: widen the bounds its
             // HUD text clips and culls labels by to the widened canvas, so names are drawn as far out as the icons;
             // this matching then places them unchanged.
             aspect_box_ && !hud_menu_ && !hud_scope_ && hud_sheet_format_ == 2 && [&] {
               const double w = (hi - lo) * 640.0, h = (y_hi - y_lo) * 360.0;
               if (h < 6.0 || h > 96.0 || w <= h || w > 640.0) return false;
               const double left = (lo + 1.0) * 640.0, cx = ((lo + hi) * 0.5 + 1.0) * 640.0,
                            cy = (1.0 - (y_lo + y_hi) * 0.5) * 360.0;
               // The latest point (the projections of the last 200 ms are kept: the nearest could be a frame old,
               // and the name then lagged behind its icon).
               return NearHudMarker(left - 12.0, cy, 16.0, &label_x, nullptr, true) ||
                      NearHudMarker(cx, cy, 16.0, &label_x, nullptr, true);
             }()) {
    ++t.middle, ++t.markers, result = "world marker's label";
    place.mode = HudMode::kPoint;
    place.point_x = label_x;
  } else if (lo < -1.02 && hi > 1.02) {
    // Past both edges (a scope's mask: a round hole in black larger than the screen): drawn twice, stretched to reach
    // the screen's edges, then in the middle so its hole stays round (DrawInternal).
    ++t.stretched, result = "oversize, twice";
    place.mode = HudMode::kOversize;
  } else if (hi - lo >= 1.8) {  // across the whole width (clip space is 2 wide)
    ++t.stretched, result = "stretched";
    place.mode = HudMode::kStretch;
  } else if (lo <= -0.97 && hi - lo >= 0.15) {  // from the canvas's left edge: from the screen's (not a small icon)
    ++t.left, result = "to the left edge";
    place.mode = HudMode::kExtendLeft;
  } else if (hi >= 0.97 && hi - lo >= 0.15) {
    ++t.right, result = "to the right edge";
    place.mode = HudMode::kExtendRight;
  } else if (const HudPanel* panel = [&]() -> const HudPanel* {
               for (auto it = hud_panels_.rbegin(); it != hud_panels_.rend(); ++it)
                 if (lo >= it->lo - 0.005 && hi <= it->hi + 0.005 && y_lo >= it->y_lo - 0.005 && y_hi <= it->y_hi + 0.005)
                   return &*it;
               return nullptr;
             }()) {
    // Inside a panel drawn before it: where the panel went.
    place = panel->place, result = "in a panel";
    ++(place.align == 0.0f ? t.left : place.align == 1.0f ? t.right : t.middle);
  } else if (double marker_x = -1;
             !hud_menu_ &&
             // 13 Nov 2026 ("separate world markers ... so they don't interfere with player HUD elements"): what a
             // draw is drawn from tells them apart where its place cannot. The game's crosshairs, gunsights and scope
             // marks are on a sheet of their own (Battlefield 1943: menu/hud_crosshair_textures, 256 x 256, 8_8_8_8),
             // and nothing on it marks a place in the world: a draw from it is never a world marker, however near
             // one it passes.
             !(hud_sheet_format_ == 6 && hud_sheet_w_ == 256 && hud_sheet_h_ == 256) &&
             // Only a draw the size and shape of a marker's icon or of a letter of its label (6 to 44 canvas pixels
             // each way, not a line). The middle of the screen is where whatever the game projects as the aim moves
             // passes, and a sight drawn there in pieces was taken apart piece by piece as each came within reach of
             // such a point: a scope's crosshair and mil dots (13 Nov), then a plane's gunsight, whose ring is larger
             // than any marker and whose bars are lines ("invisible when you first get in the plane ... glitchy").
             [&] {
               const double w = (hi - lo) * 640.0, h = (y_hi - y_lo) * 360.0;
               // D206: a ring round a marker, square, up to 56 (the squad leader's order on a flag, 44 to 45: the
               // user, 19 Nov 2026, "instead staying locked over the flag icon, it drifts as the camera moves"; run
               // ring1). A plane's gunsight ring is far larger.
               const bool square = w <= h * 1.2 && h <= w * 1.2;
               static const bool old_limit = std::getenv("NXR_HUD_MARKER_44") != nullptr;  // (a diagnosis aid: as before)
               const double most = square && !old_limit ? 56.0 : 44.0;
               return w >= 6.0 && w <= most && h >= 6.0 && h <= most && w <= h * 2.5 && h <= w * 2.5;
             }() &&
             NearHudMarker(((lo + hi) * 0.5 + 1.0) * 640.0, (1.0 - (y_lo + y_hi) * 0.5) * 360.0, 48.0, &marker_x)) {
    // A world marker (the game's projection noted it, NoteHudMarker): its centre where the 3D view shows that place,
    // its size the HUD's. Every piece of one marker moves by the marker's own place, not by its own centre (13 Nov:
    // a plane's gunsight, drawn in several pieces around one projected point, came apart and shifted in flight).
    ++t.middle, ++t.markers, result = "world marker";
    place.mode = HudMode::kPoint;
    // Not through a scope: its crosshair and mil dots are drawn near the flags seen through it, and moved by a
    // flag's place they came off the sight as the camera turned (13 Nov: "displacing the crosshair and mildots").
    place.point_x = hud_scope_ ? -1 : marker_x;
  } else if (prev.valid && prev.place.mode == HudMode::kBox && prev.vertex_shader == vertex_shader &&
             y_lo <= prev.y_hi && y_hi >= prev.y_lo && lo >= prev.lo - 0.02 && lo <= prev.hi + 0.15) {
    // The next glyph of a line, the next part of a bar: where the first went.
    place = prev.place, result = "as the last";
    ++(place.align == 0.0f ? t.left : place.align == 1.0f ? t.right : t.middle);
  } else if (hud_edges_ && !hud_menu_ && (lo + hi) * 0.5 <= -0.4) {
    ++t.left, result = "left";
    place.align = 0.0f;
  } else if (hud_edges_ && !hud_menu_ && (lo + hi) * 0.5 >= 0.4) {
    ++t.right, result = "right";
    place.align = 1.0f;
  } else {
    ++t.middle;
  }
  if (how != How::kNone) {
    // The height it is scaled about (HudPlace::anchor_y), unless it took its place from a panel or the last draw.
    if (const std::string_view r = result; r != "in a panel" && r != "as the last" && r != "unknown, as the last") {
      const double yc = (y_lo + y_hi) * 0.5, xc = (lo + hi) * 0.5;
      place.anchor_y = yc > 0.34 ? 0.0f : yc < -0.34 ? 1.0f : 0.5f;
      place.anchor_x = xc < -0.34 ? 0.0f : xc > 0.34 ? 1.0f : 0.5f;
    }
    if (lo <= -0.99 && hi >= 0.99 && y_lo <= -0.99 && y_hi >= 0.99 && hi <= 1.01 && lo >= -1.01) hud_backdrop_ = true;
    place.lo = lo, place.hi = hi, place.y_lo = y_lo, place.y_hi = y_hi;
    prev = {true, vertex_shader, lo, hi, y_lo, y_hi, place};
    if (place.mode == HudMode::kBox && y_hi - y_lo < 1.9) hud_area_ += (hi - lo) * (y_hi - y_lo);
    // Only a panel anchored to an edge passes its place on (a minimap's icons stay in it as it turns): a large
    // container in the middle took every widget into the middle with it (12 Nov 21:30, unzoomed).
    if (place.mode == HudMode::kBox && place.align != 0.5f && hi - lo >= 0.12 && y_hi - y_lo >= 0.2 &&
        y_hi - y_lo < 1.9)
      hud_panels_.push_back({lo, hi, y_lo, y_hi, place});
    // Moved since the last frame at the same order and size: a world marker for the next 3 s (90 frames at 30).
    const size_t index = hud_seen_.size();
    const HudSeen seen{(lo + hi) * 0.5, (y_lo + y_hi) * 0.5, hi - lo, y_hi - y_lo};
    if (index < hud_seen_last_.size()) {
      const HudSeen& last = hud_seen_last_[index];
      const bool same_size = std::fabs(last.w - seen.w) < 0.002 && std::fabs(last.h - seen.h) < 0.002;
      const bool moved = std::fabs(last.cx - seen.cx) > 0.003 || std::fabs(last.cy - seen.cy) > 0.003;
      if (hud_moved_frames_.size() <= index) hud_moved_frames_.resize(index + 1, 0);
      uint8_t& run = hud_moved_frames_[index];
      // Three frames in a row: a line added to the HUD shifts the draws after it once, a marker moves on and on.
      run = same_size && moved && std::string_view(result) != "in a panel" ? uint8_t(std::min(run + 1, 3)) : 0;
      if (run >= 3) {
        if (hud_moving_until_.size() <= index) hud_moving_until_.resize(index + 1, 0);
        hud_moving_until_[index] = hud_frame_ + 180;
        // NXR_HUD_MARKER_LOG=1 (a diagnosis aid, 19 Nov 2026: the squad leader's order ring drifts off its flag as the
        // camera turns): a draw that moves on at one size and is not taken for a world marker, once a size and sheet,
        // with its size in canvas pixels, its sheet and the nearest point the game projected.
        static const bool log = std::getenv("NXR_HUD_MARKER_LOG") != nullptr;
        if (log && std::string_view(result) != "world marker") {
          static std::set<uint64_t> said;
          const double w = (hi - lo) * 640.0, h = (y_hi - y_lo) * 360.0;
          const double px = ((lo + hi) * 0.5 + 1.0) * 640.0, py = (1.0 - (y_lo + y_hi) * 0.5) * 360.0;
          const uint64_t key = uint64_t(std::lround(w)) << 40 | uint64_t(std::lround(h)) << 24 |
                               uint64_t(hud_sheet_w_ & 0xFFF) << 12 | uint64_t(hud_sheet_h_ & 0xFFF);
          if (said.size() < 64 && said.insert(key).second) {
            double mx = -1;
            const bool close_by = NearHudMarker(px, py, 160.0, &mx);
            const bool in_reach = NearHudMarker(px, py, 48.0);
            REXLOG_INFO("[native_x_renderer] HUD marker log: a moving draw not taken for a world marker: {:.0f} x {:.0f} "
                        "canvas px at {:.0f}, {:.0f} ({}); sheet {}x{} format {}; vertex shader {:016X}; nearest "
                        "projected point x {} ({})",
                        w, h, px, py, result, hud_sheet_w_, hud_sheet_h_, hud_sheet_format_, vertex_shader,
                        close_by ? fmt::format("{:.0f}", mx) : std::string("none within 160 px"),
                        in_reach ? "within 48 px" : "not within 48 px");
          }
        }
      }
    }
    if (hud_seen_.size() < 4096) hud_seen_.push_back(seen);
  }
  // The scope research (Battlefield 1943 Reborn 0.4.1, the picture in picture scope): with the HUD debug on, each kind
  // of 2D draw once (its vertex shader, how it was placed, its extent), so the sniper scope's mask can be told apart.
  if (hud_debug_) {
    static std::set<std::pair<uint64_t, std::string>> seen_kinds;
    if (seen_kinds.size() < 400 && seen_kinds.insert({vertex_shader, result}).second)
      REXLOG_INFO("[native_x_renderer] HUD kind: vs {:016X} -> {} (quad {} x {:.2f}..{:.2f} y {:.2f}..{:.2f}, clip x {:.2f}..{:.2f} "
                  "y {:.2f}..{:.2f}, {} registers, phase {})",
                  vertex_shader, result, have_quad ? count : 0, cx[0], cx[1], cy[0], cy[2], lo, hi, y_lo, y_hi, used,
                  hud_menu_ ? "menu" : "game");
  }
  if (hud_debug_ && t.sampled < 12) {
    ++t.sampled;
    std::string regs_text;
    for (size_t i = 0; i < std::min<size_t>(used, 6); ++i) {
      const float* f = reg(i);
      regs_text += fmt::format(" c{}({:.3f} {:.3f} {:.3f} {:.3f})", vertex_registers_[i], f[0], f[1], f[2], f[3]);
    }
    t.samples += fmt::format(" [quad {} x {:.2f}..{:.2f} y {:.2f}..{:.2f}; {}: x {:.2f}..{:.2f} -> {}{};{}]",
                             have_quad ? count : 0, cx[0], cx[1], cy[0], cy[2],
                             how == How::kNone ? std::string("none")
                                               : fmt::format("{} c{}", how == How::kRows ? "rows" : "columns", how_register),
                             lo, hi, result,
                             hud_menu_ ? " (menu)" : "", regs_text);
  }
  return place;
}

std::string DrawPath::TakeHudLog() {
  HudTally& t = hud_tally_;
  std::string s = fmt::format("{} draws ({} stretched full width, {} left, {} right, {} middle, {} place unknown; {} "
                              "world markers; {} menu frames);{}",
                              t.draws, t.stretched, t.left, t.right, t.middle, t.unknown, t.markers, t.menu_frames,
                              t.samples);
  t = {};
  return s;
}

}  // namespace native_x_renderer
