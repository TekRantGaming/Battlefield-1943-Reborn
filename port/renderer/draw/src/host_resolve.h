// Resolve on the host (task T-0041, item 5 of docs/renderer-draw.md "What is left"): the plan of resolve.cpp recorded
// as a copy from a host target into the resolve registry's texture, with the clears after it, as NativeXRenderer's
// ExecuteResolve and ResolveClears do (its renderer.cpp).
//
// The rules, in NativeXRenderer's order:
//
// - The clears' rectangle is the source rectangle as given, or the whole source surface; once the copy is clipped it
//   is the clipped rectangle. The clears happen whether or not the copy does: flag 0x100 clears the source color
//   target with the call's color (when the source is a color target and the call gave a color), flag 0x200 the depth
//   target (the source itself when it is the depth surface) with the call's z and the stencil of RB_DEPTH_CLEAR.
// - No copy without a host target for the source, without a destination texture, or into a level other than 0.
//   Only 2D and stacked destinations and cubes are copied to (1D and 3D are not, as there). A cube's faces are its
//   slices.
// - The destination texture is the registry's of the fetch constant's GPU address, format, size and slices, at the
//   shadow scale when the source is a shadow map. Without an image there is no copy.
// - The rectangles: from the source rectangle (or the whole surface) to the point (or 0 and 0), each clipped to both
//   the source's and the destination's guest size, then taken to host pixels at each one's scale. From a reduced
//   target, or into a cube at another scale, the copy scales (color filtered, depth nearest); else the two host
//   rectangles take the smaller size.
// - What the copy does, from RB_COPY_DEST_INFO: red and blue swapped (bit 24), the exponent bias (bits 16 to 21,
//   signed) as a factor, less 5 for a 16 bit fixed point source into a 16 bit fixed point format (D130), a
//   2_10_10_10_FLOAT source within its 7e3 range, a 16 bit fixed point source within minus 32 to 32 (D139, when its
//   switch is on).
// - D64: a depth resolve into a texture a fetch reads as k_8_8_8_8 also writes the depth and stencil words into the
//   texture's packed copy, when the copy is not scaled and not into a cube.
// - Then the registry is told of the resolve (ResolvedTextures::touch, with resolve_guest_bytes), and for slice 0 of
//   a texture that is not a cube its place in guest memory is kept (D155).
//
// Where ours differs from NativeXRenderer, by choice:
//
// - The original does nothing after its trap (a level or slice of a format under 8 bits a texel) or with no source
//   surface, and copies nothing with flag 0x2000. NativeXRenderer copies in all three cases. Ours keeps the original.
//   UNVERIFIED whether the game asks for any of them.
// - A picture that was just made is cleared to 0 before the first copy into it, once, unless that copy fills all of it.
//   NativeXRenderer leaves what the memory held. The game reads some before they are whole: when a level begins, five
//   draws read the six faces of its surroundings before the last face is copied. One card gives empty memory there,
//   another need not.
// - Not written, as NativeXRenderer's finer rules of targets.h are not: the alias of a multisampled surface (D95,
//   D112), color over depth (D113, CarryColorIntoDepth), host MSAA, and D140's write of the texels into guest memory
//   for draws that read them as vertices. Nor its own passes at certain resolves (the upscaler, ambient occlusion,
//   the night, the lens, antialiasing, frame generation), which are NativeXRenderer's features, not the game's.
//
// Threads: one thread at a time, with the Targets, the registry and the Blitter.
#pragma once
#include <cstdint>

#include "blit.h"
#include "given.h"
#include "host_clear.h"
#include "resolve.h"
#include "resolved_textures.h"
#include "targets.h"

namespace bf::render::draw {

// What the host needs of a call, as NativeXRenderer's Command holds it for a resolve.
struct HostResolveCall {
  uint32_t flags = 0, level = 0, slice = 0;
  bool has_rect = false;
  int32_t rect[4] = {};  // the source rectangle as given: left, top, right, bottom
  bool has_point = false;
  int32_t point[2] = {};
  bool has_texture = false;
  uint32_t fetch[6] = {};  // the destination's fetch constant
  uint32_t dest_info = 0;  // RB_COPY_DEST_INFO as the call wrote it
  bool has_color = false;
  float color[4] = {};
  float z = 0.0f;
  uint32_t stencil = 0;  // RB_DEPTH_CLEAR bits 0 to 7
};

// RB_COPY_DEST_INFO from the plan's fields, as Resolve writes it.
uint32_t resolve_dest_info(const ResolvePlan& plan);
// The host's view of a call with its plan.
HostResolveCall host_resolve_call(const ResolveCall& call, const ResolvePlan& plan);

enum class HostResolveSkip : uint8_t {
  kNone,
  kNoSource,     // no host target for the source, or no destination texture
  kLevel,        // a level other than 0
  kDimension,    // a 1D or 3D destination
  kNoImage,      // the registry has no image for the destination
};

struct HostResolve {
  HostResolveSkip skip = HostResolveSkip::kNone;
  BlitRect copied;  // guest pixels of the source: the clears' rectangle
  // The destination texture's key.
  uint32_t address = 0, format = 0, width = 0, height = 0, slices = 1;
  bool cube = false;
  // The copy.
  BlitSource kind = BlitSource::kColor;
  BlitRect from, to;  // host texels of the source and of the destination
  BlitOptions options;
  bool scaled = false;
};

// The first part: the clears' rectangle, and whether there is a copy and to which texture key.
HostResolve plan_host_resolve(const HostResolveCall& call, const GuestSurface& surface, const Target* source);
// The second part, with the registry's texture of that key: the rectangles, the kind and the options. `fixed16`: the
// switch of D139 (NativeXRenderer's Fixed16Range, on unless NXR_D139 is 0).
void plan_host_resolve_copy(HostResolve& plan, const HostResolveCall& call, const GuestSurface& surface,
                            const Target& source, const ResolvedTexture& texture, bool fixed16 = true);

// D155: after a copy into slice 0 of a texture that is not a cube, its place in guest memory (pitch in texels from
// the fetch constant's dword 0, the width when that is 0; tiling; the endian of dword 1).
void note_resolve_layout(const HostResolve& plan, const HostResolveCall& call, ResolvedTexture& texture);
// D64: whether the copy also writes the depth and stencil words into the texture's packed copy.
bool resolve_writes_packed(const HostResolve& plan, const Target& source, const ResolvedTexture& texture);
// The clears after the copy, as ResolveClears makes them, over `copied` (HostResolve::copied): a plan for
// record_clear, the color clear into color target 0 (the source). False when there is none.
bool resolve_clears(const HostResolveCall& call, Target* source, Target* depth, const BlitRect& copied,
                    ClearPlan& plan, ClearTargets& bound);

// Records the barrier that takes a resolved texture (or its packed copy) from its last use to `use`: the whole image,
// every slice. With `together`: there, with others of the same place. kSampled: of the picture that it shows (given.h);
// for any other use Given::settle comes first, and it is the texture's own image.
void resolved_use(VkCommandBuffer cmd, const backend::Device& device, ResolvedTexture& texture, bool packed,
                  TargetUse use, Barriers* together = nullptr);
// Before the first copy into a texture that was just made, or into its packed copy: all of it is 0, unless the copy `to`
// fills all of it.
void clear_new(VkCommandBuffer cmd, const backend::Device& device, ResolvedTexture& texture, bool packed,
               const BlitRect& to);
// Whether resolved_use(..., kSampled) would record a barrier: the image is not in the shaders' layout yet, or its last
// use wrote it. A draw that samples it must then record the barrier outside its render pass.
bool resolved_sample_needs_barrier(const ResolvedTexture& texture, bool packed);

// Another image for the copy of one resolve (HostSession::resolve_into): a feature that works on the whole picture right
// after the resolve, and writes the texture itself, saves the copy of the picture from the texture into its own image.
// It is taken only for a copy that fills the whole texture, one of a single slice in this size and format, that nothing
// reads as words or as vertices. The registry is told of the resolve as always. Until the feature has written the
// texture, the texture's image has what it had before.
struct ResolveInto {
  VkImage image = VK_NULL_HANDLE;
  VkImageView view = VK_NULL_HANDLE;  // its one level and slice, as a colour attachment
  VkFormat format = VK_FORMAT_UNDEFINED;
  uint32_t width = 0, height = 0;
  ResolvedTexture::Use use;           // where its last use left it, then where the copy did
  ResolvedTexture* taken = nullptr;   // the texture whose picture it has now. Null: the copy went where all go
};

struct HostResolveCounts {
  uint32_t copies = 0;  // copies recorded (the packed words count apart)
  uint32_t given = 0;   // resolves whose texture took the target's picture itself (given.h)
  uint32_t packed = 0;
  uint32_t skipped = 0;  // resolves without a copy (HostResolve::skip, or a fault, or flag 0x2000)
  ClearCounts clears;
};

// Records one resolve into `cmd`, outside a render pass: the copy, the packed words, the registry's touch, then the
// clears. `source` is the host target of the plan's source surface, `depth` that of the depth surface bound (for flag
// 0x200). The destination is left as an attachment; the source is left sampled.
HostResolveCounts record_resolve(VkCommandBuffer cmd, backend::Device& device, Targets& targets,
                                 ResolvedTextures& resolved, Blitter& blitter, const ResolvePlan& plan,
                                 const HostResolveCall& call, const GuestSurface& surface, Target* source,
                                 Target* depth, bool fixed16 = true, ResolveInto* into = nullptr);
// The same without the clears, for a caller that records something between the two (HostSession): `copied` is the
// rectangle resolve_clears takes. False after the original's trap, when nothing more is done, no clears either. With
// `given` the target's picture may go to the texture itself, but not of a copy that `into` may have.
bool record_resolve_copy(VkCommandBuffer cmd, backend::Device& device, Targets& targets, ResolvedTextures& resolved,
                         Blitter& blitter, const ResolvePlan& plan, const HostResolveCall& call,
                         const GuestSurface& surface, Target* source, bool fixed16, HostResolveCounts& counts,
                         BlitRect& copied, ResolveInto* into = nullptr, Given* given = nullptr);

}  // namespace bf::render::draw
