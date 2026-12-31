// Command buffer devices and RunCommandBuffer, natively (task T-0044). command_lists.h has the rules.
#include "command_lists.h"

namespace bf::render::cmdbuf {

Masks load_masks(const bf::device::Guest& guest, uint32_t address) {
  return {guest.load64(address), guest.load64(address + 8), guest.load64(address + 16), guest.load64(address + 24),
          guest.load64(address + 32)};
}

void store_masks(bf::device::Guest& guest, uint32_t address, const Masks& masks) {
  guest.store64(address, masks.vertex);
  guest.store64(address + 8, masks.pixel);
  guest.store64(address + 16, masks.state);
  guest.store64(address + 24, masks.fetch);
  guest.store64(address + 32, masks.misc);
}

Masks masks_and(const Masks& a, const Masks& b) {
  return {a.vertex & b.vertex, a.pixel & b.pixel, a.state & b.state, a.fetch & b.fetch, a.misc & b.misc};
}

Masks masks_not(const Masks& a) { return {~a.vertex, ~a.pixel, ~a.state, ~a.fetch, ~a.misc}; }

bool masks_equal(const Masks& a, const Masks& b) {
  return a.vertex == b.vertex && a.pixel == b.pixel && a.state == b.state && a.fetch == b.fetch && a.misc == b.misc;
}

Masks first_sends(const Masks& device_masks, const Masks& inherited) { return masks_and(device_masks, inherited); }

Masks after_first_sends(const Masks& device_masks, const Masks& first) {
  // flush_dirty clears the device's mask of a group only when that group had something to send.
  Masks out = device_masks;
  if (first.vertex) out.vertex = 0;
  if (first.pixel) out.pixel = 0;
  if (first.state) out.state = 0;
  if (first.fetch) out.fetch = 0;
  if (first.misc) out.misc = 0;
  return out;
}

namespace {

// Each word is stored whether it changes or not: only then does the compiler take four at a time. A recorded draw has
// 2,300 of them, and a frame has up to 1,800 recorded draws.
template <size_t N>
void sent_or(std::array<uint32_t, N>& to, const std::array<uint32_t, N>& recorded, const std::array<uint32_t, N>& base) {
  for (size_t i = 0; i < N; ++i) {
    const uint32_t word = recorded[i], other = base[i];
    to[i] = word == bf::device::kUnsent ? other : word;
  }
}

void sent_or(bf::device::Sent& to, const bf::device::Sent& recorded, const bf::device::Sent& base) {
  sent_or(to.fetch, recorded.fetch, base.fetch);
  sent_or(to.constants, recorded.constants, base.constants);
  sent_or(to.bool_loop, recorded.bool_loop, base.bool_loop);
  sent_or(to.clip_plane, recorded.clip_plane, base.clip_plane);
}

}  // namespace

void fill_unsent(bf::device::Sent& recorded, const bf::device::Sent& base) { sent_or(recorded, recorded, base); }

// All of State, member by member: the words that the base may give are not copied first.
void compose(bf::device::State& out, const bf::device::State& recorded, const bf::device::State& base) {
  static_cast<bf::device::Fields&>(out) = recorded;
  out.ownership = recorded.ownership;
  out.scratch = recorded.scratch;
  out.scratch_bytes = recorded.scratch_bytes;
  out.scratch_used = recorded.scratch_used;
  sent_or(out.sent, recorded.sent, base.sent);
  out.sent.vertex_shader = recorded.sent.vertex_shader;
  out.sent.pixel_shader = recorded.sent.pixel_shader;
  out.sent.vertex_variant = recorded.sent.vertex_variant;
  out.sent.mode = recorded.sent.mode;
  out.written = recorded.written;
}

void CommandLists::begin(uint32_t buffer, uint32_t device, const Masks& inherited, const Masks& persisted) {
  auto list = std::make_unique<List>();
  list->device = device;
  list->open = true;
  list->inherited = inherited;
  list->persisted = persisted;
  bf::device::start_recording(list->last_sent);
  std::lock_guard<std::mutex> hold(mutex_);
  std::unique_ptr<List>& slot = lists_[buffer];
  if (slot) list->recordings = slot->recordings;
  ++list->recordings;
  // A list that a run is walking on another thread would go here. The engine begins a buffer only after its
  // run, on the thread that runs it (docs/renderer-cmdbuf.md), so the old list is free.
  slot = std::move(list);
  recording_[device] = buffer;
}

bool CommandLists::append(uint32_t buffer, Command&& command) {
  List* list = find(buffer);
  if (!list) return false;
  std::lock_guard<std::recursive_mutex> hold(list->mutex);
  if (!list->open) return false;
  list->commands.push_back(std::move(command));
  return true;
}

bool CommandLists::end(uint32_t buffer, const bf::device::Sent& last_sent, bool predicated) {
  List* list = find(buffer);
  if (!list) return false;
  {
    std::lock_guard<std::recursive_mutex> hold(list->mutex);
    if (!list->open) return false;
    list->open = false;
    list->ended = true;
    list->predicated = predicated;
    list->last_sent = last_sent;
  }
  std::lock_guard<std::mutex> hold(mutex_);
  const auto found = recording_.find(list->device);
  if (found != recording_.end() && found->second == buffer) recording_.erase(found);
  return true;
}

List* CommandLists::find(uint32_t buffer) {
  std::lock_guard<std::mutex> hold(mutex_);
  const auto found = lists_.find(buffer);
  return found == lists_.end() ? nullptr : found->second.get();
}

uint32_t CommandLists::recording_of(uint32_t device) {
  std::lock_guard<std::mutex> hold(mutex_);
  const auto found = recording_.find(device);
  return found == recording_.end() ? 0 : found->second;
}

bool CommandLists::finish_run(uint32_t buffer, bf::device::Sent& running, Masks& masks) {
  List* list = find(buffer);
  if (!list) {
    masks = masks_not(Masks{});
    return false;
  }
  std::lock_guard<std::recursive_mutex> hold(list->mutex);
  // The buffer's masks are in guest memory from its Begin on; a run reads them there (0x82177CF8). The list keeps
  // the same values.
  masks = masks_not(list->persisted);
  if (!list->ended) return false;
  bf::device::apply_recording(running, list->last_sent);
  return true;
}

size_t CommandLists::lists() const {
  std::lock_guard<std::mutex> hold(mutex_);
  return lists_.size();
}

size_t CommandLists::commands_held() const {
  std::lock_guard<std::mutex> hold(mutex_);
  size_t n = 0;
  for (const auto& [buffer, list] : lists_) {
    std::lock_guard<std::recursive_mutex> list_hold(list->mutex);
    n += list->commands.size();
  }
  return n;
}

}  // namespace bf::render::cmdbuf
