// The pipelines whose pixel shaders know their textures (../../shaders/matched.h says what those are).
//
// Pipelines gives a draw the pipeline of its state and its shaders. Its pixel shader asks the constants what each
// texture is, which alpha test there is and how its colors are scaled. For the textures and the state a draw has now,
// this gives the same pipeline with a shader that has the answers written in: a twin that draws the same picture in
// less of the card's time.
//
//   matched.create(device, pipelines, MatchedPipelines::Way::kBehind);
//   const uint32_t facts = matched.facts().number(textures, list);   // of what is known of a set's textures
//   const MatchedPipelines::Match* twin = matched.find(pipeline, facts, state);
//   VkPipeline draw_with = twin->pipeline.load(std::memory_order_acquire);   // null: with the pipeline itself
//
// A twin that a draw asks for first is made behind the draws, by a thread of its own, after everything a draw waits for.
// The draw takes the pipeline itself until its twin is there. And no draw takes a twin of other facts: whoever draws
// looks the twin up by the facts of its own constants (HostDraws::match), so a texture of another format in the same
// place has its effect in the same draw.
//
// A twin needs nothing of its pipeline but what that is made of, so it can be there first: a draw that has its twin does
// not ask for the pipeline itself. Only a draw that has neither waits, for its twin when an earlier run knew that one and
// it is still to be made, else for the pipeline itself (HostDraws::need).
//
// Two things more are known of a draw whose shader asks for them (Pipelines::Shader::asks): that its numbers are small
// and that the soft shadows are off (PixelState::kSmallNumbers and kNoSoftShadows). The list of earlier runs does not say
// them: what comes from there is made for a draw as nearly every one is, with small numbers and by the player's setting.
//
// A shader's textures nearly always have the same formats, so most pipelines have one twin. The limits below are for
// what nobody has thought of: a pipeline past them is drawn as before.
//
//   matched.open(list, list.open(file), stored);   // those of earlier runs, and new ones are kept from now on
//
// What draws were drawn with is kept in a list (../../shaders/matched_list.h): the twins, and the pipelines themselves
// that have none, since their shader asks nothing of its textures, there is no pixel shader, or a feature draws them
// again. The next run gives all of it to the workers of Pipelines, what the menu is drawn with first, so that its first
// match draws with them.
//
// Host C++20 with the Vulkan headers. Threads: the calls belong to one thread at a time.
#pragma once
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include "../../backend/backend.h"
#include "../../shaders/driver_cache.h"
#include "../../shaders/matched_list.h"
#include "../../shaders/stored_pipeline.h"
#include "pipelines.h"
#include "texture_facts.h"

namespace bf::render::draw {

class MatchedPipelines {
 public:
  enum class Way : uint8_t {
    kOff,
    kBehind,  // on the thread of its own
    kAtOnce,  // on the thread that asks, before the draw: for the tests, whose pictures are drawn with the twins
  };
  // The most twins of one pipeline, and of all.
  static constexpr uint32_t kMostOfOne = 6, kMost = 6144;

  MatchedPipelines() = default;
  MatchedPipelines(const MatchedPipelines&) = delete;
  MatchedPipelines& operator=(const MatchedPipelines&) = delete;
  ~MatchedPipelines() { destroy(); }

  // The pipelines must live as long as this.
  void create(backend::Device& device, Pipelines& pipelines, Way way);
  // The GPU must be done with the twins. Ends the threads first.
  void destroy();
  // What is not begun yet is given up, and the threads end. For the quit.
  void stop();
  Way way() const { return way_; }
  bool on() const { return way_ != Way::kOff; }

  // What the runs before were drawn with, `known`, of this run's stored pipelines (`stored`: each with its record in the
  // list of pipelines, as Pipelines::prepare gave it for Turn::kAsked). Each of them gets its turn: the menu's
  // (Turn::kPage), then the maps' (kLevel), of these first what a level's first pictures are drawn with and what most
  // maps need, and of the same kind those with the longest shaders, which take longest. False when none of the menu's is
  // among them: then nobody knows what the menu needs, the twins are all in the first turn, and the pipelines have none
  // yet. New ones of draws are kept in `list` from now on, which must live as long as this.
  // The list may be of a run on another card, or with another MSAA setting: `run` says what this one makes of the same
  // draws. Called again with others of `stored` when the setting changes.
  // `in_store`: what the driver has in its store, where it keeps one (Pipelines::driver_keeps), and what it gets goes in
  // there. What only other maps than the next one need rests then: nothing of it is in memory, and at a later start it
  // is not made at all before its map comes (Pipelines::add_of_map). It goes by the words of its shaders too, since
  // another version of the translator writes others.
  using Stored = std::pair<const Pipelines::Pipeline*, bf_shaders::StoredPipeline>;
  static uint64_t name_in_store(const Pipelines::Pipeline& general, const bf_shaders::StoredPipeline& record) {
    return bf_shaders::DriverPipelines::KeyOf(record) ^ Pipelines::content(general);
  }
  // `draws_know`: of PixelState::kSmallNumbers and kNoSoftShadows what the draws will say. The first not for the records
  // that are `large`. `larger`: this run draws larger than on the console, which its new records say (of_larger).
  // `of_level`: these are of a program that the level brings which loads now (HostSession::add_program). Nothing of them is
  // the menu's, and all get the maps' turn.
  bool open(bf_shaders::MatchedList& list, const std::vector<bf_shaders::MatchedPipeline>& known,
            std::span<const Stored> stored, const bf_shaders::RunFacts& run,
            bf_shaders::DriverPipelines* in_store = nullptr, uint32_t draws_know = 0, bool larger = false,
            bool of_level = false);
  // The twins that Pipelines::set_map let go of since the last call. The caller destroys them once the GPU is done with
  // every draw of before.
  std::vector<VkPipeline> take_gone();
  // How far the twins of those are, of the first two turns.
  using Prepared = Pipelines::Prepared;
  Prepared prepared(Turn turn = Turn::kPage) const;

  // The numbers of what is known of a pixel shader's textures. They hold as long as this is on.
  TextureFacts& facts() { return facts_; }

  struct Match {
    std::atomic<VkPipeline> pipeline{VK_NULL_HANDLE};  // null as long as there is none, which may be always
    std::atomic<bool> asked{false};  // it is still to be made: `pipeline` stays null once this is false
    const Pipelines::Pipeline* general = nullptr;
    const TextureFacts::List* list = nullptr;  // null: its pixel shader samples no texture
    bf_shaders::PixelState state;
    bool stored = false;  // an earlier run made it
    uint8_t maps = 0xFF;  // and the maps that it is made for, before a draw asks. Of the thread that draws
    // Under the lock:
    bool later = false;    // it waits for its turn or rests, and no draw has asked for it
    bool in_hand = false;  // a worker makes it for the driver's store now
    bool wanted = false;   // and a draw asked for it meanwhile: it stays
    bool counted = false;  // it was made once, for whichever
    Turn turn = Turn::kPage;
    uint64_t name = 0;     // for `in_store`
    mutable uint32_t used = 0;  // the place where a draw was last drawn with it (set_place)
    // A twin of the same textures that was there first: one that knows nothing of small numbers, or the one from before
    // the player changed the soft shadows.
    Match* instead = nullptr;
    // What a draw takes now. Until its own is there `instead` does, so no draw waits because of its numbers or of that
    // setting. The picture is the same, but for the shadows' edge, which stays for a moment as it was.
    VkPipeline now() const {
      const VkPipeline own = pipeline.load(std::memory_order_acquire);
      return own || !instead ? own : instead->pipeline.load(std::memory_order_acquire);
    }
    // An earlier run made it and this one is about to, or can: a draw that has no pipeline at all waits for this one, or for
    // the one that it takes instead.
    bool comes() const {
      if (stored) return asked.load(std::memory_order_acquire);
      return instead && !pipeline.load(std::memory_order_acquire) && instead->comes();
    }
  };
  // The twin of a pipeline, made or not, for facts of the textures its pixel shader samples (0: none) and what the
  // draw's state says to it. It is asked for when it is new, and goes ahead when it is of an earlier run. Never null.
  const Match* find(const Pipelines::Pipeline& general, uint32_t facts, const bf_shaders::PixelState& state);
  // Whether a pipeline has a twin that is made or asked for.
  bool knows(const Pipelines::Pipeline& general) const { return on() && versions_.contains(&general); }
  // A draw to come needs this pipeline, and not yet which twin is known: those of earlier runs go ahead. False when there
  // are none.
  bool hurry(const Pipelines::Pipeline& general);

  // A draw was drawn, with the twin or with the pipeline itself (`match` may be null: it looked for none). One that no
  // twin will be made for goes into the list too.
  void drawn(const Pipelines::Pipeline& general, const Match* match, bool twin) {
    const bool coming = !twin && match && match->asked.load(std::memory_order_acquire);
    if (!twin && !coming && !general.as_it_is) note_general(general);
    if (place_) note_place(general, twin || coming ? match : nullptr);
  }

  // For the list that comes with the program: what is drawn with from now on, or would be if its twin were made already,
  // goes into a list of its own, `file`, each once for each place, and what waits is written, at each call with the same
  // file too. Empty: nothing is noted, as at the start.
  void set_place(const std::filesystem::path& file);

  // Waits until every twin asked for is made or refused. For the tests.
  void wait_idle();

  struct Stats {
    uint32_t asked = 0;    // twins ever asked for
    uint32_t made = 0;
    uint32_t same = 0;     // the shader asks nothing of its textures: it has no twin
    uint32_t refused = 0;  // by the driver
    uint32_t over = 0;     // past the limit of one pipeline
    uint32_t general = 0;  // pipelines that draws were drawn with as they are, for good
    bool full = false;     // past the limit of all
    uint32_t most_of_one = 0;
    uint32_t cached = 0;   // that the driver's results of an earlier run had
    double ms = 0.0, longest_ms = 0.0;  // in vkCreateGraphicsPipelines
  };
  Stats stats() const;
  bool idle() const;
  const Pipelines::Pipeline* made_as(VkPipeline handle) const;  // whose twin it is, for the tools: slow

 private:
  struct Key {
    const Pipelines::Pipeline* general;
    uint32_t facts;
    bf_shaders::PixelState state;
    bool operator==(const Key&) const = default;
  };
  struct KeyHash {
    size_t operator()(const Key& key) const {
      uint64_t hash = uint64_t(reinterpret_cast<uintptr_t>(key.general)) >> 4 ^ uint64_t(key.facts) << 40;
      hash = hash * 0x9E3779B97F4A7C15ull ^ key.state.flags;
      for (const uint32_t bias : key.state.color_exp_bias) hash = (hash ^ hash >> 31 ^ bias) * 0xFF51AFD7ED558CCDull;
      return size_t(hash ^ hash >> 32);
    }
  };
  // The twins of one pipeline: how many, and those of earlier runs.
  struct Versions {
    uint32_t count = 0;
    std::vector<Match*> stored;
  };
  Match& add(const Pipelines::Pipeline& general, uint32_t facts, const bf_shaders::PixelState& state, bool& fresh);
  void make_stored(Match& match, Pipelines::Make what);  // one of an earlier run, in its turn
  void go_ahead(Match& match);     // and before it
  void note_map(Match& match);     // a draw waits for it on a map that the list does not say of it: the next start knows
  bool all_made() const;           // under the lock
  void note_general(const Pipelines::Pipeline& general);
  void note_place(const Pipelines::Pipeline& general, const Match* match);
  void keep(const bf_shaders::MatchedPipeline& record);  // under the lock
  void note_store(uint64_t name);                        // and this too
  void make(Match& match, bool for_store = false);
  void work();

  backend::Device* device_ = nullptr;
  Pipelines* pipelines_ = nullptr;
  Way way_ = Way::kOff;
  TextureFacts facts_;
  std::unordered_map<Key, std::unique_ptr<Match>, KeyHash> matches_;
  Match full_;  // what `find` gives past the limit: it never has a pipeline
  std::unordered_map<const Pipelines::Pipeline*, Versions> versions_;
  uint32_t place_ = 0, places_ = 0;  // the place of set_place, 0 for none, and how many there were
  std::filesystem::path place_path_;
  bf_shaders::MatchedList place_list_;

  mutable std::mutex lock_;  // guards what is below
  std::condition_variable wake_, idle_;
  std::deque<Match*> jobs_;  // new ones that draws asked for
  uint32_t busy_ = 0;
  bool stop_ = false;
  Stats stats_;
  Prepared prepared_[2];
  bf_shaders::MatchedList* list_ = nullptr;
  bool looks_ = false, larger_ = false;  // the draws' numbers are looked at (draws_know); open
  bf_shaders::DriverPipelines* in_store_ = nullptr;
  std::vector<uint64_t> names_;     // for in_store_
  std::vector<VkPipeline> gone_;    // take_gone
  std::chrono::steady_clock::time_point write_at_;  // when the lists go to the disk, once something waits for them
  std::thread thread_;
};

}  // namespace bf::render::draw
