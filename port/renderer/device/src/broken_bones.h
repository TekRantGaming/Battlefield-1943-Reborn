// Bones that cannot be: a word of them that is no number, or past a million. The game takes the bones of a draw from
// memory that its other threads fill, and now and then old memory still stands there: addresses, which read as numbers
// of 4.7e18. The renderer leaves the corners out that such bones move (draw/src/session.cpp, BF_RENDER_FAR_CORNERS).
// This counts the cause, so that a short run shows it and no picture has to: BF_RENDER_BONES=1 looks at the bones of
// every draw of our draw list (port/app/src/bind_library_list.cpp), says in the log which draw it was, and reads the
// same memory again later: good bones by then mean that the draw came too early, broken ones that nobody filled them.
// docs/r2d/core.md, "Black areas with edges through the middle".
#pragma once

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace bf::device {

struct BrokenBones {
  uint32_t from = 0, vectors = 0;  // where the bones are, three vectors each
  uint32_t first = 0, broken = 0;  // the first bone with a broken vector, and how many vectors are
  uint32_t words[12] = {};         // what stands in that bone
};

inline bool look_at_bones() {
  static const bool on = [] {
    const char* const text = std::getenv("BF_RENDER_BONES");
    return text && *text == '1';
  }();
  return on;
}

inline std::atomic<uint64_t> g_broken_bones{0};  // how often a draw was handed broken ones
inline thread_local BrokenBones t_broken_bones;  // what this thread copied last, until its draw is written

// `bones` as the guest has them, high byte first.
inline BrokenBones find_broken(const uint8_t* bones, uint32_t from, uint32_t vectors) {
  constexpr uint32_t kMillion = 0x49742400;
  BrokenBones found{from, vectors};
  for (uint32_t i = 0; i < vectors; ++i) {
    uint32_t words[4];
    std::memcpy(words, bones + 16 * i, 16);
    bool bad = false;
    for (uint32_t& word : words) {
      word = __builtin_bswap32(word);
      bad |= (word & 0x7FFFFFFF) > kMillion;
    }
    if (!bad) continue;
    if (!found.broken++) found.first = i / 3;
  }
  if (found.broken)
    for (uint32_t i = 0; i < 12 && 12 * found.first + i < 4 * vectors; ++i) {
      std::memcpy(&found.words[i], bones + 48 * found.first + 4 * i, 4);
      found.words[i] = __builtin_bswap32(found.words[i]);
    }
  return found;
}

// A test's: BF_TEST_BROKEN_BONES=200 has all bones of each 200th hand over be old memory.
inline bool break_these_bones() {
  static const uint32_t each = [] {
    const char* const text = std::getenv("BF_TEST_BROKEN_BONES");
    return text ? uint32_t(std::strtoul(text, nullptr, 10)) : 0u;
  }();
  static std::atomic<uint32_t> number{0};
  return each && number.fetch_add(1, std::memory_order_relaxed) % each == each - 1;
}

}  // namespace bf::device
