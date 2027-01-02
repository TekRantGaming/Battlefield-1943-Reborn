// The pipelines whose pixel shaders know their textures (matched_pipelines.h).
#include "matched_pipelines.h"

#include <algorithm>
#include <bit>
#include <chrono>
#include <string_view>
#include <tuple>

#include "../../../platform/core/quiet_thread.h"
#include "../../shaders/matched.h"
#include "../../shaders/stored_pipeline.h"
#include "../../sync/src/thread_name.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace bf::render::draw {

using bf_shaders::PixelState;

namespace {

// How long a new twin waits for others before the list goes to the disk.
constexpr std::chrono::seconds kWriteAfter(3);

// A pipeline, or a twin of it, as the list of earlier runs says it. False for one that no other run could name: of a
// shader that a feature made (Pipelines::add_variant), or with a format the list of pipelines has no number for.
// `looks`: whether the draws' numbers are looked at. `larger`: the run draws larger than on the console.
bool record_of(const Pipelines::Pipeline& p, const MatchedPipelines::Match* match, bool looks, bool larger,
               bf_shaders::MatchedPipeline& out) {
  if (!p.key || p.vertex->variant || (p.pixel && p.pixel->variant)) return false;
  bf_shaders::DrawPipeline draw;
  draw.vertex = p.vertex->key;
  if (p.pixel) draw.pixel = p.pixel->key;
  draw.state = p.key->state;
  std::copy(std::begin(p.key->formats), std::end(p.key->formats), draw.formats);
  draw.topology = uint32_t(p.topology);
  draw.samples = p.key->samples;
  if (!bf_shaders::ToStored(draw, out.pipeline)) return false;
  out.general = !match;
  if (!match) return true;
  out.state = match->state;
  out.large = looks && p.pixel && p.pixel->asks & ~match->state.flags & PixelState::kSmallNumbers;
  out.of_larger = larger;
  if (match->list) {
    out.textures = match->list->textures;
    out.facts = match->list->facts;
  }
  return true;
}

// A twin in the list of what the driver has in its store. A record of the list may be of another MSAA setting than the
// pipeline that this run draws with, and does not say what is known of the draw beside its state: `state` does.
uint64_t name_of(const bf_shaders::MatchedPipeline& record, const Pipelines::Pipeline& general,
                 const bf_shaders::PixelState& state) {
  return bf_shaders::HashOf(record) ^ Pipelines::content(general) ^
         uint64_t(general.key ? general.key->samples : 0) << 56 ^
         uint64_t(state.flags & (PixelState::kSmallNumbers | PixelState::kNoSoftShadows)) << 36;
}

std::string_view bytes_of(const bf_shaders::StoredPipeline& record) {
  return {reinterpret_cast<const char*>(&record), sizeof(record)};
}

}  // namespace

void MatchedPipelines::create(backend::Device& device, Pipelines& pipelines, Way way) {
  destroy();
  device_ = &device;
  pipelines_ = &pipelines;
  way_ = way;
  stop_ = false;
  if (way_ == Way::kBehind) thread_ = std::thread([this] { work(); });
}

void MatchedPipelines::stop() {
  {
    std::lock_guard<std::mutex> hold(lock_);
    stop_ = true;
    for (Match* const match : jobs_) match->asked.store(false, std::memory_order_release);
    jobs_.clear();
  }
  wake_.notify_all();
  if (thread_.joinable()) thread_.join();
  if (pipelines_) pipelines_->drop(this);
  std::lock_guard<std::mutex> hold(lock_);
  for (const auto& [general, versions] : versions_) {
    for (Match* const match : versions.stored) {
      if (match->asked.exchange(false) && !std::exchange(match->counted, true)) {
        ++prepared_[size_t(match->turn)].failed;
      }
    }
  }
  if (in_store_ && !names_.empty()) in_store_->add(std::exchange(names_, {}));
  idle_.notify_all();
}

void MatchedPipelines::destroy() {
  stop();
  if (device_) {
    for (const VkPipeline made : take_gone()) device_->fn.vkDestroyPipeline(device_->handle, made, nullptr);
    for (const auto& [key, match] : matches_) {
      if (const VkPipeline made = match->pipeline.load()) {
        device_->fn.vkDestroyPipeline(device_->handle, made, nullptr);
      }
    }
  }
  matches_.clear();
  versions_.clear();
  facts_.clear();
  set_place({});
  stats_ = Stats();
  for (Prepared& prepared : prepared_) prepared = Prepared();
  list_ = nullptr;
  in_store_ = nullptr;
  names_.clear();
  device_ = nullptr;
  pipelines_ = nullptr;
  way_ = Way::kOff;
}

// The entry of a twin, made when there is none (`fresh`).
MatchedPipelines::Match& MatchedPipelines::add(const Pipelines::Pipeline& general, uint32_t facts,
                                               const bf_shaders::PixelState& state, bool& fresh) {
  const auto [at, is_new] = matches_.try_emplace(Key{&general, facts, state});
  fresh = is_new;
  if (!is_new) return *at->second;
  at->second = std::make_unique<Match>();
  Match& match = *at->second;
  match.general = &general;
  match.list = facts_.list(facts);
  match.state = state;
  // Never one of small numbers for a draw that has others.
  const uint32_t plain = state.flags & ~PixelState::kSmallNumbers;
  for (const uint32_t flags : {plain, state.flags ^ PixelState::kNoSoftShadows, plain ^ PixelState::kNoSoftShadows}) {
    if (match.instead || flags == state.flags) continue;
    Key other{&general, facts, state};
    other.state.flags = flags;
    if (const auto there = matches_.find(other); there != matches_.end()) match.instead = there->second.get();
  }
  return match;
}

const MatchedPipelines::Match* MatchedPipelines::find(const Pipelines::Pipeline& general, uint32_t facts,
                                                      const bf_shaders::PixelState& state) {
  if (matches_.size() >= kMost && !matches_.contains(Key{&general, facts, state})) {
    // Nothing is kept of it, so that a state that never comes back cannot fill the memory.
    full_.general = &general;
    std::lock_guard<std::mutex> hold(lock_);
    stats_.full = true;
    return &full_;
  }
  bool fresh = false;
  Match& match = add(general, facts, state, fresh);
  if (match.comes()) {
    // Its own, or the one from before a change of the soft shadows, which the draw takes until its own is made. That one
    // may rest, or wait for its turn.
    Match* one = &match;
    while (!one->stored) one = one->instead;
    note_map(*one), go_ahead(*one);
  }
  if (!fresh) return &match;
  uint32_t& versions = versions_[&general].count;
  const bool more = general.pixel && versions < kMostOfOne;
  versions += more;
  {
    std::lock_guard<std::mutex> hold(lock_);
    ++stats_.asked;
    stats_.over += !more;
    stats_.most_of_one = std::max(stats_.most_of_one, versions);
    if (!more || stop_) return &match;
    match.asked.store(true, std::memory_order_relaxed);
    if (way_ == Way::kBehind) jobs_.push_back(&match);
  }
  if (way_ == Way::kBehind) {
    wake_.notify_all();
  } else {
    make(match);
  }
  return &match;
}

void MatchedPipelines::make_stored(Match& match, Pipelines::Make what) {
  const bool for_store = what == Pipelines::Make::kStore;
  {
    std::lock_guard<std::mutex> hold(lock_);
    if (what == Pipelines::Make::kLetGo) {
      // This is the thread that draws (Pipelines::set_map), so no draw has it in hand.
      const VkPipeline made = match.pipeline.exchange(VK_NULL_HANDLE, std::memory_order_acq_rel);
      if (!made) return;
      gone_.push_back(made);
      match.later = true;
      match.asked.store(true, std::memory_order_release);
      return;
    }
    if (stop_ || !match.later) return;  // a draw asked for it since
    match.later = match.in_hand = for_store;
  }
  make(match, for_store);
}

void MatchedPipelines::note_map(Match& match) {
  const uint8_t map = match.maps == 0xFF ? 0 : pipelines_->played();
  if (!(map & ~match.maps)) return;
  match.maps |= map;
  bf_shaders::MatchedPipeline record;
  if (!record_of(*match.general, &match, looks_, larger_, record)) return;
  {
    std::lock_guard<std::mutex> hold(lock_);
    if (!list_ || stop_) return;
    if (!list_->waiting() && names_.empty()) write_at_ = std::chrono::steady_clock::now() + kWriteAfter;
    if (!list_->add_map(std::move(record), map)) return;
  }
  wake_.notify_all();
}

void MatchedPipelines::go_ahead(Match& match) {
  {
    std::lock_guard<std::mutex> hold(lock_);
    if (stop_ || !match.later) return;
    if (match.in_hand) {
      match.wanted = true;
      return;
    }
    match.later = false;
  }
  pipelines_->add(match.turn, this, [this, &match] { make(match); }, true);
}

std::vector<VkPipeline> MatchedPipelines::take_gone() {
  std::lock_guard<std::mutex> hold(lock_);
  return std::exchange(gone_, {});
}

bool MatchedPipelines::hurry(const Pipelines::Pipeline& general) {
  const auto at = versions_.find(&general);
  if (at == versions_.end()) return false;
  bool any = false;
  for (Match* const match : at->second.stored) {
    if (match->comes()) go_ahead(*match);
    any |= match->comes() || match->pipeline.load(std::memory_order_acquire);
  }
  return any;
}

void MatchedPipelines::keep(const bf_shaders::MatchedPipeline& record) {
  if (!list_) return;
  if (!list_->waiting() && names_.empty()) write_at_ = std::chrono::steady_clock::now() + kWriteAfter;
  list_->add(record);
}

void MatchedPipelines::note_store(uint64_t name) {
  if (!in_store_ || in_store_->has(name)) return;
  if (names_.empty() && !(list_ && list_->waiting())) write_at_ = std::chrono::steady_clock::now() + kWriteAfter;
  names_.push_back(name);
}

void MatchedPipelines::note_general(const Pipelines::Pipeline& general) {
  general.as_it_is = true;
  bf_shaders::MatchedPipeline record;
  const bool named = record_of(general, nullptr, false, false, record);
  {
    std::lock_guard<std::mutex> hold(lock_);
    ++stats_.general;
    if (!named || stop_) return;
    keep(record);
  }
  wake_.notify_all();
}

void MatchedPipelines::set_place(const std::filesystem::path& file) {
  place_list_.write();
  if (place_path_ == file) return;
  place_list_.close();
  place_path_ = file;
  place_ = 0;
  if (file.empty()) return;
  place_ = ++places_;  // what was noted at another place counts for nothing
  place_list_.open(file);
}

void MatchedPipelines::note_place(const Pipelines::Pipeline& general, const Match* match) {
  uint32_t& used = match ? match->used : general.used;
  if (used == place_) return;
  used = place_;
  bf_shaders::MatchedPipeline record;
  if (record_of(general, match, looks_, larger_, record)) place_list_.add(record);
}

// The map of roofs (features/weather, BlockerMap) alone has a depth without a stencil: the game's surfaces all have both.
static bool of_roofs(const bf_shaders::DrawPipeline& draw) { return draw.formats[4] == VK_FORMAT_D32_SFLOAT; }

bool MatchedPipelines::open(bf_shaders::MatchedList& list, const std::vector<bf_shaders::MatchedPipeline>& known,
                            std::span<const Stored> stored, const bf_shaders::RunFacts& run,
                            bf_shaders::DriverPipelines* in_store, uint32_t draws_know, bool larger, bool of_level) {
  if (!on()) return false;
  if (!pipelines_->driver_keeps()) in_store = nullptr;
  std::unordered_map<std::string_view, const Pipelines::Pipeline*> by_record;
  by_record.reserve(stored.size());
  for (const Stored& one : stored) by_record.emplace(bytes_of(one.second), one.first);
  bf_shaders::StoredPipeline record;  // of the one that was found last
  const auto find = [&](bf_shaders::DrawPipeline draw, uint32_t samples) -> const Pipelines::Pipeline* {
    draw.samples = samples;
    if (!bf_shaders::ToStored(draw, record)) return nullptr;
    const auto at = by_record.find(bytes_of(record));
    return at == by_record.end() ? nullptr : at->second;
  };
  const auto state_of = [&](const bf_shaders::MatchedPipeline& one, const Pipelines::Pipeline& general) {
    PixelState state = one.state;
    const uint32_t knows = one.large ? draws_know & ~PixelState::kSmallNumbers : draws_know;
    if (general.pixel) state.flags |= knows & general.pixel->asks;
    return state;
  };
  struct Ours {
    const bf_shaders::MatchedPipeline* record;
    const Pipelines::Pipeline* pipeline;
    uint8_t maps;
    uint32_t length;  // of its pixel shader
    bool stored;      // the driver has it
    bool last;        // Need::last
  };
  std::vector<Ours> ours;
  bool menu = of_level;
  for (const bf_shaders::MatchedPipeline& one : known) {
    bf_shaders::DrawPipeline draw;
    if (bf_shaders::FromStored(one.pipeline, draw) != bf_shaders::Stored::kDraw) continue;
    bf_shaders::ForRun(draw, run);
    const Pipelines::Pipeline* pipeline = find(draw, run.samples);
    if (!pipeline) pipeline = find(draw, draw.samples);  // a surface that has no twin is drawn without MSAA
    if (!pipeline) continue;                             // no longer in the list of pipelines
    // The player's own list does not say which map it was: it may be the next one. Nobody waits for its first picture.
    const bool has = in_store && in_store->has(one.general ? name_in_store(*pipeline, record)
                                                        : name_of(one, *pipeline, state_of(one, *pipeline)));
    ours.push_back({&one, pipeline, one.maps ? one.maps : uint8_t(0xFF), pipeline->pixel ? pipeline->pixel->length : 0, has,
                    of_roofs(draw)});
    menu |= one.menu;
  }
  std::ranges::stable_sort(ours, [](const Ours& a, const Ours& b) {
    const auto rank = [](const Ours& one) {
      return std::tuple(!one.last, std::popcount(one.record->first), std::popcount(one.record->maps), one.length);
    };
    return rank(a) > rank(b);
  });
  {
    std::lock_guard<std::mutex> hold(lock_);
    list_ = &list;
    looks_ = (draws_know & PixelState::kSmallNumbers) != 0;
    larger_ = larger;
    in_store_ = in_store;
    if (stop_) return menu;
  }
  for (const auto& [one, pipeline, maps, length, has, last] : ours) {
    const Pipelines::Pipeline& general = *pipeline;
    const Turn turn = one->menu || !menu ? Turn::kPage : Turn::kLevel;
    const Pipelines::Need need{maps, one->first, has, last};
    if (one->general) {
      if (menu) pipelines_->give_turn(general, turn, need);
      continue;
    }
    // The translation of this version may sample other textures than the one the record was made with.
    if (!general.pixel || general.pixel->info.texture_mask != one->textures) continue;
    Versions& versions = versions_[&general];
    if (versions.count >= kMostOfOne || matches_.size() >= kMost) continue;
    bool fresh = false;
    Match& match = add(general, facts_.number(one->textures, one->facts.data()), state_of(*one, general), fresh);
    if (!fresh) continue;
    match.stored = true;
    match.turn = turn;
    match.maps = maps;
    match.name = name_of(*one, general, match.state);
    ++versions.count;
    versions.stored.push_back(&match);
    {
      std::lock_guard<std::mutex> hold(lock_);
      match.asked.store(true, std::memory_order_relaxed);
      match.later = true;
      ++stats_.asked;
      match.counted = turn == Turn::kLevel && has;  // it rests from the beginning, and nobody waits for it
      prepared_[size_t(turn)].asked += !match.counted;
      stats_.made += match.counted;
      stats_.most_of_one = std::max(stats_.most_of_one, versions.count);
    }
    if (way_ != Way::kBehind) {
      make_stored(match, Pipelines::Make::kKeep);
    } else if (turn == Turn::kLevel) {
      pipelines_->add_of_map(this, [this, &match](Pipelines::Make what) { make_stored(match, what); }, need);
    } else {
      pipelines_->add(turn, this, [this, &match] { make_stored(match, Pipelines::Make::kKeep); });
    }
  }
  return menu;
}

void MatchedPipelines::make(Match& match, bool for_store) {
  const TextureFacts::List* const list = match.list;
  std::vector<uint32_t> words;
  if (const Pipelines::Words general = pipelines_->words(*match.general->pixel)) {
    words = bf_shaders::MakeMatchedPixelShader(general->data(), general->size(), list ? list->textures : 0,
                                               list ? list->facts.data() : nullptr, &match.state);
  }
  VkPipeline made = VK_NULL_HANDLE;
  bool hit = false;
  double ms = 0.0;
  if (!words.empty()) {
    VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    info.codeSize = words.size() * sizeof(uint32_t);
    info.pCode = words.data();
    VkShaderModule module = VK_NULL_HANDLE;
    if (device_->direct().vkCreateShaderModule(device_->handle, &info, nullptr, &module) == VK_SUCCESS) {
      const auto begun = std::chrono::steady_clock::now();
      made = pipelines_->make_like(*match.general, module, &hit);
      ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begun).count();
      device_->direct().vkDestroyShaderModule(device_->handle, module, nullptr);
    }
  }
  bool stays = true;
  if (for_store) {
    std::lock_guard<std::mutex> hold(lock_);
    match.in_hand = false;
    stays = std::exchange(match.wanted, false) || !made;
    match.later = !stays;
  }
  if (stays) {
    match.pipeline.store(made, std::memory_order_release);
    match.asked.store(false, std::memory_order_release);
    if (match.stored) pipelines_->tell_waiting();
  } else {
    device_->fn.vkDestroyPipeline(device_->handle, made, nullptr);
  }
  bf_shaders::MatchedPipeline record;
  const bool fresh = made && !match.stored && record_of(*match.general, &match, looks_, larger_, record);
  std::lock_guard<std::mutex> hold(lock_);
  stats_.ms += ms;
  stats_.longest_ms = std::max(stats_.longest_ms, ms);
  if (!std::exchange(match.counted, true)) {
    ++(made ? stats_.made : words.empty() ? stats_.same : stats_.refused);
    stats_.cached += hit;
    if (match.stored) {
      Prepared& prepared = prepared_[size_t(match.turn)];
      ++(made ? prepared.made : prepared.failed);
      prepared.cached += hit;
    }
  }
  if (match.stored) idle_.notify_all();
  if (made && match.stored) note_store(match.name);
  if (!fresh) return;
  keep(record);
  note_store(name_of(record, *match.general, match.state));
}

void MatchedPipelines::work() {
  name_this_thread("BF Match");
#ifdef _WIN32
  // One step below the game's threads and no lower: the driver's lock, which other threads need, is taken in here.
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#else
  step_back(5);
#endif
  std::unique_lock<std::mutex> hold(lock_);
  auto work_to_do = [&] { return stop_ || !jobs_.empty(); };
  auto to_write = [&] { return (list_ && list_->waiting()) || !names_.empty(); };
  for (;;) {
    if (to_write()) {
      if (std::chrono::steady_clock::now() >= write_at_ || !wake_.wait_until(hold, write_at_, work_to_do)) {
        bf_shaders::MatchedList* const list = list_;
        bf_shaders::DriverPipelines* const in_store = in_store_;
        const std::vector<uint64_t> names = std::exchange(names_, {});
        ++busy_;
        hold.unlock();
        if (list && list->waiting()) list->write();
        if (in_store && !names.empty()) in_store->add(names);
        hold.lock();
        --busy_;
        idle_.notify_all();
        continue;
      }
    } else {
      wake_.wait(hold, [&] { return work_to_do() || to_write(); });
      if (!work_to_do()) continue;
    }
    if (stop_) break;
    // The draw has a pipeline. One that another draw waits for goes first.
    hold.unlock();
    pipelines_->wait_idle();
    hold.lock();
    if (stop_) break;
    Match* const match = jobs_.front();
    jobs_.pop_front();
    ++busy_;
    hold.unlock();
    make(*match);
    hold.lock();
    --busy_;
    idle_.notify_all();
  }
  idle_.notify_all();
}

void MatchedPipelines::wait_idle() {
  std::unique_lock<std::mutex> hold(lock_);
  idle_.wait(hold, [&] { return stop_ || all_made(); });
}

bool MatchedPipelines::all_made() const {
  return jobs_.empty() && !busy_ && prepared_[0].finished() && prepared_[1].finished();
}

bool MatchedPipelines::idle() const {
  std::lock_guard<std::mutex> hold(lock_);
  return all_made();
}

MatchedPipelines::Prepared MatchedPipelines::prepared(Turn turn) const {
  std::lock_guard<std::mutex> hold(lock_);
  return size_t(turn) < std::size(prepared_) ? prepared_[size_t(turn)] : Prepared();
}

MatchedPipelines::Stats MatchedPipelines::stats() const {
  std::lock_guard<std::mutex> hold(lock_);
  return stats_;
}

const Pipelines::Pipeline* MatchedPipelines::made_as(VkPipeline handle) const {
  for (const auto& [key, match] : matches_) {
    if (match->pipeline.load() == handle) return match->general;
  }
  return nullptr;
}

}  // namespace bf::render::draw
