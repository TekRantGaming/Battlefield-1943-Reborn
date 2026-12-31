// The shader registers of a draw from the shader objects bound (task T-0206): SQ_PROGRAM_CNTL, SQ_CONTEXT_MISC and
// SQ_INTERPOLATOR_CNTL, and which program of each object the library loads. Before, the glue took these from
// NativeXRenderer's tracker.
//
// The rules are the library's update before a draw, fn_82179DE8 (src/d3d/c1093/update_state.cpp, which passed Level
// 1), with the link of fn_82179A08 and fn_82179698 read in their instructions. VERIFIED (read). The device keeps the
// three registers at +10528, +10532 and +10536 (the register group 0x2180) and sends them from there:
//
// - The vertex program: the block of the vertex shader object at object + 872 + (u32 at object + 896 + 8 b). Block 1
//   only when no pixel shader is bound and the header copy's first word (object + 872) has 0x20; else block 0. Its
//   words: +8 the low control word, +12 the high one, +20 the export word.
// - The pixel program: at object + 40 + (u32 at object + 64). Its words: +8 the low control word, +12 the high one,
//   +20 the export word, +24 SQ_INTERPOLATOR_CNTL.
// - SQ_PROGRAM_CNTL (+10528) is the vertex program's low word, or'ed with the pixel program's low word when one is
//   bound. When the two are linked, bits 20 to 23 (vs_export_count) of the vertex part are replaced first: linked when
//   a pixel shader is bound and its export word differs from the vertex program's in the mask 0x603FF, or with no
//   pixel shader when the vertex export word has any of 0x1F. The link writes its count only when the top byte of the
//   vertex low word has its low three bits other than 7, the vertex export word lacks 0x40000 and the pixel export
//   word (if any) lacks 0x20000: then the count is the pixel export word's low five bits less one (0 stays 0; 0
//   without a pixel shader), its low four bits taken.
// - SQ_CONTEXT_MISC (+10532) is the two high words or'ed (the vertex program's alone without a pixel shader).
// - SQ_INTERPOLATOR_CNTL (+10536) is the pixel program's word +24. It is stored only when a pixel shader is loaded,
//   so a draw with none keeps the one of the last pixel shader: the caller keeps that (`last_interpolator`).
//
// The library recomputes +10528 and +10532 only when the vertex or the pixel shader changed. With the same objects
// the result is the same, so a function of the objects gives the registers of every draw. GUESS that the game never
// changes these words of an object after it binds it; the glue compares them with NativeXRenderer's tracker under
// its check switch (docs/renderer-draw.md, "The game glue").
//
// Not covered: bit 0x40 of +10940 (a command buffer's second pass, src/d3d/c1092/command_buffer_begin.cpp). There the
// library also writes these registers under bin predication, which NativeXRenderer's tracker leaves out as this file
// does. No recorded route had it (the glue counts such draws).
//
// Plain C++20. Nothing of ReXGlue, NativeXRenderer or DiligentCore.
#pragma once
#include <cstdint>


namespace bf::render::draw {

// The offsets of the shader objects read here (src/d3d/c1093/views.h).
constexpr uint32_t kVertexHeader = 872;      // the header copy; its first word has 0x20 for a second block
constexpr uint32_t kVertexBlockTable = 896;  // + 8 b: the offset of block b's program from the header copy
constexpr uint32_t kVertexSecondBlock = 0x20;
constexpr uint32_t kPixelTable = 64;         // the offset of the pixel program from object + 40
constexpr uint32_t kPixelProgram = 40;
constexpr uint32_t kProgramLow = 8, kProgramHigh = 12, kProgramExports = 20, kProgramInterpolators = 24;
constexpr uint32_t kLinkMask = 0x000603FF;   // g_82D1E268, set once by fn_82179DE8
constexpr uint32_t kExportCountMask = 0x00F00000;

// The microcode a load sends: the ranges of port/renderer/shaders/keys.h (VertexProgramRange, PixelProgramRange),
// written here again so that this file needs no hash library. test/test_programs.cpp checks them.
struct ProgramRange {
  uint32_t address = 0;  // guest physical address of the first dword
  uint32_t bytes = 0;
};

struct ProgramRegisters {
  bool vertex = false;   // a vertex shader object is bound (without one the library sends nothing)
  bool pixel = false;    // a pixel shader object is bound: its program is the one loaded
  uint32_t block = 0;    // the vertex program block loaded
  bool linked = false;   // the link wrote the export count
  ProgramRange vertex_range, pixel_range;  // the microcode the library loads (keys.h)
  uint32_t program_control = 0;       // SQ_PROGRAM_CNTL
  uint32_t context_misc = 0;          // SQ_CONTEXT_MISC
  uint32_t interpolator_control = 0;  // SQ_INTERPOLATOR_CNTL
};

// `vertex` and `pixel`: the objects bound (the native state's Programs), 0 for none. `last_interpolator`: the
// SQ_INTERPOLATOR_CNTL of the last pixel shader the device drew with. `read32(address)`: the big endian word at a
// guest address, as a host value.
template <typename Read32>
ProgramRegisters program_registers(uint32_t vertex, uint32_t pixel, uint32_t last_interpolator, Read32 read32) {
  ProgramRegisters out;
  out.interpolator_control = last_interpolator;
  if (!vertex) return out;
  out.vertex = true;
  out.pixel = pixel != 0;
  out.block = (!pixel && (read32(vertex + kVertexHeader) & kVertexSecondBlock)) ? 1u : 0u;
  const uint32_t vp = vertex + kVertexHeader + read32(vertex + kVertexBlockTable + 8 * out.block);
  const uint32_t vertex_low = read32(vp + kProgramLow);
  const uint32_t vertex_high = read32(vp + kProgramHigh);
  const uint32_t vertex_exports = read32(vp + kProgramExports);
  out.vertex_range = {read32(vertex + 32) + read32(vp), read32(vp + 4)};

  uint32_t pixel_low = 0, pixel_high = 0, pixel_exports = 0;
  if (pixel) {
    const uint32_t pp = pixel + kPixelProgram + read32(pixel + kPixelTable);
    pixel_low = read32(pp + kProgramLow);
    pixel_high = read32(pp + kProgramHigh);
    pixel_exports = read32(pp + kProgramExports);
    out.interpolator_control = read32(pp + kProgramInterpolators);
    out.pixel_range = {read32(pixel + 24) + read32(pp), read32(pp + 4)};
  }

  // fn_82179DE8's link test, then fn_82179698's write of the export count into its copy of the low word.
  const bool link = pixel ? ((pixel_exports ^ vertex_exports) & kLinkMask) != 0 : (vertex_exports & 0x1F) != 0;
  uint32_t low = vertex_low;
  if (link && ((vertex_low >> 24) & 7) != 7 && !(vertex_exports & 0x00040000u) &&
      !(pixel && (pixel_exports & 0x00020000u))) {
    uint32_t count = pixel ? (pixel_exports & 0x1F) : 0;
    if (count) --count;
    low = (low & ~kExportCountMask) | ((count << 20) & kExportCountMask);
    out.linked = true;
  }
  out.program_control = low | pixel_low;
  out.context_misc = vertex_high | pixel_high;
  return out;
}

}  // namespace bf::render::draw
