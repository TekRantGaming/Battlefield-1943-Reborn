// Command buffer devices and RunCommandBuffer, natively (task T-0044). docs/renderer-cmdbuf.md has the plan,
// the rules and what is proven.
//
// The engine records draw lists on command buffer devices (bit 7 of the device's +10940) on its job threads and
// runs each list on the main device with RunCommandBuffer 0x82177CF8. Here a recording is a host list kept beside
// the guest command buffer object, by its address: each call of the recording device adds one command with the
// device's native state after the call. Adding a command makes no host graphics call, so a job thread can record.
// A run walks the list in order on the main device's thread and hands each command to the caller with the state
// it draws with, composed by the rules of the original (below). The caller draws it.
//
// The rules, read in the decompiled library (src/d3d/c1092, Level 1 passes) and in the observer of T-0040:
// - Begin 0x82177190: the buffer keeps the inherited masks (r6, null: none) at +24 and the persisted ones (r7,
//   null: the inherited ones) at +64. The recording device starts with every mask dirty except the inherited
//   ones, its fetch constants zeroed and every sent word unknown (start_recording).
// - A recorded command keeps the recording device's state after its call. Its sent words that the recording did
//   not send (kUnsent) are those of the device that runs it, as they are when the run starts.
// - Run: first the running device sends the dirty kept data that the buffer inherits (the five masks of the device
//   and of the buffer's +24, and of each group that had any the device's mask is cleared). Then the commands, in
//   order. A buffer run by a recording device is not run: the run is recorded into the outer list, and its
//   commands go where the outer list runs, as they are then. The GPU calls the inner buffer's memory when the
//   outer one runs, so the inner buffer must not be recorded again before that. The rules here assume the same
//   (GUESS that the engine keeps to it; no route ran a buffer on a recording device).
// - After a run the running device's sent words are those the recording sent last, where it sent any
//   (apply_recording), and every mask is dirty except the persisted ones of the buffer.
// - Predication: a command whose packets carry the predicate bit (the recording device's +12724 set) runs only
//   when the bin mask of the recording at that point and the bin select have a bit in common. The select is the
//   SDK's (0x00000000FFFFFFFF), with its low word the run's r5 when the buffer is predicated (its flags +108 bit 6)
//   and the device that runs it records nothing. No route ran SetCommandBufferPredication (T-0001's coverage).
#pragma once
#include <cstdint>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

#include "../../device/src/draw_state.h"
#include "../../device/src/guest.h"
#include "../../device/src/state.h"

namespace bf::render::cmdbuf {

using bf::device::Masks;

// The guest fields that the command buffer functions keep, read in src/d3d/c1092/views.h and in the instructions.
namespace at {
constexpr uint32_t kRecordingInto = 13516;  // device: the buffer it records into (0 when none)
constexpr uint32_t kPredicate = 12724;      // device: the packets it writes carry the predicate bit (not 0)
constexpr uint32_t kBinMaskLow = 12716;     // device: the bin mask of what it records
constexpr uint32_t kBinMaskHigh = 12720;
constexpr uint32_t kFence = 10908;          // device: its fence counter
constexpr uint32_t kBufferFence = 8;        // buffer: the fence of its last run
constexpr uint32_t kBufferInherited = 24;   // buffer: five masks
constexpr uint32_t kBufferPersisted = 64;   // buffer: five masks
constexpr uint32_t kBufferFlags = 108;      // buffer: bit 6 predicated; the low four bits its state
constexpr uint32_t kFetchWords = 192;       // device: the fetch constants Begin zeroes (+1152)
}  // namespace at

constexpr uint32_t kBufferPredicated = 0x40;
constexpr uint32_t kCommandBufferDevice = 0x80;  // in the device's +10940

// The masks at a guest address (the device's +0 or a buffer's +24 or +64), in the device's order: vertex,
// pixel, state, fetch, misc.
Masks load_masks(const bf::device::Guest& guest, uint32_t address);
void store_masks(bf::device::Guest& guest, uint32_t address, const Masks& masks);
// Named, since the masks are of the device's namespace: both sets, every bit flipped, the same.
Masks masks_and(const Masks& a, const Masks& b);
Masks masks_not(const Masks& a);
bool masks_equal(const Masks& a, const Masks& b);

// The SDK's bin select and mask (its command_processor.h: both start at 0x00000000FFFFFFFF).
constexpr uint64_t kBinAll = 0xFFFFFFFFull;

// One command of a recording, in the order of the recording device's calls.
struct Command {
  enum class Kind : uint8_t {
    kCall,  // a draw, an inline draw, a clear or a resolve: the payload says which
    kRun,   // RunCommandBuffer of another buffer by the recording device
  };
  Kind kind = Kind::kCall;
  bool predicated = false;  // the packets carried the predicate bit
  uint64_t bin_mask = kBinAll;  // the recording's bin mask at the call
  // kCall: the recording device's state after the call. kRun: the state the inner buffer starts from.
  std::shared_ptr<const bf::device::State> state;
  uint32_t inner = 0, select = 0;  // kRun: the buffer run and its r5
  std::shared_ptr<const void> payload;  // kCall: what the caller needs to draw it
};

// The recording of one guest command buffer.
struct List {
  std::recursive_mutex mutex;  // held while it is changed or walked
  uint32_t device = 0;         // the recording device
  bool open = false;           // between Begin and End
  bool ended = false;          // End was called after the last Begin
  bool predicated = false;     // the buffer's flags had bit 6 at End
  Masks inherited, persisted;
  bf::device::Sent last_sent;  // the recording device's sent words at End, kUnsent where none was sent
  std::vector<Command> commands;
  uint64_t recordings = 0;     // Begins of this buffer
  uint32_t runs_of_recording = 0;  // runs since the last Begin
};

// The state a command draws with: its own, with the words it did not send taken from `base`.
void compose(bf::device::State& out, const bf::device::State& recorded, const bf::device::State& base);
// The sent words of `base` where `recorded` has kUnsent.
void fill_unsent(bf::device::Sent& recorded, const bf::device::Sent& base);

// What one run did, for the counts.
struct RunResult {
  bool found = false;          // the buffer has a list
  bool ended = false;          // and End was called after its last Begin
  uint32_t executed = 0;       // calls handed to the caller
  uint32_t skipped = 0;        // calls whose predicate failed
  uint32_t inner_runs = 0;     // runs of other buffers recorded in it, walked
  uint32_t inner_missing = 0;  // of those, buffers with no list
  uint32_t too_deep = 0;       // runs inside runs past kDepth, not walked
};

class CommandLists {
 public:
  static constexpr uint32_t kDepth = 8;

  // BeginCommandBuffer of `device` into `buffer`: a new, empty list. The old one goes.
  void begin(uint32_t buffer, uint32_t device, const Masks& inherited, const Masks& persisted);
  // Adds a command to the list of `buffer`. False when it is not recording (no Begin since its End).
  bool append(uint32_t buffer, Command&& command);
  // EndCommandBuffer: the list is closed. False when it was not recording.
  bool end(uint32_t buffer, const bf::device::Sent& last_sent, bool predicated);
  // The list of a buffer, or nullptr. It stays valid until the next begin of that buffer.
  List* find(uint32_t buffer);
  // The buffer a device records into, from its Begin up to its End (0 when none).
  uint32_t recording_of(uint32_t device);

  // Runs `buffer` from `start`, the running device's state after the run's first sends, and `select_low`, the
  // run's r5. `out(command, state)` gets each call that runs, in order, with the state it draws with (compose of
  // the command's state over the state the list runs from).
  template <class Out>
  RunResult run(uint32_t buffer, const bf::device::State& start, uint32_t select_low, Out&& out) {
    RunResult result;
    List* list = find(buffer);
    if (!list) return result;
    result.found = true;
    std::lock_guard<std::recursive_mutex> hold(list->mutex);
    result.ended = list->ended;
    ++list->runs_of_recording;
    const uint64_t select = list->predicated ? (kBinAll & ~0xFFFFFFFFull) | select_low : kBinAll;
    walk(*list, start, select, 0, result, out);
    return result;
  }

  // After the run of `buffer` on a device that records nothing: the running state's sent words and the masks the
  // device has then (the buffer's persisted ones kept, every other one dirty). False when the buffer has no list
  // that ended; then the sent words are left and the masks are all dirty.
  bool finish_run(uint32_t buffer, bf::device::Sent& running, Masks& masks);

  // Counts for the report.
  size_t lists() const;
  size_t commands_held() const;

 private:
  template <class Out>
  void walk(List& list, const bf::device::State& base, uint64_t select, uint32_t depth, RunResult& result,
            Out& out) {
    auto composed = std::make_unique<bf::device::State>();
    for (const Command& command : list.commands) {
      if (command.kind == Command::Kind::kRun) {
        if (depth + 1 >= kDepth) {
          ++result.too_deep;
          continue;
        }
        List* inner = find(command.inner);
        if (!inner) {
          ++result.inner_missing;
          continue;
        }
        ++result.inner_runs;
        std::lock_guard<std::recursive_mutex> hold(inner->mutex);
        auto inner_base = std::make_unique<bf::device::State>();
        compose(*inner_base, *command.state, base);
        // A recording device sends no bin select for the buffer it runs (0x82177CF8 tests bit 7 of +10940), so
        // the inner list runs with the select of the outer run.
        walk(*inner, *inner_base, select, depth + 1, result, out);
        continue;
      }
      if (command.predicated && !(command.bin_mask & select)) {
        ++result.skipped;
        continue;
      }
      ++result.executed;
      compose(*composed, *command.state, base);
      out(command, static_cast<const bf::device::State&>(*composed));
    }
  }

  mutable std::mutex mutex_;  // the maps
  std::unordered_map<uint32_t, std::unique_ptr<List>> lists_;
  std::unordered_map<uint32_t, uint32_t> recording_;  // device to buffer
};

// The first sends of a run: the dirty kept data the buffer inherits. `device_masks` are the running device's.
Masks first_sends(const Masks& device_masks, const Masks& inherited);
// The running device's masks after those sends: each group that had any is cleared (0x82177CF8's flush).
Masks after_first_sends(const Masks& device_masks, const Masks& first);

}  // namespace bf::render::cmdbuf
