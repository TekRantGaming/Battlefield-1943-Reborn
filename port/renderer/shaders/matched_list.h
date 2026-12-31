// What the draws of the runs before were drawn with, kept from run to run, so that the next start makes that before its
// first draw: the pipelines whose pixel shaders know their textures (matched.h), and those of the game's own that draws
// were drawn with as they are, since no shader knows more for them.
//
//   MatchedList list;
//   std::vector<MatchedPipeline> known = list.open(cache / "renderer" / "5841097E.matched");
//   if (list.add(made)) ...    // a new one of a draw: kept in memory
//   list.write();              // to the disk: on a thread that may wait for it
//
// The file is ours alone and stands beside the list of shaders and pipelines (shader_store.h), which Reborn reads and
// writes too: an older version goes on with that one and never sees this. Without it the versions are made again as
// the draws ask for them, so it may be thrown away at any time.
//
// A record says which pipeline it is of, as the other list says it, what its textures are and what the draw's state is,
// or that it is that pipeline itself.
// It names shaders by the hash of their microcode, so a translation that comes out differently in another version of
// the program is no matter: the shader is made from the words of that version. Each record has a hash. What stands
// behind a place that is damaged or cut short is left out, and the file is written anew without it.
//
// Standard C++20 and xxHash's header. Any thread may call `add` and `write`.
#pragma once

#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "matched.h"
#include "storage_reader.h"
#include "stored_pipeline.h"

namespace bf_shaders {

// A map as the records name it: one bit for each of the four, by the name of a level's folder ("wake_island_s") or the
// one that players see ("Wake Island"), and one for the game's tutorial ("wake_island_tutorial"), which is drawn with things
// that no match on Wake Island has. 0 for any other.
uint8_t MapBit(std::string_view name);

struct MatchedPipeline {
  StoredPipeline pipeline{};          // the shader pointers of its state are 0
  PixelState state;
  uint32_t textures = 0;              // the fetch constants the facts are of, bit i for constant i
  std::vector<TextureFact> facts;     // of each, in the order of the bits
  bool general = false;               // draws were drawn with the pipeline itself; the three above say nothing
  // The menu is drawn with it, so it is made first (../draw/src/pipelines.h, Turn). Of the list that comes with the
  // program (setup/matched_lists.py). It is no part of what makes two records the same, nor of a record's hash.
  bool menu = false;
  // The maps that are drawn with it (MapBit), where that is known: the one that is loaded next goes ahead of the others.
  // As `menu` it is not in the hash.
  uint8_t maps = 0;
  // Of these the maps whose first pictures are, from the level's load to the deploy screen: it goes ahead of what comes
  // later in the match. Not in the hash either.
  uint8_t first = 0;
  // A draw had numbers that are not small (matched.h), so the next run makes its shader with every test at once. That one
  // is right for the draws with small numbers too. Not in the hash either, but a list takes a record once more for it.
  bool large = false;
  // A run that draws larger than on the console was drawn with it as it is, so such a run makes it although the same one is
  // there with more textures that were drawn larger (KeepForScale): one shader's draws may read both. As with `large`, a
  // list takes a record once more for it.
  bool of_larger = false;
};

// What names a record for good: the hash that it has in a file. The marks of its places are not in it.
uint64_t HashOf(const MatchedPipeline& record);

// Of a list's records those that a run can meet, once each. Whether a texture was drawn larger than on the console is
// one of its facts, and a list has records of runs of both kinds: a player changes the setting, and the program's own
// list is made of many runs. `larger`: this run draws larger. Then a record goes when the same one is there with more
// textures that were, but for one that such a run was drawn with (of_larger). Else no texture was, and every record is
// taken as such.
void KeepForScale(std::vector<MatchedPipeline>& records, bool larger);

// Adds to what a storage held (storage_reader.h) the pipelines of a list's records that it lacks, with the translations of
// their shaders. The storage that comes with the program is Reborn's: it has no pipeline of a draw that stays in a pass with
// more targets than its own (HostDraws::wider), and none that its makers never met. Without this such a record would be
// passed over at a first start, and the draw would find nothing. A shader whose microcode the storage lacks stays out.
//
// A record of a run without host MSAA says nothing of the pipeline of the same draw with it. That one is added for each
// setting that the storage knows for the two shaders with these formats, and for shaders that it does not know at all, for
// each that it knows for these formats. A record of a run with MSAA is added for every setting.
// Returns the number of pipelines added.
size_t AddKnown(const std::vector<MatchedPipeline>& known, const RunFacts& run, StorageContents& contents);

class MatchedList {
 public:
  // The records of the file, each once. New ones are taken from now on, unless the disk takes nothing. Behind them come
  // those of `with_program` that the file lacks: a list that came with the program, which nobody writes.
  std::vector<MatchedPipeline> open(const std::filesystem::path& path, const std::filesystem::path& with_program = {});
  // Keeps the record until the next `write`. False for one that is known, or when the list takes none.
  bool add(const MatchedPipeline& record);
  // A draw on this map (MapBit) had to wait for a record that the list has for other maps alone: from now on it is one of
  // this map's too. False when it is already, when the list does not have the record, or has it without a map: then it is
  // made for all of them.
  bool add_map(MatchedPipeline record, uint8_t map);
  // Records wait to be written.
  bool waiting() const;
  // False when the disk did not take them. Nothing is kept from then on.
  bool write();
  // Takes nothing any more. What waits is lost: `write` comes first.
  void close();

  struct Stats {
    uint32_t read = 0;      // in the file
    uint32_t given = 0;     // that came with the program alone
    uint32_t added = 0;     // since
    bool renewed = false;   // the file had a wrong or a cut record, or was of another version
    bool failed = false;    // the disk took nothing
  };
  Stats stats() const;

  // More are not kept: a file that grew past it would only cost time at each start.
  static constexpr size_t kMost = 6144;

 private:
  mutable std::mutex lock_;  // guards everything below
  std::mutex file_;          // one writer at a time
  std::filesystem::path path_;
  bool open_ = false;
  std::unordered_map<uint64_t, uint32_t> known_;  // the records' hashes, and what is marked of each
  std::vector<uint8_t> waiting_;
  Stats stats_;
};

}  // namespace bf_shaders
