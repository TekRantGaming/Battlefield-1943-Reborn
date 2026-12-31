// The HD texture pack (row 23 of docs/renderer-parity.md: NativeXRenderer's D149) on our layer: the reader of the
// pack's file and the key a game texture is found by. The texture hook (patcher.h) draws a pack's picture in place of
// the game's texture, and draws the patcher's pictures into a pack's picture.
//
// From NativeXRenderer (Reborn 0.4.8.12, 11530c90; MIT, Copyright (c) 2026 Gustavo Garcia):
// guest_textures.cpp, HdEntry, HdPack, HdContentKey and HdEntryFor. Its rules, kept:
// - The file (little endian, Reborn's tools/hdpack/make_pack.py): "BFHD", version 1, the count, 0; then 56 bytes a
//   texture: its key (u64), guest format, width, height, HD width, HD height, levels, block format (0 RGBA8, 1 BC1,
//   3 BC3), 0 (u32 each), the offset of its data in the file and its size (u64); then the data, the largest level
//   first, rows of texels or of 4 x 4 blocks. A file with another magic or version, or a count over 1,000,000, is not
//   read. An entry with an HD width or height of 0 or over 16384, no levels or over 16, or data over 1 GB is left out.
// - The key: XXH3 of the texture's first 64 KB in guest memory (all of its base when smaller), xor its guest format
//   << 56, its width << 32 and its height << 16.
// - HdEntryFor: a pack's entry the patcher can draw into, only RGBA8 (block format 0) of the texture's own size, its
//   HD width a whole 2 to 8 times the width and its HD height the height times the same.
//
// Host C++20. find and read may be called from any thread once open returned.
#pragma once
#include <cstdint>
#include <fstream>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace bf::render::features::extras {

struct HdEntry {
  uint32_t guest_format = 0, width = 0, height = 0, hd_width = 0, hd_height = 0, mips = 0, bc = 0;
  uint64_t offset = 0, size = 0;
};

class HdPack {
 public:
  // Reads the file's index. False: no such file, or not a pack this reader knows.
  bool open(const std::string& path);
  const HdEntry* find(uint64_t key) const;
  // The entry's data, read from the file. False when the file is shorter.
  bool read(const HdEntry& e, std::vector<uint8_t>& out);
  size_t count() const { return entries_.size(); }

 private:
  std::ifstream file_;
  std::mutex mutex_;
  std::unordered_map<uint64_t, HdEntry> entries_;
};

// The pack's key of a texture: `hashed` bytes of its guest base (64 KB at most), its guest format and size.
uint64_t hd_pack_key(const uint8_t* guest, size_t hashed, uint32_t format, uint32_t width, uint32_t height);

// HdEntryFor: the entry of `content` that the patcher can draw into at the texture's `width` x `height`, or null.
const HdEntry* hd_entry_for(const HdPack* pack, uint64_t content, uint32_t width, uint32_t height);

}  // namespace bf::render::features::extras
