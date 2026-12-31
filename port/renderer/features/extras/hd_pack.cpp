// The HD texture pack's reader and key (D149). hd_pack.h says what it does. From NativeXRenderer (Reborn 0.4.8.12;
// MIT, Copyright (c) 2026 Gustavo Garcia): guest_textures.cpp, HdPack, HdContentKey and HdEntryFor.
#include "hd_pack.h"

#include <cstring>

// The pack's keys are XXH3 (64 bits) of the guest data: the same function, from the SDK's copy of xxHash, built into
// this file alone.
#define XXH_INLINE_ALL
#include <xxhash.h>

namespace bf::render::features::extras {

bool HdPack::open(const std::string& path) {
  file_.open(path, std::ios::binary);
  if (!file_) return false;
  char head[16];
  if (!file_.read(head, 16) || std::memcmp(head, "BFHD", 4) != 0) return false;
  uint32_t version, count;
  std::memcpy(&version, head + 4, 4);
  std::memcpy(&count, head + 8, 4);
  if (version != 1 || count > 1000000) return false;
  std::vector<uint8_t> index(size_t(count) * 56);
  if (!file_.read(reinterpret_cast<char*>(index.data()), std::streamsize(index.size()))) return false;
  for (uint32_t i = 0; i < count; ++i) {
    const uint8_t* e = &index[size_t(i) * 56];
    uint64_t key;
    HdEntry entry;
    uint32_t u[8];
    std::memcpy(&key, e, 8);
    std::memcpy(u, e + 8, 32);
    std::memcpy(&entry.offset, e + 40, 8);
    std::memcpy(&entry.size, e + 48, 8);
    entry.guest_format = u[0], entry.width = u[1], entry.height = u[2], entry.hd_width = u[3];
    entry.hd_height = u[4], entry.mips = u[5], entry.bc = u[6];
    // Sizes a pack can hold (16384 texels a side, 16 levels, 1 GB an entry): another entry is left out, so that no
    // size worked out from it can wrap.
    if (entry.hd_width == 0 || entry.hd_height == 0 || entry.hd_width > 16384 || entry.hd_height > 16384 ||
        entry.mips == 0 || entry.mips > 16 || entry.size > (uint64_t(1) << 30))
      continue;
    entries_[key] = entry;  // a later entry of the same key replaces the earlier, as NativeXRenderer's map
  }
  return true;
}

const HdEntry* HdPack::find(uint64_t key) const {
  auto it = entries_.find(key);
  return it == entries_.end() ? nullptr : &it->second;
}

bool HdPack::read(const HdEntry& e, std::vector<uint8_t>& out) {
  std::lock_guard lock(mutex_);
  out.resize(size_t(e.size));
  file_.clear();
  file_.seekg(std::streamoff(e.offset));
  return bool(file_.read(reinterpret_cast<char*>(out.data()), std::streamsize(out.size())));
}

uint64_t hd_pack_key(const uint8_t* guest, size_t hashed, uint32_t format, uint32_t width, uint32_t height) {
  return XXH3_64bits(guest, hashed) ^ (uint64_t(format) << 56) ^ (uint64_t(width) << 32) ^ (uint64_t(height) << 16);
}

const HdEntry* hd_entry_for(const HdPack* pack, uint64_t content, uint32_t width, uint32_t height) {
  const HdEntry* e = pack ? pack->find(content) : nullptr;
  if (e && (e->bc != 0 || e->width != width || e->height != height || e->hd_width % width != 0 ||
            e->hd_width / width < 2 || e->hd_width / width > 8 || e->hd_height != height * (e->hd_width / width)))
    return nullptr;
  return e;
}

}  // namespace bf::render::features::extras
