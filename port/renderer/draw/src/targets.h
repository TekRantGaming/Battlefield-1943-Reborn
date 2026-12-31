// The host render targets of the native draw (task T-0041, item 2 of docs/renderer-draw.md "What is left"): a host
// image for each guest surface, keyed as NativeXRenderer's targets.cpp keys them, the layouts and barriers of their
// uses, and the render passes and framebuffers of a draw. Nothing from the game, ReXGlue, NativeXRenderer or
// DiligentCore is in this file.
//
// There is no EDRAM. A guest surface (a color or depth surface object) becomes a host image of its own size at a
// render scale, keyed by depth, EDRAM base, pitch, MSAA, storage format and size, as NativeXRenderer does. Host
// images have one sample (NativeXRenderer's D31 and D60: the game's MSAA is not brought over). NativeXRenderer's
// shadow maps at a scale of their own (D92, task T-0223) are its TargetFor's rule: kind_for below. The other finer
// rule of NativeXRenderer (the alias of a multisampled surface) is not written.
//
// With a temporal upscaler a frame has two scales: the world is drawn at the render scale, and from the upscale on
// every surface has another target, of the full scale (set_full). So the world's half of a frame is as with a smaller
// render scale, and only what comes after it is drawn at the window's size.
//
// Host MSAA (task T-0222, NativeXRenderer's renderer.cpp MsaaSetting to MsaaDrawView and targets.h's HostTarget):
// with set_msaa, each target of the output's size (not a full one, not a shadow map) gets a multisampled twin of 2 or 4
// samples when it is first asked for. The draws go into the twins when every target a draw binds has one of the same
// samples (draw_view); whatever else reads or writes a target takes its one sample image, after msaa_read or
// msaa_write. Each side is copied from the other only when it is needed and stale: the twin's color averaged into the
// image, its depth's first sample taken (msaa_down); the image copied into every sample of the twin (msaa_up). The
// stencil is not carried either way. A float color target written by something other than a draw keeps the image as
// it was (`before`), and the twin then takes the change, added to each of its samples (BlitSource::kColorDelta), so
// that the samples of an edge stay apart.
//
// A clear of all of a target records nothing (clear_later). The next pass into the target does it as it begins. That is
// a pass and a barrier less for each, and some drivers have their quick clears only there: a clear inside a pass that
// loaded the picture writes every texel. Whatever else asks for the target (`use`) finds it cleared.
//
// Threads: one thread at a time.
#pragma once
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "../../backend/backend.h"
#include "barriers.h"
#include "card_room.h"

namespace bf::render::draw {

// A guest surface as its surface object says (XGSetSurfaceHeader).
struct GuestSurface {
  uint32_t object = 0;        // the guest address of the object; 0: none bound
  uint32_t surface_info = 0;  // RB_SURFACE_INFO: pitch, MSAA
  uint32_t info = 0;          // RB_COLOR_INFO or RB_DEPTH_INFO: EDRAM base, format
  uint32_t width = 0, height = 0;
  bool depth = false;

  uint32_t pitch() const { return surface_info & 0x3FFF; }
  uint32_t msaa() const { return (surface_info >> 16) & 3; }  // 0: 1x, 1: 2x, 2: 4x
  uint32_t edram_base() const { return info & 0xFFF; }
  uint32_t format() const { return (info >> 16) & 0xF; }
  explicit operator bool() const { return object != 0; }
  bool operator==(const GuestSurface&) const = default;
};

// The surface from the words of its object, as Battlefield 1943's XDK lays it out (Reborn's
// native_x_renderer_bf1943.cpp): +24 RB_SURFACE_INFO, +28 RB_COLOR_INFO or RB_DEPTH_INFO, +36 the size, with the
// width minus one in bits 18 to 31 and the height minus one in bits 3 to 17.
inline constexpr uint32_t kSurfaceInfoWords = 24, kSurfaceSizeWord = 36;  // the first of two, and the third
GuestSurface read_surface(uint32_t object, bool depth, uint32_t surface_info, uint32_t info, uint32_t size);

// The color formats of RB_COLOR_INFO (the SDK's ColorRenderTargetFormat).
enum class ColorFormat : uint32_t {
  k8888 = 0,
  k8888Gamma = 1,
  k2101010 = 2,
  k2101010Float = 3,
  k1616 = 4,
  k16161616 = 5,
  k1616Float = 6,
  k16161616Float = 7,
  k2101010As10101010 = 10,
  k2101010FloatAs16161616 = 12,
  k32Float = 14,
  k3232Float = 15,
};

// The format the EDRAM stores: the "as" formats only change what a resolve converts to (the SDK's
// GetStorageColorFormat).
uint32_t storage_color_format(uint32_t format);
// NativeXRenderer's host formats (its HostColorFormat and HostDepthFormat), in Vulkan's values. VK_FORMAT_UNDEFINED
// for a color format it does not draw (8, 9, 11, 13).
VkFormat host_color_format(uint32_t format);
VkFormat host_depth_format(uint32_t format, bool unorm24);

// Host pixels per guest pixel (NativeXRenderer's RenderScale): both edges of a rectangle round the same way, so
// rectangles that touch in guest pixels touch on the host.
struct RenderScale {
  float x = 1.0f, y = 1.0f;
  int32_t host_x(int64_t guest) const;
  int32_t host_y(int64_t guest) const;
  uint32_t host_width(uint32_t guest) const;
  uint32_t host_height(uint32_t guest) const;
};

// kFull: of a surface after the frame's upscale (set_full). kData: numbers and no picture (data_surface), kept at the
// guest's size.
enum class TargetKind : uint8_t { kRender, kFull, kShadow, kData };

// D92 (task T-0223): the shadow maps' scale NativeXRenderer takes at its start from native_x_renderer_shadow_scale
// (`asked`): at most the device's largest 2D image over 2048 (1 when the device says 0), and only when above the render
// scale (the larger of its axes). Worked in doubles, as NativeXRenderer does. False: no shadow scale; else `scale` is
// it.
bool shadow_map_scale(double asked, uint32_t max_image_dimension, float render_scale, float& scale);

// Whether a colour surface takes the light of the particles (vertex_resolves.h): 256 by 32 texels of k_16_16_16_16_FLOAT,
// one for each particle, by its number. At another scale particles share a texel: at half the size three of four had
// the light of another. NativeXRenderer scales it as a picture.
bool data_surface(const GuestSurface& surface);

// How a draw, a clear or a resolve has a depth surface bound, for the shadow maps' rule (NativeXRenderer's Binding of
// TargetFor): a draw with or without a color surface bound, a clear of depth with no color surface bound (kDepthOnly),
// any other clear or a resolve (kUnknown).
enum class Binding : uint8_t { kUnknown, kDepthOnly, kWithColor };

// What a target is used for next. Each use has its layout, stages and access.
// kInPlace: a colour target that a pass draws into while its pixel shader reads its own pixel of it (Targets::pass_in_place).
// kStorage: an image that a compute shader writes (resolved_use alone).
enum class TargetUse : uint8_t { kAttachment, kSampled, kTransferSource, kTransferDestination, kInPlace, kStorage };

class Blitter;

// Host MSAA: the samples of the twins, and which targets get one (NativeXRenderer's MsaaSetting and EnsureMsaa).
struct MsaaConfig {
  uint32_t samples = 1;  // 1 (none), 2 or 4; other values as NativeXRenderer reads its cvar: 4 or more 4, 2 or 3 2
  uint32_t output_width = 1280, output_height = 720;  // the guest size of the targets that get a twin (the profile's)
};
// NativeXRenderer's MsaaSetting: 1, 2 or 4 from the setting's value.
uint32_t msaa_samples_of(int32_t value);

// Where the last use left an image, or a layer of one.
struct ImageUse {
  VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
  VkPipelineStageFlags stages = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
  VkAccessFlags access = 0;
};

struct GivenNotes;
struct ResolvedTexture;
struct Target;

// A picture that a target draws for a texture (given.h): an image in the target's format, with a layer for each slice of
// the texture.
struct TargetPicture {
  backend::Image image;
  VkFormat format = VK_FORMAT_UNDEFINED;
  VkImageAspectFlags aspects = VK_IMAGE_ASPECT_COLOR_BIT;
  uint32_t width = 0, height = 0;
  uint64_t bytes = 0;
  // For the texture's readers: the color, or the depth, of every layer, as ResolvedTexture::array_view, and of a color
  // picture the first layer alone, as slice0. `swapped`: with red and blue changed, as the copy would have written them.
  VkImageView array_view = VK_NULL_HANDLE, first_view = VK_NULL_HANDLE;
  bool swapped = false;
  uint64_t serial = 0;                      // as ResolvedTexture::serial
  ResolvedTexture* texture = nullptr;       // whose it is; null when that is gone
  ImageUse use;                             // of every layer, while the texture shows it
  struct Layer {
    VkImageView attachment = VK_NULL_HANDLE, sampled = VK_NULL_HANDLE, stencil = VK_NULL_HANDLE;
    ImageUse use;              // while no target is in it
    Target* target = nullptr;  // that has it as its image
    bool given = false;        // the newest picture of the texture's slice is here: nobody may write it
  };
  std::vector<Layer> layers;
};

// An image beside a target's own, with the layout its last use left: a host MSAA twin, or a float target's image as
// it was before a write (Target::before).
struct TargetImage {
  backend::Image image;
  VkImageView attachment = VK_NULL_HANDLE;  // the color or depth and stencil view of a render pass (a twin only)
  VkImageView sampled = VK_NULL_HANDLE;     // color, or the depth of a depth twin
  VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
  VkPipelineStageFlags stages = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
  VkAccessFlags access = 0;
  explicit operator bool() const { return image.handle != VK_NULL_HANDLE; }
};

struct Target {
  backend::Image image;
  VkImageView attachment = VK_NULL_HANDLE;  // the color or depth and stencil view of a render pass
  VkImageView sampled = VK_NULL_HANDLE;     // color, or the depth of a depth target
  VkImageView stencil = VK_NULL_HANDLE;     // the stencil of a depth target
  uint32_t width = 0, height = 0;            // on the host
  uint32_t guest_width = 0, guest_height = 0;
  uint32_t guest_format = 0;  // the storage format, or the depth format
  VkFormat format = VK_FORMAT_UNDEFINED;
  bool depth = false;
  bool depth_float24 = false;  // the guest's D24FS8, whatever the host format
  TargetKind kind = TargetKind::kRender;
  RenderScale scale;
  uint64_t last_used = 0;  // the frame it was last asked for
  uint64_t created = 0;    // the frame it was made in
  bool again = false;  // in the place of one that nearly every frame drew into, which a change of the sizes took away
  // Where the last use left it.
  VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
  VkPipelineStageFlags stages = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
  VkAccessFlags access = 0;
  // Host MSAA (above): the twin, the samples it was made for (0 never decided, 1 none), and which side is stale:
  // `msaa_stale` the image was written since the twin was, `single_stale` the twin was drawn into since the image was.
  // `msaa_delta`: the twin takes the image's change since `before` at its next up copy.
  TargetImage msaa;
  uint32_t msaa_samples = 0;
  bool msaa_stale = false, single_stale = false, msaa_delta = false;
  TargetImage before;
  // Another image of a color target, with which the image above changes places (Targets::pass_beside), and the frame of the
  // last time.
  TargetImage other;
  uint64_t other_used = 0;
  // A target that draws into a picture of a texture (given.h): the picture, which of its layers the image and the
  // views above are, and the target's own ones meanwhile. `moves`: another number whenever they became others. Who
  // keeps a framebuffer with the target asks for it again then.
  std::shared_ptr<TargetPicture> away;
  uint32_t layer = 0;
  uint32_t moves = 0;
  struct Home {
    backend::Image image;
    VkImageView attachment = VK_NULL_HANDLE, sampled = VK_NULL_HANDLE, stencil = VK_NULL_HANDLE;
    ImageUse use;
    uint64_t used = 0;  // the last frame the target was in it
  } home;
  std::shared_ptr<GivenNotes> notes;
  // Whether the last use was that of an attachment.
  bool attached() const {
    return layout == (depth ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
  }
  // The parts of it that the next pass into it clears as it begins, 0 for none (Targets::clear_later), and to what.
  VkImageAspectFlags waiting = 0;
  VkClearValue cleared_to{};

  VkImageAspectFlags aspects() const {
    return depth ? VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
  }
};

class Targets {
 public:
  Targets() = default;
  Targets(const Targets&) = delete;
  Targets& operator=(const Targets&) = delete;
  ~Targets() { destroy(); }

  // `render` is the render scale. The full and shadow scales start equal to it.
  bool create(backend::Device& device, backend::Allocator& allocator, const RenderScale& render, std::string* error);
  // The GPU must be done with every target.
  void destroy();
  // Others while playing, for the targets made from now on: with the ones of kRender and kFull dropped (drop).
  void set_scales(const RenderScale& render, const RenderScale& full) {
    render_ = render, full_scale_ = full, ++generation_;
    if (!shadow_scaled_) shadow_ = render;
  }
  const RenderScale& full_scale() const { return full_scale_; }
  // Whether the frame's upscale is behind: `get` and `expect` then answer with the full target of a surface that would
  // have one at the render scale. Whoever keeps their answers keeps this word with them: the generation stays.
  void set_full(bool on) { full_ = on; }
  bool full() const { return full_; }
  // The scale of the picture that is drawn now, and of the textures the game made of it.
  const RenderScale& picture_scale() const { return full_ ? full_scale_ : render_; }
  void set_shadow_scale(const RenderScale& scale) { shadow_ = scale, ++generation_; }
  // D92 (task T-0223): NativeXRenderer's shadow maps, on when the shadow scale is above the render scale. `output_width`
  // and `output_height`: the game's output size (its profile's: 1280x720 for Battlefield 1943). Set before the first
  // draw; create turns it off.
  void set_shadow_maps(bool scaled, uint32_t output_width, uint32_t output_height);
  bool shadow_scaled() const { return shadow_scaled_; }
  const RenderScale& shadow_scale() const { return shadow_; }
  // The kind of target a surface takes, by NativeXRenderer's TargetFor (D92): with the shadow maps on, a depth surface
  // that is not of the output's size and is bound with no color surface is a shadow map. kDepthOnly marks it, and from
  // then on it is one wherever no color surface is said to be bound (kUnknown: a resolve from it, a clear); a draw with
  // a color surface (kWithColor) takes its target at the render scale. Else kRender.
  TargetKind kind_for(const GuestSurface& surface, Binding binding);
  // The same without the mark, for a draw to come.
  TargetKind kind_of(const GuestSurface& surface, Binding binding) const;
  // Whether a surface was marked a shadow map, and how many are.
  bool is_shadow(const GuestSurface& surface) const;
  size_t shadow_maps() const { return shadow_marks_.size(); }
  // Whether depth targets of the guest's D24S8 are D24_UNORM_S8_UINT (else D32_SFLOAT_S8_UINT, NativeXRenderer's
  // D103).
  bool depth_unorm24() const { return unorm24_; }

  // The host target of a surface, made on first use. nullptr for no surface, a surface wider or taller than 8192
  // (memory that no longer holds a surface), a format with no host format, or no memory. A data_surface is of kData,
  // whatever `kind` says.
  Target* get(const GuestSurface& surface, TargetKind kind = TargetKind::kRender);
  // The target at the render scale, also after the upscale: for who reads what the world left in it.
  Target* get_world(const GuestSurface& surface) {
    const bool full = std::exchange(full_, false);
    Target* const target = get(surface);
    full_ = full;
    return target;
  }
  // The host format of the target `get` gives for a surface, and the samples a draw into it alone has (its twin's, 1
  // for none), without making it. False when get gives none.
  bool expect(const GuestSurface& surface, TargetKind kind, VkFormat& format, uint32_t& samples) const;
  // Records the barrier that takes the target from its last use to `use`, when one is needed. With `together` it is
  // recorded there, with others of the same place (barriers.h). A clear that waits in the target is done first.
  void use(VkCommandBuffer cmd, Target& target, TargetUse use, Barriers* together = nullptr);
  // The same for a target's twin (kAttachment or kSampled) or its `before` image (kSampled or
  // kTransferDestination).
  void use(VkCommandBuffer cmd, const Target& target, TargetImage& image, TargetUse use, Barriers* together = nullptr);

  // Host MSAA (above). `blitter` makes the copies between a twin and its image; it must live while the targets do.
  // Called before the first target is asked for; samples 1 makes no twin.
  void set_msaa(const MsaaConfig& config, Blitter* blitter);
  const MsaaConfig& msaa() const { return msaa_; }
  // Another number of samples while playing (NativeXRenderer's EnsureMsaa follows its setting at each use of a target).
  // First msaa_settle: every image that its twin is ahead of takes the twin's picture, recorded into `cmd`, outside any
  // render pass. Then, with `cmd` submitted as `point`, change_msaa: the twins go once the queue passed the point, and
  // the targets of the output's size get twins of the new number, filled from their images at the next draw.
  void msaa_settle(VkCommandBuffer cmd);
  void change_msaa(uint32_t samples, backend::Queue& queue, uint64_t point);
  // The image brought up to date from the twin (NativeXRenderer's MsaaRead, MsaaDown), before it is read. Records
  // into `cmd`, outside any render pass, only when the image is stale.
  void msaa_read(VkCommandBuffer cmd, Target* target);
  // Before the image is written by something other than a draw (NativeXRenderer's MsaaWrite): brought up to date,
  // then the twin marked stale; a float color target first keeps the image in `before` (Target::msaa_delta).
  void msaa_write(VkCommandBuffer cmd, Target* target);
  // The twin brought up to date from the image (NativeXRenderer's MsaaUp).
  void msaa_up(VkCommandBuffer cmd, Target* target);
  // A draw's view of a target (NativeXRenderer's MsaaDrawView): the twin, brought up to date, when `multisampled`
  // (every target the draw binds has a twin of the same samples), else the image, brought up to date. `writes`: the
  // draw writes it (a depth target only tested is not made stale). True when a copy was recorded into `cmd`, which
  // must be outside any render pass whenever one may be needed (msaa_draw_needs_copy).
  bool msaa_draw_view(VkCommandBuffer cmd, Target* target, bool multisampled, bool writes);
  // Whether msaa_draw_view would record a copy.
  static bool msaa_draw_needs_copy(const Target* target, bool multisampled);
  // A clear (host_clear.h) of the target's rectangle: the twin is cleared too. `whole`: the rectangle is the whole
  // target, so both are then alike (for a depth target only when its depth was cleared).
  static void msaa_cleared(Target& target, bool whole, bool depth_cleared);

  // After a frame whose submit has `point` on the drawing queue: every 600 frames, targets not asked for in
  // `unused_frames` frames are let go; their images are freed once the queue passed the point. Pointers to them
  // become invalid. Returns how many were let go.
  uint32_t end_frame(uint64_t unused_frames, backend::Queue& queue, uint64_t point);
  // Every target of a kind let go at once, its images freed once the queue passed the point (NativeXRenderer's
  // DropKind, D953). Nothing recorded after the point may use them. Returns how many.
  uint32_t drop(TargetKind kind, backend::Queue& queue, uint64_t point);
  // Before a drop: of which surfaces a new target is no news (Target::again).
  void expect_again();
  uint64_t frame() const { return frame_; }
  size_t count() const { return targets_.size(); }
  // Another number whenever a target `get` gave before may be gone, or `get`, `kind_of` or `pass` may answer something
  // else for the same surfaces: whoever keeps their answers asks again then. While it stays, a kept target must still be
  // marked used in each frame it is drawn into (touch).
  uint64_t generation() const { return generation_; }
  void touch(Target& target) const { target.last_used = frame_; }

  // Another image for a target (given.h): a layer of a picture, which nobody else may be in, or its own again. The
  // contents stay behind, nothing is recorded and the generation stays (Target::moves). come_home is false when the own
  // image was let go and there is no memory for a new one: the target stays where it is.
  void enter(Target& target, const std::shared_ptr<TargetPicture>& picture, uint32_t layer);
  bool come_home(Target& target);
  // The moves of all targets so far: while it stays, none has another image.
  uint64_t moves() const { return moves_; }
  // The own image of a target that is away, freed once the queue passed the point.
  void let_home_go(Target& target, backend::Queue& queue, uint64_t point);
  // Told each view of a target before it is destroyed, when the card is done with it.
  void set_view_gone(std::function<void(VkImageView)> told) { view_gone_ = std::move(told); }
  // How often something was about to write into a picture while a texture shows it: a fault of whoever did, since
  // Given::keep comes first.
  uint64_t shown_written() const { return shown_written_; }
  // The framebuffers with one of these views, for whoever destroys the views.
  void take_framebuffers(const std::vector<VkImageView>& views, std::vector<VkFramebuffer>& out);
  // Whether a target has the output's size: the size that the features work on, and that host MSAA gives a twin.
  bool output_size(const Target& target) const {
    return target.guest_width == msaa_.output_width && target.guest_height == msaa_.output_height;
  }

  // The render pass of a draw: up to four color targets (nullptr where none) and a depth target. The contents are
  // loaded and stored; every target stays in its attachment layout. The targets must be in TargetUse::kAttachment.
  // `width` and `height` are the framebuffer's: the smallest of the targets'. VK_NULL_HANDLE on failure. `samples`
  // above 1: the targets' twins (every target must have one of those samples), in their attachment layout.
  struct Pass {
    VkRenderPass pass = VK_NULL_HANDLE;
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
    uint32_t width = 0, height = 0;
  };
  Pass pass(Target* const colors[4], Target* depth, uint32_t samples = 1);
  // A pass into one colour target whose pixel shader reads its own pixel of it, as input attachment 0: no copy of the
  // picture is needed then. The target is in the layout of TargetUse::kInPlace. No pixel may be drawn twice in it.
  Pass pass_in_place(Target& color);
  // The same for a pass that writes every pixel of the target: it draws beside the picture, into another image, and the
  // target goes on with that one (Target::moves). `before`: what the target had, sampled. False: nothing was done and the
  // caller works in place, as for a target with a twin, one in a texture's picture (given.h), or a card without room.
  bool pass_beside(VkCommandBuffer cmd, Target& color, VkImageView& before, Pass& out);
  // The target's other image alone, made where it has none, for a caller that draws the whole picture into it by
  // itself, reading the one the target has, and calls change_places then. False: the caller needs a copy, as for a
  // target with a twin or a card without room. Also where set_beside is off, for a pass that cannot be drawn in place
  // on any card.
  bool other_image(Target& color);
  // The two images of such a target change places. After pass_beside, when nothing was drawn: it has its picture again.
  void change_places(Target& color);
  // The render pass alone, by the formats of the four colors and the depth (VK_FORMAT_UNDEFINED: none): for a pipeline
  // made before the first draw into such targets. VK_NULL_HANDLE for no format at all, or on failure. `in_place`: that of
  // pass_in_place. `clears`: what it clears as it begins, a bit for each color and kClearDepth, kClearStencil, or
  // kDropColors: what the colors hold is not loaded (pass_beside). Pipelines and framebuffers of the one without fit it.
  static constexpr uint32_t kClearDepth = 1 << 4, kClearStencil = 1 << 5, kDropColors = 1 << 6;
  VkRenderPass render_pass(const VkFormat formats[5], uint32_t samples = 1, bool in_place = false, uint32_t clears = 0);

  // Clears these parts of all of a target, by the next pass into it. False: it is not done, and the caller clears (a target
  // with a twin, or BF_RENDER_CLEAR_LATER=0).
  bool clear_later(Target& target, VkImageAspectFlags parts, const VkClearValue& value);
  // Does the clears that wait in any target, each in a pass of its own, outside a render pass.
  void clear_waiting(VkCommandBuffer cmd);
  // For whoever begins `pass`, which `pass(targets, targets[4])` gave: whether clears wait in the targets. Then `out` is what
  // to begin in its place, with the same framebuffer, and they no longer wait. Before `use` for the targets.
  struct PassClears {
    VkRenderPass pass = VK_NULL_HANDLE;
    uint32_t count = 0;
    VkClearValue values[5];
  };
  bool take_clears(Target* const targets[5], const Pass& pass, PassClears& out);
  void set_clear_later(bool on) { clear_later_ = on; }
  // Whether pass_beside gives anything: not before it is asked for. `spare`: so much the card must have left behind it.
  void set_beside(bool on, uint64_t spare = 128 << 20) { beside_ = on, beside_spare_ = spare, beside_wait_ = 0; }
  bool beside() const { return beside_; }
  void set_other_images(bool on) { other_images_ = on; }  // whether other_image gives anything
  struct ClearStats {
    uint64_t with_draws = 0;  // clears that a pass with draws did
    uint64_t alone = 0;       // those in a pass of their own
  };
  const ClearStats& clear_stats() const { return clear_stats_; }
  // What a pass with these targets would hold, before it is made.
  static bool pass_size(Target* const colors[4], Target* depth, uint32_t& width, uint32_t& height);

  struct MsaaStats {
    uint64_t twins = 0;        // twins made
    uint64_t unsupported = 0;  // twins not made: the format has no such samples here
    uint64_t downs = 0, ups = 0, deltas = 0, befores = 0;  // copies: down, up (deltas among them), images kept
  };
  const MsaaStats& msaa_stats() const { return msaa_stats_; }

  struct Key {
    bool depth;
    uint32_t base, pitch, msaa, format, width, height;
    TargetKind kind;
    bool operator<(const Key& o) const;
    bool operator==(const Key& o) const;
  };
  static Key key(const GuestSurface& surface, TargetKind kind);

 private:
  bool make(const GuestSurface& surface, TargetKind kind, const Key& key, Target& target);
  // The image and the views of a target whose size and format are set. False: nothing was made.
  bool make_image(const Target& target, Target::Home& out);
  // The samples of the twin a target gets when it is first made, 1 for none.
  uint32_t twin_samples(TargetKind kind, uint32_t guest_width, uint32_t guest_height) const;
  // NativeXRenderer's EnsureMsaa when a target is first made: its twin, when it is of the output's size.
  void ensure_msaa(Target& target);
  void msaa_down(VkCommandBuffer cmd, Target* target);
  void clear_now(VkCommandBuffer cmd, Target& target);
  // Takes the framebuffers that hold one of the target's views out of the list.
  void take_framebuffers(const Target& target, std::vector<VkFramebuffer>& out);
  // Takes the target and its framebuffers out of the lists.
  std::map<Key, std::unique_ptr<Target>>::iterator let_go(std::map<Key, std::unique_ptr<Target>>::iterator it,
                                                          backend::Queue& queue, uint64_t point);
  void free_image(TargetImage& image);
  void free_target(Target& target);
  // The other image of a target, freed once the queue passed the point.
  void let_other_go(Target& target, backend::Queue& queue, uint64_t point);
  void retire(bool wait_all);

  backend::Device* device_ = nullptr;
  backend::Allocator* allocator_ = nullptr;
  RenderScale render_, full_scale_, shadow_;
  bool full_ = false;
  bool shadow_scaled_ = false;
  uint32_t output_width_ = 0, output_height_ = 0;
  std::set<Key> shadow_marks_;  // keyed as TargetKind::kRender
  std::set<Key> regular_;       // expect_again's, keyed so too
  uint64_t regular_at_ = 0;     // and its frame
  bool unorm24_ = true;
  MsaaConfig msaa_;
  Blitter* blitter_ = nullptr;
  MsaaStats msaa_stats_;
  std::map<Key, std::unique_ptr<Target>> targets_;
  uint64_t frame_ = 0, generation_ = 1;

  struct PassKey {
    VkFormat formats[5];
    uint32_t samples;
    bool in_place;
    uint32_t clears;
    bool operator<(const PassKey& o) const;
  };
  std::map<PassKey, VkRenderPass> passes_;
  struct FramebufferKey {
    VkRenderPass pass;
    VkImageView views[5];
    uint32_t width, height;
    bool operator<(const FramebufferKey& o) const;
  };
  std::map<FramebufferKey, VkFramebuffer> framebuffers_;
  VkFramebuffer framebuffer(const FramebufferKey& key, uint32_t views);  // one kept, or made now
  // What `pass` gave last, for the draws behind it with the same targets.
  struct LastPass {
    Target* targets[5] = {};
    uint32_t samples = 0;
    uint64_t generation = 0, moves = 0;
    Pass pass;
  } last_pass_;
  uint64_t moves_ = 0;  // of all targets
  uint64_t shown_written_ = 0;
  std::function<void(VkImageView)> view_gone_;
  bool clear_later_ = true;
  bool waiting_ = false;  // a clear may wait in some target
  bool beside_ = false, other_images_ = true;
  uint64_t beside_spare_ = 128 << 20;
  uint64_t beside_wait_ = 0;  // no other image is made before this frame: the card had no room
  CardRoom room_;
  ClearStats clear_stats_;

  // Targets let go and their framebuffers, until the queue passed the point of the last submit that used them.
  struct Gone {
    std::unique_ptr<Target> target;
    std::vector<VkFramebuffer> framebuffers;
    backend::Queue* queue;
    uint64_t point;
  };
  std::vector<Gone> gone_;
};

}  // namespace bf::render::draw
