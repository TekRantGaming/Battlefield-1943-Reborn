// Guest memory with no page watching (task T-0042). See ranges.h.
#include "ranges.h"

#include <cstring>

namespace bf::resources {

namespace {

template <typename Piece>
using PieceMap = std::map<uint32_t, Piece>;

// Sets [begin, end) to `sequence` in a map of disjoint pieces, cutting the pieces it overlaps.
template <typename Piece>
void assign(PieceMap<Piece>& pieces, uint32_t begin, uint32_t end, uint64_t sequence) {
  if (begin >= end) return;
  auto it = pieces.lower_bound(begin);
  if (it != pieces.begin()) {
    auto prev = std::prev(it);
    if (prev->second.end > begin) it = prev;
  }
  while (it != pieces.end() && it->first < end) {
    const uint32_t piece_begin = it->first;
    const Piece piece = it->second;
    if (piece_begin < begin) {
      it->second.end = begin;
      ++it;
    } else {
      it = pieces.erase(it);
    }
    if (piece.end > end) {
      pieces[end] = Piece{piece.end, piece.sequence};
      break;
    }
  }
  pieces[begin] = Piece{end, sequence};
}

// Calls `f(begin, end, sequence)` for each piece's overlap with [begin, end), in order.
template <typename Piece, typename F>
void for_each_overlap(const PieceMap<Piece>& pieces, uint32_t begin, uint32_t end, F&& f) {
  if (begin >= end) return;
  auto it = pieces.lower_bound(begin);
  if (it != pieces.begin()) {
    auto prev = std::prev(it);
    if (prev->second.end > begin) it = prev;
  }
  for (; it != pieces.end() && it->first < end; ++it) {
    const uint32_t b = it->first > begin ? it->first : begin;
    const uint32_t e = it->second.end < end ? it->second.end : end;
    if (b < e) f(b, e, it->second.sequence);
  }
}

void push_merged(std::vector<Range>& out, uint32_t begin, uint32_t end) {
  if (begin >= end) return;
  if (!out.empty() && out.back().end == begin) {
    out.back().end = end;
  } else {
    out.push_back({begin, end});
  }
}

}  // namespace

const char* source_name(Source source) {
  switch (source) {
    case Source::kTextureUnlock:
      return "texture_unlock";
    case Source::kSurfaceUnlock:
      return "surface_unlock";
    case Source::kFlushCpuRange:
      return "flush_cpu_range";
    case Source::kEngineBufferFlush:
      return "engine_buffer_flush";
    case Source::kBinkPlane:
      return "bink_plane";
    case Source::kResolve:
      return "resolve";
    case Source::kEngineWrite:
      return "engine_write";
    case Source::kNewMemory:
      return "new_memory";
    default:
      return "other";
  }
}

uint64_t DirtyRanges::announce(uint32_t address, uint32_t size, Source source) {
  if (!size) return sequence_;
  const uint64_t end64 = uint64_t(address) + size;
  const uint32_t end = end64 > 0xFFFFFFFFull ? 0xFFFFFFFFu : uint32_t(end64);
  ++sequence_;
  ++counts_[uint32_t(source)];
  assign(pieces_, address, end, sequence_);
  static_assert(kPagesPerBlock == 64);
  bool watched = end > kPagedBytes;  // no page there has a bit
  if (address < kPagedBytes) {
    const uint32_t first = address >> kPageShift, last = ((end < kPagedBytes ? end : kPagedBytes) - 1) >> kPageShift;
    for (uint32_t page = first; page <= last; ++page) pages_[page] = sequence_;
    const uint32_t first_block = first / kPagesPerBlock, last_block = last / kPagesPerBlock;
    for (uint32_t b = first_block; b <= last_block; ++b) {
      blocks_[b] = sequence_;
      uint64_t bits = watched_[b];
      if (b == first_block) bits &= ~uint64_t(0) << (first & 63);
      if (b == last_block) bits &= ~uint64_t(0) >> (63 - (last & 63));
      watched |= bits != 0;
    }
  }
  if (watched) ++watched_changes_;
  return sequence_;
}

void DirtyRanges::watch(uint32_t begin, uint32_t end) const {
  if (end > kPagedBytes) end = kPagedBytes;  // an announcement past the pages always counts
  if (begin >= end) return;
  const uint32_t first = begin >> kPageShift, last = (end - 1) >> kPageShift;
  for (uint32_t b = first / kPagesPerBlock; b <= last / kPagesPerBlock; ++b) {
    uint64_t bits = ~uint64_t(0);
    if (b == first / kPagesPerBlock) bits &= ~uint64_t(0) << (first & 63);
    if (b == last / kPagesPerBlock) bits &= ~uint64_t(0) >> (63 - (last & 63));
    watched_[b] |= bits;
  }
}

uint64_t DirtyRanges::last_change(uint32_t begin, uint32_t end) const {
  uint64_t last = 0;
  for_each_overlap(pieces_, begin, end, [&](uint32_t, uint32_t, uint64_t sequence) {
    if (sequence > last) last = sequence;
  });
  return last;
}

std::vector<Range> DirtyRanges::changed_parts(uint32_t begin, uint32_t end, uint64_t made_at) const {
  std::vector<Range> out;
  for_each_overlap(pieces_, begin, end, [&](uint32_t b, uint32_t e, uint64_t sequence) {
    if (sequence > made_at) push_merged(out, b, e);
  });
  return out;
}

std::vector<Range> BufferUploads::take(uint32_t begin, uint32_t end) {
  std::vector<Range> out;
  take(begin, end, out);
  return out;
}

namespace {

uint32_t recent_place(uint32_t begin, uint32_t end) {
  return ((begin >> 2) * 0x9E3779B1u ^ (end >> 2) * 0x85EBCA77u) >> 19;
}

}  // namespace

void BufferUploads::use(uint32_t begin, uint32_t end) {
  if (begin >= end) return;
  Recent& recent = recent_[recent_place(begin, end)];
  if (recent.begin == begin && recent.end == end) {
    if (recent.used == submits_) return;  // it is in the lists already
    recent.used = submits_;
  }
  use_begin_.push_back(begin);
  use_end_.push_back(end);
}

bool BufferUploads::use_own(uint32_t begin, uint32_t end) {
  if (begin >= end) return false;
  bool used = false;
  Range* after = nullptr;  // the run that this range goes on
  for (Range& run : own_runs_) {
    used |= run.begin < end && begin < run.end;
    if (run.end == begin) after = &run;
  }
  if (after) {
    after->end = end;
  } else {
    own_runs_.push_back({begin, end});
  }
  return used;
}

bool BufferUploads::in_use(uint32_t begin, uint32_t end) const {
  uint32_t hit = 0;
  const size_t count = use_begin_.size();
  for (size_t i = 0; i < count; ++i) hit |= uint32_t(use_begin_[i] < end) & uint32_t(use_end_[i] > begin);
  for (const Range& run : own_runs_) hit |= uint32_t(run.begin < end) & uint32_t(run.end > begin);
  return hit != 0;
}

void BufferUploads::submitted() {
  use_begin_.clear();
  use_end_.clear();
  own_runs_.clear();
  ++submits_;
}

void BufferUploads::take(uint32_t begin, uint32_t end, std::vector<Range>& out, std::vector<Range>* late) {
  if (begin >= end) return;
  static_assert(kRecent == 1u << (32 - 19));
  Recent& recent = recent_[recent_place(begin, end)];
  const bool same = recent.begin == begin && recent.end == end;
  // Nothing at all was announced since, as between most draws.
  if (same && recent.sequence == dirty_.now() && (!late || recent.used == submits_)) return;
  if (same && !dirty_.maybe_changed(begin, end, recent.sequence)) {
    recent.sequence = dirty_.now();  // asked about what came until now
    if (late) use(begin, end);
    return;
  }
  const size_t before = out.size();
  // The parts of this range are merged with one another, not with what `out` held.
  std::vector<Range> own;
  std::vector<Range>& parts = before || late ? own : out;
  uint32_t at = begin;
  for_each_overlap(uploaded_, begin, end, [&](uint32_t b, uint32_t e, uint64_t sequence) {
    push_merged(parts, at, b);  // never uploaded
    if (dirty_.changed_since(b, e, sequence)) {
      for (const Range& r : dirty_.changed_parts(b, e, sequence)) push_merged(parts, r.begin, r.end);
    }
    at = e;
  });
  push_merged(parts, at, end);
  // Everything of [begin, end) is current once the parts above are uploaded.
  if (!parts.empty()) assign(uploaded_, begin, end, dirty_.now());
  recent = {begin, end, dirty_.now(), same ? recent.used : 0};
  for (const Range& r : parts) uploaded_bytes_ += r.end - r.begin;
  if (late) {
    for (const Range& r : own) (in_use(r.begin, r.end) ? *late : out).push_back(r);
    use(begin, end);
  } else if (before) {
    out.insert(out.end(), own.begin(), own.end());
  }
}

void Readbacks::add(uint32_t address, uint32_t size, std::string name) {
  entries_.push_back({{address, address + size}, std::move(name)});
}

uint32_t Readbacks::resolved(uint32_t address, uint32_t size, const Copy& copy) const {
  const uint32_t end = address + size;
  uint32_t n = 0;
  for (const Entry& entry : entries_) {
    const uint32_t b = entry.range.begin > address ? entry.range.begin : address;
    const uint32_t e = entry.range.end < end ? entry.range.end : end;
    if (b >= e) continue;
    copy({b, e});
    ++n;
  }
  return n;
}

uint64_t hash_bytes(const uint8_t* data, size_t size) {
  const uint64_t k = 0x9E3779B97F4A7C15ull;
  uint64_t h = 0xCBF29CE484222325ull ^ (size * k);
  size_t i = 0;
  for (; i + 8 <= size; i += 8) {
    uint64_t w;
    std::memcpy(&w, data + i, 8);
    h = (h ^ w) * k;
    h ^= h >> 29;
  }
  for (; i < size; ++i) h = (h ^ data[i]) * 0x100000001B3ull;
  return h ^ (h >> 32);
}

bool UnannouncedChanges::read(uint32_t address, uint32_t size, const uint8_t* data, Use use, uint64_t draw) {
  return read_sampled(address, size, data, use, draw, clock_++, 0);
}

bool UnannouncedChanges::read_sampled(uint32_t address, uint32_t size, const uint8_t* data, Use use, uint64_t draw,
                                      uint64_t clock, uint64_t interval) {
  ++reads_;
  const uint64_t key = (uint64_t(address) << 32) | size;
  auto it = seen_.find(key);
  if (it != seen_.end() && interval && clock - it->second.clock < interval &&
      !dirty_.changed_since(address, address + size, it->second.sequence)) {
    ++skipped_;
    return false;
  }
  const uint64_t hash = hash_bytes(data, size);
  hashed_bytes_ += size;
  if (it == seen_.end()) {
    seen_[key] = {hash, dirty_.now(), clock};
    return false;
  }
  bool unannounced = false;
  if (it->second.hash != hash) {
    ++changes_;
    if (!dirty_.changed_since(address, address + size, it->second.sequence)) {
      reports_.push_back({{address, address + size}, use, draw, it->second.hash, hash});
      unannounced = true;
    }
  }
  it->second = {hash, dirty_.now(), clock};
  return unannounced;
}

}  // namespace bf::resources
