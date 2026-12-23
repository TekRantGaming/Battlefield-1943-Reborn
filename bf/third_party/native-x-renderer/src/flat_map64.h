// NativeXRenderer - a small open-addressing hash table for 64-bit hash keys (perf-1219, D2103).
//
// For the per-draw tables whose keys are already well mixed hashes (the blocker map's models): one array of slots,
// linear probing, so a lookup is one or two cache lines where std::unordered_map chased a bucket and a node (its
// blocker tables were 1.5% of the render thread's samples, run pf_reborn). Key 0 marks an empty slot: a key of 0 is
// stored as 1. No erase of single entries; Prune keeps the entries a test wants (the table rebuilt).

#pragma once

#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace native_x_renderer {

template <typename V>
class FlatMap64 {
 public:
  struct Slot {
    uint64_t key = 0;
    V value{};
  };

  // The value for `key` and whether it was added now (value-initialised).
  std::pair<V&, bool> FindOrInsert(uint64_t key) {
    if (!key) key = 1;
    if ((size_ + 1) * 2 > slots_.size()) Grow();
    const size_t mask = slots_.size() - 1;
    for (size_t i = size_t(Mix(key)) & mask;; i = (i + 1) & mask) {
      Slot& s = slots_[i];
      if (s.key == key) return {s.value, false};
      if (!s.key) {
        s.key = key;
        ++size_;
        return {s.value, true};
      }
    }
  }
  V& operator[](uint64_t key) { return FindOrInsert(key).first; }

  size_t size() const { return size_; }
  void clear() {
    slots_.clear();
    size_ = 0;
  }
  // Keeps the entries for which keep(value) is true.
  template <typename Keep>
  void Prune(Keep keep) {
    std::vector<Slot> old;
    old.swap(slots_);
    size_ = 0;
    slots_.assign(old.size(), Slot{});
    const size_t mask = slots_.size() - 1;
    for (Slot& s : old) {
      if (!s.key || !keep(s.value)) continue;
      size_t i = size_t(Mix(s.key)) & mask;
      while (slots_[i].key) i = (i + 1) & mask;
      slots_[i] = std::move(s);
      ++size_;
    }
  }

 private:
  // (The keys are hashes already; mixed once more so that keys differing only in their high bits spread too.)
  static uint64_t Mix(uint64_t k) {
    k ^= k >> 33;
    k *= 0xFF51AFD7ED558CCDull;
    k ^= k >> 33;
    return k;
  }
  void Grow() {
    std::vector<Slot> old;
    old.swap(slots_);
    slots_.assign(old.empty() ? 1024 : old.size() * 2, Slot{});
    const size_t mask = slots_.size() - 1;
    for (Slot& s : old) {
      if (!s.key) continue;
      size_t i = size_t(Mix(s.key)) & mask;
      while (slots_[i].key) i = (i + 1) & mask;
      slots_[i] = std::move(s);
    }
  }

  std::vector<Slot> slots_;
  size_t size_ = 0;
};

}  // namespace native_x_renderer
