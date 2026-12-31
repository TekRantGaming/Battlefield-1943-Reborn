// Guest memory with no page watching (task T-0042, points 2 to 5). Nothing from the game is in this file.
//
// Data reaches the host only when a call says it changed (docs/renderer-native.md section 5). Each such call
// announces its range here. A host copy of guest data (a texture, a run of vertex or index data) remembers the
// announcement number it was made at; it is out of date when a later announcement overlaps it. Nothing watches
// pages and nothing keeps a GPU copy of guest memory.
#pragma once
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace bf::resources {

// Who announced a range. The names are the calls of the task.
enum class Source : uint8_t {
  kTextureUnlock,      // TextureUnlock 821722D0
  kSurfaceUnlock,      // the surface unlock 82172708
  kFlushCpuRange,      // FlushCpuRange 82178310
  kEngineBufferFlush,  // the engine's flush methods 825835B8 and 825849C8 (slot 7 of their tables)
  kBinkPlane,          // a Bink plane the decoder wrote
  kResolve,            // a resolve wrote the range (host data is newer than guest memory there)
  kEngineWrite,        // an engine function that writes data a draw reads with no flush, found by the writer watch
  kOther,
  kNewMemory,          // the game's allocators gave the range out: what lay there was another owner's
  kCount,
};
const char* source_name(Source source);

struct Range {
  uint32_t begin, end;  // [begin, end), guest physical
};

// The announcements. Each range keeps the number of the last announcement that covered it.
class DirtyRanges {
 public:
  // Returns the announcement's number. A size of 0 announces nothing and returns the current number.
  uint64_t announce(uint32_t address, uint32_t size, Source source);
  // The number the next announcement gets minus one: a host copy made now is up to date at this number.
  uint64_t now() const { return sequence_; }
  // The highest announcement number that touched [begin, end), 0 when none did.
  uint64_t last_change(uint32_t begin, uint32_t end) const;
  // Whether a host copy of [begin, end) made at `made_at` is out of date.
  bool changed_since(uint32_t begin, uint32_t end, uint64_t made_at) const {
    return maybe_changed(begin, end, made_at) && last_change(begin, end) > made_at;
  }
  // The quick form of that question, by whole pages: false is certain, true is a maybe. A draw asks it for each of its
  // textures and buffers, and nearly every answer is false: the blocks alone say so.
  bool maybe_changed(uint32_t begin, uint32_t end, uint64_t made_at) const {
    if (made_at >= sequence_ || begin >= end) return false;
    if (end > kPagedBytes) return true;
    const uint32_t first = begin >> kPageShift, last = (end - 1) >> kPageShift;
    for (uint32_t block = first / kPagesPerBlock; block <= last / kPagesPerBlock; ++block) {
      if (blocks_[block] <= made_at) continue;
      const uint32_t block_first = block * kPagesPerBlock, block_last = block_first + kPagesPerBlock - 1;
      if (first <= block_first && block_last <= last) return true;
      for (uint32_t page = first > block_first ? first : block_first; page <= last && page <= block_last; ++page) {
        if (pages_[page] > made_at) return true;
      }
    }
    return false;
  }
  // The parts of [begin, end) that an announcement after `made_at` touched, in order and merged.
  std::vector<Range> changed_parts(uint32_t begin, uint32_t end, uint64_t made_at) const;
  // The pages of [begin, end) hold what somebody made a host copy of and would have to ask about at every draw (a
  // loaded texture). While watched_changes() stays the same, no announcement touched any page ever named here, so
  // nothing need be asked. A page stays named.
  void watch(uint32_t begin, uint32_t end) const;
  uint64_t watched_changes() const { return watched_changes_; }
  uint64_t count(Source source) const { return counts_[uint32_t(source)]; }
  size_t pieces() const { return pieces_.size(); }

 private:
  struct Piece {
    uint32_t end;
    uint64_t sequence;
  };
  // Guest physical memory in pages of 4 KiB and blocks of 64 pages: the newest announcement that touched each.
  static constexpr uint32_t kPageShift = 12, kPagedBytes = 512u << 20, kPagesPerBlock = 64;
  std::vector<uint64_t> pages_ = std::vector<uint64_t>(kPagedBytes >> kPageShift);
  std::vector<uint64_t> blocks_ = std::vector<uint64_t>((kPagedBytes >> kPageShift) / kPagesPerBlock);
  std::map<uint32_t, Piece> pieces_;  // disjoint, by begin
  uint64_t sequence_ = 0;
  // A bit for each watched page, a word for each block. Naming a page changes no answer of the class, only when
  // watched_changes counts: whoever reads the announcements may do it.
  mutable std::vector<uint64_t> watched_ = std::vector<uint64_t>((kPagedBytes >> kPageShift) / kPagesPerBlock);
  uint64_t watched_changes_ = 1;
  uint64_t counts_[uint32_t(Source::kCount)] = {};
};

// Vertex and index data on the host (point 3): which parts of a range a draw uses must be uploaded, because they
// were never uploaded or because an announcement after their upload overlaps them.
class BufferUploads {
 public:
  explicit BufferUploads(const DirtyRanges& dirty) : dirty_(dirty) {}
  const DirtyRanges& dirty() const { return dirty_; }
  // The parts of [begin, end) to upload now, in order. They count as uploaded at dirty.now() from then on.
  std::vector<Range> take(uint32_t begin, uint32_t end);
  // The same, put after what `out` holds.
  void take(uint32_t begin, uint32_t end, std::vector<Range>& out) { take(begin, end, out, nullptr); }
  // The same, with the parts that something recorded since the last `submitted` uses in `late`. The others may be
  // copied before all of it. The whole of [begin, end) is in use from then on.
  void take(uint32_t begin, uint32_t end, std::vector<Range>& out, std::vector<Range>& late) {
    take(begin, end, out, &late);
  }
  // [begin, end) is in use without `take`: by a draw drawn again, or a write of the graphics card.
  void use(uint32_t begin, uint32_t end);
  // [begin, end) was written for one draw alone, in memory that no other range lies in: the caller uploads all of it,
  // and no map knows it. It is in use from then on. True when something recorded since the last `submitted` uses some
  // of it already. Such draws take their memory one after the other, so all of them are a few runs.
  bool use_own(uint32_t begin, uint32_t end);
  bool in_use(uint32_t begin, uint32_t end) const;
  // What was recorded is submitted: nothing is in use.
  void submitted();
  uint64_t uploaded_bytes() const { return uploaded_bytes_; }

 private:
  void take(uint32_t begin, uint32_t end, std::vector<Range>& out, std::vector<Range>* late);
  struct Piece {
    uint32_t end;
    uint64_t sequence;
  };
  const DirtyRanges& dirty_;
  std::map<uint32_t, Piece> uploaded_;  // disjoint, by begin
  uint64_t uploaded_bytes_ = 0;
  // Ranges taken lately and when. The draws of a scene take the same ranges in every frame: with nothing announced
  // over one since, there is nothing to upload and the map need not be asked.
  struct Recent {
    uint32_t begin = 0, end = 0;
    uint64_t sequence = 0;
    uint64_t used = 0;  // the last of `submits_` in which it was given to `use`
  };
  static constexpr uint32_t kRecent = 8192;
  std::vector<Recent> recent_ = std::vector<Recent>(kRecent);
  // The ranges in use, each once as a rule, as two lists to go through quickly.
  std::vector<uint32_t> use_begin_, use_end_;
  std::vector<Range> own_runs_;  // of `use_own`
  uint64_t submits_ = 1;
};

// Resolves whose result the CPU reads (point 4). The list is kept small: only ranges known to be read back,
// such as the undergrowth masks of Reborn's D165. When a resolve writes guest memory that overlaps an entry, the
// host result is copied back into guest memory at the resolve, through `copy`.
class Readbacks {
 public:
  using Copy = std::function<void(const Range& range)>;
  void add(uint32_t address, uint32_t size, std::string name);
  // Called by the resolve with the guest range it writes. Calls `copy` for each overlap with an entry, and
  // returns how many there were.
  uint32_t resolved(uint32_t address, uint32_t size, const Copy& copy) const;
  size_t size() const { return entries_.size(); }

 private:
  struct Entry {
    Range range;
    std::string name;
  };
  std::vector<Entry> entries_;
};

// The debug mode of point 5, a test tool that is off in play: every range a draw reads is hashed; when the hash
// differs from the last time and no announcement touched the range since, the change was not announced. Each
// such report is a missing flush.
class UnannouncedChanges {
 public:
  enum class Use : uint8_t { kTexture, kVertices, kIndices };
  struct Report {
    Range range;
    Use use;
    uint64_t draw;
    uint64_t old_hash, new_hash;
  };
  explicit UnannouncedChanges(const DirtyRanges& dirty) : dirty_(dirty) {}
  // `data` points at the range's bytes in guest memory. Returns true when the change was not announced.
  bool read(uint32_t address, uint32_t size, const uint8_t* data, Use use, uint64_t draw);
  // The same, but a range hashed less than `interval` ticks of `clock` ago, with no announcement over it since,
  // is not hashed again: a game draws from one range many times a frame. A change is then found at a later read.
  bool read_sampled(uint32_t address, uint32_t size, const uint8_t* data, Use use, uint64_t draw, uint64_t clock,
                    uint64_t interval);
  const std::vector<Report>& reports() const { return reports_; }
  void clear_reports() { reports_.clear(); }
  uint64_t reads() const { return reads_; }
  uint64_t changes() const { return changes_; }  // announced ones included
  uint64_t skipped() const { return skipped_; }  // reads of read_sampled that were not hashed
  uint64_t hashed_bytes() const { return hashed_bytes_; }
  size_t ranges() const { return seen_.size(); }

 private:
  struct Seen {
    uint64_t hash;
    uint64_t sequence;
    uint64_t clock;
  };
  const DirtyRanges& dirty_;
  std::map<uint64_t, Seen> seen_;  // by address << 32 | size
  std::vector<Report> reports_;
  uint64_t reads_ = 0, changes_ = 0, skipped_ = 0, hashed_bytes_ = 0;
  uint64_t clock_ = 0;
};

// A 64 bit hash of the bytes, eight at a time. Only equality is used.
uint64_t hash_bytes(const uint8_t* data, size_t size);

}  // namespace bf::resources
