// NativeXRenderer - see motion.h.

#include "motion.h"

#include <rex/logging.h>
#include <xxhash.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace native_x_renderer {

namespace {
// NXR_MOTION_DUMP=<file>[,<first frame>,<frames>] (investigation): Match's inputs and the frames' ends, for replaying
// them in a benchmark (scratchpad motion_bench).
// NXR_MOTION_DUMP=<file>,auto,<frames>: from the frame after 30 running whose matching took over 5 ms each.
struct MotionDump {
  std::FILE* file = nullptr;
  uint64_t frame = 0, first = 0, last = 0, frames = 0;
  bool automatic = false;
  uint64_t frame_ns = 0;  // this frame's matching
  uint32_t slow = 0;      // frames running over 5 ms
  MotionDump() {
    const char* v = std::getenv("NXR_MOTION_DUMP");
    if (!v || !*v) return;
    std::string spec(v);
    const size_t comma = spec.find(',');
    const std::string path = spec.substr(0, comma);
    if (comma != std::string::npos && spec.compare(comma + 1, 4, "auto") == 0) {
      automatic = true;
      const size_t comma2 = spec.find(',', comma + 1);
      frames = comma2 != std::string::npos ? std::strtoull(spec.c_str() + comma2 + 1, nullptr, 10) : 900;
      first = last = UINT64_MAX;
    } else if (comma != std::string::npos) {
      first = std::strtoull(spec.c_str() + comma + 1, nullptr, 10);
      const size_t comma2 = spec.find(',', comma + 1);
      last = first + (comma2 != std::string::npos ? std::strtoull(spec.c_str() + comma2 + 1, nullptr, 10) : 300);
    } else {
      last = 300;
    }
    file = std::fopen(path.c_str(), "wb");
  }
  bool on() const { return file && frame >= first && frame < last; }
};
MotionDump& Dump() {
  static MotionDump dump;
  return dump;
}
// NXR_MOTION_MAX_INSTANCES=<n> (tests): another limit than D812's kMaxInstances, e.g. to see a crowded key's wind motion.
uint32_t MaxInstances(uint32_t standard) {
  static const uint32_t max_instances = [standard] {
    const char* e = std::getenv("NXR_MOTION_MAX_INSTANCES");
    return e && *e ? uint32_t(std::strtoul(e, nullptr, 10)) : standard;
  }();
  return max_instances;
}
}  // namespace

bool ObjectMotion::Crowded(uint64_t key) const {
  static const bool copy = [] {
    const char* e = std::getenv("NXR_MOTION_CROWDED_COPY");
    return e && *e == '1';
  }();
  if (copy || Dump().file) return false;
  const uint32_t limit = MaxInstances(kMaxInstances);
  const Frame& previous = frames_[current_ ^ 1];
  auto it = std::lower_bound(previous.index.begin(), previous.index.end(), IndexItem{key, 0, 0, {}});
  uint32_t n = 0;
  for (; it != previous.index.end() && it->key == key; ++it)
    if (++n > limit) return true;
  return false;
}

void ObjectMotion::MatchCrowded(uint64_t key) {
  // (As Match's D812 branch: an entry without constants, counted next frame; nothing else of the frame touched.)
  Frame& current = frames_[current_];
  current.entries.push_back({key, uint32_t(current.data.size()), uint32_t(current.registers.size()), 0, 0, Bounds{}});
  ++stats_.crowded;
}

const uint8_t* ObjectMotion::Match(uint64_t key, const uint8_t* constants, const uint8_t* registers, uint32_t count,
                                   const uint8_t** matched) {
  const auto started = std::chrono::steady_clock::now();
  struct Timed {
    std::chrono::steady_clock::time_point at;
    uint64_t& ns;
    uint64_t& frame_ns;
    ~Timed() {
      const uint64_t d =
          uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - at).count());
      ns += d, frame_ns += d;
    }
  } timed{started, stats_.match_ns, frame_match_ns_};
  struct TimedDump {
    std::chrono::steady_clock::time_point at;
    ~TimedDump() {
      if (MotionDump& dump = Dump(); dump.file)
        dump.frame_ns += uint64_t(
            std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - at).count());
    }
  } timed_dump{started};
  if (matched) *matched = nullptr;
  if (MotionDump& dump = Dump(); dump.on()) {
    const uint8_t tag = 1;
    std::fwrite(&tag, 1, 1, dump.file);
    std::fwrite(&key, 8, 1, dump.file);
    std::fwrite(&count, 4, 1, dump.file);
    std::fwrite(registers, 1, count, dump.file);
    std::fwrite(constants, 16, count, dump.file);
  }
  // The last frame's draws of this key.
  const Frame& previous = frames_[current_ ^ 1];
  auto it = std::lower_bound(previous.index.begin(), previous.index.end(), IndexItem{key, 0, 0, {}});
  uint32_t n = 0;
  for (auto e = it; e != previous.index.end() && e->key == key; ++e) ++n;
  // D812: a mesh drawn in many places last frame (plants and grass: up to 125 draws of one key) is not matched: its
  // draws keep the camera's motion (as most games give foliage). Matching them (and drawing their wind's motion) was
  // most of the upscalers' cost on the renderer's thread on land: 2.7 ms of matching and 600 motion draws a frame on
  // Guadalcanal, 4.8 ms of matching on the ROG Ally. Nothing of its constants is kept or read: only its key, to be
  // counted next frame (an entry without constants, which nothing is matched with).
  // (NXR_MOTION_MAX_INSTANCES: MaxInstances.) D1004: the render thread asks Crowded first and queues such a draw
  // without its constants (MatchCrowded); this branch is left for NXR_MOTION_CROWDED_COPY=1 and the dump.
  if (n > MaxInstances(kMaxInstances)) {
    Frame& current = frames_[current_];
    current.entries.push_back({key, uint32_t(current.data.size()), uint32_t(current.registers.size()), 0, 0, Bounds{}});
    ++stats_.crowded;
    return nullptr;
  }
  // The registers the view shares, for the next frame (a register two draws already disagreed on is not compared
  // again).
  // And the constants the view does not share, in runs compared whole (D122: one comparison per register was most of
  // this function's time with GH Metallica's 256 registers a draw). One pass over the registers for both (D818).
  ++view_draws_;
  runs_.clear();
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t r = registers[i];
    const uint8_t* c = constants + 16 * size_t(i);
    if (!view_users_[r]++) {
      std::memcpy(view_values_[r].data(), c, 16);
    } else if (!view_mixed_.test(r)) {
      uint64_t a[2], b[2];
      std::memcpy(a, view_values_[r].data(), 16);
      std::memcpy(b, c, 16);
      if (a[0] != b[0] || a[1] != b[1]) view_mixed_.set(r);
    }
    if (shared_.test(r)) continue;
    if (!runs_.empty() && runs_.back().second == i) {
      ++runs_.back().second;
    } else {
      runs_.push_back({i, i + 1});
    }
  }
  // D143: a hash of those constants (the same object, not moved, has the same) and their bounds. D808: the bounds
  // only for a key drawn several times last frame (they choose among its draws): most of Battlefield 1943's keys are
  // drawn once, and the bounds of up to 256 registers a draw were most of the matching's time.
  // D818: none at all for a key drawn once last frame: its one draw is compared with it whole (below), and a hash of 0
  // matches no other draw by hash next frame (it is then compared whole or by bounds).
  uint64_t hash = 0;
  Bounds bounds{};
  bounds.valid = false;
  if (n != 1) {
    // (The runs copied whole: one copy a run, not a test and a copy a register.)
    scratch_.clear();
    for (const auto& [from, to] : runs_)
      scratch_.insert(scratch_.end(), constants + 16 * size_t(from), constants + 16 * size_t(to));
    SummarizeKept(hash, bounds, true);
  }

  // This frame's, for the next.
  Frame& current = frames_[current_];
  uint32_t offset = uint32_t(current.data.size());
  current.data.insert(current.data.end(), constants, constants + 16 * size_t(count));
  const uint32_t registers_at = uint32_t(current.registers.size());
  current.registers.insert(current.registers.end(), registers, registers + count);
  current.entries.push_back({key, offset, registers_at, count, hash, bounds});

  // The last frame's.
  if (n == 0) return nullptr;
  ++stats_.matched;
  const bool only = n == 1;
  stats_.candidates += n;
  stats_.longest_key = std::max(stats_.longest_key, n);
  auto same_as = [&](const uint8_t* old) {
    for (const auto& [from, to] : runs_) {
      if (std::memcmp(old + 16 * size_t(from), constants + 16 * size_t(from), 16 * size_t(to - from))) return false;
    }
    return true;
  };
  // The last frame's hashes and bounds were made with the same shared registers (made again at the frame's end when
  // they changed): the one that did not move is found by its hash, beside the key, without reading the others'
  // constants.
  const bool hashed = previous.shared == shared_;
  if (hashed || only) {  // (the only one: compared whole, D818)
    for (uint32_t k = 0; k < n; ++k) {
      if (!only && it[k].hash != hash) continue;
      const Entry& entry = previous.entries[it[k].entry];
      if (entry.count != count) continue;
      const uint8_t* old = previous.data.data() + entry.offset;
      if (same_as(old)) {  // One of them did not move: it is this one.
        ++stats_.by_hash;
        if (matched) *matched = old;
        return nullptr;
      }
    }
  }
  // D143: the closest of the others. A mesh drawn in many places (Guadalcanal's palms, a hundred draws of one key, 256
  // constants each) was found by comparing each of them whole, up to 9 ms a frame there. Now their bounds are
  // compared first, beside the key: the one closest in its bounds is compared whole first, and its distance rules out
  // every other no closer in its bounds alone (the closest is the same, ties aside). A float sum's rounding is left
  // room: a bound counts only past the closest by a thousandth.
  const uint8_t* closest = nullptr;
  float closest_distance = INFINITY;
  auto consider = [&](const IndexItem& item) {
    const Entry& entry = previous.entries[item.entry];
    if (entry.count != count) return false;
    const uint8_t* old = previous.data.data() + entry.offset;
    // Without the hashes: one of them did not move, it is this one.
    if (!hashed && same_as(old)) {
      if (matched) *matched = old;
      return true;
    }
    // The only one of its key: the same object, however far (D122).
    if (only) {
      closest = old;
      return false;
    }
    float distance = 0.0f;
    for (const auto& [from, to] : runs_) {
      for (uint32_t i = from; i < to; ++i) {
        float a[4], b[4];
        std::memcpy(a, old + 16 * i, 16);
        std::memcpy(b, constants + 16 * i, 16);
        for (uint32_t c = 0; c < 4; ++c) {
          float d = std::abs(a[c] - b[c]);
          distance += d < 1e30f ? d : 1e30f;  // NaN and infinities count as far
        }
        if ((i & 7) == 7 && !(distance < closest_distance)) return false;
      }
    }
    if (distance < closest_distance) {
      closest_distance = distance;
      closest = old;
    }
    return false;
  };
  if (hashed && !only && bounds.valid) {
    parts_.resize(n);
    uint32_t first = 0;
    float first_part = INFINITY;
    for (uint32_t k = 0; k < n; ++k) {
      const Bounds& o = it[k].bounds;
      float part = -1.0f;  // compared whole
      if (o.valid && o.kept == bounds.kept) {
        double sums = 0.0;
        float samples = 0.0f;
        for (uint32_t i = 0; i < kGroups * 4; ++i) sums += std::abs(o.sums[i] - bounds.sums[i]);
        for (uint32_t i = 0; i < kSamples * 4; ++i) samples += std::abs(o.samples[i] - bounds.samples[i]);
        part = std::max(float(sums), samples);
        if (part < first_part) first_part = part, first = k;
      }
      parts_[k] = part;
    }
    // Past the frame's budget (a fast turn with a few hundred plant batches: every draw's constants change with the
    // camera, so their bounds rule out few), only the kLimited closest in their bounds are compared whole.
    if (frame_match_ns_ > kBudgetNs && n > kLimited) {
      order_.clear();
      for (uint32_t k = 0; k < n; ++k)
        if (parts_[k] >= 0.0f) order_.push_back({parts_[k], k});
      const size_t take = std::min<size_t>(kLimited, order_.size());
      std::partial_sort(order_.begin(), order_.begin() + take, order_.end());
      for (size_t j = 0; j < take; ++j) consider(it[order_[j].second]);
      ++stats_.limited;
      stats_.summarized += n - take;
    } else {
      consider(it[first]);
      for (uint32_t k = 0; k < n; ++k) {
        if (k == first) continue;
        if (parts_[k] >= 0.0f && parts_[k] > closest_distance * 1.001f + 1e-3f) {
          ++stats_.summarized;
          continue;
        }
        consider(it[k]);
      }
    }
  } else {
    if (!only) ++(hashed ? stats_.unbounded : stats_.unhashed);
    for (uint32_t k = 0; k < n; ++k) {
      if (consider(it[k])) return nullptr;
      if (only) break;
    }
  }
  if (closest) ++stats_.moved;
  if (matched) *matched = closest;
  return closest;
}

void ObjectMotion::Summarize(const uint8_t* constants, const uint8_t* registers, uint32_t count, uint64_t& hash,
                             Bounds& bounds, bool with_bounds) {
  scratch_.resize(16 * size_t(count));
  size_t kept = 0;
  for (uint32_t i = 0; i < count; ++i) {
    if (!shared_.test(registers[i])) std::memcpy(scratch_.data() + 16 * kept++, constants + 16 * size_t(i), 16);
  }
  scratch_.resize(16 * kept);
  SummarizeKept(hash, bounds, with_bounds);
}

void ObjectMotion::SummarizeKept(uint64_t& hash, Bounds& bounds, bool with_bounds) {
  hash = XXH3_64bits(scratch_.data(), scratch_.size());
  bounds = {};
  if (!with_bounds) return;  // valid stays false: compared whole if ever needed
  const uint32_t m = uint32_t(scratch_.size() / 16);
  auto clamped = [](float v) { return v == v ? std::clamp(v, -1e6f, 1e6f) : 0.0f; };
  // Group g holds the constants j with g = j * kGroups / m: from ceil(g * m / kGroups) (D818: each group's range found
  // once, not with a 64 bit division a constant).
  for (uint32_t g = 0; g < kGroups; ++g) {
    const uint32_t from = uint32_t((uint64_t(g) * m + kGroups - 1) / kGroups);
    const uint32_t to = uint32_t((uint64_t(g + 1) * m + kGroups - 1) / kGroups);
    double* sums = bounds.sums + 4 * g;
    for (uint32_t j = from; j < to; ++j) {
      float v[4];
      std::memcpy(v, scratch_.data() + 16 * size_t(j), 16);
      for (uint32_t c = 0; c < 4; ++c) sums[c] += clamped(v[c]);
    }
  }
  bounds.valid = m > 0;
  bounds.kept = m;
  for (uint32_t j = 0; j < kSamples && m; ++j) {
    float v[4];
    std::memcpy(v, scratch_.data() + 16 * (uint64_t(j) * m / kSamples), 16);
    for (uint32_t c = 0; c < 4; ++c) bounds.samples[4 * j + c] = clamped(v[c]);
  }
}

bool ObjectMotion::ChangedOnlyIn(const uint8_t* constants, const uint8_t* previous, uint32_t from, uint32_t to) const {
  // The runs Match made for this draw, without [from, to).
  auto differ = [&](uint32_t a, uint32_t b) {
    return a < b && std::memcmp(constants + 16 * size_t(a), previous + 16 * size_t(a), 16 * size_t(b - a)) != 0;
  };
  for (const auto& [a, b] : runs_) {
    if (differ(a, std::min(b, from)) || differ(std::max(a, to), b)) return false;
  }
  return true;
}

namespace {

// D806: a register that changed by float noise only (each component within 1e-5 of its size, or both values huge:
// no geometry is a million units out) moved nothing. Battlefield 1943 recomputes per object values every frame with
// their last bits differing (a light direction with a slowly growing time of day, a camera term, a counter of about
// 1e16), and an exact compare sent about 257 of its 836 draws through a second, motion draw every frame.
bool RegisterMoved(const uint8_t* now, const uint8_t* before) {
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

int ObjectMotion::FirstChangedOutside(const uint8_t* constants, const uint8_t* previous, uint32_t from,
                                      uint32_t to) const {
  for (const auto& [a, b] : runs_) {
    for (uint32_t r = a; r < b; ++r) {
      if (r >= from && r < to) continue;
      if (RegisterMoved(constants + 16 * size_t(r), previous + 16 * size_t(r))) return int(r);
    }
  }
  return -1;
}

bool ObjectMotion::Uses(uint32_t r) const {
  for (const auto& [a, b] : runs_) {
    if (r >= a && r < b) return true;
  }
  return false;
}

bool ObjectMotion::RotationAt(const uint8_t* constants, uint32_t s) const {
  if (!Uses(s) || !Uses(s + 1) || !Uses(s + 2)) return false;
  float m[3][4];
  std::memcpy(m, constants + 16 * size_t(s), sizeof(m));
  for (const auto& row : m)
    for (int c = 0; c < 3; ++c)
      if (!std::isfinite(row[c])) return false;
  // Orthogonal rows or orthogonal columns of its 3 x 3 (a rotation, scaled per axis in either layout), none near zero.
  auto orthogonal = [](const float (&u)[3], const float (&v)[3], const float (&w)[3]) {
    auto dot = [](const float (&x)[3], const float (&y)[3]) { return x[0] * y[0] + x[1] * y[1] + x[2] * y[2]; };
    const float lu = std::sqrt(dot(u, u)), lv = std::sqrt(dot(v, v)), lw = std::sqrt(dot(w, w));
    if (lu < 1e-4f || lv < 1e-4f || lw < 1e-4f) return false;
    return std::fabs(dot(u, v)) < 0.02f * lu * lv && std::fabs(dot(u, w)) < 0.02f * lu * lw &&
           std::fabs(dot(v, w)) < 0.02f * lv * lw;
  };
  const float r0[3] = {m[0][0], m[0][1], m[0][2]}, r1[3] = {m[1][0], m[1][1], m[1][2]}, r2[3] = {m[2][0], m[2][1], m[2][2]};
  const float c0[3] = {m[0][0], m[1][0], m[2][0]}, c1[3] = {m[0][1], m[1][1], m[2][1]}, c2[3] = {m[0][2], m[1][2], m[2][2]};
  return orthogonal(r0, r1, r2) || orthogonal(c0, c1, c2);
}

bool ObjectMotion::ChangedLikeACameraValue(const uint8_t* constants, const uint8_t* previous) const {
  uint32_t changed[2], n = 0;
  for (const auto& [a, b] : runs_) {
    for (uint32_t r = a; r < b; ++r) {
      if (!RegisterMoved(constants + 16 * size_t(r), previous + 16 * size_t(r))) continue;
      if (n == 2) return false;  // three or more: an object's own motion (a matrix, a skeleton)
      changed[n++] = r;
    }
  }
  // An object's world matrix that only moved (no turn) changes one or two registers too: its translation. Either the
  // w of rows of a rotation block (three rows with the translation in their w: only w changed), or a fourth row after
  // one (x, y, z changed, w 1). A per object value beside a matrix (a time, a wind phase) is neither.
  auto components = [&](uint32_t r) {  // which components changed, as RegisterMoved judges them
    float a[4], b[4];
    std::memcpy(a, constants + 16 * size_t(r), 16);
    std::memcpy(b, previous + 16 * size_t(r), 16);
    uint32_t mask = 0;
    for (int c = 0; c < 4; ++c) {
      const float size = std::max(std::fabs(a[c]), std::fabs(b[c]));
      if (!(std::fabs(a[c] - b[c]) <= 1e-5f * size + 1e-7f)) mask |= 1u << c;
    }
    return mask;
  };
  for (uint32_t i = 0; i < n; ++i) {
    const uint32_t r = changed[i];
    const uint32_t mask = components(r);
    if (mask == 8u) {  // only w: a row of a 3 x 4 matrix's translation?
      for (uint32_t s = r >= 2 ? r - 2 : 0; s <= r; ++s)
        if (RotationAt(constants, s)) return false;
    } else if (!(mask & 8u) && r >= 3) {  // x, y or z with w unchanged: a fourth row (w 1) after a rotation?
      float w;
      std::memcpy(&w, constants + 16 * size_t(r) + 12, 4);
      if (std::fabs(w - 1.0f) < 1e-4f && RotationAt(constants, r - 3)) return false;
    }
  }
  return true;  // (none changed: the camera's motion, as D813 had it)
}

void ObjectMotion::EndFrame() {
  frame_match_ns_ = 0;
  if (MotionDump& dump = Dump(); dump.file) {
    dump.slow = dump.frame_ns > 5000000 ? dump.slow + 1 : 0;
    if (dump.automatic && dump.first == UINT64_MAX && dump.slow >= 30) {
      dump.first = dump.frame + 1, dump.last = dump.first + dump.frames;
      REXLOG_INFO("[native_x_renderer] object motion: recording Match's inputs from frame {} (this one's matching took "
                  "{:.1f} ms)", dump.first, dump.frame_ns / 1e6);
    }
    dump.frame_ns = 0;
    if (dump.on()) {
      const uint8_t tag = 2;
      std::fwrite(&tag, 1, 1, dump.file);
    }
    if (++dump.frame == dump.last) std::fclose(dump.file), dump.file = nullptr;
  }
  frames_[current_].shared = shared_;  // the registers its hashes and bounds left out (D143)
  if (view_draws_) {
    std::bitset<256> shared;
    for (uint32_t r = 0; r < 256; ++r) {
      shared[r] = !view_mixed_[r] && view_users_[r] >= 2 && view_users_[r] * 2 >= view_draws_;
    }
    if (shared != shared_) {
      // Rarely: the camera's registers are the same from view to view.
      static uint32_t logged = 0;
      if (logged < 8) {
        ++logged;
        std::string list;
        for (uint32_t r = 0; r < 256; ++r) {
          if (shared[r]) list += " c" + std::to_string(r);
        }
        REXLOG_INFO("[native_x_renderer] object motion: the registers the main view shares:{}", list);
      }
      shared_ = shared;
    }
  }
  view_users_.fill(0);
  view_mixed_.reset();
  view_draws_ = 0;
  Frame& done = frames_[current_];
  // The shared registers changed: this frame's hashes and bounds made again without the new ones, so the next frame
  // finds its draws by them too (a frame compared whole took up to 15 ms on Guadalcanal).
  if (done.shared != shared_) {
    for (Entry& entry : done.entries) {
      Summarize(done.data.data() + entry.offset, done.registers.data() + entry.registers_at, entry.count, entry.hash,
                entry.bounds, true);
    }
    done.shared = shared_;
  }
  done.index.resize(done.entries.size());
  for (uint32_t e = 0; e < uint32_t(done.entries.size()); ++e) {
    const Entry& entry = done.entries[e];
    IndexItem& item = done.index[e];
    item.key = entry.key, item.entry = e, item.hash = entry.hash, item.bounds = entry.bounds;
  }
  std::sort(done.index.begin(), done.index.end());
  current_ ^= 1;
  frames_[current_].Clear();
}

}  // namespace native_x_renderer
