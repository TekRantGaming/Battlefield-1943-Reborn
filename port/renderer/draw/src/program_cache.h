// The programs of the draws, kept for a frame: what a pair of shader objects gives (programs.h) and the hashes of their
// microcode. A frame of 1,500 draws has about 150 pairs, and a hash reads a few KiB, so reading them at each draw cost
// more than the rest of the call. The microcode of a hash that is new goes to the maker of the shaders.
//
// A pair is read again in the next frame, and at once when one of the words that name its microcode changed: the vertex
// object's microcode address (+32) and the serial number of the declaration its fetches are patched for (+40, the first
// word of block 0; fn_8217A758 writes both blocks' together, src/d3d/c1093/bind.cpp), and the pixel object's microcode
// address (+24). So a shader made in the place of a freed one, and one bound to another declaration in the middle of a
// frame, are seen. GUESS that the game writes microcode in no other way between two draws of a frame.
//
// One thread at a time. Plain C++20; nothing of the game, ReXGlue, NativeXRenderer or DiligentCore.
#pragma once
#include <cstdint>
#include <memory>
#include <unordered_map>

#include "programs.h"

namespace bf_shaders {
class ShaderMaker;
}

namespace bf::render::draw {

// The hash of a program by its microcode, as the cache reads it at a draw (../../shaders/keys.h), for who is not at one.
uint64_t microcode_hash(const void* microcode, uint32_t bytes);

class ProgramCache {
 public:
  struct Programs {
    // As program_registers gives them. With no pixel shader bound, interpolator_control is the one of the last pixel
    // shader the device drew with.
    ProgramRegisters registers;
    uint64_t vertex_hash = 0, pixel_hash = 0;  // 0 without a program, or for one outside guest memory
  };

  // `physical`: guest physical memory on the host, `bytes` of it. `maker` gets the microcode behind each hash read
  // (null: nobody does).
  void create(const uint8_t* physical, uint64_t bytes, bf_shaders::ShaderMaker* maker);

  // The programs of a draw on `device` with the objects `vertex` and `pixel` (0: none) in the frame `frame`.
  // `read32(address)`: the big endian word at a guest address, as a host value. The result is good until the next call.
  template <typename Read32>
  const Programs& get(uint32_t device, uint32_t vertex, uint32_t pixel, uint64_t frame, Read32 read32) {
    if (!last_ || device != last_device_) {
      last_device_ = device;
      last_ = &last_interpolator_[device];  // a map's values stay where they are
    }
    if (!pairs_) pairs_ = std::make_unique<Pair[]>(kPairs);
    Pair& pair = pairs_[((vertex >> 4) * 0x9E3779B1u ^ (pixel >> 4) * 0x85EBCA77u) >> (32 - kPairBits)];
    const uint32_t words[3] = {vertex ? read32(vertex + 32) : 0, vertex ? read32(vertex + 40) : 0,
                               pixel ? read32(pixel + 24) : 0};
    if (pair.frame != frame || pair.vertex != vertex || pair.pixel != pixel || pair.words[0] != words[0] ||
        pair.words[1] != words[1] || pair.words[2] != words[2]) {
      pair.programs.registers = program_registers(vertex, pixel, *last_, read32);
      pair.vertex = vertex;
      pair.pixel = pixel;
      for (int i = 0; i < 3; ++i) pair.words[i] = words[i];
      pair.frame = frame;
      hash(pair.programs);
      ++reads_;
    }
    ProgramRegisters& r = pair.programs.registers;
    if (r.pixel) {
      *last_ = r.interpolator_control;
    } else {
      r.interpolator_control = *last_;
    }
    return pair.programs;
  }

  uint64_t reads() const { return reads_; }  // pairs read and hashed

 private:
  void hash(Programs& programs);
  static constexpr uint32_t kPairBits = 10, kPairs = 1u << kPairBits;
  struct Pair {
    uint64_t frame = ~0ull;
    uint32_t vertex = 0, pixel = 0;
    uint32_t words[3] = {};
    Programs programs;
  };
  std::unique_ptr<Pair[]> pairs_;
  std::unordered_map<uint32_t, uint32_t> last_interpolator_;  // by device (programs.h)
  uint32_t last_device_ = 0;
  uint32_t* last_ = nullptr;
  const uint8_t* physical_ = nullptr;
  uint64_t physical_bytes_ = 0;
  bf_shaders::ShaderMaker* maker_ = nullptr;
  uint64_t reads_ = 0;
};

}  // namespace bf::render::draw
