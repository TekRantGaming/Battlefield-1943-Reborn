// Guest memory as the native device sees it (task T-0040): big endian, at guest addresses. Nothing from the game is in
// this file.
//
// The comparison with the original's functions (test/differential.py) is built with BF_DEVICE_COMPARED: with an overlay
// every store goes to the overlay there and memory stays as it is, so that our call runs beside the original one. In the
// program memory is plain, and no load and no store asks.
#pragma once
#include <atomic>
#include <cstdint>
#include <cstring>
#include <vector>
#if defined(__SSSE3__)
#include <tmmintrin.h>
#endif

namespace bf::device {

#if defined(BF_DEVICE_COMPARED)
inline constexpr bool kCompared = true;
#else
inline constexpr bool kCompared = false;
#endif

// The stores of one predicted call, in order.
class Overlay {
 public:
  struct Block {
    uint32_t address, size, from;
  };

  void clear() {
    blocks_.clear();
    bytes_.clear();
  }
  void store(uint32_t address, const uint8_t* data, uint32_t size) {
    if (!size) return;
    blocks_.push_back({address, size, uint32_t(bytes_.size())});
    bytes_.insert(bytes_.end(), data, data + size);
  }
  // Puts the stored bytes that lie in [address, address + size) over `out`, which holds memory's.
  void apply(uint32_t address, uint8_t* out, uint32_t size) const {
    const uint64_t end = uint64_t(address) + size;
    for (const Block& b : blocks_) {
      const uint64_t b_end = uint64_t(b.address) + b.size;
      if (b_end <= address || b.address >= end) continue;
      const uint64_t low = b.address > address ? b.address : address;
      const uint64_t high = b_end < end ? b_end : end;
      std::memcpy(out + (low - address), bytes_.data() + b.from + (low - b.address), size_t(high - low));
    }
  }
  const std::vector<Block>& blocks() const { return blocks_; }

 private:
  std::vector<Block> blocks_;
  std::vector<uint8_t> bytes_;
};

class Guest {
 public:
  explicit Guest(uint8_t* base, Overlay* overlay = nullptr) : base_(base), overlay_(overlay) {}

  uint8_t* host(uint32_t address) const { return base_ + address; }

  void read(uint32_t address, void* out, uint32_t size) const {
    std::memmove(out, host(address), size);
    if (kCompared && overlay_) overlay_->apply(address, static_cast<uint8_t*>(out), size);
  }
  void write(uint32_t address, const void* data, uint32_t size) {
    if (kCompared && overlay_) {
      overlay_->store(address, static_cast<const uint8_t*>(data), size);
    } else {
      std::memmove(host(address), data, size);
    }
  }

  uint8_t load8(uint32_t address) const { return load<uint8_t>(address); }
  uint16_t load16(uint32_t address) const { return load<uint16_t>(address); }
  uint32_t load32(uint32_t address) const { return load<uint32_t>(address); }
  uint64_t load64(uint32_t address) const { return load<uint64_t>(address); }
  void store8(uint32_t address, uint8_t value) { store(address, value); }
  void store32(uint32_t address, uint32_t value) { store(address, value); }
  void store64(uint32_t address, uint64_t value) { store(address, value); }
  void or64(uint32_t address, uint64_t bits) { store64(address, load64(address) | bits); }

  // `count` words from `address` on, each in the host's order.
  void load_words(uint32_t address, uint32_t* out, uint32_t count) const {
    if (kCompared && overlay_) {
      for (uint32_t i = 0; i < count; ++i) out[i] = load32(address + 4 * i);
      return;
    }
    const uint8_t* from = host(address);
    uint32_t i = 0;
#if defined(__SSSE3__)
    const __m128i order = _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
    for (; i + 4 <= count; i += 4) {
      const __m128i four = _mm_loadu_si128(reinterpret_cast<const __m128i*>(from + 4 * i));
      _mm_storeu_si128(reinterpret_cast<__m128i*>(out + i), _mm_shuffle_epi8(four, order));
    }
#endif
    for (; i < count; ++i) {
      uint32_t word;
      std::memcpy(&word, from + 4 * i, 4);
      out[i] = swap(word);
    }
  }

  // The same for the 16 words of a group of constants. False: `out` had them already.
  bool load_group(uint32_t address, uint32_t* out) const {
#if defined(__SSSE3__)
    if (!(kCompared && overlay_)) {
      const __m128i order = _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
      const __m128i* const from = reinterpret_cast<const __m128i*>(host(address));
      __m128i* const to = reinterpret_cast<__m128i*>(out);
      __m128i differs = _mm_setzero_si128();
      for (int i = 0; i < 4; ++i) {
        const __m128i now = _mm_shuffle_epi8(_mm_loadu_si128(from + i), order);
        differs = _mm_or_si128(differs, _mm_xor_si128(now, _mm_loadu_si128(to + i)));
        _mm_storeu_si128(to + i, now);
      }
      return _mm_movemask_epi8(_mm_cmpeq_epi32(differs, _mm_setzero_si128())) != 0xFFFF;
    }
#endif
    uint32_t now[16];
    load_words(address, now, 16);
    const bool differs = std::memcmp(now, out, sizeof(now)) != 0;
    std::memcpy(out, now, sizeof(now));
    return differs;
  }

  // lwarx and stwcx. of the original: adds to a word that other threads change too, gives the new value.
  uint32_t atomic_add32(uint32_t address, uint32_t amount) {
    if (kCompared && overlay_) {
      const uint32_t value = load32(address) + amount;
      store32(address, value);
      return value;
    }
    std::atomic_ref<uint32_t> word(*reinterpret_cast<uint32_t*>(host(address)));
    uint32_t seen = word.load();
    for (;;) {
      const uint32_t value = swap(seen) + amount;
      if (word.compare_exchange_weak(seen, swap(value))) return value;
    }
  }

  // The hosts are little endian (x86-64, as Reborn's).
  static uint8_t swap(uint8_t v) { return v; }
  static uint16_t swap(uint16_t v) { return __builtin_bswap16(v); }
  static uint32_t swap(uint32_t v) { return __builtin_bswap32(v); }
  static uint64_t swap(uint64_t v) { return __builtin_bswap64(v); }

 private:
  template <class T>
  T load(uint32_t address) const {
    T value;
    std::memcpy(&value, host(address), sizeof(T));
    if (kCompared && overlay_) overlay_->apply(address, reinterpret_cast<uint8_t*>(&value), sizeof(T));
    return swap(value);
  }
  template <class T>
  void store(uint32_t address, T value) {
    value = swap(value);
    if (kCompared && overlay_) {
      overlay_->store(address, reinterpret_cast<const uint8_t*>(&value), sizeof(T));
    } else {
      std::memcpy(host(address), &value, sizeof(T));
    }
  }

  uint8_t* base_;
  Overlay* overlay_;
};

}  // namespace bf::device
