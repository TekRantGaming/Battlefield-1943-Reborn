// The table of what the draws keep from frame to frame (draw_textures.h, the recipes of host_draw.h), and its hash.
//
// Plain C++20 (and the compiler's 128 bit integer). Threads: one at a time.
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace bf::render::draw {

// Two words into one that depends on each bit of both.
inline uint64_t hash_mix(uint64_t a, uint64_t b) {
  const unsigned __int128 product = static_cast<unsigned __int128>(a) * b;
  return uint64_t(product) ^ uint64_t(product >> 64);
}
inline constexpr uint64_t kHashMix[3] = {0x9E3779B97F4A7C15ull, 0xD1B54A32D192ED03ull, 0xA0761D6478BD642Full};

// The hash of some words. Never 0.
inline uint64_t hash_key(const uint32_t* key, uint32_t count) {
  uint64_t hash = kHashMix[0];
  for (uint32_t i = 0; i < count; ++i) hash = hash_mix(hash ^ key[i], kHashMix[1]);
  return hash | 1;
}

// Pointers by a hash that is not 0, in a table of a power of two with linear probing. Nothing is taken out.
template <typename T>
class KeptTable {
 public:
  // `same(value)`: whether it is the one looked for. Null when none is.
  template <typename Same>
  T* find(uint64_t hash, const Same& same) const {
    if (slots_.empty()) return nullptr;
    const size_t mask = slots_.size() - 1;
    for (size_t i = size_t(hash) & mask; slots_[i].value; i = (i + 1) & mask) {
      if (slots_[i].hash == hash && same(*slots_[i].value)) return slots_[i].value;
    }
    return nullptr;
  }
  void add(uint64_t hash, T* value) {
    if (2 * (count_ + 1) > slots_.size()) {
      std::vector<Slot> old(slots_.empty() ? 1024 : 2 * slots_.size());
      old.swap(slots_);
      for (const Slot& s : old) {
        if (s.value) put(s);
      }
    }
    put({hash, value});
    ++count_;
  }
  void clear() {
    slots_.clear();
    count_ = 0;
  }
  size_t count() const { return count_; }

 private:
  struct Slot {
    uint64_t hash = 0;
    T* value = nullptr;
  };
  void put(const Slot& s) {
    const size_t mask = slots_.size() - 1;
    size_t i = size_t(s.hash) & mask;
    while (slots_[i].value) i = (i + 1) & mask;
    slots_[i] = s;
  }
  std::vector<Slot> slots_;
  size_t count_ = 0;
};

}  // namespace bf::render::draw
