// Vertices a resolve wrote (task T-0041): NativeXRenderer's D140 and its layout rules (Blitter::WriteToMirror and
// kMirrorWriteShader in its blit.cpp, the call in its renderer.cpp ExecuteResolve), on our guest buffer.
//
// Battlefield 1943 lights its particles on the GPU: it draws one factor for each particle vertex into a 256 x 32
// k_32_32_32_32_FLOAT target, resolves it into one of three buffers each frame, and its particle vertex shader fetches
// those words as a vertex stream (NativeXRenderer's D140). On the Xbox 360 the resolve writes guest memory. Ours, like
// NativeXRenderer's, keeps a resolve on the host, so the guest buffer the vertex shaders read held what the CPU's
// guest memory held there: no light, the smoke and dust near black. Found by the run r1 (docs/renderer-draw.md, "The
// pictures").
//
// The rules, as NativeXRenderer's:
// - A draw marks the resolved texture whose guest bytes its vertex ranges overlap, if it is still valid and was
//   resolved this frame or the last (ResolvedTextures::vertex_source), as read for vertices (`vertex_data`).
// - From then on, each resolve into such a texture, of a 2D texture's slice 0 in k_32_FLOAT, k_32_32_FLOAT or
//   k_32_32_32_32_FLOAT, writes the texture's texels into the guest buffer as the guest's resolve lays them out: one
//   guest texel from the middle of its host texels (host x = (x + 0.5) times the scale, rounded down), at linear rows
//   of the fetch constant's pitch or at the Xenos 2D tiling (the SDK's GetTiledOffset2D), each 32 bit word in the
//   destination's endianness.
// - The bytes so written stay in the guest buffer: an upload from the CPU's guest memory does not copy over them
//   while their texture is the vertex source there (NativeXRenderer's mirror is copied again only where the CPU wrote;
//   ours has no word of the CPU's writes yet, T-0042, and copies every range a draw reads).
//
// NativeXRenderer's D155 (its draw.cpp): when a draw is the first to mark a texture, that texture's newest resolve is
// written into the guest buffer before the draw, so the first frame that reads it does not read old data.
// `note_ranges` names those textures; HostSession writes them and draws again (DrawResult::kVertexResolveFirst).
//
// Not taken over: NativeXRenderer 0.4.8.12's D530. The game resolves the particles' light into three buffers in turn, and
// D530 copies each such resolve into the other two as well, as if each frame's light stepped on from the buffer that it is
// about to write, three frames old. It steps on from the one of the frame before. In the recording named below all 2,095
// pictures came out the same with these copies and without. What made the smoke flicker is this:
//
// The light of the frame before. The light of particle n is texel (n % 256, n / 256) of the pass that draws it, and the
// resolve writes that picture tiled. The vertex shaders read the memory with a stream, by the number of the particle: so
// the console's numbers are places in memory, not in the picture. The next frame's light pass reads the light that each
// particle had, by its number of that frame, from the same memory as a texture that is NOT tiled, 256 texels a row: again
// by the place in memory. Ours and NativeXRenderer's keep a resolve as a picture and gave it to that fetch as it lay, so
// each particle went on from the light of a wholly other one: in a recording of burning houses 130,574 of 130,574 did, one
// in fifteen changed its light by more than 0.3 from one frame to the next, and whole puffs of smoke lit up for a single
// picture (TekRantGaming, 24 December 2026: "any smoke effect looked like it flickers"). Four of five read a texel that
// no particle had, so smoke in the sun was too dark as well. So such a resolve is written a third time, as a picture whose
// texels lie in the order of their bytes (ResolvedTexture::rows, vertex_writer.h), and a fetch that reads the memory in
// rows gets that one (as_read). The target itself stays at the guest's size (TargetKind::kData).
//
// The bytes are laid out by a compute pass (vertex_writer.h), as NativeXRenderer's are. lay_out_vertex_resolve is the
// same on the CPU, for the tests. Plain C++20 with the standard library.
#pragma once
#include <cstdint>
#include <vector>

#include "../../resources/src/ranges.h"
#include "resolved_textures.h"
#include "vertex_ranges.h"

namespace bf::render::draw {

// The guest bytes a resolve writes for vertices: k_32_FLOAT (36), k_32_32_FLOAT (37) and k_32_32_32_32_FLOAT (38);
// 0 words for any other format.
uint32_t vertex_resolve_words(uint32_t guest_format);

// The Xenos 2D tiling's byte offset of texel (x, y) of a texture `pitch` texels wide with 2^bpb_log2 bytes a texel
// (the SDK's GetTiledOffset2D, as kMirrorWriteShader has it).
int32_t tiled_offset_2d(int32_t x, int32_t y, uint32_t pitch, int32_t bpb_log2);

// The bytes from the layout's address that its texels reach; 0 for a format or layout lay_out_vertex_resolve does not
// write.
uint32_t vertex_resolve_bytes(const ResolvedTexture::GuestLayout& layout);

// Lays the host texels of a resolve out as the guest's resolve writes them. `host` holds host_width times
// host_height texels of `words` 32 bit floats each (little endian, as read back), rows top first. `out` gets the
// bytes from the layout's address for as far as the texels reach; bytes no texel covers keep what `out` held (its
// size is grown with zeros first). Returns the bytes covered, 0 for a format or layout it does not write.
uint32_t lay_out_vertex_resolve(const ResolvedTexture::GuestLayout& layout, const uint8_t* host, uint32_t host_width,
                                uint32_t host_height, std::vector<uint8_t>& out);

class VertexResolves {
 public:
  // The vertex ranges of a draw: marks the resolved textures they read (D140). With `first`, the textures marked by
  // this call are added to it (D155).
  void note_ranges(ResolvedTextures& resolved, const std::vector<VertexRange>& ranges,
                   std::vector<ResolvedTexture*>* first = nullptr);
  // A span of the guest buffer that a resolve into `texture` wrote.
  void wrote(const ResolvedTexture& texture, uint32_t begin, uint32_t end);
  // Takes out of `parts` (ranges to copy from the CPU's guest memory) the bytes a resolve wrote whose texture is
  // still the vertex source there.
  void keep_written(ResolvedTextures& resolved, std::vector<resources::Range>& parts);
  // vertex_resolve_bytes, counted once for a layout.
  uint32_t reach(const ResolvedTexture::GuestLayout& layout);

  struct Stats {
    uint64_t marked = 0;   // textures marked as read for vertices
    uint64_t written = 0;  // resolves written into the guest buffer
    uint64_t kept = 0;     // upload parts cut because a resolve's bytes were there
  };
  Stats& stats() { return stats_; }

 private:
  struct Span {
    uint32_t begin, end;
    uint32_t address;       // the texture's
    uint64_t last_resolve;  // its resolve that wrote the span
  };
  std::vector<Span> spans_;
  struct Reach {
    uint32_t format, width, height, pitch, bytes;
    bool tiled;
  };
  std::vector<Reach> reaches_;
  Stats stats_;
};

}  // namespace bf::render::draw
