// See matched_list.h.
#ifndef XXH_INLINE_ALL
#define XXH_INLINE_ALL
#endif
#include <xxhash.h>

#include "matched_list.h"

#include <algorithm>
#include <bit>
#include <cstring>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include "whole_file.h"

namespace bf_shaders {

namespace {

// The part of a record in front of the facts. One word for each texture and the hash follow.
struct Head {
  StoredPipeline pipeline;
  uint32_t flags;
  uint32_t color_exp_bias[4];
  uint32_t textures;
};
static_assert(sizeof(Head) == sizeof(StoredPipeline) + 24, "a record has no padding");

// "BFMP", the version of the records and of the facts' meaning (matched.h), and the size of a record's head.
constexpr uint32_t kHeader[4] = {0x504D4642, 2, sizeof(Head), 0};

// Of `flags`: MatchedPipeline::general, menu, maps, first, large and of_larger. All but the first are not in the hash. The
// tutorial, the fifth map, has its bit in front of the others'.
constexpr uint32_t kGeneral = 1u << 31, kMenu = 1u << 30, kMapsAt = 26, kFifthMap = 1u << 25, kFirstAt = 4,
                   kLarge = 1u << 9, kOfLarger = 1u << 10;
constexpr uint32_t kMaps = 15u << kMapsAt, kFirst = 31u << kFirstAt,
                   kPlaces = kMenu | kMaps | kFifthMap | kFirst | kLarge | kOfLarger;
constexpr uint8_t kTutorial = 16;
static_assert(!(PixelState::kFlags & (kGeneral | kPlaces)));

uint32_t marks_of(const MatchedPipeline& record) {
  return (record.menu ? kMenu : 0) | (uint32_t(record.maps) << kMapsAt & kMaps) |
         (record.maps & kTutorial ? kFifthMap : 0) | (uint32_t(record.first) << kFirstAt & kFirst) |
         (record.large ? kLarge : 0) | (record.of_larger ? kOfLarger : 0);
}

std::vector<uint8_t> bytes_of(const MatchedPipeline& record) {
  Head head{};
  head.pipeline = record.pipeline;
  head.pipeline.state.shaders[0] = head.pipeline.state.shaders[1] = 0;
  if (record.general) {
    head.flags = kGeneral;
  } else {
    head.flags = record.state.flags & PixelState::kFlags;
    std::memcpy(head.color_exp_bias, record.state.color_exp_bias, sizeof(head.color_exp_bias));
    head.textures = record.textures;
  }
  const size_t facts = size_t(std::popcount(head.textures)) * sizeof(TextureFact);
  std::vector<uint8_t> out(sizeof(head) + facts + sizeof(uint64_t));
  std::memcpy(out.data(), &head, sizeof(head));
  if (facts) std::memcpy(out.data() + sizeof(head), record.facts.data(), facts);
  const uint64_t hash = XXH3_64bits(out.data(), sizeof(head) + facts);
  std::memcpy(out.data() + sizeof(head) + facts, &hash, sizeof(hash));
  head.flags |= marks_of(record);
  std::memcpy(out.data(), &head, sizeof(head));
  return out;
}

// The records of a file, each once: `known` has their hashes and places in `out`. The bytes up to the first one that is
// damaged or cut short: 0 for a file of another version.
size_t read_records(std::vector<uint8_t>& data, std::unordered_map<uint64_t, size_t>& known,
                    std::vector<MatchedPipeline>& out) {
  if (data.size() < sizeof(kHeader) || std::memcmp(data.data(), kHeader, sizeof(kHeader))) return 0;
  size_t good = sizeof(kHeader);
  while (data.size() - good >= sizeof(Head) + sizeof(uint64_t) && out.size() < MatchedList::kMost) {
    Head head;
    std::memcpy(&head, data.data() + good, sizeof(head));
    const size_t facts = size_t(std::popcount(head.textures)) * sizeof(TextureFact);
    const size_t bytes = sizeof(head) + facts;
    uint64_t hash;
    if (data.size() - good < bytes + sizeof(hash)) break;
    std::memcpy(&hash, data.data() + good + bytes, sizeof(hash));
    const uint32_t places = head.flags & kPlaces;
    head.flags &= ~kPlaces;
    std::memcpy(data.data() + good, &head, sizeof(head));
    if (hash != XXH3_64bits(data.data() + good, bytes)) break;
    MatchedPipeline record;
    record.pipeline = head.pipeline;
    record.general = (head.flags & kGeneral) != 0;
    record.menu = (places & kMenu) != 0;
    record.maps = uint8_t((places & kMaps) >> kMapsAt | (places & kFifthMap ? kTutorial : 0));
    record.first = uint8_t((places & kFirst) >> kFirstAt);
    record.large = (places & kLarge) != 0;
    record.of_larger = (places & kOfLarger) != 0;
    record.state.flags = head.flags & PixelState::kFlags;
    std::memcpy(record.state.color_exp_bias, head.color_exp_bias, sizeof(head.color_exp_bias));
    record.textures = head.textures;
    record.facts.resize(facts / sizeof(TextureFact));
    if (facts) std::memcpy(record.facts.data(), data.data() + good + sizeof(head), facts);
    good += bytes + sizeof(hash);
    // One that was in the other list, or twice in this one, is of all the places that they say.
    const auto [at, fresh] = known.try_emplace(hash, out.size());
    if (fresh) {
      out.push_back(std::move(record));
    } else {
      MatchedPipeline& same = out[at->second];
      same.menu |= record.menu, same.maps |= record.maps, same.first |= record.first, same.large |= record.large;
      same.of_larger |= record.of_larger;
    }
  }
  return good;
}

// Which of the record's facts are of a texture that was drawn larger, and the record without that.
uint32_t take_larger(MatchedPipeline& record) {
  uint32_t larger = 0;
  for (size_t i = 0; i < record.facts.size(); ++i) {
    larger |= uint32_t((record.facts[i] & kDrawnLarger) != 0) << i;
    record.facts[i] &= ~kDrawnLarger;
  }
  return larger;
}

}  // namespace

uint64_t HashOf(const MatchedPipeline& record) {
  const std::vector<uint8_t> bytes = bytes_of(record);
  uint64_t hash;
  std::memcpy(&hash, bytes.data() + bytes.size() - sizeof(hash), sizeof(hash));
  return hash;
}

uint8_t MapBit(std::string_view name) {
  constexpr std::pair<std::string_view, uint8_t> kNames[] = {
      {"tutorial", kTutorial}, {"wake", 1}, {"guadal", 2}, {"iwo", 4}, {"coral", 8}};
  for (const auto& [part, bit] : kNames) {
    const auto same = [](char a, char b) { return (a >= 'A' && a <= 'Z' ? char(a - 'A' + 'a') : a) == b; };
    if (std::search(name.begin(), name.end(), part.begin(), part.end(), same) != name.end()) return bit;
  }
  return 0;
}

void KeepForScale(std::vector<MatchedPipeline>& records, bool larger) {
  struct Same {
    std::vector<uint32_t> were;
    bool menu = false, large = false;
    uint8_t maps = 0, first = 0;
  };
  std::vector<std::pair<uint64_t, uint32_t>> each;  // the hash of the record without it, and which were
  std::unordered_map<uint64_t, Same> found;
  each.reserve(records.size());
  for (const MatchedPipeline& record : records) {
    MatchedPipeline plain = record;
    const uint32_t were = take_larger(plain);
    const uint64_t hash = HashOf(plain);
    each.emplace_back(hash, were);
    Same& same = found[hash];
    same.were.push_back(were);
    same.menu |= record.menu, same.maps |= record.maps, same.first |= record.first, same.large |= record.large;
  }
  size_t kept = 0;
  for (size_t i = 0; i < records.size(); ++i) {
    const uint32_t were = each[i].second;
    Same& same = found[each[i].first];
    std::vector<uint32_t>& all = same.were;
    records[i].menu = same.menu, records[i].maps = same.maps, records[i].first = same.first;
    records[i].large = same.large;
    if (larger) {
      if (!records[i].of_larger &&
          std::ranges::any_of(all, [&](uint32_t other) { return other != were && !(were & ~other); })) continue;
    } else {
      if (all.empty()) continue;  // it is there already
      all.clear();
      take_larger(records[i]);
    }
    if (kept != i) records[kept] = std::move(records[i]);
    ++kept;
  }
  records.resize(kept);
}

size_t AddKnown(const std::vector<MatchedPipeline>& known, const RunFacts& run, StorageContents& contents) {
  // A pipeline as this run draws with it, by the bytes that a file has of it.
  struct Key {
    uint64_t vertex, pixel;          // the two shaders
    uint64_t formats[2];             // with these and the number of samples: what it is drawn into
    uint64_t all;                    // the whole of it
  };
  const auto key_of = [](const DrawPipeline& p, Key& key) {
    StoredPipeline record;
    if (!ToStored(p, record)) return false;
    key.vertex = record.vertex_hash, key.pixel = record.pixel_hash;
    std::memcpy(&key.formats[0], record.state.color_formats, sizeof(key.formats[0]));
    key.formats[1] = uint64_t(record.state.depth_format) << 8 | record.state.samples;
    key.all = XXH3_64bits(&record, sizeof(record));
    return true;
  };
  const auto hash_of = [](auto... part) {
    const uint64_t parts[] = {uint64_t(part)...};
    return XXH3_64bits(parts, sizeof(parts));
  };
  std::unordered_set<uint64_t> whole, pairs, drawn, into;  // `drawn`: a pair with formats, `into`: these alone
  DrawPipeline p;
  Key key;
  for (const StoredPipeline& record : contents.pipelines) {
    if (FromStored(record, p) != Stored::kDraw) continue;
    ForRun(p, run);
    if (!key_of(p, key)) continue;
    whole.insert(key.all);
    pairs.insert(hash_of(key.vertex, key.pixel));
    drawn.insert(hash_of(key.vertex, key.pixel, key.formats[0], key.formats[1]));
    into.insert(hash_of(key.formats[0], key.formats[1]));
  }
  std::unordered_set<uint64_t> shaders[2];
  for (const StoredShader& shader : contents.shaders) shaders[shader.type & 1].insert(shader.hash);

  size_t added = 0;
  const auto add = [&](const DrawPipeline& one) {
    if (!key_of(one, key) || !whole.insert(key.all).second) return;
    contents.pipelines.emplace_back();
    ToStored(one, contents.pipelines.back());
    contents.translations.push_back({0, one.vertex.hash, one.vertex.modification});
    if (one.pixel.hash) contents.translations.push_back({1, one.pixel.hash, one.pixel.modification});
    ++added;
  };
  for (const MatchedPipeline& one : known) {
    if (FromStored(one.pipeline, p) != Stored::kDraw) continue;
    if (!shaders[0].contains(p.vertex.hash) || (p.pixel.hash && !shaders[1].contains(p.pixel.hash))) continue;
    ForRun(p, run);
    const uint32_t its_own = p.samples;
    for (const uint32_t samples : {1u, 2u, 4u}) {
      p.samples = samples;
      if (!key_of(p, key)) continue;
      const bool known_shaders = pairs.contains(hash_of(key.vertex, key.pixel));
      if (samples == its_own || its_own > 1 ||
          (known_shaders ? drawn.contains(hash_of(key.vertex, key.pixel, key.formats[0], key.formats[1]))
                         : into.contains(hash_of(key.formats[0], key.formats[1])))) {
        add(p);
      }
    }
  }
  return added;
}

std::vector<MatchedPipeline> MatchedList::open(const std::filesystem::path& path,
                                               const std::filesystem::path& with_program) {
  std::lock_guard<std::mutex> one(file_);
  std::lock_guard<std::mutex> hold(lock_);
  path_ = path;
  known_.clear();
  waiting_.clear();
  stats_ = {};
  std::vector<MatchedPipeline> out;
  std::vector<uint8_t> data;
  std::unordered_map<uint64_t, size_t> known;
  const std::span<const uint8_t> header(reinterpret_cast<const uint8_t*>(kHeader), sizeof(kHeader));
  const size_t good = ReadFile(path, data) ? read_records(data, known, out) : 0;
  stats_.read = uint32_t(out.size());
  open_ = true;
  if (good != data.size() || !good) {
    stats_.renewed = !data.empty();
    open_ = ReplaceFile(path, {good ? std::span<const uint8_t>(data).first(good) : header});
    stats_.failed = !open_;
  }
  data.clear();
  if (!with_program.empty() && ReadFile(with_program, data)) read_records(data, known, out);
  stats_.given = uint32_t(out.size()) - stats_.read;
  for (const auto& [hash, at] : known) known_.emplace(hash, marks_of(out[at]));
  return out;
}

bool MatchedList::add(const MatchedPipeline& record) {
  const std::vector<uint8_t> bytes = bytes_of(record);
  const uint64_t hash = HashOf(record);
  std::lock_guard<std::mutex> hold(lock_);
  if (!open_ || known_.size() >= kMost) return false;
  const uint32_t marks = marks_of(record);
  const auto [at, fresh] = known_.try_emplace(hash, marks);
  // Where it was drawn with is add_map's.
  if (!fresh && !(marks & ~at->second & (kLarge | kOfLarger))) return false;
  at->second |= marks;
  waiting_.insert(waiting_.end(), bytes.begin(), bytes.end());
  ++stats_.added;
  return true;
}

bool MatchedList::add_map(MatchedPipeline record, uint8_t map) {
  record.menu = false, record.maps = map, record.first = 0;
  const std::vector<uint8_t> bytes = bytes_of(record);
  const uint64_t hash = HashOf(record);
  const uint32_t mark = marks_of(record) & (kMaps | kFifthMap);
  std::lock_guard<std::mutex> hold(lock_);
  const auto at = known_.find(hash);
  if (!open_ || at == known_.end() || !(at->second & (kMaps | kFifthMap)) || !(mark & ~at->second)) return false;
  at->second |= marks_of(record);
  waiting_.insert(waiting_.end(), bytes.begin(), bytes.end());
  ++stats_.added;
  return true;
}

bool MatchedList::waiting() const {
  std::lock_guard<std::mutex> hold(lock_);
  return open_ && !waiting_.empty();
}

bool MatchedList::write() {
  std::lock_guard<std::mutex> one(file_);
  std::vector<uint8_t> piece;
  std::filesystem::path path;
  {
    std::lock_guard<std::mutex> hold(lock_);
    if (!open_ || waiting_.empty()) return !stats_.failed;
    piece.swap(waiting_);
    path = path_;
  }
  if (AppendFile(path, piece)) return true;
  std::lock_guard<std::mutex> hold(lock_);
  open_ = false;
  stats_.failed = true;
  return false;
}

void MatchedList::close() {
  std::lock_guard<std::mutex> one(file_);
  std::lock_guard<std::mutex> hold(lock_);
  open_ = false;
  waiting_.clear();
}

MatchedList::Stats MatchedList::stats() const {
  std::lock_guard<std::mutex> hold(lock_);
  return stats_;
}

}  // namespace bf_shaders
