// The draws of the main view matched with the last frame's (object_motion.h). Where a sum decides which draw is the
// closest, it runs in NativeXRenderer's order, so the answer is the same to the bit.
#include "object_motion.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <utility>

namespace bf::render::features::motion {

namespace {

inline uint64_t mix(uint64_t a, uint64_t b) {
  const unsigned __int128 m = static_cast<unsigned __int128>(a) * b;
  return uint64_t(m) ^ uint64_t(m >> 64);
}

// A constant that changed by more than the noise of its last bits (D806): the game works some of them out again each
// frame. Two values past a million say nothing of geometry.
bool changed(const uint8_t* now, const uint8_t* before) {
  if (std::memcmp(now, before, 16) == 0) return false;
  float a[4], b[4];
  std::memcpy(a, now, 16);
  std::memcpy(b, before, 16);
  for (int c = 0; c < 4; ++c) {
    if (!std::isfinite(a[c]) || !std::isfinite(b[c])) {
      if (std::memcmp(&a[c], &b[c], 4) != 0) return true;
      continue;
    }
    const float size = std::max(std::fabs(a[c]), std::fabs(b[c]));
    if (size > 1e6f) continue;
    if (std::fabs(a[c] - b[c]) > 1e-5f * size + 1e-7f) return true;
  }
  return false;
}

}  // namespace

uint64_t hash_blocks(const void* data, size_t bytes) {
  const auto* p = static_cast<const uint8_t*>(data);
  auto word = [](const uint8_t* at) {
    uint64_t v;
    std::memcpy(&v, at, 8);
    return v;
  };
  constexpr uint64_t k0 = 0xA0761D6478BD642Full, k1 = 0xE7037ED1A0B428DBull, k2 = 0x8EBC6AF09C88C6E3ull,
                     k3 = 0x589965CC75374CC3ull;
  uint64_t a = k0 ^ bytes, b = k1, c = k2, d = k3;
  for (; bytes >= 64; bytes -= 64, p += 64) {
    a = mix(word(p) ^ a, word(p + 8) ^ k0);
    b = mix(word(p + 16) ^ b, word(p + 24) ^ k1);
    c = mix(word(p + 32) ^ c, word(p + 40) ^ k2);
    d = mix(word(p + 48) ^ d, word(p + 56) ^ k3);
  }
  for (; bytes >= 16; bytes -= 16, p += 16) a = mix(word(p) ^ a, word(p + 8) ^ k0);
  if (bytes) {
    uint8_t rest[16] = {};
    std::memcpy(rest, p, bytes);
    a = mix(word(rest) ^ a, word(rest + 8) ^ k0);
  }
  return mix(a ^ (b << 1 | b >> 63), k1) ^ mix(c ^ k2, d ^ k3);
}

// ---- A frame's draws by their key ----

const ObjectMotion::Slot* ObjectMotion::Frame::find(uint64_t key) const {
  if (slots.empty()) return nullptr;
  const size_t mask = slots.size() - 1;
  for (size_t at = size_t(key ^ key >> 32) & mask; slots[at].draws; at = (at + 1) & mask) {
    if (slots[at].key == key) return &slots[at];
  }
  return nullptr;
}

void ObjectMotion::Frame::add(uint64_t key, const Entry& entry) {
  if (size_t(keys + 1) * 2 > slots.size()) {
    std::vector<Slot> old(std::max<size_t>(slots.size() * 2, 16));
    old.swap(slots);
    const size_t mask = slots.size() - 1;
    for (const Slot& s : old) {
      if (!s.draws) continue;
      size_t at = size_t(s.key ^ s.key >> 32) & mask;
      while (slots[at].draws) at = (at + 1) & mask;
      slots[at] = s;
    }
  }
  const uint32_t index = uint32_t(entries.size());
  entries.push_back(entry);
  const size_t mask = slots.size() - 1;
  size_t at = size_t(key ^ key >> 32) & mask;
  while (slots[at].draws && slots[at].key != key) at = (at + 1) & mask;
  Slot& slot = slots[at];
  if (slot.draws) {
    entries[slot.last].next = index;
  } else {
    slot.key = key;
    slot.first = index;
    ++keys;
  }
  slot.last = index;
  ++slot.draws;
}

void ObjectMotion::Frame::clear() {
  entries.clear();
  constants.clear();
  registers.clear();
  bounds.clear();
  if (keys) std::fill(slots.begin(), slots.end(), Slot());
  keys = 0;
}

// ---- Matching ----

bool ObjectMotion::crowded(uint64_t key) const {
  const Slot* slot = frames_[current_ ^ 1].find(key);
  return slot && slot->draws > kCrowd;
}

void ObjectMotion::match_crowded(uint64_t key) {
  frames_[current_].add(key, Entry());
  ++stats_.crowded;
}

bool ObjectMotion::same(const uint8_t* constants, const uint8_t* old) const {
  for (uint32_t k = 0; k < run_count_; ++k) {
    const size_t at = 16 * size_t(runs_[k].from);
    if (std::memcmp(old + at, constants + at, 16 * size_t(runs_[k].to - runs_[k].from))) return false;
  }
  return true;
}

// The sum of the differences to one of the last frame's draws. When it is below `closest`, it is the new closest.
void ObjectMotion::distance(const uint8_t* constants, const uint8_t* old, float& closest, const uint8_t*& best) const {
  float sum = 0.0f;
  for (uint32_t k = 0; k < run_count_; ++k) {
    for (uint32_t i = runs_[k].from; i < runs_[k].to; ++i) {
      float a[4], b[4];
      std::memcpy(a, old + 16 * size_t(i), 16);
      std::memcpy(b, constants + 16 * size_t(i), 16);
      for (int c = 0; c < 4; ++c) {
        const float d = std::abs(a[c] - b[c]);
        sum += d < 1e30f ? d : 1e30f;  // what is not a number counts as far
      }
      if ((i & 7) == 7 && !(sum < closest)) return;
    }
  }
  if (sum < closest) {
    closest = sum;
    best = old;
  }
}

const uint8_t* ObjectMotion::match(uint64_t key, const uint8_t* constants, const uint8_t* registers, uint32_t count,
                                   const uint8_t** matched) {
  if (matched) *matched = nullptr;
  const Frame& last = frames_[current_ ^ 1];
  const Slot* slot = last.find(key);
  const uint32_t n = slot ? slot->draws : 0;
  if (n > kCrowd) {
    match_crowded(key);
    return nullptr;
  }
  // One pass over the registers: what this frame says of the shared ones, and the runs of those that are not.
  ++draws_;
  run_count_ = 0;
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t r = registers[i];
    uint64_t v[2];
    std::memcpy(v, constants + 16 * size_t(i), 16);
    if (!users_[r]++) {
      values_[r][0] = v[0], values_[r][1] = v[1];
    } else if (values_[r][0] != v[0] || values_[r][1] != v[1]) {
      mixed_.set(r);
    }
    if (shared_.test(r)) continue;
    if (run_count_ && runs_[run_count_ - 1].to == i) {
      ++runs_[run_count_ - 1].to;
    } else {
      runs_[run_count_++] = {uint16_t(i), uint16_t(i + 1)};
    }
  }
  // Kept for the next frame. The hash and the bounds choose among several draws of a key: one drawn once is compared
  // whole, and has neither.
  Frame& frame = frames_[current_];
  Entry entry;
  entry.constants = uint32_t(frame.constants.size());
  entry.registers = uint32_t(frame.registers.size());
  entry.count = count;
  frame.constants.insert(frame.constants.end(), constants, constants + 16 * size_t(count));
  frame.registers.insert(frame.registers.end(), registers, registers + count);
  if (n != 1) summarize(entry, frame);
  frame.add(key, entry);
  if (!n) return nullptr;

  ++stats_.matched;
  stats_.candidates += n;
  auto bytes_of = [&](const Entry& e) { return last.constants.data() + e.constants; };
  if (n == 1) {
    // The only one of its key is the same object, however far it is.
    const Entry& e = last.entries[slot->first];
    if (e.count != count) return nullptr;
    const uint8_t* old = bytes_of(e);
    if (matched) *matched = old;
    if (same(constants, old)) {
      ++stats_.still;
      return nullptr;
    }
    ++stats_.moved;
    return old;
  }
  const Entry* draws[kCrowd];
  {
    uint32_t k = 0;
    for (uint32_t e = slot->first; e != kNone; e = last.entries[e].next) draws[k++] = &last.entries[e];
  }
  // One that did not move has the same hash.
  for (uint32_t k = 0; k < n; ++k) {
    const Entry& e = *draws[k];
    if (!e.hashed || e.hash != entry.hash || e.count != count) continue;
    const uint8_t* old = bytes_of(e);
    if (same(constants, old)) {
      ++stats_.still;
      if (matched) *matched = old;
      return nullptr;
    }
  }
  // The closest of the others.
  const uint8_t* best = nullptr;
  float closest = std::numeric_limits<float>::infinity();
  auto consider = [&](uint32_t k) {
    if (draws[k]->count == count) distance(constants, bytes_of(*draws[k]), closest, best);
  };
  if (entry.bounds != kNone) {
    // Their bounds first: the one closest by them is compared whole, and rules out every other that is further by its
    // bounds alone. A thousandth is left for the rounding of the sums.
    const Bounds& own = frame.bounds[entry.bounds];
    float parts[kCrowd];
    uint32_t first = 0;
    float first_part = std::numeric_limits<float>::infinity();
    for (uint32_t k = 0; k < n; ++k) {
      parts[k] = -1.0f;  // no bounds: compared whole
      if (draws[k]->bounds == kNone) continue;
      const Bounds& o = last.bounds[draws[k]->bounds];
      if (o.kept != own.kept) continue;
      double sums = 0.0;
      float samples = 0.0f;
      for (uint32_t i = 0; i < kGroups * 4; ++i) sums += std::abs(o.sums[i] - own.sums[i]);
      for (uint32_t i = 0; i < kSamples * 4; ++i) samples += std::abs(o.samples[i] - own.samples[i]);
      parts[k] = std::max(float(sums), samples);
      if (parts[k] < first_part) first_part = parts[k], first = k;
    }
    if (spent_ > kBudget && n > kLimited) {
      std::pair<float, uint32_t> order[kCrowd];
      uint32_t kept = 0;
      for (uint32_t k = 0; k < n; ++k) {
        if (parts[k] >= 0.0f) order[kept++] = {parts[k], k};
      }
      const uint32_t take = std::min(kLimited, kept);
      std::partial_sort(order, order + take, order + kept);
      for (uint32_t j = 0; j < take; ++j) consider(order[j].second);
      ++stats_.limited;
      stats_.ruled_out += n - take;
    } else {
      consider(first);
      for (uint32_t k = 0; k < n; ++k) {
        if (k == first) continue;
        if (parts[k] >= 0.0f && parts[k] > closest * 1.001f + 1e-3f) {
          ++stats_.ruled_out;
          continue;
        }
        consider(k);
      }
    }
  } else {
    for (uint32_t k = 0; k < n; ++k) consider(k);
  }
  if (best) ++stats_.moved;
  if (matched) *matched = best;
  return best;
}

// The hash and the bounds of a kept draw, without the registers the view shares.
void ObjectMotion::summarize(Entry& entry, Frame& frame) {
  const uint8_t* constants = frame.constants.data() + entry.constants;
  const uint8_t* registers = frame.registers.data() + entry.registers;
  scratch_.resize(16 * size_t(entry.count));
  size_t kept = 0;
  for (uint32_t i = 0; i < entry.count; ++i) {
    if (!shared_.test(registers[i])) std::memcpy(scratch_.data() + 16 * kept++, constants + 16 * size_t(i), 16);
  }
  entry.hash = hash_blocks(scratch_.data(), 16 * kept);
  entry.hashed = true;
  entry.bounds = kNone;
  if (!kept) return;
  const uint32_t m = uint32_t(kept);
  Bounds b{};
  b.kept = m;
  // Clamped, so that what is not a number or is huge in an unused register leaves the bounds of use.
  auto clamped = [](float v) { return v == v ? std::clamp(v, -1e6f, 1e6f) : 0.0f; };
  for (uint32_t g = 0; g < kGroups; ++g) {
    const uint32_t from = uint32_t((uint64_t(g) * m + kGroups - 1) / kGroups);
    const uint32_t to = uint32_t((uint64_t(g + 1) * m + kGroups - 1) / kGroups);
    for (uint32_t j = from; j < to; ++j) {
      float v[4];
      std::memcpy(v, scratch_.data() + 16 * size_t(j), 16);
      for (int c = 0; c < 4; ++c) b.sums[4 * g + c] += clamped(v[c]);
    }
  }
  for (uint32_t j = 0; j < kSamples; ++j) {
    float v[4];
    std::memcpy(v, scratch_.data() + 16 * (uint64_t(j) * m / kSamples), 16);
    for (int c = 0; c < 4; ++c) b.samples[4 * j + c] = clamped(v[c]);
  }
  entry.bounds = uint32_t(frame.bounds.size());
  frame.bounds.push_back(b);
}

// ---- What changed ----

int ObjectMotion::first_changed_outside(const uint8_t* constants, const uint8_t* previous, uint32_t from,
                                        uint32_t to) const {
  for (uint32_t k = 0; k < run_count_; ++k) {
    for (uint32_t i = runs_[k].from; i < runs_[k].to; ++i) {
      if (i >= from && i < to) continue;
      if (changed(constants + 16 * size_t(i), previous + 16 * size_t(i))) return int(i);
    }
  }
  return -1;
}

bool ObjectMotion::uses(uint32_t position) const {
  for (uint32_t k = 0; k < run_count_; ++k) {
    if (position >= runs_[k].from && position < runs_[k].to) return true;
  }
  return false;
}

// Three constants from `position` on hold a rotation: orthogonal rows or orthogonal columns, none near zero.
bool ObjectMotion::rotation_at(const uint8_t* constants, uint32_t position) const {
  if (!uses(position) || !uses(position + 1) || !uses(position + 2)) return false;
  float m[3][4];
  std::memcpy(m, constants + 16 * size_t(position), sizeof(m));
  for (const auto& row : m) {
    for (int c = 0; c < 3; ++c) {
      if (!std::isfinite(row[c])) return false;
    }
  }
  auto orthogonal = [](const float (&u)[3], const float (&v)[3], const float (&w)[3]) {
    auto dot = [](const float (&x)[3], const float (&y)[3]) { return x[0] * y[0] + x[1] * y[1] + x[2] * y[2]; };
    const float lu = std::sqrt(dot(u, u)), lv = std::sqrt(dot(v, v)), lw = std::sqrt(dot(w, w));
    if (lu < 1e-4f || lv < 1e-4f || lw < 1e-4f) return false;
    return std::fabs(dot(u, v)) < 0.02f * lu * lv && std::fabs(dot(u, w)) < 0.02f * lu * lw &&
           std::fabs(dot(v, w)) < 0.02f * lv * lw;
  };
  const float r0[3] = {m[0][0], m[0][1], m[0][2]}, r1[3] = {m[1][0], m[1][1], m[1][2]},
              r2[3] = {m[2][0], m[2][1], m[2][2]};
  const float c0[3] = {m[0][0], m[1][0], m[2][0]}, c1[3] = {m[0][1], m[1][1], m[2][1]},
              c2[3] = {m[0][2], m[1][2], m[2][2]};
  return orthogonal(r0, r1, r2) || orthogonal(c0, c1, c2);
}

bool ObjectMotion::changed_like_a_camera_value(const uint8_t* constants, const uint8_t* previous) const {
  uint32_t which[2], n = 0;
  for (uint32_t k = 0; k < run_count_; ++k) {
    for (uint32_t i = runs_[k].from; i < runs_[k].to; ++i) {
      if (!changed(constants + 16 * size_t(i), previous + 16 * size_t(i))) continue;
      if (n == 2) return false;  // three or more: a matrix that turned, a skeleton
      which[n++] = i;
    }
  }
  // An object that moved without turning changes only its matrix's translation: the w of the three rows of a rotation,
  // or a fourth row after them whose w stays 1.
  auto components = [&](uint32_t i) {
    float a[4], b[4];
    std::memcpy(a, constants + 16 * size_t(i), 16);
    std::memcpy(b, previous + 16 * size_t(i), 16);
    uint32_t mask = 0;
    for (int c = 0; c < 4; ++c) {
      const float size = std::max(std::fabs(a[c]), std::fabs(b[c]));
      if (!(std::fabs(a[c] - b[c]) <= 1e-5f * size + 1e-7f)) mask |= 1u << c;
    }
    return mask;
  };
  for (uint32_t k = 0; k < n; ++k) {
    const uint32_t i = which[k];
    const uint32_t mask = components(i);
    if (mask == 8u) {
      for (uint32_t s = i >= 2 ? i - 2 : 0; s <= i; ++s) {
        if (rotation_at(constants, s)) return false;
      }
    } else if (!(mask & 8u) && i >= 3) {
      float w;
      std::memcpy(&w, constants + 16 * size_t(i) + 12, 4);
      if (std::fabs(w - 1.0f) < 1e-4f && rotation_at(constants, i - 3)) return false;
    }
  }
  return true;
}

// ---- The frame's end ----

void ObjectMotion::end_frame() {
  spent_ = 0;
  Frame& done = frames_[current_];
  if (draws_) {
    // A register the view shares: at least two draws read it, at least half of the view's, all with one value.
    std::bitset<256> shared;
    for (uint32_t r = 0; r < 256; ++r) shared[r] = !mixed_[r] && users_[r] >= 2 && uint64_t(users_[r]) * 2 >= draws_;
    if (shared != shared_) {
      // The frame's hashes and bounds again, without the new ones: the next frame's draws are made without them too.
      shared_ = shared;
      done.bounds.clear();
      for (Entry& entry : done.entries) summarize(entry, done);
    }
    std::memset(users_, 0, sizeof(users_));
    mixed_.reset();
    draws_ = 0;
  }
  current_ ^= 1;
  frames_[current_].clear();
}

}  // namespace bf::render::features::motion
