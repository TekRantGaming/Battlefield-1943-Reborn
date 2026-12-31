// The test of the command lists (task T-0044, port/renderer/cmdbuf/src).
//
// The reference is a model of what the GPU does with the original's packets, written from the decompiled library
// (src/d3d/c1092) and the SDK's command processor (bin mask and select, its command_processor.cpp): a recording is a
// stream of register writes, bin mask writes, draws and calls of other buffers, and a run executes the stream on
// the running device's registers. Each draw sees the registers as they are at that point of the stream. Our lists
// keep the recording device's state after each call instead, with the words it did not send unknown, and compose it
// over the running state. For random recordings on several threads, nested runs and predication, every draw must
// get the same words in both, in the same order, and the registers after a run must be equal.
//
// Usage: test_command_lists [seed] [rounds]
#include <cstdio>
#include <cstdlib>
#include <random>
#include <thread>
#include <vector>

#include "../src/command_lists.h"

namespace {

using bf::device::Sent;
using bf::device::State;
using bf::device::kUnsent;
using namespace bf::render::cmdbuf;

int g_failures = 0;
uint64_t g_checks = 0;

void expect(bool good, const char* what, uint32_t round) {
  ++g_checks;
  if (good) return;
  if (++g_failures <= 20) std::printf("FAIL round %u: %s\n", round, what);
}

// A word of Sent by one number: fetch, then constants, then bools and loops, then clip planes.
constexpr uint32_t kWords = 6 * 32 + 8 * 256 + 40 + 24;
uint32_t& word(Sent& s, uint32_t k) {
  if (k < s.fetch.size()) return s.fetch[k];
  k -= uint32_t(s.fetch.size());
  if (k < s.constants.size()) return s.constants[k];
  k -= uint32_t(s.constants.size());
  if (k < s.bool_loop.size()) return s.bool_loop[k];
  return s.clip_plane[k - uint32_t(s.bool_loop.size())];
}

bool same(const Sent& a, const Sent& b) {
  return a.fetch == b.fetch && a.constants == b.constants && a.bool_loop == b.bool_loop &&
         a.clip_plane == b.clip_plane;
}

struct Packet {
  enum Kind { kSend, kDraw, kPredicate, kCall } kind;
  uint32_t a = 0, b = 0;  // kSend: word and value; kDraw: id and predicate bit; kPredicate: low and high; kCall: buffer
};

constexpr uint32_t kBuffers = 6;  // 4 and 5 run nothing, 2 and 3 may run 4 and 5, 0 and 1 may run 2 and 3
constexpr uint32_t kBufferBase = 0x40010000;
constexpr uint32_t kDeviceBase = 0x70000000;
uint32_t buffer_address(uint32_t i) { return kBufferBase + 0x100 * i; }
uint32_t device_address(uint32_t i) { return kDeviceBase + 0x10000 * i; }

struct Stream {
  std::vector<Packet> packets;
  bool predicated = false;
};

// What the recording device of one buffer does, through our lists, and the same calls as packets.
void record(CommandLists& lists, uint32_t index, Stream& stream, const std::vector<uint32_t>& words, uint32_t seed,
            uint32_t round, uint32_t& next_id, bool nested) {
  std::mt19937 rng(seed * 7919u + round * 131u + index);
  const uint32_t buffer = buffer_address(index), device = device_address(index);
  stream = Stream();
  lists.begin(buffer, device, Masks{}, Masks{});
  State rec;
  rec.device = device;
  bf::device::start_recording(rec.sent);
  bool predicate = false;
  uint64_t mask = kBinAll;
  const uint32_t steps = 1 + rng() % 40;
  for (uint32_t s = 0; s < steps; ++s) {
    const uint32_t pick = rng() % 100;
    if (pick < 50) {
      const uint32_t k = words[rng() % words.size()];
      uint32_t value = rng();
      if (value == kUnsent) value ^= 1;
      word(rec.sent, k) = value;
      stream.packets.push_back({Packet::kSend, k, value});
    } else if (pick < 85) {
      const uint32_t id = next_id++;
      Command c;
      c.state = std::make_shared<const State>(rec);
      c.predicated = predicate;
      c.bin_mask = mask;
      c.payload = std::make_shared<const uint32_t>(id);
      expect(lists.append(buffer, std::move(c)), "append while recording", round);
      stream.packets.push_back({Packet::kDraw, id, predicate ? 1u : 0u});
    } else if (pick < 93) {
      // SetCommandBufferPredication 0x82177B58: (0, 0) ends the predication, any other pair sets the mask.
      const uint32_t low = (rng() % 3) ? rng() : 0, high = (rng() % 3) ? rng() : 0;
      stream.predicated = true;
      if (!low && !high) {
        predicate = false;
        mask = kBinAll;
      } else {
        predicate = true;
        mask = uint64_t(high) << 32 | low;
      }
      stream.packets.push_back({Packet::kPredicate, low, high});
    } else if (nested && index < 4) {
      const uint32_t inner = (index < 2 ? 2 : 4) + rng() % 2;
      Command c;
      c.kind = Command::Kind::kRun;
      c.state = std::make_shared<const State>(rec);
      c.inner = buffer_address(inner);
      c.select = rng();
      expect(lists.append(buffer, std::move(c)), "append a run", round);
      // The recording device's words after the inner run: what the inner recording sent last.
      if (List* list = lists.find(buffer_address(inner))) bf::device::apply_recording(rec.sent, list->last_sent);
      stream.packets.push_back({Packet::kCall, buffer_address(inner), 0});
    }
  }
  expect(lists.recording_of(device) == buffer, "recording_of while recording", round);
  expect(lists.end(buffer, rec.sent, stream.predicated), "end", round);
  expect(lists.recording_of(device) == 0, "recording_of after end", round);
  Command late;
  late.state = std::make_shared<const State>(rec);
  expect(!lists.append(buffer, std::move(late)), "no append after end", round);
}

struct Drawn {
  uint32_t id;
  Sent sent;
};

// The GPU: the packets of a buffer on the registers, calls of other buffers inside, bin mask and select as the SDK.
void execute(const Stream* streams, uint32_t index, Sent& registers, uint64_t& mask, uint64_t select,
             std::vector<Drawn>& drawn, uint32_t depth) {
  bool predicate = false;
  for (const Packet& p : streams[index].packets) {
    switch (p.kind) {
      case Packet::kSend:
        word(registers, p.a) = p.b;
        break;
      case Packet::kDraw:
        if (!p.b || (mask & select)) drawn.push_back({p.a, registers});
        break;
      case Packet::kPredicate:
        predicate = p.a || p.b;
        mask = predicate ? uint64_t(p.b) << 32 | p.a : kBinAll;
        break;
      case Packet::kCall: {
        const uint32_t inner = (p.a - kBufferBase) / 0x100;
        const uint64_t outer_mask = mask;
        if (depth < 8) execute(streams, inner, registers, mask, select, drawn, depth + 1);
        // 0x82177CF8 sends the running device's bin mask again after a predicated buffer.
        if (streams[inner].predicated) mask = outer_mask;
        break;
      }
    }
  }
  (void)predicate;
}

void run_round(uint32_t seed, uint32_t round) {
  std::mt19937 rng(seed * 1000003u + round);
  std::vector<uint32_t> words;
  const uint32_t count = 1 + rng() % 64;
  for (uint32_t i = 0; i < count; ++i) words.push_back(rng() % kWords);

  CommandLists lists;
  Stream streams[kBuffers];
  uint32_t ids[kBuffers];
  // The leaves first, then the buffers that run them: the inner buffers stay as they are until the outer ones ran.
  // Each level is recorded by threads of its own, as the engine's jobs do.
  const bool nested = rng() % 2;
  const int levels[3][2] = {{4, 5}, {2, 3}, {0, 1}};
  for (const auto& level : levels) {
    std::vector<std::thread> threads;
    for (int i : level) {
      ids[i] = 1000000u * uint32_t(i + 1);
      threads.emplace_back([&, i] { record(lists, uint32_t(i), streams[i], words, seed, round, ids[i], nested); });
    }
    for (std::thread& t : threads) t.join();
  }

  for (uint32_t top = 0; top < kBuffers; ++top) {
    State start;
    start.device = 0x7F000000;
    for (uint32_t k = 0; k < kWords; ++k) {
      uint32_t value = rng();
      if (value == kUnsent) value ^= 1;
      word(start.sent, k) = value;
    }
    const uint32_t select_low = (rng() % 4) ? rng() : 0;

    // The model.
    Sent registers = start.sent;
    uint64_t mask = kBinAll;
    const uint64_t select = streams[top].predicated ? select_low : kBinAll;
    std::vector<Drawn> expected;
    execute(streams, top, registers, mask, select, expected, 0);

    // Ours.
    std::vector<Drawn> got;
    const RunResult result = lists.run(buffer_address(top), start, select_low, [&](const Command& c, const State& s) {
      got.push_back({*static_cast<const uint32_t*>(c.payload.get()), s.sent});
    });
    expect(result.found && result.ended, "the list is there and ended", round);
    expect(result.executed == got.size(), "executed counts the calls handed out", round);
    expect(got.size() == expected.size(), "as many draws as the model", round);
    for (size_t i = 0; i < got.size() && i < expected.size(); ++i) {
      expect(got[i].id == expected[i].id, "the same draw in the same place", round);
      expect(same(got[i].sent, expected[i].sent), "the words a draw sees", round);
    }
    Sent after = start.sent;
    Masks masks;
    expect(lists.finish_run(buffer_address(top), after, masks), "finish_run of an ended list", round);
    expect(same(after, registers), "the words after the run", round);
    expect(masks_equal(masks, masks_not(Masks{})), "every mask dirty after a run with nothing persisted", round);
  }
}

// The masks of a run, against 0x82177CF8 as decompiled (src/d3d/c1092/command_buffer_run.cpp, dirty_state.h).
void masks_round(uint32_t seed, uint32_t round) {
  std::mt19937_64 rng(seed * 31337u + round);
  auto random_masks = [&] {
    Masks m;
    for (uint64_t* w : {&m.vertex, &m.pixel, &m.state, &m.fetch, &m.misc}) *w = (rng() % 4) ? rng() : 0;
    return m;
  };
  const Masks device = random_masks(), inherited = random_masks(), persisted = random_masks();
  const Masks first = first_sends(device, inherited);
  // flush_dirty: each group's value is the buffer's mask and the device's; a group with any is sent and cleared.
  const uint64_t d[5] = {device.vertex, device.pixel, device.state, device.fetch, device.misc};
  const uint64_t b[5] = {inherited.vertex, inherited.pixel, inherited.state, inherited.fetch, inherited.misc};
  uint64_t cleared[5];
  for (int g = 0; g < 5; ++g) cleared[g] = (b[g] & d[g]) ? 0 : d[g];
  const Masks after = after_first_sends(device, first);
  expect(after.vertex == cleared[0] && after.pixel == cleared[1] && after.state == cleared[2] &&
             after.fetch == cleared[3] && after.misc == cleared[4],
         "the masks after the first sends", round);

  // The end of the run: device->dirty.group[i] = ~buffer->persisted.group[i].
  CommandLists lists;
  lists.begin(buffer_address(0), device_address(0), inherited, persisted);
  Sent sent{};
  bf::device::start_recording(sent);
  lists.end(buffer_address(0), sent, false);
  Sent running{};
  Masks end;
  lists.finish_run(buffer_address(0), running, end);
  expect(masks_equal(end, masks_not(persisted)), "the masks after the run", round);
  Sent zero{};
  expect(same(running, zero), "a recording that sent nothing leaves the words", round);

  // Masks in guest memory: big endian, five double words.
  std::vector<uint8_t> memory(64);
  bf::device::Guest guest(memory.data() - 0x1000, 0);
  store_masks(guest, 0x1000, device);
  expect(masks_equal(load_masks(guest, 0x1000), device), "masks stored and loaded", round);
  expect(memory[0] == uint8_t(device.vertex >> 56) && memory[39] == uint8_t(device.misc),
         "masks are big endian in the device's order", round);
}

// A buffer begun again loses its old commands, keeps its count of recordings; a run of an unknown buffer finds none.
void lifecycle_checks() {
  CommandLists lists;
  const uint32_t buffer = buffer_address(1), device = device_address(1);
  State s;
  bf::device::start_recording(s.sent);
  lists.begin(buffer, device, Masks{}, Masks{});
  Command c;
  c.state = std::make_shared<const State>(s);
  c.payload = std::make_shared<const uint32_t>(7);
  expect(lists.append(buffer, std::move(c)), "append", 0);
  lists.end(buffer, s.sent, false);
  lists.begin(buffer, device, Masks{}, Masks{});
  List* list = lists.find(buffer);
  expect(list && list->commands.empty() && list->recordings == 2 && list->open && !list->ended, "begin again", 0);
  State start;
  uint32_t n = 0;
  const RunResult unended = lists.run(buffer, start, 0, [&](const Command&, const State&) { ++n; });
  expect(unended.found && !unended.ended && n == 0, "a run before the end", 0);
  const RunResult none = lists.run(buffer_address(5), start, 0, [&](const Command&, const State&) { ++n; });
  expect(!none.found && n == 0, "a run of a buffer with no list", 0);
  Sent running{};
  Masks masks;
  expect(!lists.finish_run(buffer_address(5), running, masks) && masks_equal(masks, masks_not(Masks{})), "finish of no list", 0);
  expect(!lists.end(buffer_address(5), s.sent, false), "end of no list", 0);
  expect(lists.lists() == 1, "one list held", 0);
}

}  // namespace

int main(int argc, char** argv) {
  const uint32_t seed = argc > 1 ? uint32_t(std::strtoul(argv[1], nullptr, 10)) : 1;
  const uint32_t rounds = argc > 2 ? uint32_t(std::strtoul(argv[2], nullptr, 10)) : 2000;
  lifecycle_checks();
  for (uint32_t r = 0; r < rounds; ++r) {
    run_round(seed, r);
    masks_round(seed, r);
  }
  std::printf("test_command_lists seed %u: %u rounds, %llu checks, %d failures\n", seed, rounds,
              (unsigned long long)g_checks, g_failures);
  return g_failures ? 1 : 0;
}
