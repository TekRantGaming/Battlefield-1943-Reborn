// The recording of a draw (task T-0041, item 4 of docs/renderer-draw.md "What is left", "the recording of a draw"):
// one part of a game draw call, from the native state of T-0040, recorded as Vulkan commands on our backend with the
// pieces of this folder. Nothing of the game, ReXGlue, NativeXRenderer or DiligentCore is used.
//
// It does what NativeXRenderer's DrawPath::DrawInternal (draw.cpp) does for a draw of the game, in its order, without
// Reborn's features (the sky, the HUD placement and scaling, the jitter, the glass, sea and object motion, the grass,
// the crosshair, the scope, the research logs) and without the waits for translations and pipelines (D101): a draw
// whose pipeline a worker still compiles is skipped, as NativeXRenderer skips it when it does not wait.
//
//  1. The EDRAM mode: only color and depth, or depth only.
//  2. The shaders: the analysis records of the vertex shader and of the pixel shader loaded (T-0169), by microcode
//     hash. A shader that exports to memory is not drawn. Rasterization must be possible.
//  3. The primitives (Primitives::process); a draw of no host vertices or of a host type with no topology is not drawn.
//  4. The modifications (ChooseModifications), then the translations of the prepared set and their modules.
//  5. The targets: the colors the pixel shader writes with a mask, depth when it is tested; the fixed state; with
//     host MSAA (task T-0222, targets.h) the twins when every target has one of the same samples, each brought up to
//     date (its copies outside the render pass); the pipeline (Pipelines::get) for the formats and samples of those
//     targets.
//  6. The viewport and scissor; an empty one is not drawn.
//  7. The textures the shaders sample (TextureBindings::request), the vertex fetch constants (a draw reading one that
//     is not a vertex fetch is dropped), the constants of the five buffers.
//  8. Outside the render pass, only when something is to be done: the texture loads, the copies of the vertex ranges
//     and of the guest or converted indices, the barrier after them, the barriers of resolved textures sampled, and
//     the barriers of the targets when a new render pass begins. A render pass is kept open from draw to draw while
//     the targets stay the same and nothing has to be recorded outside it.
//  9. The pipeline, the four descriptor sets, the viewport (with DiligentCore's flip: y at the bottom and a negative
//     height, so the shaders' NDC of the SDK's Direct3D setting land the right way up), the scissor, the blend
//     constants, the stencil reference when stencil is on, the index buffer, and the draw.
//
// The caller owns the command buffer and the submits. Before it records anything else into the command buffer (a
// clear, a resolve, the end of the frame) it calls end_pass. After a submit it calls submitted with the submit's point.
//
// The hooks of the features (task T-0226): NativeXRenderer's DrawInternal changes some game draws for Reborn's
// features while it records them (draw.cpp: the reticle cut to the scope's lens, D168's SetScopeClip; the weapon skin's
// view in place of the gun's colour texture, SkinView). A DrawHook is told each draw that is to be recorded, after
// every check that can refuse it and before its commands, with the classes of the features' frame when a classifier
// is set (the game glue sets one); it may change the host scissor and replace the image view of a texture binding.
// It is told again after the draw. With no hook, nothing of this runs and the draws are recorded as before.
// Since 0.4.8.12 (docs/r2d/core.md H5 to H7) a hook says which calls it takes (DrawHook::calls), so a draw pays for
// those alone: `choose` before the pipeline is looked up (another pixel shader, other fixed state), `constants`
// before the float constants are uploaded, `before` with the viewport, the scissor and the texture views, `after`.
//
// A draw drawn again with a feature's own pixel shader (task T-0264, NativeXRenderer's KeepSkinDraw and DrawSkinOver):
// draw_over takes a draw's call (a kept one, features/game/kept_draws.h) and a DrawOver, and records the draw with
// the feature's fragment module, into the feature's color attachment, tested EQUAL against the depth the feature
// names, with the feature's descriptor set at set 3. Steps 1 to 8 are the draw's, so its translated vertex shader,
// its constants, its vertex fetches and vertex textures, its viewport, scissor, primitive and indices are the same;
// only the pipeline (Pipelines::get_over, over_state) and the render pass are the feature's.
// docs/renderer-feature-frame.md says how a feature uses it.
//
// The same without the work of a draw (docs/r2d/core.md H9): `recorded` gives the last draw as it was recorded, its
// shaders, state, indices and the places of its constants and texture sets, some hundred bytes. `replay` draws it
// again in the same frame with a DrawOver. Nothing is looked up, translated, packed or uploaded again. A pass of many
// draws keeps one render pass open (DrawOver::keep_open).
//
// Host C++20 with the Vulkan headers. Threads: one thread at a time.
#pragma once
#include <chrono>
#include <cstdint>
#include <map>
#include <deque>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "../../backend/backend.h"
#include "../../resources/src/load.h"
#include "../../resources/src/ranges.h"
#include "../../shaders/prepared_set.h"
#include "constant_buffers.h"
#include "constants.h"
#include "draw_call.h"
#include "draw_changes.h"
#include "draw_textures.h"
#include "geometry.h"
#include "ground_shaders.h"
#include "host_textures.h"
#include "kept_table.h"
#include "pipeline_state.h"
#include "matched_pipelines.h"
#include "pipelines.h"
#include "primitives.h"
#include "samplers.h"
#include "soft_shadows.h"
#include "targets.h"
#include "texture_bindings.h"
#include "texture_sets.h"
#include "texture_views.h"
#include "vertex_ranges.h"
#include "particle_light.h"
#include "vertex_resolves.h"

namespace bf::device {
struct State;
}

namespace bf::render::draw {

class ChangeFinder;
class DrawHook;
class DrawClassifier;
struct DrawHookInfo;
struct DrawChoice;

// One part of a draw call, as the library sends it, with what the native state does not hold.
struct DrawCall {
  const bf::device::State* state = nullptr;
  DrawPart part;  // initiator, dma_base, dma_size and index_offset of the part (draw_call.h); the rest is taken here
  // The registers the shader objects set (not in the native state): SQ_PROGRAM_CNTL, SQ_CONTEXT_MISC,
  // SQ_INTERPOLATOR_CNTL.
  uint32_t program_control = 0;
  uint32_t context_misc = 0;
  uint32_t interpolator_control = 0;
  // The XXH3 of each shader's microcode (keys.h). `pixel_loaded` false: no pixel program is loaded.
  uint64_t vertex_hash = 0;
  uint64_t pixel_hash = 0;
  bool pixel_loaded = false;
  // The surfaces bound: colors 0 to 3, then depth (read_surface). A surface with object 0 is not bound.
  GuestSurface surfaces[5];
  uint64_t frame = 0;  // the frame, for the textures' use marks
  // Guest physical [begin, end): vertices that were written for this draw alone, in memory that holds nothing else.
  // Nobody announces them, and a draw that comes without them does not read them. `serial` is another one for each
  // writing, 0 without such vertices.
  struct OwnVertices {
    uint32_t begin = 0, end = 0;
    uint64_t serial = 0;
  } own_vertices;
  // What changed since the draw given to HostSession::draw before this one, by the rules of draw_changes.h. Null: it is
  // not known, so everything may have. Read during the call only; a copy of a call that is kept has null.
  const DrawChanges* changes = nullptr;
};

class Given;

// What the draws draw with. Every pointer must be set and live while the draws are recorded.
struct DrawResources {
  backend::Device* device = nullptr;
  const bf_shaders::PreparedSet* set = nullptr;
  Pipelines* pipelines = nullptr;
  MatchedPipelines* matched = nullptr;  // null, or one that is off: every draw has the pipeline itself
  Primitives* primitives = nullptr;
  Geometry* geometry = nullptr;
  Targets* targets = nullptr;
  ConstantBuffers* constants = nullptr;
  TextureBindings* bindings = nullptr;
  TextureViews* views = nullptr;
  HostTextures* textures = nullptr;
  Samplers* samplers = nullptr;
  TextureSets* sets = nullptr;
  const resources::DirtyRanges* dirty = nullptr;
  // With DrawOptions::buffer_coherence: where each draw announces its vertex and index ranges.
  resources::DirtyRanges* announce = nullptr;
  resources::BufferUploads* uploads = nullptr;
  resources::PhysicalMemory memory{};  // guest physical memory on the host
  // NativeXRenderer's D140 (vertex_resolves.h): the textures a draw reads as vertices are marked in `resolved`, and the
  // guest bytes their resolves wrote are not copied over. Both null: off.
  ResolvedTextures* resolved = nullptr;
  VertexResolves* vertex_resolves = nullptr;
  Given* given = nullptr;  // given.h. Null: no texture shows a target's own picture
};

// NativeXRenderer's settings that change a draw.
struct DrawOptions {
  DrawCaps caps;                        // the device, and D69
  SystemOptions system;                 // D139, the render scale, D197 (soft_shadow: set by each draw), D258
  bool param_gen_texel_centre = false;  // D164
  bool allow_invalid_fetch = false;     // the SDK's gpu_allow_invalid_fetch_constants (off in NativeXRenderer)
  // A test mode of the game glue: each draw announces the guest ranges of its vertices and indices before it takes
  // them, so they are read again at every draw (data the CPU changed since an earlier draw of the frame is seen).
  bool buffer_coherence = false;
  // NativeXRenderer's D155 (vertex_resolves.h): a draw that is the first to read a resolved texture as vertices
  // stops with kVertexResolveFirst before it records anything, naming the textures in Last::first_vertex. The caller
  // writes their newest resolves into the guest buffer and draws again.
  bool first_vertex_resolves = false;
  // NativeXRenderer's D256 and D411: the vertex modification's nan_clip bit (modification.h, NanClipCovers), so a
  // triangle with a vertex whose position is not a number or too large is clipped away. Only with shaders made for clip
  // distances (HostSession turns it on from their configuration, translator_config.h).
  bool nan_clip = false;
  // What a pixel shader may know of its draw beside its textures (../../shaders/matched.h, PixelState).
  uint32_t draw_facts = bf_shaders::PixelState::kSmallNumbers | bf_shaders::PixelState::kNoSoftShadows;
  // NativeXRenderer's waits for a pipeline a worker still makes (D101, D128, D266, D406), in milliseconds a frame in
  // all: a draw into a target not of the output's size, which may be drawn once and resolved (a mask, a cube map),
  // waits up to `offscreen_ms` (its cvar pipeline_wait_budget_ms), any other draw up to `scene_ms`
  // (scene_pipeline_wait_ms). A target in its first frames has no such limit: each draw into it waits up to 3 s. Past
  // the limit the draw is left out. `on` false: every such draw is left out at once. `again_ms` is ours: a target that
  // is new only because the sizes changed in play (Target::again) is no first picture, and a frame waits so long at
  // most for draws into these. `frame_ms` is ours: no frame waits longer in all, whatever its targets are. The first
  // frame of a map asked for 52 pipelines nobody had made, each half a second on a busy PC, and Reborn takes a frame of
  // 20 s for a hang.
  struct PipelineWait {
    bool on = false;
    double offscreen_ms = 2.0, scene_ms = 4.0;
    double again_ms = 100.0, frame_ms = 8000.0;
    uint32_t output_width = 1280, output_height = 720;
  } wait;
  // NativeXRenderer 0.4.8.7's native_partition_overlap (N18, D263): how far the depth partitions of the ground's
  // opaque draws overlap (ground_shaders.h). 0 turns it off.
  float partition_overlap = kPartitionOverlap;
  // The light of the particles changes with the time and not with the frames (particle_light.h).
  bool particle_light_by_time = false;
};

// The bit of SpirvShaderTranslator::Modification::vertex::nan_clip in SDK 0.12 (after tessellation_mode, bits 36
// and 37; modification.h lists the others).
inline constexpr uint64_t kVertexNanClip = 1ull << 38;

// What happened to a draw. The first is drawn; the others say why it was not, in the order the checks run.
enum class DrawResult : uint8_t {
  kDrawn,
  kEdramMode,         // neither color and depth nor depth only
  kNoVertexShader,    // no analysis record of the vertex shader
  kNoPixelShader,     // a pixel program is loaded, and the set has no analysis of it
  kMemoryExport,      // a shader exports to memory: not supported, as in NativeXRenderer
  kNoRasterization,   // the SDK's IsRasterizationPotentiallyDone is false
  kPrimitives,        // Primitives::process refused it (`refusal`)
  kNoVertices,        // no host vertices
  kTopology,          // a host primitive type with no topology
  kNoTranslation,     // the prepared set has no translation of a shader with this modification
  kShaderModule,      // the module of a translation could not be read or made
  kNoTargets,         // nothing to draw into
  kPipeline,          // no pipeline (`pipeline_refusal`); kCompiling when a worker still makes it
  kCompiling,
  kEmptyViewport,
  kEmptyScissor,
  kInvalidFetch,      // a vertex fetch constant the shader reads is not one
  kConstantsFull,     // the constant ring is full and nothing can be waited for: submit, close and draw again
  kTextureObjects,    // a view or sampler of a texture set is missing
  kTextureSet,        // a descriptor set could not be made
  kIndices,           // the index buffer cannot be bound (`index_problem`)
  kUploads,           // an upload buffer could not be made: some guest data did not reach the GPU (the draw is drawn)
  kVertexResolveFirst,  // D155: textures read as vertices for the first time (Last::first_vertex); draw again after
  kLeftOut,             // a feature left it out before anything was recorded (session.h SessionHook)
  kCount,
};
const char* draw_result_name(DrawResult result);

// A draw's system constants, to change in place: a pointer that makes the draw's own copy when it is first used, since
// nearly no draw needs one.
class SystemEdit {
 public:
  SystemEdit() = default;
  SystemEdit(SystemConstants* own) : own_(own) {}
  // `own` becomes a copy of `from`, and `copied` true, at the first use.
  SystemEdit(SystemConstants* own, const SystemConstants* from, bool* copied) : own_(own), from_(from), copied_(copied) {}
  explicit operator bool() const { return own_ != nullptr; }
  SystemConstants& operator*() const {
    if (copied_ && !*copied_) *own_ = *from_, *copied_ = true;
    return *own_;
  }
  SystemConstants* operator->() const { return &**this; }

 private:
  SystemConstants* own_ = nullptr;
  const SystemConstants* from_ = nullptr;
  bool* copied_ = nullptr;
};

// The float constants of a draw before their upload: one stage's, for a hook (DrawHook::constants) or a draw drawn
// again (DrawOver::constants) to change. Told for the vertex stage, then for the pixel stage, each when its shader
// reads float constants, as NativeXRenderer calls its ApplyOutdoorLight.
struct DrawConstants {
  const DrawCall* call = nullptr;  // null for a replay
  uint32_t stage = 0;              // 0 vertex, 1 pixel
  uint64_t hash = 0;               // the stage's shader
  const bf_shaders::ShaderAnalysis* analysis = nullptr;  // float_bitmap: the registers it reads
  const float* registers = nullptr;  // the stage's 256 vec4 as the game set them, never changed; null for a replay
  float* values = nullptr;           // the vec4 the shader reads, in register order, to change in place
  uint32_t count = 0;                // how many
  // The draw's system constants, to change in place (a row of soft_shadow for a shader made to read it, the NDC
  // transform). The next draw fills them again.
  SystemEdit system;

  bool used(uint32_t reg) const;
  float* at(uint32_t reg) const;  // the value of a register; null when the shader does not read it
};

// A draw as it was recorded (HostDraws::recorded), to draw it again in the same frame (HostDraws::replay). Plain data:
// a feature may keep thousands. The pointers live as long as the pipelines.
struct RecordedDraw {
  uint64_t vertex_hash = 0, pixel_hash = 0;
  const Pipelines::Shader* vertex = nullptr;
  const Pipelines::Shader* pixel = nullptr;  // null: drawn with none
  const bf_shaders::ShaderAnalysis* vertex_analysis = nullptr;
  const bf_shaders::ShaderAnalysis* pixel_analysis = nullptr;
  FixedState state{};
  VkPrimitiveTopology topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  float blend[4] = {};
  uint8_t stencil_reference = 0;
  VkViewport viewport{};  // with DiligentCore's flip: y at the bottom, a negative height
  VkRect2D scissor{};
  float ndc_scale[3] = {}, ndc_offset[3] = {};  // the system constants' NDC transform
  IndexBinding index;
  bool guest_indexed = false;     // the guest's draw: indexed, and its index or vertex count
  uint32_t guest_count = 0;
  uint32_t first_vertex_address = 0;  // of its first vertex buffer, guest physical; 0: none
  resources::Range reads[4] = {};     // what it reads of the guest's memory: its vertices, and last its indices
  RenderScale scale;                  // of the targets it was drawn into, and their guest size
  uint32_t guest_width = 0, guest_height = 0;
  ConstantBuffers::Bound constants;
  TextureSets::Given textures[2];
  // The resolved textures it samples, brought back into the shaders' layout before a replay.
  struct Sampled {
    ResolvedTexture* texture = nullptr;
    bool packed = false;
  };
  Sampled sampled[6];
  uint32_t sampled_count = 0;
  // Its constants, for a replay that changes them, or a feature that compares them with the next frame's. Null unless
  // whoever kept the draw copied them (KeptDraws, KeepRule::constants).
  const SystemConstants* system = nullptr;
  const float* vertex_values = nullptr;
  const float* pixel_values = nullptr;
  uint32_t vertex_count = 0, pixel_count = 0;  // vec4, in register order (ShaderAnalysis::float_bitmap)
};

// What a feature draws a draw again with (task T-0264, HostDraws::draw_over, and HostDraws::replay).
struct DrawOver {
  const char* who = "a feature";  // for the counts: what is drawn. The words must live on (HostDraws::take_late_repeats)
  static constexpr uint8_t kKeep = 0xFF;  // in the fields below that say so: the draw's own
  // The feature's SPIR-V fragment module, entry point "main", in place of the game's pixel shader. It reads the vertex
  // shader's interpolators at their locations (interpolator n at location n when the draw's interpolator mask has no
  // gap below n: the SDK's translator packs them), may read sets 0 and 1 as the translated shaders do, and its own
  // resources at set 3 (kSetTexturesPixel). It must live until Pipelines::drop_over or the end of the pipelines.
  VkShaderModule fragment = VK_NULL_HANDLE;
  // The one color attachment, in VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, and the depth attachment (depth and
  // stencil aspects of a depth format), in VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, both put there by the
  // feature before the call and left there. Both are loaded and stored. `width` and `height` are the attachments'
  // host size: that of the draw's own targets, since the viewport is the draw's at its targets' scale. The depth
  // must hold what the draw wrote: EQUAL keeps only the pixels where the draw's depth is still the nearest.
  VkImageView color = VK_NULL_HANDLE;
  VkFormat color_format = VK_FORMAT_UNDEFINED;
  VkImageView depth = VK_NULL_HANDLE;
  VkFormat depth_format = VK_FORMAT_UNDEFINED;
  uint32_t width = 0, height = 0;
  // The samples of both attachments: 1, or with host MSAA the 2 or 4 of the draw's targets' twins (targets.h), which
  // the feature has brought up to date (Targets::msaa_draw_view) and passes as `color` and `depth`.
  uint32_t samples = 1;
  uint8_t write_mask = 0xF;  // VkColorComponentFlags of the color attachment
  // The feature's set (a uniform buffer and combined image samplers, or anything its module reads) and its layout,
  // bound at set 3. The layout must live until Pipelines::drop_over or the end of the pipelines.
  VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
  VkDescriptorSet set = VK_NULL_HANDLE;

  const uint32_t* set_offsets = nullptr;  // the set's dynamic offsets, when its layout has dynamic buffers
  uint32_t set_offset_count = 0;

  // The rest is as task T-0264 had it unless a feature sets it.
  // A variant of the draw's vertex shader (Pipelines::variant) in place of it; it takes the same constants and
  // textures. `previous_values`: for one that reads last frame's vertex floats (kVariantMotion), those values,
  // RecordedDraw::vertex_count vec4 in register order.
  const Pipelines::Shader* vertex = nullptr;
  const float* previous_values = nullptr;
  // The draw's own pixel shader, with its constants and textures, in place of `fragment` (then `fragment`, the set
  // and the push constants are not used).
  bool own_pixel = false;
  // No color attachment. Without `fragment` and `own_pixel` there is no pixel shader either: the depth alone.
  bool depth_only = false;
  // No depth attachment, and so no depth test.
  bool color_only = false;
  uint8_t depth_compare = 2;  // VkCompareOp, VK_COMPARE_OP_EQUAL; kKeep
  uint8_t depth_write = 0;    // 1: the depth is written; kKeep
  uint8_t cull = kKeep;       // VkCullModeFlags; kKeep
  bool mirrored = false;      // a mirrored camera: the other winding is the front
  bool keep_blend = false;    // the draw's own blending of its first color target; else `blend`
  const BlendTarget* blend = nullptr;  // null: none, the color is written as it comes
  bool change_bias = false;            // the depth bias below in place of the draw's
  int32_t bias_constant = 0;
  float bias_slope = 0.0f;
  const VkViewport* viewport = nullptr;  // null: the draw's
  const VkRect2D* scissor = nullptr;     // null: the draw's
  // Changes the constants before their upload, once for each stage that reads float constants. A replay needs the
  // draw's constants kept for it (RecordedDraw::system), else it is not drawn (kConstantsFull).
  void (*constants)(void* context, DrawConstants& constants) = nullptr;
  void* context = nullptr;
  // Up to kPushBytes of push constants for `fragment` (layout(push_constant), offset 0).
  static constexpr uint32_t kPushBytes = Pipelines::kOverPushBytes;
  const void* push = nullptr;
  uint32_t push_size = 0;
  // The render pass stays open after the draw, for the next one with the same attachments. The caller ends it with
  // HostDraws::end_pass.
  bool keep_open = false;
};

// What a hook may change of a draw before it is recorded.
struct DrawEdit {
  // The host scissor, in the pixels of the draw's targets. Kept on the target after the hooks (NativeXRenderer's
  // on_target: never left of or above it).
  VkRect2D scissor{};
  // The objects of each stage's texture set (0 vertex, 1 pixel; null: the stage binds none), binding i of the stage's
  // textures at views[i] (DrawHookInfo::stages, ShaderInfo::textures). A view put there must be of the view type the
  // binding samples (2D array for 1D and 2D bindings, 3D, or cube) and in VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
  // ready for the vertex and fragment shaders, before the draw is submitted, and live until the GPU is past that
  // submit (HostSession::SubmitListener). The draw's set is made again with the views given.
  StageObjects* objects[2] = {};
  // The host viewport, with DiligentCore's flip (y at the bottom, a negative height), as the draw will set it: moved
  // and scaled for the HUD's place and size.
  VkViewport viewport{};
  // The draw drawn again right after itself, each time with a viewport and a scissor of its own: the parts of a HUD
  // draw outside its box (NativeXRenderer's HudMode::kOversize).
  struct More {
    VkViewport viewport;
    VkRect2D scissor;
  };
  More more[4];
  uint32_t more_count = 0;
};

class HostDraws {
 public:
  HostDraws();
  HostDraws(const HostDraws&) = delete;
  HostDraws& operator=(const HostDraws&) = delete;
  ~HostDraws();

  // Makes the descriptor set of the guest memory (set 0). The resources must be created.
  bool create(const DrawResources& resources, const DrawOptions& options, std::string* error);
  // The GPU must be done with every draw.
  void destroy();

  DrawOptions& options() { return options_; }
  // For a temporal upscaler: the draws into targets of the output's size at the render scale lie so many pixels to the
  // right and down (less than half a one), and the draws at the render scale take their textures with this bias. From
  // the next draw on.
  void set_jitter(float x, float y, float lod_bias) {
    jitter_[0] = x, jitter_[1] = y;
    lod_bias_ = lod_bias;
    last_of_ = nullptr;
  }
  // The sun's soft shadows (task T-0223, soft_shadows.h): each draw takes its system constants' soft shadow rows
  // (DrawOptions::system.soft_shadow) from here, then tells it its stages and the pixel stage's texture bindings.
  SoftShadows& soft_shadows() { return soft_shadows_; }
  const SoftShadows& soft_shadows() const { return soft_shadows_; }

  // The hooks of the features (task T-0226, below). A hook must live until it is removed. The hooks are told in the
  // order they were added.
  void add_hook(DrawHook* hook);
  void remove_hook(DrawHook* hook);
  size_t hooks() const { return hooks_.size(); }
  // The calls that the hooks beside `mine` take, as last asked.
  uint32_t calls_beside(const DrawHook* mine) const {
    uint32_t calls = 0;
    for (const Hook& h : hooks_) calls |= h.hook == mine ? 0 : h.calls;
    return calls;
  }
  // The calls a hook takes changed (DrawHook::calls): a feature that was turned on or off tells it here.
  void hooks_changed();
  // The draws' classes for the hooks (null: none, every draw is told unclassified). Must live while it is set.
  void set_classifier(DrawClassifier* classifier) { classifier_ = classifier; }
  // The textures the draws load, for a feature's load hook (HostTextures::add_load_hook). Null before create.
  HostTextures* textures() const { return r_.textures; }
  // The shaders and pipelines, for a feature's own variant of a shader (Pipelines::variant), and the SPIR-V words of
  // a translation to make one from (empty: the set no longer has it).
  Pipelines* pipelines() const { return r_.pipelines; }
  MatchedPipelines* matched() const { return r_.matched; }
  std::vector<uint32_t> words(const Pipelines::Shader& shader) const;

  // The sun's shadow map as the last draw that received shadows sampled it this frame or before (NativeXRenderer's
  // NoteShadowMap, 0.4.8.12): the view its pixel shader had at fetch constant 0, with the cascades of
  // soft_shadows().cascades(). `texture` is null for a view that is no resolved texture's.
  struct ShadowView {
    VkImageView view = VK_NULL_HANDLE;
    ResolvedTexture* texture = nullptr;
    bool packed = false;
    uint64_t frame = ~uint64_t(0);  // DrawCall::frame of that draw
  };
  const ShadowView& shadow_view() const { return shadow_view_; }
  void forget_shadow_view() { shadow_view_ = {}; }

  // Records one part of a draw into `cmd`, which must be outside any render pass but the one this class left open.
  // kUploads is a draw that was recorded.
  DrawResult draw(VkCommandBuffer cmd, const DrawCall& call);
  // A draw that is not given to `draw` (a feature left it out): what it changed (DrawCall::changes) counts for the
  // next one.
  void skipped(const DrawCall& call) { take_changes(call); }
  // The end of a frame, after the textures no draw used went (HostTextures::evict): what the draws keep is looked at
  // again.
  void end_frame() { textures_.end_frame(); }
  // Checks what the draws rely on (BF_DRAW_CHECK_CHANGES), and logs what is wrong: every promise of DrawCall::changes
  // is compared with the state (broken_changes), and whatever a draw takes from the draws before is made again and
  // compared (broken_kept). Slow: for tests, and for a look in the game.
  void set_check_changes(bool on);
  // Draws stay in an open pass that has more targets than they draw into (BF_RENDER_WIDE_PASSES=0: not). On by itself.
  void set_wide_passes(bool on) { wide_passes_ = on; }
  uint64_t broken_changes() const { return broken_changes_; }
  uint64_t broken_kept() const { return broken_kept_; }
  // The textures and sets the draws keep, and what they wrote of their constants.
  const DrawTextures& kept_textures() const { return textures_; }
  const ConstantBuffers::Stats& constant_stats() const { return r_.constants->stats(); }
  // How many recipes are kept (what a draw is drawn with: Recipe below), and the most there may be: past it all go.
  size_t recipes() const { return recipes_.size(); }
  size_t most_recipes = 4096;
  // For a draw that comes later: asks for its pipeline, so that a worker makes it, and does nothing else. False when
  // the draw will not be drawn anyway. `call.state` as at that draw; guest memory is not read.
  bool ask(const DrawCall& call);
  // Before a change in play of the samples of host MSAA, or to a temporal upscaler (`full`: the targets behind it):
  // asks the workers for what the draws of the last seconds will be drawn with then. How many of these are still to
  // come.
  uint32_t foresee(uint32_t samples, bool full);
  // Called before a draw waits for its pipeline (DrawOptions::wait): the caller then asks for the draws it has behind
  // this one, so that their pipelines are made at the same time and not one after the other. Null: nobody.
  void set_before_wait(void (*call)(void* context), void* context) {
    before_wait_ = call;
    before_wait_context_ = context;
  }
  // Task T-0264: records `call` again with what `over` gives (DrawOver, above). It ends the render pass left open, and
  // its own: none is left open, unless keep_open asks. The hooks are not told. Results as `draw`; kNoTargets also for
  // a DrawOver without its module, views, formats, size or set.
  DrawResult draw_over(VkCommandBuffer cmd, const DrawCall& call, const DrawOver& over);
  // The last draw as it was recorded (kDrawn or kUploads). False when the last one was not drawn.
  bool recorded(RecordedDraw& out) const;
  // Of it alone, the mesh: the guest addresses of its first vertices and of its indices (0: none), their count and
  // where the indices come from. A draw of the same mesh has the same in the next frame.
  void recorded_mesh(uint32_t (&mesh)[4]) const {
    mesh[0] = recorded_.first_vertex_address, mesh[1] = last_.primitives.guest_base;
    mesh[2] = recorded_.initiator >> 16, mesh[3] = uint32_t(last_.primitives.source);
  }
  // The constants of the last draw as they were uploaded, for whoever keeps a copy (RecordedDraw::system and the two
  // after it): to be asked for before the state of its call changes, and valid until the next draw.
  const SystemConstants& last_system() const { return last_.system ? *last_.system : system_; }
  const float* last_values(uint32_t stage) const;
  // Draws a draw recorded earlier in this frame again with what `over` gives. The hooks are not told. kConstantsFull
  // when its constants are gone or not kept (a feature leaves the draw out then); else as draw_over.
  DrawResult replay(VkCommandBuffer cmd, const RecordedDraw& draw, const DrawOver& over);
  // Destroys the framebuffers draw_over made with `view` (a color or depth view of a DrawOver). The GPU must be done
  // with them. Before the feature destroys the view.
  void drop_over(VkImageView view);
  size_t over_framebuffers() const { return over_framebuffers_.size(); }

  // Ends the render pass left open, if any. Call it before recording anything else into `cmd`, and before ending it.
  void end_pass(VkCommandBuffer cmd);
  bool pass_open() const { return open_.pass != VK_NULL_HANDLE; }
  // After the submit that holds the recorded draws: the constant ring, the texture sets, the geometry and the
  // textures are told its point.
  void submitted(uint64_t point);

  // What the last draw that got that far decided, for tests and logs.
  struct Last {
    HostDraw primitives;
    bf_shaders::TranslationKey vertex_key, pixel_key;
    bool pixel_shader = false;
    FixedDraw fixed;
    Viewport viewport{};
    Scissor scissor{};
    VkViewport host_viewport{};
    VkRect2D host_scissor{};
    IndexBinding index;
    uint32_t used_textures = 0;
    uint32_t vertex_floats = 0, pixel_floats = 0;
    Refusal refusal = Refusal::kNone;
    Pipelines::Refusal pipeline_refusal = Pipelines::Refusal::kNone;
    IndexProblem index_problem = IndexProblem::kNone;
    uint32_t samples = 1;      // host MSAA (T-0222): the twins' samples when the draw went into them, else 1
    bool new_pass = false;     // the draw began a render pass
    bool outside = false;      // the draw recorded work outside the render pass
    std::vector<ResolvedTexture*> first_vertex;  // kVertexResolveFirst: the textures this draw marked first
    // Task T-0226: the hooks were told this draw, with these classes (classified: the classifier gave them); the host
    // scissor above is the one recorded, after the hooks; views of texture bindings the hooks replaced.
    bool hooked = false, classified = false;
    uint32_t classes = 0;
    bool scissor_changed = false;
    uint32_t views_replaced = 0;
    // T-0245: the draw's partition was widened (D263), the vertex modification has nan_clip (D256), the pipeline was
    // already bound in the command buffer and was not bound again (DiligentCore patch 0014).
    bool terrain_overlap = false, nan_clip = false, pipeline_kept = false;
    bool over = false;  // T-0264: the draw was a draw_over
    // The shaders of the draw and their records, once they are known (null: not that far, or no pixel shader).
    const bf_shaders::ShaderAnalysis* vertex_analysis = nullptr;
    const bf_shaders::ShaderAnalysis* pixel_analysis = nullptr;
    const Pipelines::Shader* vertex = nullptr;
    const Pipelines::Shader* pixel = nullptr;
    const SystemConstants* system = nullptr;  // the system constants uploaded
    bool chosen = false;            // a hook's choice was drawn (DrawChoice)
    bool viewport_changed = false;  // a hook moved the viewport
  };
  const Last& last() const { return last_; }

  struct Stats {
    uint64_t results[uint32_t(DrawResult::kCount)] = {};
    uint64_t passes = 0;         // render passes begun
    uint64_t pass_breaks = 0;    // render passes ended for work outside them
    uint64_t texture_updates = 0, guest_copies = 0, converted_copies = 0, resolved_barriers = 0;
    uint64_t late_copies = 0;  // of `guest_copies`, those of memory the same submit had used already
    uint64_t failed_texture_loads = 0;
    // Task T-0226: draws told to the hooks, those classified, scissors changed, views replaced, and hooked draws
    // whose texture set could not be made again with the replaced views.
    uint64_t hooked = 0, classified = 0, scissors_changed = 0, views_replaced = 0, hooked_set_failures = 0;
    // T-0245: draws whose partition was widened, draws with nan_clip, and pipeline binds left out.
    uint64_t terrain_overlaps = 0, nan_clips = 0, pipelines_kept = 0;
    uint64_t overs = 0, overs_drawn = 0;  // T-0264: draw_over calls, and those drawn (kDrawn or kUploads)
    uint64_t replays = 0, replays_drawn = 0;
    uint64_t choices = 0, choices_drawn = 0, viewports_changed = 0, passes_more = 0;  // the hooks' changes
    uint64_t waits = 0;                   // draws that waited for their pipeline, how long, and the longest
    double waited_ms = 0.0, longest_wait_ms = 0.0;
    // Draws whose recipe was the one of the draw before, was found, and was made; and how often all were dropped.
    uint64_t recipes_same = 0, recipes_found = 0, recipes_made = 0, recipe_drops = 0;
    uint64_t pixels = 0, matched = 0;  // draws with a pixel shader, and with one that knows its textures
    uint64_t matched_first = 0;        // of the last, before their pipeline itself was made
    uint64_t small_asked = 0, small = 0;  // draws whose pixel shader could do with small numbers, and that have them
    uint64_t wide = 0;                 // draws in a pass with more targets than they draw into
    uint64_t wide_begun = 0;           // the passes that such a draw began
  };
  const Stats& stats() const { return stats_; }

  // The repeats that a feature asked for (draw_over and replay) and that were left out because their pipeline was not there
  // yet, since the last call: how many, in how many pictures, and for how long the one pipeline was asked for in vain that
  // took longest. The game's own draws are not in it (HostSession::Stats::results).
  struct LateRepeats {
    const char* who = nullptr;
    uint64_t draws = 0, pictures = 0, frame = 0;
    uint64_t longest_pictures = 0;
    double longest_ms = 0.0;
  };
  std::vector<LateRepeats> take_late_repeats() { return std::exchange(late_repeats_, {}); }

 private:
  void note_late_repeat(const char* who, const void* key, size_t bytes);
  std::vector<LateRepeats> late_repeats_;
  struct LateKey {
    std::chrono::steady_clock::time_point first{}, last{};
    uint64_t frame = 0, pictures = 0;
  };
  std::unordered_map<uint64_t, LateKey> late_keys_;  // by the pipeline's key

  DrawResult finish(DrawResult result) {
    ++stats_.results[uint32_t(result)];
    return result;
  }
  // Notes what the call changed (DrawCall::changes) for whatever is kept from the draws before.
  void take_changes(const DrawCall& call);
  void check_changes(const DrawCall& call);
  // What is kept is of another draw than the next one's changes are against.
  void forget_kept() {
    textures_.words_changed(~uint32_t(0));
    stale_ = Stale();
    sent_.recipe = nullptr;
    sent_.floats[0] = sent_.floats[1] = nullptr;
    sent_.sampled = sent_.fetched = 0;
    ranges_of_ = RangesOf();
  }
  // draw and draw_over (null `over`: a draw).
  DrawResult record(VkCommandBuffer cmd, const DrawCall& call, const DrawOver* over);

  // What a draw is drawn with, known before anything is recorded: its shaders, its fixed state, its targets, its
  // pipeline and its area. The draw's registers, programs and surfaces decide all of it (RecipeKey), so it is kept: a
  // frame has some hundred recipes, and nearly each was there in the frame before. Only draws that nothing of this
  // speaks against have one. All go when a target went or a setting changed (Targets::generation, RecipeOptions).
  struct RecipeKey {  // plain words, compared as memory
    FixedRegisters registers;  // program_control and draw_initiator stay 0: they are below
    uint32_t hos_control = 0;
    uint32_t surfaces[25] = {};
    uint32_t program_control = 0, context_misc = 0, interpolator_control = 0;
    uint32_t draw = 0;  // the initiator without its count, and bit 16: a pixel program is loaded
    uint64_t vertex_hash = 0, pixel_hash = 0;
  };
  static_assert(sizeof(RecipeKey) == 288, "no padding");
  // The twin of the pipeline a draw had last (matched_pipelines.h), for which textures, and for which words of the system
  // constants: the flags and the colors' scales.
  struct Twin {
    const MatchedPipelines::Match* match = nullptr;
    uint32_t facts = 0, flags = 0;
    float bias[4] = {};
  };
  struct Recipe {
    RecipeKey key;
    uint64_t touched = ~uint64_t(0);  // the frame its targets were marked used in
    const Pipelines::Pipeline* pipeline = nullptr;  // made or not; null: no draw has got that far yet
    Twin twin;  // of it
    // The same draw in a pass that has more targets than the draw (wider): the pipeline for one of these formats, made or
    // not, and its twin. And all targets that the pass should have had which it began last.
    const Pipelines::Pipeline* wide = nullptr;
    VkFormat wide_formats[5] = {};
    Twin wide_twin;
    Target* ahead[5] = {};
    bool more = false;  // there are any
    const bf_shaders::ShaderAnalysis* vertex_analysis = nullptr;
    const bf_shaders::ShaderAnalysis* pixel_analysis = nullptr;  // null: the draw has no pixel shader
    const Pipelines::Shader* vertex = nullptr;
    const Pipelines::Shader* pixel = nullptr;  // null too for a draw_over with a module of the feature's
    Targets::Pass pass;                        // none for a draw_over
    uint64_t moves = 0;                        // Target::moves of all its targets when it was made
    uint64_t moves_at = ~uint64_t(0);          // Targets::moves up to which that was looked at
    VkPrimitiveTopology topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    uint32_t samples = 1;  // host MSAA: of the twins it is drawn into, 1 for the images
    bool twins = false;    // a target it draws into has a twin
    bool depth_writes = false;
    bool nan_clip = false;
    bool alpha_blended = false;  // alpha_to_coverage_blended
    bool may_fill = false;       // it writes all of its one color target when its corners say so (fills.h)
    bool empty_viewport = false, empty_scissor = false;
    // D263: the depth range below is widened; the vertex shader reads one texture alone, and it is to be widened when
    // that is a terrain's heightmap, which the fetch constant says at each draw.
    bool overlaps = false, overlaps_by_height = false;
    Rasterization raster;
    FixedDraw fixed;
    Viewport viewport{};
    Scissor scissor{};
    VkViewport host_viewport{};
    VkRect2D host_scissor{};
    bool jitters = false;             // its viewport moves with set_jitter
    Target* targets[5] = {};          // that it draws into: the colors, then the depth
    Target* asked[5] = {};            // these, and those it could have drawn into
    const Target* sized = nullptr;    // the draw's size and scale are this target's
    VkFormat formats[5] = {};
    bf_shaders::TranslationKey vertex_key, pixel_key;
    // What its shaders read of the constants: how many float vectors each stage does, in which groups of four (as
    // DrawChanges::vertex and pixel say what changed), and by which fetch constants the vertex shader reads vertices
    // (bit i for constant i of the 32).
    uint32_t float_count[2] = {};
    uint64_t float_groups[2] = {};
    uint32_t vertex_constants = 0;
    const LightShader* light[2] = {};  // each stage's row of the light table (SoftShadows::listed), null: not listed
    bool particle_light = false;       // it draws the light of the particles (particle_light.h)
  };
  // The settings a recipe depends on.
  struct RecipeOptions {
    DrawCaps caps;
    bool param_gen_texel_centre = false, nan_clip = false;
    float partition_overlap = 0.0f;
    bool operator==(const RecipeOptions&) const = default;
  };
  // Steps 1 to 5 of a draw. kDrawn: nothing speaks against it so far. `ahead` (ask): for a draw to come, so no index is
  // converted, no target is made and nothing is counted; the recipe then has no targets, no pass and no area.
  DrawResult choose(const DrawCall& call, const DrawOver* over, bool ahead, HostDraw& host, Refusal& refusal,
                    Recipe& recipe);
  // Their parts: 1 and 2, the EDRAM mode and the shaders' records; 3, the primitives; the rest, for the host primitives
  // and the vertex shader's kind that 3 gave.
  DrawResult choose_shaders(const DrawCall& call, const FixedRegisters& regs, bool ahead, Recipe& recipe);
  DrawResult primitives(const DrawCall& call, bool ahead, HostDraw& host, Refusal& refusal);
  DrawResult choose_state(const DrawCall& call, const FixedRegisters& regs, const DrawOver* over, bool ahead,
                          const HostDraw& host, Recipe& recipe);
  // The same with what is kept: the draw's recipe, found or made, with `last_` filled from it.
  DrawResult decide(const DrawCall& call, const DrawOver* over, Recipe*& recipe);
  // The kept recipe of the draw, from what changed since the draw before. Null when there is none.
  Recipe* known(const DrawCall& call);
  void drop_recipes();
  // The pass of a recipe of whose targets one has another image now (Target::moves). False when there is none.
  bool pass_again(Recipe& recipe);
  bool comes(const Recipe& recipe, const Pipelines::Shader* pixel, uint32_t samples);  // for foresee
  // What a pass that begins with this draw does to the pictures that textures show of its color targets (given.h): a
  // target that the draw fills begins anew, and of any other the picture is kept. Outside a render pass, before the
  // targets are used. `only`: nothing else is drawn with it or in its place. False: there is no pass for its targets any
  // more.
  bool begin_colors(VkCommandBuffer cmd, Recipe& recipe, bool only, Target* const* targets, const Targets::Pass& pass,
                    const uint32_t (&fetch)[32][6], Barriers& together);
  // Whether the last draw, one of this recipe, goes over all of the target.
  bool fills_target(const Recipe& recipe, const Target& target, const uint32_t (&fetch)[32][6]) const;
  // A kept recipe against one made now, for set_check_changes.
  void check_recipe(const DrawCall& call, const HostDraw& host, const Recipe& kept);
  // What `last_` and `recorded_` have of a recipe.
  void take_recipe(const Recipe& recipe);
  // A draw's first step: what the draw before left in `last_` and `recorded_` and this one may not set.
  void begin_last();
  // `last_` and `recorded_` as before the first draw, without giving their lists' memory back.
  void forget_last();
  // `recorded` whether or not the draw was drawn yet.
  void fill_recorded(RecordedDraw& out) const;
  // The last step of draw_over and replay: the feature's pipeline and pass, and the draw. `draw.constants` and
  // `draw.textures` are ready.
  DrawResult issue_over(VkCommandBuffer cmd, const RecordedDraw& draw, const DrawOver& over);
  // Step 7's constants: writes the pieces of set 1 whose bytes are not the ones last written, and binds them all
  // (`recorded_.constants`). `textures`: the fetch constants the draw samples. `hooks`: what the hooks are told, when
  // one may change the constants. False when the ring is full (kConstantsFull).
  bool write_constants(const DrawCall& call, const Recipe& recipe, const DrawOver* over, uint32_t textures,
                       const DrawHookInfo* hooks);
  // The twin of the draw's pipeline, made or not. `textures`: its pixel shader's set, or null. Null when a hook
  // says something else of them.
  const MatchedPipelines::Match* match(const Recipe& recipe, Twin& twin, const Pipelines::Pipeline& pipeline,
                                       const DrawTextures::Set* textures);
  // Whether the facts of the set are what the constants of the draw say, and what its twin knows beside them, for
  // set_check_changes.
  void check_facts(const DrawCall& call, uint32_t facts, uint32_t textures, const MatchedPipelines::Match* twin);
  // The system constants of the draw from everything, into `c` (fill_system_constants).
  void fill_system(const DrawCall& call, const Recipe& recipe, const TextureConstants& textures,
                   SystemConstants& c) const;
  // The same made anew and compared with what the draw binds, for set_check_changes, but the pieces a hook or a
  // DrawOver changed: `system` false for that of the system constants, packed_ for the floats'.
  void check_constants(const DrawCall& call, const Recipe& recipe, uint32_t textures, bool system);
  // The game turns the depth test and the writing of colors off and on between draws into the same two targets. A pass for
  // the targets of each draw alone would end at each such change: the card waits until all is drawn, and everything is
  // bound again. So a draw stays in the open pass when all its targets are in it, with a pipeline that leaves the others as
  // they are. Whether this draw could, and into what (wide_pass_, wide_targets_).
  bool wider(const Recipe& recipe);
  // Its pipeline there, made or not: a new one is made behind the draws, which take their own pass until then.
  const Pipelines::Pipeline* wide_pipeline(Recipe& recipe);
  // The open pass ends since the draw has a target that is not in it: the next time it begins with that one too.
  void not_wide_enough(const Recipe& recipe);
  // Begins a render pass over the whole of its attachments, unless it is the one open. True when it began. `clears`: one that
  // begins in its place and clears.
  bool begin_pass(VkCommandBuffer cmd, VkRenderPass pass, VkFramebuffer framebuffer, uint32_t width, uint32_t height,
                  const Targets::PassClears* clears = nullptr);
  // What a draw binds, and the draw. Only what differs from the last one in this command buffer is recorded.
  struct Binds {
    const Pipelines::Pipeline* pipeline = nullptr;
    VkPipeline twin = VK_NULL_HANDLE;  // drawn with in its place
    const ConstantBuffers::Bound* constants = nullptr;
    VkDescriptorSet sets[2] = {};  // the textures' of each stage; null: the stage binds none
    const uint32_t* offsets = nullptr;  // the dynamic offsets of sets[1] (DrawOver::set_offsets)
    uint32_t offset_count = 0;
    const float* blend = nullptr;
    uint32_t stencil_reference = 0;
    const FixedState* state = nullptr;  // its depth bias
    const IndexBinding* index = nullptr;
  };
  void bind(VkCommandBuffer cmd, const Binds& binds);
  void set_area(VkCommandBuffer cmd, const VkViewport& viewport, const VkRect2D& scissor);
  void issue(VkCommandBuffer cmd, const IndexBinding& index);
  // The shadow map's view of the draw that just noted one (SoftShadows::bound).
  void note_shadow_view(const Pipelines::Shader& pixel, const DrawTextures::Set& set, const uint32_t (&fetch)[32][6],
                        uint64_t frame);
  // The render pass and framebuffer of a DrawOver, made on first use. False when Vulkan fails.
  bool over_pass(const DrawOver& over, VkRenderPass& pass, VkFramebuffer& framebuffer);
  // Ends the open pass because work outside it follows.
  void break_pass(VkCommandBuffer cmd);
  // The barrier of a draw over the targets of the pass that was just broken: what the draws before it wrote comes first.
  void after_break(VkCommandBuffer cmd, const DrawOver& over);
  // For a draw that has neither its pipeline nor a twin of it: what an earlier run knew of the two goes ahead, and the
  // draw waits as long as DrawOptions::wait allows. The pipeline when that is made then, else nullptr with the reason
  // (last_); the twin may be there all the same. `match`: null for none.
  const Pipelines::Pipeline* need(const Recipe& recipe, const Pipelines::Pipeline& own, const MatchedPipelines::Match* match,
                                  uint64_t frame);
  // The hooks after a draw they were told before.
  DrawResult told(VkCommandBuffer cmd, const DrawHookInfo& info, DrawResult result);

  DrawResources r_;
  DrawOptions options_;
  DrawTextures textures_;
  // The parts of the call that may have changed since a stage looked at them (DrawChanges). All, to begin with.
  struct Stale {
    uint32_t lines = ~uint32_t(0);          // the registers of the recipe
    bool programs = true, surfaces = true;  // the recipe's
    uint32_t system_lines = ~uint32_t(0);   // the registers of the system constants that are not of the recipe
    uint64_t floats[2] = {~uint64_t(0), ~uint64_t(0)};  // the groups of each stage's floats, since its last piece
    bool bool_loop = true;                              // since its last piece
    uint32_t fetch = ~uint32_t(0);                      // the fetch constants, bit i for i, since `ranges_`
  } stale_;
  // What `system_` and the last pieces of the constant ring are of (write_constants).
  struct Sent {
    const Recipe* recipe = nullptr;  // the registers and the area in `system_` are this one's; null: another draw's
    uint32_t few[8] = {};            // the registers of the system constants that no recipe holds
    float texture_scale[2] = {};
    bool guest_color_range = false, soft_shadow_alpha_tested = false;  // SystemOptions'
    uint64_t cascades = ~uint64_t(0);  // SoftShadows::changes of its soft shadow rows
    bool system = false;               // the last piece holds `system_`
    // The last pieces hold the state's floats that these shaders read. Null: they do not.
    const bf_shaders::ShaderAnalysis* floats[2] = {};
    uint32_t sampled = 0, fetched = 0;  // Samplers::send_fetch's, without the constants that changed since
    bool forced = false;                // Samplers::changes_fetch at that piece
  } sent_;
  // The recipes, by their keys.
  std::deque<Recipe> recipes_;
  KeptTable<Recipe> recipe_table_;
  RecipeKey recipe_key_;              // of the draw before
  uint64_t recipe_hashes_[2] = {};    // of the key's registers and surfaces
  uint64_t recipe_hash() const;       // of the key
  RecipeOptions recipe_options_;
  uint64_t recipes_at_ = 0;          // Targets::generation of those kept
  Recipe* recipe_ = nullptr;         // of recipe_key_; null: look it up
  float jitter_[2] = {}, lod_bias_ = 0.0f;
  const Recipe* last_of_ = nullptr;  // `last_` has the values of this one; null: or others
  Recipe own_;                       // of a draw whose recipe is not kept, and of one while it is made
  // The state of the call given last, for check_changes. Null: nothing is checked.
  std::unique_ptr<ChangeFinder> finder_;
  uint64_t broken_changes_ = 0, broken_kept_ = 0;
  VkDescriptorPool pool_ = VK_NULL_HANDLE;
  VkDescriptorSet shared_memory_ = VK_NULL_HANDLE;
  VkDescriptorSet empty_ = VK_NULL_HANDLE;  // of Pipelines::empty_layout
  SystemConstants system_{};  // kept from draw to draw, as NativeXRenderer keeps its member
  SystemConstants checked_{};  // the same, filled anew at each draw: for check_constants
  SoftShadows soft_shadows_;
  // The packed floats of each stage, only when a hook or a DrawOver may change them, or when `last_values` is asked.
  mutable std::vector<uint32_t> floats_[2];
  ParticleLight particle_light_;
  mutable bool packed_[2] = {};
  uint8_t pixel_large_[256] = {};  // of the pixel shader's floats that were written last (large_constants)
  const uint32_t* last_registers_[2] = {};  // the floats of each stage in the last draw's state
  SystemConstants edited_{};              // the system constants of a draw whose constants a hook may change
  std::vector<uint32_t> over_floats_[2];  // a replay's changed constants, and the registers of a stage as changed
  ShadowView shadow_view_;
  // Kept from draw to draw for their memory.
  // The guest ranges of the vertices of the last draw that came so far, and what is known of them.
  VertexRanges ranges_;
  struct RangesOf {
    const bf_shaders::ShaderAnalysis* vertex = nullptr;  // the shader that reads them; null: they are no draw's
    bool allow_invalid = false;
    // The resolves they were noted for (VertexResolves::note_ranges), by ResolvedTextures::generation and its frame,
    // and the announcements up to which their data is uploaded (DirtyRanges::now). UINT64_MAX: not yet.
    uint64_t noted_at = ~uint64_t(0), noted_frame = ~uint64_t(0), uploaded_at = ~uint64_t(0);
  } ranges_of_;
  uint64_t own_uploaded_ = 0;  // the serial of the last OwnVertices that were copied
  std::vector<resources::Range> parts_, late_;  // of a draw's vertices and indices to copy, and late ones among them
  StageObjects objects_[2];
  std::vector<VkImageView> views_before_[2];
  DrawEdit edit_;  // the last one the hooks were given
  // What `recorded` adds to `last_`.
  struct Recorded {
    bool drawn = false;
    VkPrimitiveTopology topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    float blend[4] = {};
    uint64_t pixel_hash = 0;
    uint32_t initiator = 0, first_vertex_address = 0;
    resources::Range indices{};
    RenderScale scale;
    uint32_t guest_width = 0, guest_height = 0;
    ConstantBuffers::Bound constants;
    TextureSets::Given textures[2];
    RecordedDraw::Sampled sampled[6];
    uint32_t sampled_count = 0;
  } recorded_;
  struct Open {
    VkRenderPass pass = VK_NULL_HANDLE;
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
    // Of one that `record` began, into images that have no twin: the draw that began it, what is attached, and the size.
    Recipe* by = nullptr;
    Target* targets[5] = {};
    uint32_t width = 0, height = 0;
  } open_;
  bool wide_passes_ = true;
  Targets::Pass wide_pass_;  // what `wider` found, and its targets
  Target* wide_targets_[5] = {};
  VkFramebuffer broken_ = VK_NULL_HANDLE;  // that of the pass that break_pass ended, until the next pass
  // What the last draw bound, in which command buffer (N20 of docs/move-0487.md, DiligentCore patch 0014: a draw with
  // the pipeline already bound does not bind it again; the same here for the sets, the viewport, the scissor, the
  // blend constants, the stencil reference and the index buffer). Forgotten at end_pass, since the caller may then
  // record anything into the buffer.
  struct Bound {
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
    // The sets, as long as the layouts they were bound with fit the next pipeline's (Vulkan's pipeline layout
    // compatibility: the same set layouts up to the set, and the same push constants).
    bool memory = false, constants = false, push = false;
    uint32_t offsets[kConstantsBindings] = {};
    VkDescriptorSet sets[2] = {};
    VkDescriptorSetLayout layouts[2] = {};
    bool area = false, factors = false, index = false, bias = false;
    VkViewport viewport{};
    VkRect2D scissor{};
    float blend[4] = {};
    uint32_t stencil_reference = 0;
    int32_t bias_constant = 0;
    float bias_slope = 0.0f;
    VkBuffer index_buffer = VK_NULL_HANDLE;
    VkDeviceSize index_offset = 0;
    VkIndexType index_type = VK_INDEX_TYPE_UINT16;
  } bound_;
  uint64_t wait_frame_ = 0;     // the frame the waits below are of
  double frame_waited_ms_ = 0.0;
  void (*before_wait_)(void* context) = nullptr;
  void* before_wait_context_ = nullptr;
  // T-0264: the render passes of draw_over by their two formats, and its framebuffers.
  struct OverPassKey {
    VkFormat color, depth;
    uint32_t samples;
    bool operator<(const OverPassKey& o) const {
      if (color != o.color) return color < o.color;
      return depth != o.depth ? depth < o.depth : samples < o.samples;
    }
  };
  struct OverFramebufferKey {
    VkRenderPass pass;
    VkImageView color, depth;
    uint32_t width, height;
    bool operator<(const OverFramebufferKey& o) const;
  };
  std::map<OverPassKey, VkRenderPass> over_passes_;
  std::map<OverFramebufferKey, VkFramebuffer> over_framebuffers_;
  Last last_;
  Stats stats_;
  struct Hook {
    DrawHook* hook;
    uint32_t calls;  // DrawHook::calls, as last asked
    bool edits;      // DrawHook::edits, of the draw now
  };
  std::vector<Hook> hooks_;
  uint32_t hook_calls_ = 0;  // the calls of every hook together
  DrawClassifier* classifier_ = nullptr;
};

// What a hook is told of a draw (task T-0226). Pointers live only during the call.
struct DrawHookInfo {
  const DrawCall* call = nullptr;
  // What the draw decided (HostDraws::last): every field but new_pass; the host scissor is the one the draw will set.
  const HostDraws::Last* last = nullptr;
  // The features' classes of the draw (port/renderer/features/game/frame.h, DrawClass bits), as the frame classes the
  // draw after it is recorded; `classified` false when there is no classifier, or it had none to give.
  bool classified = false;
  uint32_t classes = 0;
  const bf_shaders::ShaderAnalysis* vertex_analysis = nullptr;
  const bf_shaders::ShaderAnalysis* pixel_analysis = nullptr;  // null: no pixel shader
  // The texture and sampler bindings of each stage after translation (0 vertex, 1 pixel; null: no such stage).
  const ShaderInfo* stages[2] = {};
  // The guest vertex ranges the draw reads (its inline vertices among them), in guest physical memory.
  const std::vector<VertexRange>* ranges = nullptr;
  resources::PhysicalMemory memory{};
  const uint32_t (*fetch)[6] = nullptr;  // the 32 fetch constants, six words each
};

// What a hook may choose of a draw before its pipeline is looked up (DrawHook::choose). When the pipeline of the choice
// is not ready yet or cannot be made, the draw is drawn as the game has it, and HostDraws::Last::chosen stays false:
// NativeXRenderer does the same with its snow and its tint (D419, D533).
struct DrawChoice {
  // The pixel shader: the draw's, or one with the same bindings made from it (Pipelines::variant).
  const Pipelines::Shader* pixel = nullptr;
  // The fixed state of its pipeline: blending, masks, culling, depth, bias. The targets must stay.
  FixedState state{};
};

// The calls a hook takes (DrawHook::calls).
enum HookCall : uint32_t {
  kHookChoose = 1u << 0,
  kHookConstants = 1u << 1,
  kHookBefore = 1u << 2,
  kHookAfter = 1u << 3,
};

// A feature's hook at the draws (task T-0226). HostDraws::add_hook.
class DrawHook {
 public:
  virtual ~DrawHook() = default;
  // The calls this hook takes, HookCall bits. Asked when it is added and at HostDraws::hooks_changed. A hook with no
  // work now (its feature is off) gives 0 and costs nothing.
  virtual uint32_t calls() const { return kHookBefore | kHookAfter; }
  // Before the pipeline is looked up: the shaders, the fixed state, the viewport and the classes are known
  // (DrawHookInfo::last, stages), the texture views are not. Nothing may be recorded.
  virtual void choose(const DrawHookInfo& draw, DrawChoice& choice) { (void)draw, (void)choice; }
  // Whether `constants` is to be called for a stage of this draw (`hash`: the stage's shader). A draw no hook wants
  // takes the constants that are uploaded already, so a hook that changes few draws should say here which.
  virtual bool changes_constants(const DrawHookInfo& draw, uint32_t stage, uint64_t hash) {
    (void)draw, (void)stage, (void)hash;
    return true;
  }
  // The float constants of a stage before their upload (DrawConstants). Nothing may be recorded.
  virtual void constants(const DrawHookInfo& draw, DrawConstants& constants) { (void)draw, (void)constants; }
  // Whether `before` is to be called for this draw, asked right before it. For a draw no hook wants, the views of its
  // textures are not laid out, so a hook that changes few draws should say here which.
  virtual bool edits(const DrawHookInfo& draw) {
    (void)draw;
    return true;
  }
  // Before the draw is recorded. The draw's render pass may be open: nothing may be recorded here.
  virtual void before(const DrawHookInfo& draw, DrawEdit& edit) { (void)draw, (void)edit; }
  // After the draw was recorded into `cmd` (kDrawn or kUploads), or refused after `before` (kTextureSet: the set with
  // the replaced views could not be made). The draw's render pass is open; a hook that records here first ends it
  // (HostDraws::end_pass), and records outside any render pass.
  virtual void after(VkCommandBuffer cmd, const DrawHookInfo& draw, DrawResult result) {
    (void)cmd, (void)draw, (void)result;
  }
};

// The classes of a draw for the hooks, from the features' frame (features/api/session_features.cpp).
class DrawClassifier {
 public:
  virtual ~DrawClassifier() = default;
  // The classes the features' frame will give the draw once it is recorded, without telling the frame. False: none.
  virtual bool classes(const DrawHookInfo& draw, uint32_t& classes) = 0;
};

}  // namespace bf::render::draw
