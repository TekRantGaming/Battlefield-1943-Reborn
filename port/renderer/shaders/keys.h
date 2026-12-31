// Shader keys from the game's shader objects (task T-0043), for our own render layer.
//
// A key is the shader type and the XXH3_64 of the microcode range that the library's microcode load (IM_LOAD,
// packet 0xC0012700) would hand the GPU, read in guest memory as it is when the draw happens. That is the hash
// NativeXRenderer keeps (its state.h: the microcode of the last IM_LOAD before a draw) and Reborn's shader list
// keeps, so one prepared set serves both. With the translator's modification it is the prepared set's key.
//
// The ranges, VERIFIED by reading the decompiled library (src/d3d/c1093/update_state.cpp, which passed Level 1):
//   pixel shader:  table = u32 at object + 64; the range starts at (u32 at object + 24) + (u32 at object + table
//                  + 40) and is (u32 at object + table + 44) bytes long.
//   vertex shader, program block b (0, or 1 when the header's first word has 0x20): table = u32 at object + 896 +
//                  8 * b; the range starts at (u32 at object + 32) + (u32 at object + table + 872) and is (u32 at
//                  object + table + 876) bytes long.
//
// The vertex declaration is part of the key through the microcode itself. fn_8217A758 patches the vertex fetches
// of each program block in place for the declaration it binds, and links the vertex program to the pixel shader
// when fn_821797D8 asks for it (src/d3d/c1093/bind.cpp). So the same vertex shader object gives other bytes, and
// another key, for each declaration and pixel shader it is drawn with. Reborn's shader list keeps those
// differences as XOR masks of 2 to 22 dwords (UNVERIFIED here, its docs/03-shaders.md).
//
// Hashing the range at every draw would be slow. The library marks a block patched for a declaration by writing
// the declaration's serial number into the block's first word (bind.cpp), and the pixel shader object does not
// change after it is made. So a native layer may keep the key of (vertex object, block, serial in its first word,
// pixel object) and hash again only when one of them changes. GUESS that this covers every change: a program
// written by the engine itself without the library would not be seen. T-0041's per draw compare with
// NativeXRenderer's hash proves or breaks it.

#pragma once

#include <xxhash.h>

#include <cstdint>
#include <vector>

#include "prepared_set.h"

namespace bf_shaders {

// The range of one program in guest memory, as the load would send it.
struct ProgramRange {
  uint32_t address = 0;  // guest physical address of the first dword
  uint32_t bytes = 0;
};

// `read32(address)`: the big endian word at a guest address, as a host value. Pixel shader objects.
template <typename Read32>
ProgramRange PixelProgramRange(uint32_t object, Read32 read32) {
  const uint32_t table = read32(object + 64);
  return {read32(object + 24) + read32(object + table + 40), read32(object + table + 44)};
}

// Vertex shader objects, block 0 or 1.
template <typename Read32>
ProgramRange VertexProgramRange(uint32_t object, uint32_t block, Read32 read32) {
  const uint32_t table = read32(object + 896 + 8 * block);
  return {read32(object + 32) + read32(object + table + 872), read32(object + table + 876)};
}

// The key's hash of microcode bytes as they lie in guest memory (big endian dwords, not swapped).
inline uint64_t MicrocodeHash(const void* bytes, uint32_t size) { return XXH3_64bits(bytes, size); }

inline TranslationKey MakeKey(ShaderType type, uint64_t microcode_hash, uint64_t modification) {
  return {uint8_t(type), microcode_hash, modification};
}

}  // namespace bf_shaders
