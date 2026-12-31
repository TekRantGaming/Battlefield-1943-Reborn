// The differential test of the native device (task T-0040). It is built by differential.py next to the
// recompiler's bodies of the original functions, which stay in the ignored build folder.
//
// Five sides get the same random calls on the same random memory:
//   original   the recompiled functions
//   bridge     ours with the mirror on: the whole device and every object must equal the original's
//   predict    ours into an overlay on the original's memory before the call: the same, as the observer uses it
//   native     ours with no mirror and no packets: the kept fields and the state must equal the original's
//   mirror     ours with the mirror and no packets: the whole device but the fields of packets must equal the original's
// At each draw the state that ours prepares must equal what the library's draw sends and leaves in the device.
#ifdef _WIN32
#include <windows.h>
#else
#include <signal.h>
#include <sys/mman.h>
#endif

#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <string>

#include "../src/constants.h"
#include "../src/draw_state.h"
#include "../src/entries.h"
#include "../src/lifecycle.h"
#include "rexmin.h"

using namespace bf::device;

using GuestFunction = void (*)(PPCContext&, uint8_t*);
struct Original {
  uint32_t address;
  GuestFunction run;
};
// differential.py writes this table.
extern const Original g_originals[];
extern const unsigned g_original_count;

namespace {

constexpr uint32_t kImage = 0x82000000, kImageBytes = 0x00DB0000;
constexpr uint32_t kArena = 0xA0000000, kArenaBytes = 0x01000000;
constexpr uint32_t kDevice = kArena + 0x10000;
constexpr uint32_t kObjects = kArena + 0x20000, kObjectsBytes = 0x20000;
constexpr uint32_t kSurfaces = kObjects, kTextures = kObjects + 0x1000, kBuffers = kObjects + 0x2000;
constexpr uint32_t kVertexShaders = kObjects + 0x4000, kPixelShaders = kObjects + 0x10000;
constexpr uint32_t kRecords = kArena + 0x60000, kRecordsBytes = 0x20000;
constexpr uint32_t kDrawRecords = kArena + 0x80000;
constexpr uint32_t kData = kArena + 0xC0000, kDataBytes = 0x4000;
constexpr uint32_t kDepthPlaces = kArena + 0xD0000;
constexpr uint32_t kPackets = kArena + 0x100000, kPacketsEnd = kArena + 0x800000;
constexpr uint32_t kMicrocode = kArena + 0x900000, kMicrocodeBytes = 0x10000;
constexpr uint32_t kHeap = kArena + 0xA00000;
constexpr uint32_t kStack = kArena + 0xF00000;
constexpr uint32_t kObjectCount = 4;
constexpr uint32_t kFallbackBlock = 16728;  // of the original's device: where its packets go when nothing else is there

struct Random {
  uint64_t s;
  uint64_t next() {
    s ^= s << 13;
    s ^= s >> 7;
    s ^= s << 17;
    return s;
  }
  uint32_t word() { return uint32_t(next() >> 16); }
  uint32_t below(uint32_t n) { return word() % n; }
  bool one_in(uint32_t n) { return below(n) == 0; }
  uint32_t value() {
    static constexpr uint32_t kEdge[] = {0, 1, 2, 3, 4, 5, 7, 8, 15, 16, 0xFF, 0xFFFF, 0x7FFFFFFF, 0x80000000u,
                                         0xFFFFFFFFu, 0x3F800000, 0xBF800000u, 0x7F800000, 0xFF800000u, 0x7FC00001,
                                         0x7FA00001, 0x00000001, 0x4F000000, 0xCF000000u, 0x5F000000};
    switch (below(5)) {
      case 0: return kEdge[below(sizeof(kEdge) / 4)];
      case 1: return below(16);
      case 2: return std::bit_cast<uint32_t>(float(int32_t(below(200000)) - 100000) / 64.0f);
      default: return word();
    }
  }
};

void report(const char* what, const std::string& where);

// One side's memory, 4 GB of address space.
struct Memory {
  uint8_t* base = nullptr;
  uint32_t heap = kHeap;
  uint32_t cursor_grows = 0;
  int held = 0;  // blocks of the allocator that nobody gave back

  void start(const std::vector<uint8_t>& image) {
#ifdef _WIN32
    base = static_cast<uint8_t*>(VirtualAlloc(nullptr, 0x100010000ull, MEM_RESERVE, PAGE_NOACCESS));
    const auto open = [&](uint32_t at, uint32_t bytes) { return VirtualAlloc(base + at, bytes, MEM_COMMIT, PAGE_READWRITE) != nullptr; };
#else
    void* const all = mmap(nullptr, 0x100010000ull, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    base = all == MAP_FAILED ? nullptr : static_cast<uint8_t*>(all);
    const auto open = [&](uint32_t at, uint32_t bytes) { return mprotect(base + at, bytes, PROT_READ | PROT_WRITE) == 0; };
#endif
    if (!base || !open(kImage, kImageBytes) || !open(kArena, kArenaBytes)) {
      std::puts("no memory");
      std::exit(2);
    }
    std::memcpy(base + kImage, image.data(), image.size() < kImageBytes ? image.size() : kImageBytes);
  }
  Guest guest(Overlay* overlay = nullptr) const { return Guest(base, overlay); }
  uint32_t load(uint32_t a) const { return guest().load32(a); }
  void store(uint32_t a, uint32_t v) const { guest().store32(a, v); }
};

// What the library sent to the GPU, as far as the native device models it.
struct Sends {
  Sent sent;
  uint32_t scanned = kPackets;

  void scan(const Memory& m, uint32_t written) {
    uint32_t at = scanned;
    if (written + 4 < at) return;
    while (at < written + 4) {
      const uint32_t header = m.load(at);
      at += 4;
      const uint32_t kind = header >> 30, count = ((header >> 16) & 0x3FFF) + 1;
      if (!header || kind == 2) continue;
      if (kind == 1) {
        at += 8;
        continue;
      }
      if (kind == 3) {
        const uint32_t op = (header >> 8) & 0x7F;
        if (op == 0x2F) {
          const uint32_t from = 0xA0000000u | (m.load(at) & 0x1FFFFFFF);
          const uint32_t first = m.load(at + 4) & 0x7FF, size = m.load(at + 8) & 0xFFF;
          for (uint32_t i = 0; i < size && first + i < sent.constants.size(); ++i) {
            sent.constants[first + i] = m.load(from + 4 * i);
          }
        } else if (op == 0x2D && count > 1) {
          const uint32_t tag = m.load(at), type = (tag >> 16) & 0xFF, first = tag & 0x7FF;
          for (uint32_t i = 0; i + 1 < count; ++i) {
            const uint32_t value = m.load(at + 4 + 4 * i);
            if (type == 0 && first + i < sent.constants.size()) sent.constants[first + i] = value;
            if (type == 2 && first + i < kBoolLoopWords) sent.bool_loop[first + i] = value;
          }
        }
      }
      at += 4 * count;
    }
    scanned = written + 4;
  }
};

Memory g_original, g_bridge, g_native, g_mirror;
Sends g_sends;
const Memory* g_running = nullptr;
const char* g_step = "start";
uint64_t g_failures = 0, g_faults = 0, g_compared = 0;

GuestFunction original(uint32_t address) {
  static std::map<uint32_t, GuestFunction> table;
  if (table.empty()) {
    for (unsigned i = 0; i < g_original_count; ++i) table[g_originals[i].address] = g_originals[i].run;
  }
  auto found = table.find(address);
  return found == table.end() ? nullptr : found->second;
}

uint64_t run_guest(const Memory& m, uint32_t address, const Args& a, uint32_t stack = kStack) {
  GuestFunction f = original(address);
  if (!f) {
    std::printf("no original at %08X\n", address);
    std::exit(2);
  }
  PPCContext ctx{};
  ctx.fpscr.csr = ctx.fpscr.getcsr();
  ctx.r1.u64 = stack;
  ctx.r3.u64 = a.r[0];
  ctx.r4.u64 = a.r[1];
  ctx.r5.u64 = a.r[2];
  ctx.r6.u64 = a.r[3];
  ctx.r7.u64 = a.r[4];
  ctx.r8.u64 = a.r[5];
  ctx.r9.u64 = a.r[6];
  ctx.r10.u64 = a.r[7];
  const Memory* before = g_running;
  g_running = &m;
  f(ctx, m.base);
  g_running = before;
  return ctx.r3.u64;
}

// Where the library's packets go.
void give_packets(const Memory& m, uint32_t device) {
  m.store(device + at::kWritePointer, kPackets - 4);
  m.store(device + 52, kPacketsEnd);
  m.store(device + 56, kPacketsEnd - 0x10000);
}

struct Side final : Host {
  Memory* memory;
  State state;
  bool packets;  // the library's own packet writers run on this side

  explicit Side(Memory* m, bool writes_packets = false) : memory(m), packets(writes_packets) {}
  uint64_t call(uint32_t address, const uint32_t* args, uint32_t count) override {
    Args a;
    for (uint32_t i = 0; i < count && i < 8; ++i) a.r[i] = args[i];
    return run_guest(*memory, address, a, kStack - 0x8000);
  }
  State& created(uint32_t device) override {
    state.device = device;
    state.reset();
    if (packets) give_packets(*memory, device);
    return state;
  }
  void fault(uint32_t) override { ++g_faults; }
};

void report(const char* what, const std::string& where) {
  if (++g_failures <= 40) std::printf("differs: %s: %s\n", what, where.c_str());
}

std::string place(uint32_t address, uint32_t ours, uint32_t theirs) {
  char text[96];
  if (address >= kDevice && address < kDevice + at::kDeviceBytes) {
    std::snprintf(text, sizeof(text), "device+%u ours %08X original %08X", address - kDevice, ours, theirs);
  } else {
    std::snprintf(text, sizeof(text), "%08X ours %08X original %08X", address, ours, theirs);
  }
  return text;
}

using Skip = std::function<bool(uint32_t)>;

bool same(const char* what, const uint8_t* ours, const uint8_t* theirs, uint32_t address, uint32_t size,
          const Skip& skip) {
  if (std::memcmp(ours, theirs, size) == 0) return true;
  bool equal = true;
  for (uint32_t i = 0; i < size; ++i) {
    if (ours[i] == theirs[i] || skip(address + i)) continue;
    if (equal) {
      const uint32_t w = i & ~3u;
      uint32_t x, y;
      std::memcpy(&x, ours + w, 4);
      std::memcpy(&y, theirs + w, 4);
      report(what, place(address + w, Guest::swap(x), Guest::swap(y)));
    }
    equal = false;
  }
  return equal;
}

// The write pointer and the room of the packets, which no side but the original's and the bridge's has.
bool packet_fields(uint32_t address) { return address - kDevice >= 48 && address - kDevice < 60; }

// What a draw of the library's leaves in the device beside the native state: its packets, the program registers that it
// makes from the shaders (+10528 to +10540; draw/src/programs.h makes ours), what only its packets need (+12708, bits of
// +10941 to +10943, the records of tiles) and the vertex patcher's bytes.
bool draw_fields(uint32_t address) {
  const uint32_t in = address - kDevice;
  return (in >= 48 && in < 60) || (in >= 10528 && in < 10540) || (in >= 11840 && in < 11856) ||
         (in >= 12536 && in < 12552) || (in >= 10941 && in <= at::kFlags3) || (in >= 12708 && in < 12712) ||
         (in >= 13256 && in < 13268) || (in >= at::kRecordCursor && in < at::kRecordCursor + 8) ||
         (in >= at::kBuiltInDeclaration + 72 && in < at::kBuiltInDeclaration + 76);
}

// The junk byte of the built in declaration (docs/notes/c1087.md).
bool junk(uint32_t address) { return address == kDevice + at::kBuiltInDeclaration + 72 + 3; }

// The library's draw puts the fence into the program block of a vertex shader that it loads (T-0043 and T-0045).
bool draw_fence(uint32_t address) {
  const uint32_t in = address - kVertexShaders;
  if (in >= 0x3000 * kObjectCount) return false;
  const uint32_t at = in % 0x3000;
  return at - 64 < 4 || at - 480 < 4;
}

// What the native side keeps in guest memory.
bool kept(uint32_t offset) {
  return offset < 48 || (offset >= at::kReferences && offset < 1032) ||
         (offset >= at::kFetchConstants && offset < at::kBoolLoopConstants + 4 * kBoolLoopWords) ||
         (offset >= at::kOwnerThread && offset < at::kSystemProcess + 4) ||
         (offset >= at::kBlockCallback && offset < at::kBlockCallback + 4) ||
         (offset >= at::kSwapCallback && offset < at::kSwapCallback + 4) ||
         (offset >= at::kRecordCursor && offset < at::kRecordCursor + 8) || (offset >= 13520 && offset < 13524);
}

void same_state(const char* what, const State& state, const Memory& m) {
  visit_values(state, [&](uint32_t offset, auto value, uint32_t size) {
    const uint32_t original = size == 1 ? m.guest().load8(kDevice + offset) : m.load(kDevice + offset);
    if (uint32_t(value) != original) report(what, place(kDevice + offset, uint32_t(value), original));
  });
  const Guest g = m.guest();
  if (state.early_depth_allowed != bool(g.load8(kDevice + at::kFlags2) & 0x20)) report(what, "early depth allowed");
  if (state.color_format_off_for_depth_only != bool(g.load8(kDevice + at::kFlags3) & 8)) report(what, "format flag");
}

template <class T>
void same_list(const char* what, const T& ours, const T& theirs) {
  for (size_t i = 0; i < ours.size(); ++i) {
    if (ours[i] == theirs[i]) continue;
    char text[96];
    std::snprintf(text, sizeof(text), "[%u] ours %08X original %08X", unsigned(i), ours[i], theirs[i]);
    return report(what, text);
  }
}

uint32_t object(Random& r, uint32_t base, uint32_t step, bool or_null = true) {
  return or_null && r.one_in(4) ? 0 : base + step * r.below(kObjectCount);
}

uint32_t surface(Random& r) { return object(r, kSurfaces, 0x100); }
uint32_t texture(Random& r) { return object(r, kTextures, 0x100); }
uint32_t buffer(Random& r) { return object(r, kBuffers, 0x100); }
uint32_t vertex_shader(Random& r, bool or_null = true) { return object(r, kVertexShaders, 0x3000, or_null); }
uint32_t pixel_shader(Random& r) { return object(r, kPixelShaders, 0x3000); }

// A table of a shader: literals, copied words, words under masks.
void shader_table(Random& r, const Memory& m, uint32_t list) {
  uint32_t at = list + 20;
  auto record = [&](uint32_t first, uint32_t count) {
    m.store(at, (first << 16) | count);
    at += 4;
  };
  for (uint32_t i = r.below(3); i; --i) {
    const uint32_t vectors = 1 + r.below(3);
    record(r.below(512 - vectors), 4 * vectors);
    m.store(at, 16 * r.below(0x800));
    at += 4;
  }
  record(0, 0);
  for (uint32_t i = r.below(3); i; --i) {
    const uint32_t count = 1 + r.below(3);
    record(8960 + 4 * r.below(kBoolLoopWords - count), count);
    for (uint32_t k = 0; k < count; ++k) m.store(at + 4 * k, r.value());
    at += 4 * count;
  }
  record(0, 0);
  for (uint32_t i = r.below(3); i; --i) {
    const uint32_t count = 1 + r.below(2);
    record(8960 + 4 * r.below(kBoolLoopWords - count), 2 * count);
    for (uint32_t k = 0; k < 2 * count; ++k) m.store(at + 4 * k, r.word());
    at += 8 * count;
  }
  m.store(list + 16, at - (list + 20));
}

// A program header at `header` of a shader object, with two variants.
void shader_program(Random& r, const Memory& m, uint32_t shader, uint32_t header) {
  m.store(header, (r.word() & ~0x10u) | (r.one_in(2) ? 0x20 : 0));
  for (uint32_t entry = 0; entry < 2; ++entry) {
    const uint32_t list = header + 0x200 + 0x100 * entry;
    m.store(header + 20 + 8 * entry, r.one_in(4) ? 0 : list - header);
    shader_table(r, m, list);
    const uint32_t variant = 0x1000 + 0x400 * entry;
    m.store(header + 24 + 8 * entry, variant);
    const uint32_t program = shader + variant + (header - shader);
    m.store(program, 16 * r.below(0x400));
    m.store(program + 4, 4 * (1 + r.below(64)));
    if (r.one_in(2)) m.store(program + 16, 0);
    static constexpr uint32_t kLink[] = {0, 1, 2, 3, 0x20000, 0x40000, 0x40001, 0x200};
    if (!r.one_in(5)) m.store(program + 20, kLink[r.below(8)]);
  }
}

void random_device(Random& r, const Memory& m) {
  auto set = [&](uint32_t offset, uint32_t value) { m.store(kDevice + offset, value); };
  auto set8 = [&](uint32_t offset, uint32_t value) { m.guest().store8(kDevice + offset, uint8_t(value)); };
  for (uint32_t i = 0; i < 4; ++i) set(12448 + 4 * i, surface(r));
  set(12464, surface(r));
  set(12444, buffer(r));
  for (uint32_t i = 0; i < kStreams; ++i) set(12468 + 4 * i, buffer(r));
  for (uint32_t i = 0; i < kSamplers; ++i) set(12552 + 4 * i, texture(r));
  set(12704, vertex_shader(r));
  set(12700, pixel_shader(r));
  for (uint32_t i = 0; i < 2; ++i) set(i ? at::kOwnBackBuffer : at::kOwnDepthSurface, surface(r));
  for (uint32_t i = 0; i < 5; ++i) set(at::kTiledSurfaces + 4 * i, surface(r));
  for (uint32_t i = 0; i < kSamplers; ++i) set8(11932 + i, r.below(17));
  set(at::kFence, r.one_in(2) ? 0 : r.word() | 1);
  set(at::kWritePointer, kPackets - 4);
  set(52, kPacketsEnd);
  set(56, kPacketsEnd - 0x10000);
  set(at::kRecordCursor, kRecords);
  set(at::kRecordLimit, r.one_in(20) ? kRecords : kRecords + kRecordsBytes / 2);
  set(13256, kDrawRecords);  // the records of draws for each tile
  set(13260, kDrawRecords + 0x20000);
  set(at::kPredicatedBuffer, 1);
  set(13516, kRecords + kRecordsBytes - 0x200);  // the command buffer that a first block is hung into
  set(13520, 0);  // no block before
  set(kFallbackBlock, kRecords + kRecordsBytes - 0x1000);
  set(at::kPredicatedPackets, r.one_in(4) ? 1 : 0);
  set(12756, 1 + r.below(3));  // 0 tiles make 0x82178668 read an unwritten stack word
  set8(at::kDrawFlagsIndex, r.one_in(8) ? r.below(8) : 0);
  set8(10942, r.word() & 0x3F);  // bits 6 and 7 are the vertex patcher's
  // The format flag is only ever set for a target 0 that is there.
  if (!m.load(kDevice + 12448)) set8(at::kFlags3, r.word() & 0xF7);
}

void random_memory(Random& r) {
  const Memory& m = g_original;
  auto fill = [&](uint32_t address, uint32_t size) {
    const bool calm = r.one_in(3);
    for (uint32_t i = 0; i < size; i += 4) m.store(address + i, calm ? r.value() : r.word());
  };
  fill(kDevice, at::kDeviceBytes);
  fill(kObjects, kObjectsBytes);
  fill(kData, kDataBytes);
  fill(kMicrocode, kMicrocodeBytes);
  std::memset(m.base + kRecords, 0, kRecordsBytes);
  for (uint32_t n = 0; n < kObjectCount; ++n) {
    const uint32_t s = kSurfaces + 0x100 * n, t = kTextures + 0x100 * n, b = kBuffers + 0x100 * n;
    m.store(s, (r.word() & ~0xFu) | 5);
    if (r.one_in(2)) m.store(s + 36, (r.below(2048) << 18) | (r.below(2048) << 3));
    m.store(t, (r.word() & ~0xFu) | (r.one_in(2) ? 4 : 3));
    m.store(t + 4, r.below(3));
    m.store(t + 24, n ? kTextures + 0x100 * (n - 1) : kBuffers);
    m.store(kBuffers, (r.word() & ~0xFu) | 1);
    m.store(b, (r.word() & ~0xFu) | 1);
    const uint32_t vs = kVertexShaders + 0x3000 * n, ps = kPixelShaders + 0x3000 * n;
    m.store(vs + 32, kMicrocode);
    shader_program(r, m, vs, vs + 872);
    m.store(ps + 24, kMicrocode);
    shader_program(r, m, ps, ps + 40);
  }
  random_device(r, m);
}

void copy_memory() {
  for (Memory* to : {&g_bridge, &g_native, &g_mirror}) {
    for (auto [at, size] : {std::pair{kDevice - 128, at::kDeviceBytes + 128}, std::pair{kObjects, kObjectsBytes},
                            std::pair{kRecords, kRecordsBytes}, std::pair{kData, kDataBytes},
                            std::pair{kMicrocode, kMicrocodeBytes}}) {
      std::memcpy(to->base + at, g_original.base + at, size);
    }
  }
}

Args arguments(Random& r, const Entry& e) {
  Args a;
  a.r[0] = kDevice;
  for (int i = 1; i < 8; ++i) a.r[i] = r.value();
  const uint32_t data = kData + 4 * r.below(0x400);
  switch (e.address) {
    case 0x82163A10: a.r[1] = data; break;
    case 0x82163B08: a.r[1] = data; break;
    case 0x82163B88: a.r[1] = buffer(r); break;
    case 0x82163C18:
    case 0x82163C20: a.r[1] = r.below(4), a.r[2] = surface(r); break;
    case 0x82163F70: a.r[1] = surface(r); break;
    case 0x82164248: a.r[1] = r.below(4); break;
    case 0x82164460: a.r[1] = r.below(kClipPlanes), a.r[2] = data; break;
    case 0x821644B0: a.r[1] = r.below(kStreams), a.r[2] = object(r, kBuffers, 0x100, false); break;
    case 0x82172788: {
      const uint32_t sampler = r.below(kSamplers);
      a.r[1] = sampler, a.r[2] = texture(r), a.r[3] = dirty::from_top(sampler + 32);
      break;
    }
    case 0x821763C8: a.r[0] = object(r, kTextures, 0x100, false); break;
    case 0x8217AD60:
    case 0x8217AE38: {
      const uint32_t count = r.one_in(4) ? r.below(120) : r.below(9);
      a.r[1] = r.below(kShaderConstants - count + 1), a.r[2] = kData + r.below(0x1000), a.r[3] = count;
      a.r[4] = r.next();
      break;
    }
    case 0x8217AF10:
    case 0x8217AF70: {
      const uint32_t count = 1 + r.below(20);
      a.r[1] = r.below(128 - count), a.r[2] = data, a.r[3] = count;
      break;
    }
    case 0x8217AFD0:
    case 0x8217B020: {
      const uint32_t count = 1 + r.below(8);
      a.r[1] = r.below(17 - count), a.r[2] = data, a.r[3] = count;
      break;
    }
    case 0x8217B198: a.r[1] = pixel_shader(r); break;
    case 0x8217B540: a.r[1] = vertex_shader(r); break;
    case 0x82180220: {
      const uint32_t type = r.below(2), count = 1 + r.below(8);
      a.r[1] = type, a.r[2] = 256 * type + r.below(kShaderConstants - count), a.r[3] = count;
      // The packet's index and the window of the stage: the engine passes the vector of 512.
      a.r[2] = a.r[2] + (type << 8);
      break;
    }
    case 0x821802A8:
      a.r[1] = vertex_shader(r, false), a.r[2] = pixel_shader(r), a.r[3] = r.one_in(3) ? 0 : data;
      break;
    default:
      if (e.address >= 0x82162FE0 && e.address < 0x821639C0 && e.device_first) {
        a.r[1] = r.below(kSamplers);
        if (e.address == 0x82163428) a.r[2] = r.below(17);
      }
  }
  return a;
}

struct Test {
  Random random;
  Side bridge{&g_bridge, true}, native{&g_native}, predict{&g_original}, mirror{&g_mirror};
  std::vector<uint8_t> before = std::vector<uint8_t>(at::kDeviceBytes);
  std::vector<uint8_t> objects = std::vector<uint8_t>(kObjectsBytes);
  std::vector<uint8_t> predicted = std::vector<uint8_t>(at::kDeviceBytes);
  std::map<uint32_t, uint64_t> runs;

  void begin() {
    random_memory(random);
    copy_memory();
    g_sends = {};
    for (Side* side : {&bridge, &native, &predict, &mirror}) {
      side->memory->heap = kHeap;
      side->memory->cursor_grows = 0;
      side->memory->held = 0;
      side->state = State();
      side->state.device = kDevice;
      adopt(side->state, g_original.guest());
    }
    g_sends.sent = predict.state.sent;
  }

  void write_constants(uint32_t at, uint32_t native_at, uint32_t mirror_at, uint32_t count) {
    for (uint32_t i = 0; i < 4 * count; ++i) {
      const uint32_t value = random.value();
      g_original.store(at + 4 * i, value);
      g_bridge.store(at + 4 * i, value);
      g_native.store(native_at + 4 * i, value);
      g_mirror.store(mirror_at + 4 * i, value);
    }
  }

  void call(const Entry& e) {
    const Args a = arguments(random, e);
    g_step = e.name;
    ++runs[e.address];
    std::memcpy(before.data(), g_original.base + kDevice, before.size());
    std::memcpy(objects.data(), g_original.base + kObjects, objects.size());

    Overlay overlay;
    Guest watched = g_original.guest(&overlay);
    Context pc{predict.state, watched, predict, Mode::kPredict};
    const uint64_t predicted_result = e.run(pc, a);

    const uint64_t theirs = run_guest(g_original, e.address, a);

    Guest bg = g_bridge.guest();
    Context bc{bridge.state, bg, bridge, Mode::kBridge};
    const uint64_t bridged = e.run(bc, a);
    if (e.kind == Kind::kPackets) run_guest(g_bridge, e.address, a);

    Guest ng = g_native.guest();
    Context nc{native.state, ng, native, Mode::kNative};
    const uint64_t ours = e.run(nc, a);

    Guest mg = g_mirror.guest();
    Context mc{mirror.state, mg, mirror, Mode::kMirror};
    const uint64_t mirrored = e.run(mc, a);

    if (e.address == 0x82180220) {
      note_constant_write(predict.state, a.w(1), a.w(2), a.w(3), uint32_t(theirs));
      if (theirs) write_constants(uint32_t(theirs), uint32_t(ours), uint32_t(mirrored), a.w(3));
    }
    const std::string name = e.name;
    if (e.returns == Returns::kWord) {
      if (uint32_t(bridged) != uint32_t(theirs)) report((name + " bridge result").c_str(), "r3");
      if (e.address != 0x82180220) {
        if (uint32_t(ours) != uint32_t(theirs)) report((name + " native result").c_str(), "r3");
        if (uint32_t(mirrored) != uint32_t(theirs)) report((name + " mirror result").c_str(), "r3");
        if (!pc.unpredicted && uint32_t(predicted_result) != uint32_t(theirs)) {
          report((name + " predicted result").c_str(), "r3");
        }
      }
    }

    // The top bit of a record's first word is an unwritten stack word's in the original (docs/notes/c1084.md).
    for (Memory* m : {&g_original, &g_bridge, &g_native, &g_mirror}) {
      for (uint32_t i = 0; i < kRecordsBytes; i += 8) m->base[kRecords + i] &= 0x7F;
    }
    const uint8_t* o = g_original.base;
    same((name + " bridge").c_str(), g_bridge.base + kDevice, o + kDevice, kDevice, at::kDeviceBytes, junk);
    same((name + " bridge").c_str(), g_bridge.base + kObjects, o + kObjects, kObjects, kObjectsBytes, junk);
    same((name + " bridge").c_str(), g_bridge.base + kRecords, o + kRecords, kRecords, kRecordsBytes, junk);
    same((name + " native kept").c_str(), g_native.base + kDevice, o + kDevice, kDevice, at::kDeviceBytes,
         [](uint32_t address) { return !kept(address - kDevice) || packet_fields(address); });
    same((name + " native").c_str(), g_native.base + kObjects, o + kObjects, kObjects, kObjectsBytes, draw_fence);
    same((name + " native").c_str(), g_native.base + kRecords, o + kRecords, kRecords, kRecordsBytes, junk);
    same((name + " mirror").c_str(), g_mirror.base + kDevice, o + kDevice, kDevice, at::kDeviceBytes, draw_fields);
    if ((g_mirror.base[kDevice + at::kFlags2] ^ o[kDevice + at::kFlags2]) & 0x20 ||
        (g_mirror.base[kDevice + at::kFlags3] ^ o[kDevice + at::kFlags3]) & 8) {
      report((name + " mirror").c_str(), "flags");
    }
    same((name + " mirror").c_str(), g_mirror.base + kObjects, o + kObjects, kObjects, kObjectsBytes, draw_fence);
    same((name + " mirror").c_str(), g_mirror.base + kRecords, o + kRecords, kRecords, kRecordsBytes, junk);
    same_state((name + " mirror state").c_str(), mirror.state, g_original);
    same_state((name + " native state").c_str(), native.state, g_original);
    same_state((name + " predicted state").c_str(), predict.state, g_original);
    if (!pc.unpredicted) {
      overlay.apply(kDevice, before.data(), at::kDeviceBytes);
      overlay.apply(kObjects, objects.data(), kObjectsBytes);
      // A prediction also has no write pointer and none of the fields of packets (+10916, +10920).
      same((name + " predicted").c_str(), before.data(), o + kDevice, kDevice, at::kDeviceBytes,
           [](uint32_t address) { return packet_fields(address) || junk(address); });
      same((name + " predicted").c_str(), objects.data(), o + kObjects, kObjects, kObjectsBytes, junk);
    }
    ++g_compared;
  }

  void draw() {
    if (!predict.state.programs.vertex_shader.value) {
      if (const Entry* set = find_entry(0x8217B540)) call(*set);
      if (!predict.state.programs.vertex_shader.value) return;
    }
    g_step = "draw";
    const Guest og = g_original.guest();
    const Masks masks = Masks::load(og, kDevice);
    Overlay overlay;
    Guest watched = g_original.guest(&overlay);
    Context pc{predict.state, watched, predict, Mode::kPredict};
    prepare_draw(pc, masks);
    Guest bg = g_bridge.guest();
    Context bc{bridge.state, bg, bridge, Mode::kBridge};
    prepare_draw(bc, Masks::load(bg, kDevice));
    Guest ng = g_native.guest();
    Context nc{native.state, ng, native, Mode::kNative};
    prepare_draw(nc, Masks::load(ng, kDevice));
    Guest mg = g_mirror.guest();
    Context mc{mirror.state, mg, mirror, Mode::kMirror};
    const Sent sent_before = mirror.state.sent;
    mirror.state.written = {};
    prepare_draw(mc, Masks::load(mg, kDevice));
    same_written(sent_before, mirror.state);

    Args a;
    a.r[0] = kDevice, a.r[1] = 4, a.r[2] = random.below(100), a.r[3] = 3 * (1 + random.below(50));
    g_running = &g_original;
    run_guest(g_original, 0x8217F868, a);
    g_sends.scan(g_original, g_original.load(kDevice + at::kWritePointer));
    run_guest(g_bridge, 0x8217F868, a);
    for (uint32_t i = 0; i < 5; ++i) ng.store64(kDevice + 8 * i, 0);  // T-0041's draw clears the masks
    for (uint32_t i = 0; i < 5; ++i) mg.store64(kDevice + 8 * i, 0);

    same_state("draw native", native.state, g_original);
    same_state("draw predicted", predict.state, g_original);
    same_state("draw mirror", mirror.state, g_original);
    for (const Side* side : {&bridge, &native, &predict, &mirror}) {
      const Sent& s = side->state.sent;
      same_list("draw constants", s.constants, g_sends.sent.constants);
      same_list("draw fetch", s.fetch, g_sends.sent.fetch);
      same_list("draw bool and loop", s.bool_loop, g_sends.sent.bool_loop);
      same_list("draw clip planes", s.clip_plane, g_sends.sent.clip_plane);
    }
    same("draw bridge", g_bridge.base + kDevice, g_original.base + kDevice, kDevice, at::kDeviceBytes, junk);
    same("draw mirror", g_mirror.base + kDevice, g_original.base + kDevice, kDevice, at::kDeviceBytes, draw_fields);
    ++g_compared;
  }

  // Every sent word that a draw's preparation changed is in a group that it named.
  void same_written(const Sent& before_, const State& after) {
    const Sent& now = after.sent;
    const Written& w = after.written;
    for (uint32_t i = 0; i < now.constants.size(); ++i) {
      const uint32_t group = i / 16;
      const uint64_t mask = group < 64 ? w.vertex : w.pixel;
      if (now.constants[i] != before_.constants[i] && !(mask & dirty::from_top(group & 63))) {
        return report("written constants", std::to_string(i));
      }
    }
    for (uint32_t i = 0; i < now.fetch.size(); ++i) {
      if (now.fetch[i] != before_.fetch[i] && !((w.fetch << (i / 6)) & 0x80000000u)) {
        return report("written fetch", std::to_string(i));
      }
    }
    if (now.bool_loop != before_.bool_loop && !w.bool_loop) report("written bool and loop", "");
    if (now.clip_plane != before_.clip_plane && !w.clip_plane) report("written clip planes", "");
  }
};

// CreateDevice of a device that only records, then the state and the device against the original's.
void creation(Test& t) {
  t.begin();
  g_step = "CreateDevice";
  Args a;
  a.r[1] = 2, a.r[3] = t.random.one_in(2) ? 0 : 0x100;
  a.r[4] = kData, a.r[5] = kData + 0x3000;
  for (Memory* m : {&g_original, &g_bridge, &g_native}) m->heap = kDevice - 4;
  const uint64_t theirs = run_guest(g_original, 0x8216B890, a);
  State none;
  for (auto [side, mode] : {std::pair{&t.bridge, Mode::kBridge}, std::pair{&t.native, Mode::kNative}}) {
    Guest g = side->memory->guest();
    Context c{none, g, *side, mode};
    const uint64_t ours = find_entry(0x8216B890)->run(c, a);
    if (uint32_t(ours) != uint32_t(theirs)) report("CreateDevice result", "r3");
  }
  // Only the original's packets need the block to fall back to, and a flag that says there is one. Its defaults write
  // packets here, and ours none.
  same("CreateDevice bridge", g_bridge.base + kDevice, g_original.base + kDevice, kDevice, at::kDeviceBytes,
       [](uint32_t address) {
         const uint32_t in = address - kDevice;
         return junk(address) || packet_fields(address) || in == 10941 ||
                (in >= kFallbackBlock && in < kFallbackBlock + 4);
       });
  same("CreateDevice native kept", g_native.base + kDevice, g_original.base + kDevice, kDevice, at::kDeviceBytes,
       [](uint32_t address) { return !kept(address - kDevice) || packet_fields(address); });
  same_state("CreateDevice native state", t.native.state, g_original);
  same_state("CreateDevice bridge state", t.bridge.state, g_original);
  g_compared += 4;
}

// The start and the end of the device that draws for the program, as the program runs them. The original's start wakes the
// graphics chip and cannot run here: what somebody reads of it is looked at one by one.
void main_device(Test& t) {
  t.begin();
  g_step = "CreateDevice, main";
  const Memory& m = g_mirror;
  Side& side = t.mirror;
  const uint32_t out = kData + 0x3000, variable = kData + 0x3010;
  const uint32_t width = 16 * (1 + t.random.below(40)), height = 8 * (1 + t.random.below(60));
  const bool front = !t.random.one_in(3), back = !t.random.one_in(4), depth = !t.random.one_in(4);
  for (uint32_t i = 0; i < given::kBytes; i += 4) m.store(kData + i, 0);
  m.store(kData + given::kWidth, width);
  m.store(kData + given::kHeight, height);
  m.store(kData + given::kBackFormat, 0x18280186);
  m.store(kData + given::kMakeDepth, depth);
  m.store(kData + given::kDepthFormat, 0x2D200196);
  m.store(kData + given::kNoBackBuffer, !back);
  m.store(kData + given::kNoFrontBuffer, !front);
  m.store(game::kMainDeviceImport, variable);
  g_mirror.heap = kDevice - 4;
  Args a;
  a.r[1] = 1, a.r[4] = kData, a.r[5] = out;
  State none;
  Guest g = m.guest();
  Context c{none, g, side, Mode::kMirror};
  const auto is = [](const char* what, uint32_t ours, uint32_t wanted) {
    if (ours != wanted) report(what, place(0, ours, wanted));
  };
  is("CreateDevice, main: result", uint32_t(find_entry(0x8216B890)->run(c, a)), 0);
  const auto word = [&](uint32_t offset) { return m.load(kDevice + offset); };
  is("the device given back", m.load(out), kDevice);
  is("the kernel's variable", m.load(variable), kDevice);
  is("the next fence", word(at::kFence), 3);
  const uint32_t screen[4] = {1280, 720, 1280, 60};
  for (uint32_t i = 0; i < 4; ++i) is("the screen", word(at::kDisplay + 4 * i), screen[i]);
  for (uint32_t i = 0; i < 10; ++i) is("what is to be sent", word(4 * i), 0xFFFFFFFFu);
  for (uint32_t i = 0; i < at::kCaptureMarkCount; ++i) is("a mark", word(at::kCaptureMarks + 4 * i), 0xFFFFFFFFu);
  for (const uint32_t none_yet : at::kNoneYet) is("none yet", word(none_yet), 0xFFFFFFFFu);
  is("a front buffer", word(at::kOwnFrontBuffer) != 0, front);
  is("a back buffer", word(at::kOwnBackBuffer) != 0, back);
  is("a depth buffer", word(at::kOwnDepthSurface) != 0, depth);
  if (front) is("the front buffer's size", m.load(word(at::kOwnFrontBuffer) + 28 + 8), (height - 1) << 13 | (width - 1));
  is("target 0", side.state.targets.surface.value[0], word(at::kOwnBackBuffer));
  is("the depth target", side.state.targets.surface.value[kDepthSurface], word(at::kOwnDepthSurface));
  same_state("CreateDevice, main: state", side.state, m);

  g_step = "ReleaseDevice, main";
  Context made{side.state, g, side, Mode::kMirror};
  a = {};
  a.r[0] = kDevice;
  is("ReleaseDevice, main: result", uint32_t(find_entry(0x8216B9D0)->run(made, a)), 0);
  is("the kernel's variable after it", m.load(variable), 0);
  is("blocks not given back", uint32_t(m.held), 0);
  g_compared += 2;
}

// Names the call and the guest address of a fault, which is a fault of the test or of ours.
void say_fault(uintptr_t at) {
  for (auto [side, name] : {std::pair{&g_original, "original"}, std::pair{&g_bridge, "bridge"},
                            std::pair{&g_native, "native"}, std::pair{&g_mirror, "mirror"}}) {
    const auto base = uintptr_t(side->base);
    if (at >= base && at - base < 0x100010000ull) {
      std::printf("fault in %s memory at %08X during %s\n", name, unsigned(at - base), g_step);
    }
  }
}
#ifdef _WIN32
LONG CALLBACK on_fault(EXCEPTION_POINTERS* info) {
  if (info->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION) return EXCEPTION_CONTINUE_SEARCH;
  say_fault(uintptr_t(info->ExceptionRecord->ExceptionInformation[1]));
  std::printf("fault during %s at code +%llX\n", g_step,
              (unsigned long long)(uintptr_t(info->ExceptionRecord->ExceptionAddress) -
                                   uintptr_t(GetModuleHandleA(nullptr))));
  std::fflush(stdout);
  return EXCEPTION_CONTINUE_SEARCH;
}
void watch_faults() { AddVectoredExceptionHandler(1, on_fault); }
#else
void on_fault(int, siginfo_t* info, void*) {
  say_fault(uintptr_t(info->si_addr));
  std::printf("fault during %s\n", g_step);
  std::fflush(stdout);  // the fault comes again, and then it ends the program: SA_RESETHAND
}
void watch_faults() {
  struct sigaction action = {};
  action.sa_sigaction = on_fault;
  action.sa_flags = SA_SIGINFO | SA_RESETHAND;
  sigaction(SIGSEGV, &action, nullptr);
}
#endif

// ReleaseDevice of a device that only records: with references left, and as the last one.
void release(Test& t, uint32_t references) {
  t.begin();
  g_step = "ReleaseDevice";
  for (Memory* m : {&g_original, &g_bridge, &g_native}) {
    m->store(kDevice + at::kReferences, references);
    m->guest().store8(kDevice + at::kFlags0, uint8_t(m->guest().load8(kDevice + at::kFlags0) | 0x80));
  }
  Args a;
  a.r[0] = kDevice;
  const uint64_t theirs = run_guest(g_original, 0x8216B9D0, a);
  for (auto [side, mode] : {std::pair{&t.bridge, Mode::kBridge}, std::pair{&t.native, Mode::kNative}}) {
    Guest g = side->memory->guest();
    Context c{side->state, g, *side, mode};
    const uint64_t ours = find_entry(0x8216B9D0)->run(c, a);
    if (uint32_t(ours) != uint32_t(theirs)) report("ReleaseDevice result", "r3");
    same("ReleaseDevice", side->memory->base + kDevice, g_original.base + kDevice, kDevice, at::kDeviceBytes,
         [&](uint32_t address) {
           return junk(address) || (mode == Mode::kNative && (!kept(address - kDevice) || packet_fields(address)));
         });
    same("ReleaseDevice", side->memory->base + kObjects, g_original.base + kObjects, kObjects, kObjectsBytes, junk);
  }
  g_compared += 2;
}

}  // namespace

// The parts of the game that are not under test.
extern "C" void bf_test_stub(uint32_t address, PPCContext& ctx, uint8_t* base) {
  const Memory& m = *g_running;
  Memory& side = const_cast<Memory&>(m);
  const uint32_t r3 = ctx.r3.u32, r4 = ctx.r4.u32, r5 = ctx.r5.u32;
  const bool sends = &m == &g_original;
  auto written = [&] { g_sends.scan(m, m.load(r3 + at::kWritePointer)); };
  switch (address) {
    case 0x827BE2D0:  // memcpy
      for (uint32_t i = 0; i < r5; ++i) base[r3 + i] = base[r4 + i];
      return;
    case 0x827BEE30:  // memset
      std::memset(base + r3, int(r4 & 0xFF), r5);
      return;
    case 0x82377B80: {  // the allocator
      if (r3 == 804) {  // the library's list of places for coarse depth, which it keeps from then on
        ctx.r3.u64 = kDepthPlaces;
        return;
      }
      const uint32_t at = side.heap;
      // A device is at an address that the caller aligns from 131 bytes on.
      side.heap = r3 == 24192 ? kHeap : (side.heap + r3 + 127) & ~127u;
      ctx.r3.u64 = r3 == 24192 ? kDevice - 4 : at;
      ++side.held;
      return;
    }
    case 0x82377CB8:  // and what is given back
      side.held -= r3 != 0;
      return;
    case 0x8216C6D0:  // the end of a device that only records: its bindings go
      original(0x8216BB10)(ctx, base);
      return;
    case 0x82164B58:  // room for a block of records
      ctx.r3.u64 = kRecords + kRecordsBytes / 2 + 0x800 * (side.cursor_grows++ & 15);
      return;
    case 0x821658B0: ctx.r3.u64 = m.load(r3 + at::kWritePointer); return;
    case 0x827D81E0: ctx.r3.u64 = 0x55; return;
    case 0x829FA7FC: ctx.r3.u64 = 1; return;
    case 0x8216C468: ctx.r3.u64 = 1; return;
    case 0x821647F8: give_packets(m, r3); return;
    case 0x82179CA8: ctx.r3.u64 = 0; return;
    case 0x82178D98:  // float constant groups
      if (sends) {
        written();
        for (uint32_t group = 0; group < 64; ++group) {
          if (!(ctx.r4.u64 & dirty::from_top(group))) continue;
          for (uint32_t i = 16 * group; i < 16 * group + 16; ++i) {
            g_sends.sent.constants[r5 - 0x4000 + i] = m.load(ctx.r6.u32 + 4 * i);
          }
        }
      }
      return;
    case 0x82178C40:  // fetch constant slots
      if (sends) {
        written();
        for (uint32_t slot = 0; slot < kFetchSlots; ++slot) {
          if (!(ctx.r4.u64 & dirty::from_top(slot))) continue;
          for (uint32_t i = 6 * slot; i < 6 * slot + 6; ++i) {
            g_sends.sent.fetch[i] = m.load(r3 + at::kFetchConstants + 4 * i);
          }
        }
      }
      return;
    case 0x82178AC0:  // clip planes
      if (sends) {
        written();
        for (uint32_t plane = 0; plane < kClipPlanes; ++plane) {
          if (!(ctx.r4.u64 & dirty::from_top(plane))) continue;
          for (uint32_t i = 4 * plane; i < 4 * plane + 4; ++i) g_sends.sent.clip_plane[i] = m.load(r3 + 10272 + 4 * i);
        }
      }
      return;
    case 0x82178A00:  // a register group
      if (sends && r5 == 0x4900) {
        written();
        for (uint32_t i = 0; i < kBoolLoopWords; ++i) g_sends.sent.bool_loop[i] = m.load(ctx.r6.u32 + 4 * i);
      }
      return;
    default:
      return;
  }
}

extern "C" void bf_test_indirect(uint32_t address, PPCContext& ctx, uint8_t* base) {
  GuestFunction f = original(address);
  if (!f) {
    std::printf("no original at %08X for an indirect call\n", address);
    std::exit(2);
  }
  f(ctx, base);
}

extern "C" void bf_invalid_trap() {
  std::puts("the original hit a trap");
  std::exit(2);
}
extern "C" void bf_invalid_unsupported() { bf_invalid_trap(); }
int bf_test_lock_depth = 0;
extern "C" int bf_global_lock_depth;
int bf_global_lock_depth = 0;

int main(int argc, char** argv) {
  if (argc < 2) {
    std::puts("usage: differential IMAGE [rounds] [seed]");
    return 2;
  }
  std::vector<uint8_t> image(kImageBytes);
  FILE* file = std::fopen(argv[1], "rb");
  if (!file) return 2;
  std::fread(image.data(), 1, image.size(), file);
  std::fclose(file);
  for (Memory* m : {&g_original, &g_bridge, &g_native, &g_mirror}) m->start(image);
  watch_faults();

  const uint32_t rounds = argc > 2 ? uint32_t(std::atoi(argv[2])) : 2000;
  Test test;
  test.random.s = (argc > 3 ? uint64_t(std::atoll(argv[3])) : 1) * 0x9E3779B97F4A7C15ull | 1;
  uint32_t count = 0;
  const Entry* list = entries(count);
  for (uint32_t round = 0; round < rounds; ++round) {
    test.begin();
    // One round in three stays with what a draw works on: the shaders, their constants, and more draws.
    static constexpr uint32_t kDrawWork[] = {0x8217B198, 0x8217AD60, 0x8217AE38, 0x8217B540, 0x82180200, 0x821802A8};
    const bool draw_work = round % 3 == 2;
    for (uint32_t step = 0; step < 100; ++step) {
      if (test.random.one_in(draw_work ? 3 : 10)) {
        test.draw();
        continue;
      }
      const Entry& e = draw_work && !test.random.one_in(4) ? *find_entry(kDrawWork[test.random.below(6)])
                                                           : list[test.random.below(count)];
      if (e.kind == Kind::kLifecycle) continue;
      if ((e.address == 0x8216BD28 || e.address == 0x8217C208) && !test.random.one_in(4)) continue;
      test.call(e);
    }
    if (round % 8 == 0) {
      creation(test);
      main_device(test);
      release(test, 1);
      release(test, 2 + test.random.below(1000));
    }
  }
  uint64_t least = ~uint64_t(0);
  uint32_t tested = 0;
  for (uint32_t i = 0; i < count; ++i) {
    if (list[i].kind == Kind::kLifecycle) continue;
    const uint64_t n = test.runs[list[i].address];
    least = n < least ? n : least;
    tested += n != 0;
  }
  std::printf("entries %u, called at random %u, fewest calls of one %llu, compared %llu, faults %llu, failures %llu\n",
              count, tested, (unsigned long long)least, (unsigned long long)g_compared, (unsigned long long)g_faults,
              (unsigned long long)g_failures);
  return g_failures || g_faults ? 1 : 0;
}
