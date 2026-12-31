// The draw path alone, on a tape of the game's calls (../src/tape.h): what each kind of call costs the thread that
// draws, with no game beside it, and the pictures of the front buffer, so that a change can be measured and shown to
// draw the same. bench.py builds and runs it.
//
//   bench TAPE [--set FILE] [--scale N] [--seconds N] [--loops N] [--pictures FOLDER] [--wait-pipelines]
//              [--list FILE [--hold]] [--used FILE] [--ask] [--dry] [--changes] [--check] [--calls] [--binds] [--cold]
//              [--load-workers N]
//              [--in-order] [--gpu] [--passes FRAME [--draws PASS [--shaders FOLDER]]] [--places [--every]]
//              [--window WxH [--hidden] [--images N] [--show-when N] [--ways NNN] [--vsync]] [--anisotropy N] [--replace]
//
// The tape's frames are played in a loop. First until no draw waits for its pipeline, then for --seconds (or --loops
// times), which is measured. At most two frames are in flight, as the program's present keeps it. At the end of the
// tape guest memory is put back to what it held at its start, so the first frame of each loop has more to load than
// the game's had: it is left out of the numbers.
//
// The PC is seldom quiet, so the number to compare is the sum of each call's median over the loops ("steady"): a call
// that another program held up in one loop does not count.
//
// --list: Reborn's storage of shaders and pipelines (a copy: the run adds to it), opened as the program does, and the
// shaders made from it with no set unless --set names one. --hold: its pipelines are made only when a draw cannot do
// without one, as when the shaders that know their textures come first; with --pictures a worker makes them then, and the
// draw waits for it. --used: what is drawn with is noted in this list (HostSession::note_drawn_in). --ask: at the start
// of each frame its draws ask for their
// pipelines (HostSession::ask), and what they then begin all the same is counted: it should be nothing. --dry: once it
// is warm the GPU gets nothing more and no frame waits for it, for a profile of the processor's part on a PC whose GPU
// is busy. --changes: each draw says what changed since the one before it (DrawCall::changes), as the program's player
// does. --check: the draws compare these promises with the state (HostDraws::broken_changes). --announced: the vertices
// that come with a draw are announced as all other changed memory, not given to the draw (DrawCall::own_vertices).
// --calls: the driver's calls, how many a frame has of each and what they cost; the counting itself makes the other times
// longer. --binds: what a pipeline has other than the one before it, and what each such change costs (bind_kinds.h).
//
// --cold: the first frame alone, again and again, each time with no texture of the game's loaded, as in the first frame
// that shows a map after its load. The pipelines are there. --load-workers: threads that read the textures.
//
// --in-order: the copies of the vertices stand between the draws, in the order of the calls, and not in front of their
// submit (SessionConfig::copies_in_front). --gpu: what the graphics card spends on a frame (gpu_times.h), with the
// rounds by turns the one way and the other: other programs share the card, and two runs one after the other say
// nothing. --passes: the time of each render pass of one frame of the tape there, and of what stands between them.
// --draws: also of each draw of one of these passes, by the pass's number in that list, with the pixels that passed the
// depth test, dearest first. The shaders of the dearest go to FOLDER as SPIR-V: they are the game's, keep it in build/.
//
// --submits A,B: the submits that the tape's program made between the draws are left out, and the session makes them: one
// after A draws, or up to B while the card still works at the one before (SessionConfig::draws_while_busy). Compare
// "the thread ran", which no other program's work changes much. Not with --dry: there the card is always done.
//
// --places: at the end, what we hold in the card's memory and how much of it lies in the PC's instead
// (../../backend/places.h), with --every block by block. BF_RENDER_BUDGET=<MB> in the environment: the renderer is told
// that it may hold no more than that, as on a card that other programs fill. Nobody else's memory is touched.
//
// --window: once it is warm the frames are shown in a window of this size, as the program shows them (bench_window.h):
// frames a second, what our threads waited for, and the processor time of every thread, the driver's too. --hidden:
// the window is never on the screen. --images: so many images in its swap chain. --show-when 0 to 3: when a picture goes
// to the driver (present::ShowWhen). --vsync. --ways 0321: these take turns, and for each: what every thread cost, and
// with --seen how long it took from a frame's begin until the screen showed it. 4 to 7 are 0 to 3 with the driver's own
// word for a free image (PresenterConfig::image_fence off). Two such runs at once share the card as two games.
//
// --anisotropy: the filter that the setting Texture filtering forces, 0 to 5 (1 to 16 times is 1 to 5), -1: the game's.
// --replace: other pictures in place of many of the game's textures, as an HD pack brings them (bench_replace.h).
//
// --pictures: each pipeline is made at its first draw, so that every build plays the same number of loops (--loops,
// 6 by default) and draws the same frames. In the last loop the result of every resolve (the shadow maps, the scene's
// colour and depth, each step after it) and the front buffer are read back: FOLDER/pictures.txt has a line for each,
// with its hash and how many different texels it holds. Those of the first frame and every front buffer are written
// beside it (<name>.raw: width, height, bytes a texel and VkFormat as four little endian words, then the texels),
// and with --keep WxH those of every resolve of that size, in every frame (256x32: the light of the particles). A
// tape has no picture of what was resolved before its first frame, so its front buffers may be black where the game's
// last step needs one of those. A frame of which no large picture holds a scene proves nothing: the run fails.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// after windows.h
#include <psapi.h>
#else
#include <sys/mman.h>
#endif

#include "../../backend/places.h"
#include "../src/session.h"
#include "bench_replace.h"
#include "bind_kinds.h"
#include "call_counts.h"
#include "gpu_times.h"
#if defined(BENCH_WINDOW)
#include "bench_window.h"
#endif

namespace {

using namespace bf::render::draw;
namespace resources = bf::resources;
using Clock = std::chrono::steady_clock;

double ms(Clock::duration d) { return std::chrono::duration<double, std::milli>(d).count(); }

struct Event {
  TapeEvent kind;
  const uint8_t* at;
  uint32_t bytes;
};

enum Kind { kDraw, kListDraw, kClear, kResolve, kAnnounce, kNote, kFront, kFlush, kEndFrame, kWait, kKinds };
const char* const kNames[kKinds] = {"draw", "-", "clear", "resolve", "announce", "note", "front", "flush", "end", "wait"};

struct Frame {
  size_t first = 0, last = 0;  // events
};

struct Count {
  uint64_t calls = 0;
  double ms = 0.0;
};

uint64_t hash_bytes(const uint8_t* p, size_t n) {
  uint64_t h = 0x9E3779B97F4A7C15ull ^ n;
  for (; n >= 8; p += 8, n -= 8) {
    uint64_t v;
    std::memcpy(&v, p, 8);
    h = (h ^ v) * 0xff51afd7ed558ccdull;
    h ^= h >> 32;
  }
  for (; n; ++p, --n) h = (h ^ *p) * 0x100000001b3ull;
  return h;
}

uint8_t* guest_memory(uint64_t bytes) {
#if defined(_WIN32)
  return static_cast<uint8_t*>(VirtualAlloc(nullptr, bytes, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
#else
  void* p = mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  return p == MAP_FAILED ? nullptr : static_cast<uint8_t*>(p);
#endif
}

// The same file is built with a tree from before these were there (bench.py --source).
template <typename Session>
void finish_reads(Session& session) {
  if constexpr (requires { session.finish_reads(); }) session.finish_reads();
}
template <typename Config>
void set_load_workers(Config& config, uint32_t threads) {
  if constexpr (requires { config.load_workers; }) config.load_workers = threads;
}
template <typename Config>
void set_submits(Config& config, uint32_t draws, uint32_t busy) {
  if constexpr (requires { config.draws_while_busy; }) {
    config.draws_per_submit = draws;
    config.draws_while_busy = busy;
  }
}
template <typename Config>
void set_in_order(Config& config) {
  if constexpr (requires { config.copies_in_front; }) config.copies_in_front = false;
}

// What this thread ran so far, in the ticks of __rdtsc: the time in which another program had the processor is not in it.
uint64_t thread_ticks() {
#if defined(_WIN32)
  ULONG64 ticks = 0;
  QueryThreadCycleTime(GetCurrentThread(), &ticks);
  return ticks;
#else
  timespec t{};
  clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
  static const auto begun = Clock::now();
  static const uint64_t first = __rdtsc();
  const double ns = std::max(1.0, std::chrono::duration<double, std::nano>(Clock::now() - begun).count());
  return uint64_t((double(t.tv_sec) * 1e9 + double(t.tv_nsec)) * double(__rdtsc() - first) / ns);
#endif
}

struct Player {
  HostSession session;
  bool own_submits = false;  // --submits
#if defined(BENCH_WINDOW)
  BenchWindow* window = nullptr;  // --window, once the frames are shown in it
#endif
  HostSession::FrontBuffer shown;  // the picture of the frame
  std::vector<uint8_t> tape;
  TapeHeader header;
  std::vector<Event> events;
  std::vector<Frame> frames;
  uint8_t* memory = nullptr;
  std::vector<std::pair<uint32_t, uint32_t>> touched;  // the announced ranges, joined
  std::vector<uint8_t> original;                       // what they held at the start
  bf::device::State state;
  std::vector<ClearOp> ops;
  std::vector<uint64_t> points;  // the last frames' submits
  std::string pictures;
  std::FILE* picture_list = nullptr;
  bool take_pictures = false;
  uint32_t keep_width = 0, keep_height = 0;  // the resolves of this size are written raw in every frame (--keep)
  uint32_t empty_frames = 0, one_colour_fronts = 0;
  double kind_ms[kKinds] = {};
  uint64_t kind_calls[kKinds] = {};
  uint32_t not_drawn = 0;
  std::vector<std::vector<float>> took_us;  // of each event, a value a loop, once `keep_times`
  std::vector<uint8_t> event_kind;
  bool keep_times = false;
  bool ask = false;
  std::vector<DrawChanges> changes;  // of each event that is a draw, against the draw before it on the tape
  bool give_changes = false, known = false;
  // Of each event: it announces the vertices of the one draw after it, which has them itself (--announced: it does not).
  std::vector<uint8_t> own_vertices;
  uint64_t own_given = 0;
  uint64_t asked = 0, ask_refused = 0, begun_asking = 0, begun_drawing = 0;
  double ask_ms = 0.0;

  bool load(const char* path);
  void find_changes();
  void find_own_vertices();
  void restore();
  double play(size_t frame);
  // A draw of the tape, with `state` as it was.
  DrawCall draw_call(const Event& e);
  // Reads the resolved picture at the address back into the list, and `raw`: into a file. How many different texels it
  // holds, counted to 4,096; 0: none could be read. `texels`: its size.
  uint32_t take_picture(const std::string& name, uint32_t address, uint32_t slice, bool raw, uint64_t* texels = nullptr);
};

uint32_t Player::take_picture(const std::string& name, uint32_t address, uint32_t slice, bool raw, uint64_t* texels) {
  HostSession::Picture p;
  if (!session.read_resolved(address, p, slice) || p.texels.empty()) {
    std::fprintf(picture_list, "%s address %08X slice %u: none\n", name.c_str(), address, slice);
    return 0;
  }
  if (texels) *texels = uint64_t(p.width) * p.height;
  constexpr uint32_t kMost = 4096;
  std::vector<uint64_t> seen(4 * kMost, 0);
  uint32_t colours = 0;
  uint64_t last = 0;
  for (size_t at = 0; at + p.bytes_per_texel <= p.texels.size() && colours < kMost; at += p.bytes_per_texel) {
    const uint64_t h = hash_bytes(&p.texels[at], p.bytes_per_texel) | 1;
    if (h == last) continue;
    last = h;
    size_t slot = size_t(h >> 20) & (seen.size() - 1);
    while (seen[slot] && seen[slot] != h) slot = (slot + 1) & (seen.size() - 1);
    if (!seen[slot]) seen[slot] = h, ++colours;
  }
  std::fprintf(picture_list, "%s address %08X slice %u: %ux%u format %d colours %u hash %016llx\n", name.c_str(),
               address, slice, p.width, p.height, int(p.format), colours,
               (unsigned long long)hash_bytes(p.texels.data(), p.texels.size()));
  if (raw) {
    if (std::FILE* out = std::fopen((pictures + "/" + name + ".raw").c_str(), "wb")) {
      const uint32_t head[4] = {p.width, p.height, p.bytes_per_texel, uint32_t(p.format)};
      std::fwrite(head, 1, sizeof(head), out);
      std::fwrite(p.texels.data(), 1, p.texels.size(), out);
      std::fclose(out);
    }
  }
  return colours;
}

bool Player::load(const char* path) {
  std::FILE* f = std::fopen(path, "rb");
  if (!f) return false;
#if defined(_WIN32)
  _fseeki64(f, 0, SEEK_END);
  tape.resize(size_t(_ftelli64(f)));
  _fseeki64(f, 0, SEEK_SET);
#else
  fseeko(f, 0, SEEK_END);
  tape.resize(size_t(ftello(f)));
  fseeko(f, 0, SEEK_SET);
#endif
  const bool read = std::fread(tape.data(), 1, tape.size(), f) == tape.size();
  std::fclose(f);
  if (!read || tape.size() < sizeof(header)) return false;
  std::memcpy(&header, tape.data(), sizeof(header));
  if (!tape_fits(header)) {
    std::fprintf(stderr, "bench: the tape is of a build with other structures\n");
    return false;
  }
  memory = guest_memory(header.memory_bytes);
  if (!memory) return false;
  size_t at = sizeof(header);
  Frame frame;
  bool ended = false;
  std::vector<std::pair<uint32_t, uint32_t>> ranges;
  while (at + 8 <= tape.size() && !ended) {
    uint32_t head[2];
    std::memcpy(head, tape.data() + at, 8);
    at += 8;
    if (at + head[1] > tape.size()) break;
    const Event e{TapeEvent(head[0]), tape.data() + at, head[1]};
    at += head[1];
    switch (e.kind) {
      case TapeEvent::kMemory: {
        uint32_t address;
        std::memcpy(&address, e.at, 4);
        std::memcpy(memory + address, e.at + 4, e.bytes - 4);
        continue;
      }
      case TapeEvent::kEnd:
        ended = true;
        continue;
      case TapeEvent::kAnnounce: {
        uint32_t w[3];
        std::memcpy(w, e.at, 12);
        if (e.bytes > 12) ranges.push_back({w[0] & 0x1FFFFFFF, (w[0] & 0x1FFFFFFF) + w[1]});
        break;
      }
      default: break;
    }
    events.push_back(e);
    if (e.kind == TapeEvent::kFrame) {
      frame.last = events.size();
      frames.push_back(frame);
      frame.first = events.size();
    }
  }
  std::sort(ranges.begin(), ranges.end());
  for (const auto& r : ranges) {
    if (!touched.empty() && r.first <= touched.back().second) {
      touched.back().second = std::max(touched.back().second, r.second);
    } else {
      touched.push_back(r);
    }
  }
  for (const auto& r : touched) original.insert(original.end(), memory + r.first, memory + r.second);
  return !frames.empty();
}

// A tape has the vertices that come with a draw (DrawVerticesUP) as an announcement just before it, as the game's glue
// once did it: fetch slot 31 of the draw points at them.
void Player::find_own_vertices() {
  const size_t fetch_at = sizeof(TapeDraw) + header.state_bytes +
                          size_t(reinterpret_cast<const uint8_t*>(state.sent.fetch.data()) -
                                 reinterpret_cast<const uint8_t*>(&state.sent)) + 24 * 31 + 16;
  for (size_t i = 0; i < events.size(); ++i) {
    if (events[i].kind != TapeEvent::kAnnounce) continue;
    uint32_t w[3];
    std::memcpy(w, events[i].at, 12);
    size_t next = i + 1;
    if (next < events.size() && events[next].kind == TapeEvent::kNote) ++next;
    if (resources::Source(w[2]) != resources::Source::kOther || next >= events.size() ||
        events[next].kind != TapeEvent::kDraw) {
      continue;
    }
    uint32_t fetch[2];
    std::memcpy(fetch, events[next].at + fetch_at, 8);
    if ((fetch[0] & 3) != 3 || (fetch[0] & 0x1FFFFFFC) != w[0] || (fetch[1] & 0x03FFFFFC) != w[1]) continue;
    for (size_t k = i; k < next; ++k) own_vertices[k] = 1;
  }
}

// The vertices that the event before the draw announces, when that is left out for it.
template <typename Call>
bool give_own(Call& call, const Event& announced, uint64_t serial) {
  if constexpr (requires { call.own_vertices; }) {
    uint32_t w[3];
    std::memcpy(w, announced.at, 12);
    call.own_vertices = {w[0], w[0] + w[1], serial};
    return true;
  }
  return false;
}

void Player::find_changes() {
  constexpr size_t kLine = 64;
  changes.resize(events.size());
  std::vector<uint8_t> before, now;
  const size_t head = sizeof(TapeDraw), sent_at = head + header.state_bytes;
  for (size_t i = 0; i < events.size(); ++i) {
    const Event& e = events[i];
    if (e.kind != TapeEvent::kDraw) continue;
    now.assign(e.at, e.at + sent_at + sizeof(bf::device::Sent));
    if (!before.empty()) {
      DrawChanges& c = changes[i];
      c.none();
      TapeDraw a, b;
      std::memcpy(static_cast<void*>(&a), before.data(), sizeof(a));
      std::memcpy(static_cast<void*>(&b), now.data(), sizeof(b));
      c.programs = a.program_control != b.program_control || a.context_misc != b.context_misc ||
                   a.interpolator_control != b.interpolator_control || a.vertex_hash != b.vertex_hash ||
                   a.pixel_hash != b.pixel_hash || a.pixel_loaded != b.pixel_loaded;
      c.surfaces = std::memcmp(static_cast<const void*>(a.surfaces), static_cast<const void*>(b.surfaces),
                               sizeof(a.surfaces)) != 0;
      for (size_t line = 0; line * kLine < sizeof(bf::device::Fields); ++line) {
        const size_t at = head + line * kLine, bytes = std::min(kLine, sizeof(bf::device::Fields) - line * kLine);
        if (std::memcmp(&before[at], &now[at], bytes)) c.lines |= 1u << line;
      }
      const auto differ = [&](const void* member, size_t offset, size_t bytes) {
        const size_t at = sent_at + size_t(static_cast<const uint8_t*>(member) -
                                           reinterpret_cast<const uint8_t*>(&state.sent)) + offset;
        return std::memcmp(&before[at], &now[at], bytes) != 0;
      };
      for (uint32_t group = 0; group < 64; ++group) {
        if (differ(state.sent.constants.data(), 64 * group, 64)) c.vertex |= (uint64_t(1) << 63) >> group;
        if (differ(state.sent.constants.data(), 4096 + 64 * group, 64)) c.pixel |= (uint64_t(1) << 63) >> group;
      }
      for (uint32_t slot = 0; slot < 32; ++slot) {
        if (differ(state.sent.fetch.data(), 24 * slot, 24)) c.fetch |= 0x80000000u >> slot;
      }
      c.bool_loop = differ(state.sent.bool_loop.data(), 0, sizeof(state.sent.bool_loop));
      c.clip_planes = differ(state.sent.clip_plane.data(), 0, sizeof(state.sent.clip_plane));
    }
    before.swap(now);
  }
}

void Player::restore() {
  known = false;  // the first draw of the tape follows its last one
  finish_reads(session);
  const uint8_t* from = original.data();
  for (const auto& r : touched) {
    std::memcpy(memory + r.first, from, r.second - r.first);
    from += r.second - r.first;
    session.announce(r.first, r.second - r.first, resources::Source::kOther);
  }
}

DrawCall Player::draw_call(const Event& e) {
  TapeDraw d;
  std::memcpy(static_cast<void*>(&d), e.at, sizeof(d));
  // The state lies in the cache, as the game's calls left it.
  std::memcpy(static_cast<void*>(&state), e.at + sizeof(d), header.state_bytes);
  std::memcpy(static_cast<void*>(&state.sent), e.at + sizeof(d) + header.state_bytes, sizeof(state.sent));
  DrawCall call;
  call.state = &state;
  call.part = d.part;
  call.program_control = d.program_control;
  call.context_misc = d.context_misc;
  call.interpolator_control = d.interpolator_control;
  call.vertex_hash = d.vertex_hash;
  call.pixel_hash = d.pixel_hash;
  call.pixel_loaded = d.pixel_loaded;
  for (uint32_t s = 0; s < 5; ++s) call.surfaces[s] = d.surfaces[s];
  call.frame = session.stats().frames;
  return call;
}

double Player::play(size_t which) {
  const Frame& frame = frames[which];
  double busy = 0.0;
  not_drawn = 0;
  uint32_t resolves = 0, most_colours = 0;
  uint32_t pipelines = session.draws().pipelines()->new_count();
  if (ask) {
    for (size_t i = frame.first; i < frame.last; ++i) {
      if (events[i].kind != TapeEvent::kDraw) continue;
      const DrawCall call = draw_call(events[i]);
      const auto begin = Clock::now();
      ask_refused += !session.ask(call);
      ask_ms += ms(Clock::now() - begin);
      ++asked;
    }
    begun_asking += session.draws().pipelines()->new_count() - pipelines;
    pipelines = session.draws().pipelines()->new_count();
  }
  for (size_t i = frame.first; i < frame.last; ++i) {
    const Event& e = events[i];
    Kind kind = kKinds;
    Clock::duration took{};
    const auto timed = [&](auto&& call) {
      const auto begin = Clock::now();
      call();
      took = Clock::now() - begin;
    };
    switch (e.kind) {
      case TapeEvent::kDraw: {
        kind = kDraw;
        DrawCall call = draw_call(e);
        if (give_changes && known) call.changes = &changes[i];
        if (i && own_vertices[i - 1]) {
          const size_t announced = events[i - 1].kind == TapeEvent::kAnnounce ? i - 1 : i - 2;
          give_own(call, events[announced], ++own_given);
        }
        known = true;
        DrawResult result = DrawResult::kDrawn;
        timed([&] { result = session.draw(call); });
        if (result == DrawResult::kCompiling) ++not_drawn;
        break;
      }
      case TapeEvent::kClear: {
        kind = kClear;
        TapeClear c;
        std::memcpy(static_cast<void*>(&c), e.at, sizeof(c));
        ClearPlan plan;
        std::memcpy(plan.color, c.color, sizeof(plan.color));
        plan.z = c.z;
        plan.stencil = uint8_t(c.stencil);
        plan.ops.resize(c.ops);
        if (c.ops) std::memcpy(static_cast<void*>(plan.ops.data()), e.at + sizeof(c), c.ops * sizeof(ClearOp));
        timed([&] { session.clear(plan, c.surfaces, c.tiled != 0); });
        break;
      }
      case TapeEvent::kResolve: {
        kind = kResolve;
        TapeResolve r;
        std::memcpy(static_cast<void*>(&r), e.at, sizeof(r));
        timed([&] { session.resolve(r.plan, r.call, r.surfaces); });
        if (take_pictures && r.call.has_texture) {
          char name[48];
          std::snprintf(name, sizeof(name), "frame%zu_resolve%02u", which, resolves++);
          uint64_t texels = 0;
          const uint32_t address = gpu_address(r.call.fetch[1] & 0xFFFFF000u);
          const bool kept = keep_width && r.plan.width == keep_width && r.plan.height == keep_height;
          const uint32_t colours = take_picture(name, address, r.call.slice, which == 0 || kept, &texels);
          if (texels >= 1280 * 720) most_colours = std::max(most_colours, colours);
        }
        break;
      }
      case TapeEvent::kAnnounce: {
        kind = kAnnounce;
        uint32_t w[3];
        std::memcpy(w, e.at, 12);
        if (e.bytes > 12) {
          timed([&] { finish_reads(session); });
          busy += ms(took);
          std::memcpy(memory + (w[0] & 0x1FFFFFFF), e.at + 12, e.bytes - 12);
        }
        if (own_vertices[i]) break;
        timed([&] { session.announce(w[0], w[1], resources::Source(w[2])); });
        break;
      }
      case TapeEvent::kNote: {
        kind = kNote;
        if (own_vertices[i]) break;
        uint32_t w[3];
        std::memcpy(w, e.at, 12);
        timed([&] { session.note_range(w[0], w[1], w[2] != 0); });
        break;
      }
      case TapeEvent::kFrontBuffer: {
        kind = kFront;
        uint32_t address;
        std::memcpy(&address, e.at, 4);
        shown = {};
        timed([&] { session.front_buffer(address, shown); });
        if (take_pictures) {
          const uint32_t colours = take_picture("frame" + std::to_string(which) + "_front", address, 0, true);
          one_colour_fronts += colours < 2;
        }
        break;
      }
      case TapeEvent::kFlush:
        kind = kFlush;
        if (!own_submits) timed([&] { session.flush(); });
        break;
      case TapeEvent::kFrame: {
        kind = kEndFrame;
        uint64_t point = 0;
#if defined(BENCH_WINDOW)
        if (window) {
          timed([&] { window->end_frame(session, shown); });
          points.clear();
          break;
        }
#endif
        timed([&] { point = session.end_frame(); });
        points.push_back(point);
        if (points.size() > 2) {
          const auto begin = Clock::now();
          session.device().graphics.wait(points.front(), UINT64_MAX);
          kind_ms[kWait] += ms(Clock::now() - begin);
          ++kind_calls[kWait];
          points.erase(points.begin());
        }
        break;
      }
      default: break;
    }
    if (kind == kKinds) continue;
    if (keep_times) {
      took_us[i].push_back(float(ms(took) * 1000.0));
      event_kind[i] = uint8_t(kind);
    }
    kind_ms[kind] += ms(took);
    ++kind_calls[kind];
    busy += ms(took);
  }
  if (ask) begun_drawing += session.draws().pipelines()->new_count() - pipelines;
  if (take_pictures) empty_frames += most_colours < 256;
  return busy;
}

// The same file is built with a tree from before these were there (bench.py --source).
template <typename Draws>
void check_changes(Draws& draws) {
  if constexpr (requires { draws.set_check_changes(true); }) draws.set_check_changes(true);
}
template <typename Draws>
void print_broken(const Draws& draws) {
  if constexpr (requires { draws.broken_changes(); }) {
    std::printf("broken promises: %llu\n", (unsigned long long)draws.broken_changes());
  }
  if constexpr (requires { draws.broken_kept(); }) {
    std::printf("kept parts that were wrong: %llu\n", (unsigned long long)draws.broken_kept());
  }
}
// The pipeline of a handle that a draw bound, also of one whose shader knows its textures.
template <typename Draws>
const Pipelines::Pipeline* pipeline_of(const Draws& draws, VkPipeline handle) {
  const Pipelines::Pipeline* made = draws.pipelines()->made_as(handle);
  if constexpr (requires { draws.matched()->made_as(handle); }) {
    if (!made && draws.matched()) made = draws.matched()->made_as(handle);
  }
  return made;
}

// How many draws had their shader before the pipeline itself was made, and how many pipelines are made.
template <typename Draws>
void print_first(const Draws& draws, double n) {
  const auto& s = draws.stats();
  const Pipelines::Made made = draws.pipelines()->made();
  std::printf("a frame %.1f draws had it before the pipeline itself was made; %u pipelines are drawn with as they are; %llu "
              "pipelines made of %zu; %llu draws waited %.0f ms\n",
              double(s.matched_first) / n, draws.matched()->stats().general,
              (unsigned long long)(made.quick + made.slow), draws.pipelines()->pipeline_count(), (unsigned long long)s.waits,
              s.waited_ms);
}

// The draws with a pixel shader so far, and those whose shader knows its textures.
template <typename Draws>
std::pair<uint64_t, uint64_t> shaders_so_far(const Draws& draws) {
  if constexpr (requires { draws.stats().pixels; }) return {draws.stats().pixels, draws.stats().matched};
  return {};
}

// The bench's last line, the words of the features' bench (features/bench/card_bench.cpp). The game draws nearly everything
// with shaders that know their textures, and the card needs a fifth to a half less with them.
template <typename Draws>
void print_shaders(const Draws& draws, std::pair<uint64_t, uint64_t> before) {
  const auto now = shaders_so_far(draws);
  const uint64_t pixels = now.first - before.first, known = now.second - before.second;
  const double part = pixels ? 100.0 * double(known) / double(pixels) : 0.0;
  std::printf("# shaders that know their textures: %.1f%% of %llu draws%s\n", part, (unsigned long long)pixels,
              part < 95.0 ? ": GENERAL SHADERS, the game does not draw like this" : "");
}

// Until each shader that the draws so far asked for is made. False when the draws asked for new ones since the last time.
template <typename Draws>
bool shaders_made(Draws& draws, uint32_t* asked) {
  if constexpr (requires { draws.matched()->wait_idle(); }) {
    if (auto* const matched = draws.matched(); matched && matched->on()) {
      matched->wait_idle();
      return std::exchange(*asked, uint32_t(matched->stats().asked)) == matched->stats().asked;
    }
  }
  return true;
}

// What the draws keep, by the counts of `n` frames.
template <typename Draws>
void print_kept(const Draws& draws, double n) {
  if constexpr (requires { draws.stats().recipes_made; }) {
    const auto& s = draws.stats();
    std::printf("recipes: %zu kept; a frame %.1f of the draw before, %.1f found, %.2f made; dropped %llu times\n",
                draws.recipes(), double(s.recipes_same) / n, double(s.recipes_found) / n, double(s.recipes_made) / n,
                (unsigned long long)s.recipe_drops);
  }
  {
    const auto& s = draws.stats();
    double late = 0.0;
    if constexpr (requires { s.late_copies; }) late = double(s.late_copies) / n;
    std::printf("passes: a frame %.1f begun, %.1f ended for work outside; %.1f copies of vertices (%.1f late), %.1f of "
                "indices, %.1f times textures, %.1f barriers of resolves\n",
                double(s.passes) / n, double(s.pass_breaks) / n, double(s.guest_copies) / n, late,
                double(s.converted_copies) / n, double(s.texture_updates) / n, double(s.resolved_barriers) / n);
  }
  if constexpr (requires { draws.kept_textures().stats().sets; }) {
    const auto& t = draws.kept_textures();
    std::printf("textures: %zu states and %zu sets kept; a frame %.1f sets of the draw before, %.1f found, %.2f made\n",
                t.states(), t.sets(), double(t.stats().kept) / n, double(t.stats().found) / n,
                double(t.stats().sets) / n);
  }
  if constexpr (requires { draws.matched()->stats().made; }) {
    if (draws.matched() && draws.matched()->on()) {
      const auto m = draws.matched()->stats();
      const auto& s = draws.stats();
      std::printf("shaders that know their textures: %u of %u made, %u that ask nothing, %u refused, %u past the limits, at "
                  "most %u of one; %.0f ms, the longest %.1f; %zu lists of facts; a frame %.1f draws\n",
                  m.made, m.asked, m.same, m.refused, m.over, m.most_of_one, m.ms, m.longest_ms,
                  draws.matched()->facts().count(), double(s.matched) / n);
      if constexpr (requires { s.matched_first; }) print_first(draws, n);
    }
  }
  if constexpr (requires { draws.constant_stats().written[0]; }) {
    const auto& c = draws.constant_stats();
    std::printf("constants: a frame %.1f draws; written system %.1f, vertex %.1f, pixel %.1f, bool and loop %.1f, "
                "fetch %.1f; %.1f KB\n",
                double(c.draws) / n, double(c.written[0]) / n, double(c.written[1]) / n, double(c.written[2]) / n,
                double(c.written[3]) / n, double(c.written[4]) / n, double(c.written_bytes) / 1024.0 / n);
  }
}

template <typename Session>
void print_copied(const Session& session, double n) {
  if constexpr (requires { session.geometry_stats(); }) {
    const auto& g = session.geometry_stats();
    std::printf("vertices and indices: a frame %.1f KB copied, %.1f KB of converted indices, %.1f barriers\n",
                double(g.guest_bytes) / 1024.0 / n, double(g.converted_bytes) / 1024.0 / n, double(g.barriers) / n);
  }
}

double part_of(std::vector<double> values, double part) {
  if (values.empty()) return 0.0;
  std::sort(values.begin(), values.end());
  return values[std::min(values.size() - 1, size_t(double(values.size()) * part))];
}

}  // namespace

uint64_t page_faults() {
#if defined(_WIN32)
  PROCESS_MEMORY_COUNTERS counters{};
  return K32GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters)) ? counters.PageFaultCount : 0;
#else
  return 0;
#endif
}

// How many frames a texture that nothing draws is kept, with --cold.
constexpr uint32_t kColdFrames = 8;

// The first frame with no texture of the game's loaded, `rounds` times.
void play_cold(Player& player, uint32_t rounds, CallCounts* driver) {
  struct Round {
    double all, draws, resolves, clears, loads;
    uint64_t faults;
  };
  std::vector<Round> took;
  uint64_t loads = 0, bytes = 0, made = 0, own = 0;
  if (driver) driver->clear();
  for (uint32_t round = 0; round < rounds; ++round) {
    player.restore();
    for (uint32_t i = 0; i < kColdFrames + 4; ++i) player.session.end_frame();
    player.session.device().wait_idle();
    player.session.end_frame();  // those the GPU was not done with
    const HostTextures::Stats before = player.session.textures().stats();
    const double draws = player.kind_ms[kDraw], resolves = player.kind_ms[kResolve], clears = player.kind_ms[kClear];
    const uint64_t faults = page_faults();
    if (driver) driver->count(true);
    const double all = player.play(0);
    if (driver) driver->count(false);
    const HostTextures::Stats& after = player.session.textures().stats();
    took.push_back({all, player.kind_ms[kDraw] - draws, player.kind_ms[kResolve] - resolves,
                    player.kind_ms[kClear] - clears, after.load_ms - before.load_ms, page_faults() - faults});
    loads = after.loads - before.loads;
    bytes = after.loaded_bytes - before.loaded_bytes;
    made = after.made - before.made;
    own = after.own_buffers - before.own_buffers;
  }
  std::printf("the first frame, %u times: %llu textures made, %llu loads (%.1f MB), %llu in buffers of their own\n",
              rounds, (unsigned long long)made, (unsigned long long)loads, double(bytes) / 1e6, (unsigned long long)own);
  const auto line = [&](const char* name, auto&& value) {
    std::vector<double> v;
    for (const Round& r : took) v.push_back(double(value(r)));
    std::printf("  %-22s median %9.2f  least %9.2f  most %9.2f\n", name, part_of(v, 0.5), part_of(v, 0.0),
                part_of(v, 1.0));
  };
  line("processor ms", [](const Round& r) { return r.all; });
  line("draws ms", [](const Round& r) { return r.draws; });
  line("of it texture loads ms", [](const Round& r) { return r.loads; });
  line("resolves ms", [](const Round& r) { return r.resolves; });
  line("clears ms", [](const Round& r) { return r.clears; });
  line("page faults", [](const Round& r) { return r.faults; });
  if (driver) driver->print(double(rounds));
}

// Whether the two ways of the copies can be compared in one run: the round is played the one way or the other.
template <typename Session>
bool set_way(Session& session, bool in_front) {
  if constexpr (requires { session.set_copies_in_front(in_front); }) {
    session.set_copies_in_front(in_front);
    return true;
  }
  return false;
}

// What the graphics card spends on a frame, by --gpu: the sum of each submit's median over the rounds. By turns with
// the copies of the vertices in front of the submits and in their order, unless --in-order asks for that alone.
int play_gpu(Player& player, double seconds, bool in_order) {
  auto& device = player.session.device();
  GpuTimes times;
  if (!times.create(device, device.graphics.family)) {
    std::fprintf(stderr, "bench: no time stamps\n");
    return 1;
  }
  const size_t frames = player.frames.size();
  std::vector<std::vector<double>> took[2];  // of each submit of the tape, a value a round
  std::vector<size_t> begins(frames + 1);
  std::vector<double> now;
  const auto start = Clock::now();
  uint32_t rounds = 0;
  bool two = false;
  for (; ms(Clock::now() - start) < seconds * 1000.0; ++rounds) {
    const uint32_t way = in_order ? 0 : rounds & 1;
    if (!in_order) two = set_way(player.session, way == 0);
    for (size_t f = 0; f < frames; ++f) {
      begins[f] = times.submits();
      player.play(f);
    }
    begins[frames] = times.submits();
    device.wait_idle();
    times.read(now);
    player.restore();
    if (took[way].empty()) took[way].resize(now.size());
    if (took[way].size() != now.size()) continue;  // a round with a draw that waited: not the same submits
    for (size_t i = 0; i < now.size(); ++i) took[way][i].push_back(now[i]);
  }
  const size_t first = frames > 1 ? 1 : 0;
  const double n = double(frames - first);
  for (uint32_t way = 0; way < 2; ++way) {
    if (took[way].empty() || (way && !two)) continue;
    double sum[4] = {};
    for (size_t i = begins[first]; i < std::min(took[way].size(), begins[frames]); ++i) {
      const double parts[4] = {0.0, 0.1, 0.25, 0.5};
      for (int k = 0; k < 4; ++k) sum[k] += part_of(took[way][i], parts[k]) / n;
    }
    std::printf("the graphics card, ms a frame: least %.3f, a tenth of the rounds %.3f, a quarter %.3f, half %.3f; %u "
                "rounds, %.1f submits a frame%s\n", sum[0], sum[1], sum[2], sum[3], rounds,
                double(begins[frames] - begins[first]) / n, !two ? "" : way ? "; copies in their order" : "; copies in front");
  }
  times.destroy();
  return 0;
}

// The draws of the watched pass, dearest first, and the shaders of the first of them.
void print_draws(Player& player, const std::vector<PassTimes::Part>& parts, const std::string& folder) {
  struct Row {
    size_t number;
    const PassTimes::Part* part;
    double ms;
  };
  std::vector<Row> rows;
  double all = 0.0;
  for (const PassTimes::Part& part : parts) {
    if (!part.draw) continue;
    rows.push_back({rows.size(), &part, part_of(part.ms, 0.1)});
    all += rows.back().ms;
  }
  std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) { return a.ms > b.ms; });
  std::printf("the draws of the pass, %zu, %.3f ms in all, the dearest first\n", rows.size(), all);
  std::printf("  draw  indices      pixels       ms  ns a pixel  vertex shader     pixel shader\n");
  double sum = 0.0;
  for (size_t i = 0; i < std::min<size_t>(rows.size(), 40); ++i) {
    const Row& r = rows[i];
    const Pipelines::Pipeline* p = pipeline_of(player.session.draws(), r.part->pipeline);
    const uint64_t vertex = p && p->vertex ? p->vertex->key.hash : 0, pixel = p && p->pixel ? p->pixel->key.hash : 0;
    sum += r.ms;
    std::printf("  %4zu  %7u  %10llu  %7.4f  %10.3f  %016llx  %016llx\n", r.number, r.part->count,
                static_cast<unsigned long long>(r.part->pixels), r.ms,
                r.part->pixels ? r.ms * 1e6 / double(r.part->pixels) : 0.0, static_cast<unsigned long long>(vertex),
                static_cast<unsigned long long>(pixel));
    if (folder.empty() || i >= 12 || !p) continue;
    for (const Pipelines::Shader* shader : {p->vertex, p->pixel}) {
      if (!shader) continue;
      char name[64];
      std::snprintf(name, sizeof(name), "/%s_%016llx_%llx.spv", shader == p->vertex ? "vs" : "ps",
                    static_cast<unsigned long long>(shader->key.hash),
                    static_cast<unsigned long long>(shader->key.modification));
      const std::vector<uint32_t> words = player.session.draws().words(*shader);
      if (std::FILE* out = std::fopen((folder + name).c_str(), "wb")) {
        std::fwrite(words.data(), 4, words.size(), out);
        std::fclose(out);
      }
    }
  }
  std::printf("  these are %.3f ms of the %.3f\n", sum, all);
}

// The parts of one frame of the tape on the graphics card (--passes): a tenth of the rounds took no longer. `watched`:
// the pass whose draws are looked at too, or -1.
int play_passes(Player& player, double seconds, size_t frame, int watched, const std::string& folder) {
  auto& device = player.session.device();
  PassTimes times;
  bf::render::backend::CommandPool commands;
  if (!times.create(device) || !commands.create(device, device.graphics)) {
    std::fprintf(stderr, "bench: no time stamps\n");
    return 1;
  }
  const size_t frames = player.frames.size();
  frame = std::min(frame, frames - 1);
  size_t begins = 0, ends = 0;
  uint32_t rounds = 0;
  for (const auto start = Clock::now(); ms(Clock::now() - start) < seconds * 1000.0; ++rounds) {
    const VkCommandBuffer cmd = commands.begin();
    times.reset(cmd);
    commands.submit(cmd);
    for (size_t f = 0; f < frames; ++f) {
      if (f == frame) begins = times.place();
      times.watch(f == frame ? watched : -1);
      player.play(f);
      if (f == frame) ends = times.place();
    }
    device.wait_idle();
    times.take();
    player.restore();
  }
  double all = 0.0, passes = 0.0, draws = 0.0;
  std::printf("the parts of frame %zu on the graphics card, %u rounds: a tenth of them took no longer\n", frame, rounds);
  uint32_t number = 0;
  for (size_t i = begins; i < std::min(ends, times.parts().size()); ++i) {
    PassTimes::Part part = times.parts()[i];
    double took = part_of(part.ms, 0.1);
    if (part.draw) {
      draws += took;
      continue;
    }
    if (part.pass) took += std::exchange(draws, 0.0);
    all += took;
    if (part.pass) passes += took;
    if (part.pass) {
      std::printf("  %3u  %4ux%-4u  %4u draws  %7.3f ms\n", number++, part.area.width, part.area.height, part.draws, took);
    } else if (took >= 0.005) {
      std::printf("       between, %u barriers       %7.3f ms\n", part.others, took);
    }
  }
  std::printf("  all %.3f ms, in the passes %.3f\n", all, passes);
  if (watched >= 0) print_draws(player, times.parts(), folder);
  times.destroy();
  return 0;
}

// As the game asks for it (Reborn's frame_rate.cpp, RaiseTimerResolution). Windows 11 counts a program with no window in
// front as one that may be slow, and gives it hardly anything of a card that others keep busy: beside two games a frame
// of this bench took 400 ms without this call and 9 with it.
void ask_for_full_power() {
#if defined(_WIN32)
  struct State {
    ULONG version = 1, control = 5, state = 0;  // the speed and the timer are ours to set, and neither is throttled
  } state;
  using Set = BOOL(WINAPI*)(HANDLE, int, void*, DWORD);
  if (const auto set = reinterpret_cast<Set>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "SetProcessInformation"))) {
    set(GetCurrentProcess(), 4, &state, sizeof(state));  // ProcessPowerThrottling
  }
#endif
}

int main(int argc, char** argv) {
  std::string path, set, pictures, list, used;
  bool ask = false, dry = false, changes = false, check = false, count_calls = false, cold = false;
  bool count_binds = false, hold = false;
  bool in_order = false, gpu = false, places = false, every = false, announced = false;
  int passes = -1, watched = -1, anisotropy = -1;
  std::string shaders;
  float scale = 0.0f;
  double seconds = 10.0;
  uint32_t loops = 0, load_workers = 0, submit_after = 0, submit_busy = 0;
  bool wait_pipelines = false, hidden = false, vsync = false, replace = false, second = false;
  int show_when = 0;
  bool seen = false;
  std::string ways;
  uint32_t window_width = 0, window_height = 0, images = 3;
  uint32_t keep_width = 0, keep_height = 0;
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    const char* next = i + 1 < argc ? argv[i + 1] : "";
    if (a == "--set") set = next, ++i;
    else if (a == "--scale") scale = float(std::atof(next)), ++i;
    else if (a == "--seconds") seconds = std::atof(next), ++i;
    else if (a == "--loops") loops = uint32_t(std::atoi(next)), ++i;
    else if (a == "--pictures") pictures = next, ++i;
    else if (a == "--keep") std::sscanf(next, "%ux%u", &keep_width, &keep_height), ++i;
    else if (a == "--wait-pipelines") wait_pipelines = true;
    else if (a == "--list") list = next, ++i;
    else if (a == "--ask") ask = true;
    else if (a == "--hold") hold = true;
    else if (a == "--used") used = next, ++i;
    else if (a == "--dry") dry = true;
    else if (a == "--changes") changes = true;
    else if (a == "--check") check = true;
    else if (a == "--announced") announced = true;
    else if (a == "--calls") count_calls = true;
    else if (a == "--binds") count_binds = true;
    else if (a == "--cold") cold = true;
    else if (a == "--in-order") in_order = true;
    else if (a == "--gpu") gpu = true;
    else if (a == "--passes") passes = std::atoi(next), ++i;
    else if (a == "--draws") watched = std::atoi(next), ++i;
    else if (a == "--shaders") shaders = next, ++i;
    else if (a == "--submits") std::sscanf(next, "%u,%u", &submit_after, &submit_busy), ++i;
    else if (a == "--places") places = true;
    else if (a == "--every") every = true;
    else if (a == "--anisotropy") anisotropy = std::atoi(next), ++i;
    else if (a == "--load-workers") load_workers = uint32_t(std::atoi(next)), ++i;
    else if (a == "--window") std::sscanf(next, "%ux%u", &window_width, &window_height), ++i;
    else if (a == "--hidden") hidden = true;
    else if (a == "--images") images = uint32_t(std::atoi(next)), ++i;
    else if (a == "--show-when") show_when = std::atoi(next), ++i;
    else if (a == "--vsync") vsync = true;
    else if (a == "--ways") ways = next, ++i;
    else if (a == "--seen") seen = true;
    else if (a == "--replace") replace = true;
    else if (a == "--second") second = true;
    else path = a;
  }
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  ask_for_full_power();
  auto player = std::make_unique<Player>();
  if (path.empty() || !player->load(path.c_str())) {
    std::fprintf(stderr, "bench: no tape\n");
    return 2;
  }
  SessionConfig config;
  config.set_path = set.empty() && list.empty() ? player->header.set_path : set;
  if (config.set_path.empty() && list.empty()) {
    std::fprintf(stderr, "bench: the tape names no prepared set of shaders (its program made them itself): --set\n");
    return 2;
  }
  config.scale = scale > 0.0f ? scale : player->header.scale;
  if (!(scale > 0.0f)) config.scale_y = player->header.scale_y;
  config.msaa = player->header.msaa;
  config.alpha_to_coverage = player->header.alpha_to_coverage;
  config.compile_workers = (pictures.empty() || hold) && !wait_pipelines;
  // As the program has it (port/app/src/bind_render.cpp): the pixel shaders know their textures. For the pictures each is
  // made before the draw that asks for it.
  if constexpr (requires { config.match; }) {
    if (!std::getenv("BF_RENDER_MATCH")) config.match = !pictures.empty() && !hold ? 2 : 1;
  }
  if (cold) config.unused_frames = kColdFrames;
  set_load_workers(config, load_workers);
  if (in_order) set_in_order(config);
  if (submit_after) set_submits(config, submit_after, submit_busy);
  player->own_submits = submit_after != 0;
  const resources::PhysicalMemory memory{player->memory, player->header.memory_bytes};
  std::string error;
#if defined(BENCH_WINDOW)
  auto window = std::make_unique<BenchWindow>();  // it goes before the session
  if (window_width && !window->open(window_width, window_height, hidden)) {
    std::fprintf(stderr, "bench: no window\n");
    return 1;
  }
  if (window_width) config.window = window->native();
#else
  if (window_width) {
    std::fprintf(stderr, "bench: built without the window: bench.py --window\n");
    return 2;
  }
  (void)hidden, (void)images, (void)show_when, (void)vsync, (void)ways, (void)seen;
#endif
  if (!player->session.create(config, memory, &error)) {
    std::fprintf(stderr, "bench: %s\n", error.c_str());
    return 1;
  }
  if (player->header.shadow_scale > 0.0f) player->session.set_shadow_scale(player->header.shadow_scale);
  if constexpr (requires { player->session.set_call_thread(true); }) {
    if (second && !player->session.set_call_thread(true)) {
      std::fprintf(stderr, "bench: no thread for the driver's calls\n");
      return 1;
    }
  }
  player->session.set_pipeline_wait(0.0, hold && !pictures.empty() ? 50.0 : 0.0);
  player->session.samplers().anisotropic_override = anisotropy;
  const auto replacer = replace ? std::make_unique<Replacer>(player->session) : nullptr;
  if (replacer && !replacer->create()) {
    std::fprintf(stderr, "bench: no pictures in place of the textures\n");
    return 1;
  }
  std::printf("%s: %zu frames, scale %.2f, %zu ranges announced (%.1f MB)\n", path.c_str(), player->frames.size(),
              config.scale, player->touched.size(), double(player->original.size()) / 1048576.0);
  const size_t frames = player->frames.size();
  if constexpr (requires { player->session.note_drawn_in(used); }) {
    if (!used.empty()) player->session.note_drawn_in(used);
    if (hold) player->session.draws().pipelines()->hold_prepared(true);
  }
  if (!list.empty()) {
    if (!player->session.open_pipelines(list, &error)) std::fprintf(stderr, "bench: the list: %s\n", error.c_str());
    // As a match's start has it: they are made while the game loads.
    const auto begin = Clock::now();
    while (!player->session.stored_pipelines().finished() && ms(Clock::now() - begin) < 600000.0) {
      player->session.end_frame();
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    const StoredPipelines& s = player->session.stored_pipelines();
    std::printf("list: %u records, %u shaders that know their textures and %u pipelines as they are; the driver's results: "
                "%s\n", s.records, s.matched_known, s.general_known, bf_shaders::CacheOwnerName(s.cache));
    for (const auto& [whose, part] : {std::pair{"menu", s.page}, std::pair{"maps", s.level}}) {
      std::printf("list: for the %s %u asked for, %u made until %.0f ms, %u refused, %u from the driver's results\n",
                  whose, part.asked, part.made, part.ms, part.failed, part.cached);
    }
  }
  player->ask = ask;
  if (changes || check) player->find_changes();
  player->own_vertices.assign(player->events.size(), 0);
  if constexpr (requires(DrawCall c) { c.own_vertices; }) {
    if (!announced) player->find_own_vertices();
  }
  player->give_changes = changes || check;
  if (check) check_changes(player->session.draws());
  if (!pictures.empty()) {
    const uint32_t count = loops ? loops : 6;
    player->pictures = pictures;
    player->keep_width = keep_width, player->keep_height = keep_height;
    player->picture_list = std::fopen((pictures + "/pictures.txt").c_str(), "wb");
    if (!player->picture_list) {
      std::fprintf(stderr, "bench: cannot write %s/pictures.txt\n", pictures.c_str());
      return 1;
    }
    std::pair<uint64_t, uint64_t> before;
    for (uint32_t loop = 0; loop < count; ++loop) {
      player->take_pictures = loop + 1 == count;
      if (player->take_pictures) before = shaders_so_far(player->session.draws());
      for (size_t f = 0; f < frames; ++f) player->play(f);
      player->restore();
    }
    player->session.device().wait_idle();
    std::fclose(player->picture_list);
    if (check) print_broken(player->session.draws());
    if constexpr (requires { player->session.draws().stats().matched_first; }) {
      if (player->session.draws().matched()->on()) print_first(player->session.draws(), double(count) * double(frames));
    }
    std::printf("pictures: %zu frames, front buffers of one colour: %u, frames without a scene: %u\n", frames,
                player->one_colour_fronts, player->empty_frames);
    if (player->empty_frames) {
      std::fprintf(stderr, "bench: no large picture of these frames holds a scene, so they prove nothing\n");
      return 3;
    }
    print_shaders(player->session.draws(), before);
    return 0;
  }
  // Until every pipeline is there and the textures are loaded.
  const auto begun = Clock::now();
  uint32_t warm = 0, quiet = 0, asked_shaders = 0;
  while (quiet < 3 && ms(Clock::now() - begun) < 300000.0) {
    uint32_t missing = 0;
    for (size_t f = 0; f < frames; ++f) {
      player->play(f);
      missing += player->not_drawn;
    }
    player->restore();
    if (!shaders_made(player->session.draws(), &asked_shaders)) ++missing;
    quiet = missing ? 0 : quiet + 1;
    ++warm;
  }
  std::printf("warm after %u loops, %.1f s; %u pipelines the draws began\n", warm, ms(Clock::now() - begun) / 1000.0,
              player->session.draws().pipelines()->new_count());
  if (ask) {
    std::printf("asked ahead for %llu draws (%.2f us each), %llu refused: %llu pipelines begun by asking, %llu by the "
                "draws all the same\n",
                (unsigned long long)player->asked, player->ask_ms * 1000.0 / double(std::max<uint64_t>(1, player->asked)),
                (unsigned long long)player->ask_refused, (unsigned long long)player->begun_asking,
                (unsigned long long)player->begun_drawing);
    player->ask = false;
  }
  if (dry) {
    player->session.device().wait_idle();
    player->session.device().graphics.set_dry(true);
  }
  CallCounts driver;
  if (count_calls) {
    player->session.device().wait_idle();
    driver.wrap(player->session.device().fn);
  }
  BindKinds binds;
  if (count_binds) binds.wrap(player->session);
  const auto shaders_before = shaders_so_far(player->session.draws());
  if (gpu || passes >= 0) {
    const int code = gpu ? play_gpu(*player, seconds, in_order)
                         : play_passes(*player, seconds, size_t(passes), watched, shaders);
    player->session.device().wait_idle();
    print_shaders(player->session.draws(), shaders_before);
    return code;
  }
  if (cold) {
    play_cold(*player, loops ? loops : 20, count_calls ? &driver : nullptr);
    player->session.device().graphics.set_dry(false);
    player->session.device().wait_idle();
    print_shaders(player->session.draws(), shaders_before);
    return 0;
  }
#if defined(BENCH_WINDOW)
  if (window_width) {
    if (!window->start(player->session, images, show_when, vsync, seen, &error)) {
      std::fprintf(stderr, "bench: the window: %s\n", error.c_str());
      return 1;
    }
    player->window = window.get();
    for (const auto begin = Clock::now(); ms(Clock::now() - begin) < 1000.0; player->restore()) {
      for (size_t f = 0; f < frames; ++f) player->play(f);
    }
    window->count_from_here();
    // --ways: they take turns, two seconds each.
    if (!ways.empty()) {
      std::vector<BenchWindow::Way> each;
      for (char c : ways) {
        if (c >= '0' && c <= '7') each.emplace_back().when = c - '0';
      }
      for (const auto begin = Clock::now(); ms(Clock::now() - begin) < seconds * 1000.0;) {
        for (BenchWindow::Way& way : each) {
          window->begin_way(way);
          for (const double length : {300.0, 2000.0}) {  // the first is for the way to settle
            for (const auto now = Clock::now(); ms(Clock::now() - now) < length; player->restore()) {
              for (size_t f = 0; f < frames; ++f) player->play(f);
            }
            if (length < 1000.0) window->count_from_here();
          }
          window->end_way(way);
        }
      }
      for (BenchWindow::Way& way : each) BenchWindow::print_way(way);
      window->print_unseen();
      window->close();
      print_shaders(player->session.draws(), shaders_before);
      return 0;
    }
  }
#endif
  binds.clear();
  std::vector<double> busy, wall;
  double kinds[kKinds] = {};
  uint64_t calls[kKinds] = {};
  uint64_t counted = 0;
  player->took_us.resize(player->events.size());
  player->event_kind.assign(player->events.size(), uint8_t(kKinds));
  player->keep_times = true;
  std::vector<std::vector<double>> ran(frames);  // the ticks of each frame's loops
  const uint64_t first_tick = __rdtsc(), first_submits = player->session.stats().submits;
  bf::render::backend::CallThread& made = player->session.call_thread();
  made.set_timed(true);
  const bf::render::backend::CallThread::Stats made_before = made.stats();
  const auto start = Clock::now();
  for (uint32_t loop = 0; loops ? loop < loops : ms(Clock::now() - start) < seconds * 1000.0; ++loop) {
    for (size_t f = 0; f < frames; ++f) {
      double before[kKinds];
      uint64_t before_calls[kKinds];
      std::copy(std::begin(player->kind_ms), std::end(player->kind_ms), before);
      std::copy(std::begin(player->kind_calls), std::end(player->kind_calls), before_calls);
      const auto begin = Clock::now();
      const uint64_t ticks = thread_ticks();
      const double took = player->play(f);
      ran[f].push_back(double(thread_ticks() - ticks));
      const double all = ms(Clock::now() - begin);
      if (!f) continue;
      busy.push_back(took);
      wall.push_back(all);
      for (uint32_t k = 0; k < kKinds; ++k) {
        kinds[k] += player->kind_ms[k] - before[k];
        calls[k] += player->kind_calls[k] - before_calls[k];
      }
      ++counted;
    }
    player->restore();
  }
#if defined(BENCH_WINDOW)
  if (window_width) window->print();
#endif
  double sum = 0.0, all = 0.0;
  for (double v : busy) sum += v;
  for (double v : wall) all += v;
  const double n = double(std::max<uint64_t>(counted, 1));
  std::printf("frames %llu\n", (unsigned long long)counted);
  std::printf("processor ms a frame: mean %.3f  median %.3f  p99 %.3f  longest %.3f\n", sum / n, part_of(busy, 0.5),
              part_of(busy, 0.99), part_of(busy, 1.0));
  std::printf("wall ms a frame: mean %.3f  median %.3f  p99 %.3f\n", all / n, part_of(wall, 0.5), part_of(wall, 0.99));
  const double tick_ms = ms(Clock::now() - start) / double(__rdtsc() - first_tick);
  double ran_half = 0.0, ran_tenth = 0.0;
  for (size_t f = 1; f < frames; ++f) {
    ran_half += part_of(ran[f], 0.5) * tick_ms / double(std::max<size_t>(frames, 2) - 1);
    ran_tenth += part_of(ran[f], 0.1) * tick_ms / double(std::max<size_t>(frames, 2) - 1);
  }
  std::printf("the thread ran: %.3f ms a frame, %.3f in the best tenth of the loops; %.1f submits a frame\n", ran_half,
              ran_tenth,
              double(player->session.stats().submits - first_submits) / std::max(1.0, n * double(frames) /
                                                                                      double(std::max<size_t>(frames, 2) - 1)));
  if (second) {
    const double all_frames = std::max(1.0, n * double(frames) / double(std::max<size_t>(frames, 2) - 1));
    const bf::render::backend::CallThread::Stats now = made.stats();
    std::printf("the driver's thread: %.3f ms a frame in %.0f calls, %.0f KB; it slept %.1f times and was woken %.1f times, "
                "the ring was full %.2f times and all of it waited for %.2f times\n",
                (now.busy_ms - made_before.busy_ms) / all_frames, double(now.calls - made_before.calls) / all_frames,
                double(now.bytes - made_before.bytes) / 1024.0 / all_frames, double(now.slept - made_before.slept) / all_frames,
                double(now.wakes - made_before.wakes) / all_frames, double(now.rooms - made_before.rooms) / all_frames,
                double(now.finishes - made_before.finishes) / all_frames);
  }
  // Each call's median over the loops, of the frames that count.
  double steady[kKinds] = {}, steady_all = 0.0;
  for (size_t f = 1; f < frames; ++f) {
    for (size_t i = player->frames[f].first; i < player->frames[f].last; ++i) {
      std::vector<float>& t = player->took_us[i];
      if (t.empty() || player->event_kind[i] >= kKinds) continue;
      std::nth_element(t.begin(), t.begin() + ptrdiff_t(t.size() / 2), t.end());
      steady[player->event_kind[i]] += t[t.size() / 2] / 1000.0;
    }
  }
  const double of = double(std::max<size_t>(frames, 2) - 1);
  for (double v : steady) steady_all += v / of;
  std::printf("steady ms a frame: %.3f\n", steady_all);
  for (uint32_t k = 0; k < kKinds; ++k) {
    if (!calls[k]) continue;
    std::printf("  %-9s %8.1f calls  %8.3f ms  %8.2f us a call   steady %8.3f ms  %8.2f us a call\n", kNames[k],
                double(calls[k]) / n, kinds[k] / n, kinds[k] * 1000.0 / double(calls[k]), steady[k] / of,
                steady[k] / of * 1000.0 / (double(calls[k]) / n));
  }
  const HostSession::Stats& s = player->session.stats();
  std::printf("submits a frame %.1f; redrawn %llu; failed submits %llu\n", double(s.submits) / double(s.frames),
              (unsigned long long)s.redrawn, (unsigned long long)s.failed_submits);
  for (uint32_t i = 0; i < uint32_t(DrawResult::kCount); ++i) {
    if (s.results[i]) std::printf("  %s %.1f", draw_result_name(DrawResult(i)), double(s.results[i]) / double(s.frames));
  }
  std::printf("\n");
  print_kept(player->session.draws(), double(s.frames));
  print_copied(player->session, double(s.frames));
  if (count_calls) driver.print(std::max(1.0, double(busy.size()) * double(frames) / of));
  if (count_binds) binds.print(std::max(1.0, double(busy.size()) * double(frames) / of));
  if (check) print_broken(player->session.draws());
  player->session.device().graphics.set_dry(false);
  player->session.device().wait_idle();
  if (places) {
    const bf::render::backend::CardMemory memory = player->session.device().card_memory();
    std::printf("the program holds %llu MB of the %llu MB it may\n", (unsigned long long)(memory.used >> 20),
                (unsigned long long)(memory.budget >> 20));
    bf::render::backend::print_places(player->session.device(), player->session.allocator(), every);
  }
  print_shaders(player->session.draws(), shaders_before);
  return 0;
}
