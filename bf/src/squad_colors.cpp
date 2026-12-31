// The squad's colour (TekRantGaming, 18 Nov 2026: "change the color of squad UI, player and squad mate icons in the
// world and on the map/minimap to a brighter Green").
//
// The game's HUD icons are white pictures in its icon atlas, tinted when drawn by their kind's colour from the level's
// HUD data (run hud_green1: the squad mates' icons and the squad's list drawn blue). The colours as drawn (runs
// hud_green6, sub_8241FA58's r4 for each kind on the minimap): UIHudIcon_SquadMember (4) 0.510 0.663 0.875, the
// player's own (LocalPlayer, 0) 0.439 0.561 0.322; the vehicles' icons white (their pictures coloured). Those two
// colours, as floats wherever they are in guest memory (the level's HUD data and its copies), become a brighter green
// a few seconds after each level is up (a thread of its own: reading all of guest memory takes about a second), and a
// map's icon drawn in either is drawn in the green (the hook, for any copy made later). The player's game only.
//
// 29 Nov 2026 (GitHub issue 102, a player: the green is too loud; TekRantGaming: "we'll make the colour an optional
// setting"): Settings, Gameplay, HUD, Squad colour (bf_hud_squad_colour): Radar green (the default, as before), the
// original game's own light blue, and the player's two, Shallow water #7DB1A2 and Palm green #606E3A. A change applies
// at once in a match: the scan runs again, taking the original colours and every colour chosen before in this run to
// the new one (the player's own copies are the squad's colour with the lowest bit of its blue flipped, so Original
// can give them back their olive).

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include <SDL3/SDL_thread.h>

#include "capture_points.h"
#include "colour_vision.h"
#include "dev_guest_memory.h"
#include "guest_readable.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cstdio>

#include <sys/mman.h>  // mincore
#include <unistd.h>
#endif

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xmemory.h>

REXCVAR_DECLARE(bool, server);
REXCVAR_DEFINE_BOOL(bf_hud_squad_icons_smooth, true, "BF1943",
                    "Each squad mate's icon in the world follows him on every frame");
REXCVAR_DEFINE_BOOL(bf_hud_squad_bright_green, true, "BF1943",
                    "The squad's and the player's own icons on the HUD, the minimap and the maps in bf_hud_squad_colour "
                    "(false: the game's own colours, as bf_hud_squad_colour original)");
REXCVAR_DEFINE_STRING(bf_hud_squad_colour, "green", "BF1943",
                      "The squad's colour on the HUD, the minimap and the maps: green (radar green, the default), "
                      "original (the game's own light blue), water (#7DB1A2) or palm (#606E3A)");

namespace bf1943 {
bool InMatch();      // auto_join.cpp
bool LevelLoaded();  // auto_join.cpp
}  // namespace bf1943

namespace {

uint32_t Load32(const uint8_t* base, uint32_t a) {
  const uint8_t* p = base + a;
  return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}
float LoadF(const uint8_t* base, uint32_t a) {
  const uint32_t v = Load32(base, a);
  float f;
  std::memcpy(&f, &v, 4);
  return f;
}
void StoreF(uint8_t* base, uint32_t a, float f) {
  uint32_t v;
  std::memcpy(&v, &f, 4);
  uint8_t* p = base + a;
  p[0] = uint8_t(v >> 24), p[1] = uint8_t(v >> 16), p[2] = uint8_t(v >> 8), p[3] = uint8_t(v);
}

// Whether guest memory is there (dev_guest_memory.h: a one byte read of each page through the kernel; VirtualQuery,
// used here before, took up to 100 us in the game's large committed regions, for every marker and every team mate
// every frame: 12 FPS at the start of a round with bots, the user, 20 Nov 2026).
// cpuopt (2 Dec 2026): asked of the guest's own page table (guest_readable.h, as the bots' checks are) instead of the
// kernel: a lock and a few table reads instead of a system call (ReadProcessMemory about 0.35 us, Linux's
// process_vm_readv 1.2 us) for every squad marker and two for every team mate on every frame: 1% of a game thread's
// samples in a full Guadalcanal at 3 cores (run prof2_gc3_base). The answer is the same: the game's memory is
// committed and readable in its page table exactly where it is on the host. BF_AB_SQUAD_KERNEL_READ=1: the kernel read.
bool KernelRead() {
  static const bool on = [] {
    const char* v = std::getenv("BF_AB_SQUAD_KERNEL_READ");
    return v && *v == '1';
  }();
  return on;
}
bool Mapped(const uint8_t* base, uint32_t address, uint32_t size) {
  // Linux too (ally-0486, 30 Nov 2026): dev::GuestReadable reads through process_vm_readv there; this returned false
  // on Linux since 19 Nov (written a day before the Linux read existed), so map icons and the smooth squad markers
  // never took the chosen colour for a Linux player.
  if (address < 0x10000) return false;
  if (!KernelRead()) {
    auto* state = rex::system::kernel_state();
    if (rex::memory::Memory* memory = state ? state->memory() : nullptr)
      return bf1943::GuestCommittedReadable(memory, address, size);
  }
  return bf1943::dev::GuestReadable(base, address, size);
}

// The colours replaced: the squad's light blue and the player's olive, as the game's floats (big endian words).
constexpr uint32_t kSquadBlue[3] = {0x3F028F5C, 0x3F29BA5E, 0x3F600000};
constexpr uint32_t kPlayerOlive[3] = {0x3EE0C49C, 0x3F0F9DB2, 0x3EA4DD2F};

bool Is(const uint8_t* base, uint32_t a, const uint32_t (&c)[3]) {
  return Load32(base, a) == c[0] && Load32(base, a + 4) == c[1] && Load32(base, a + 8) == c[2];
}

// The Squad colour choices (bf_hud_squad_colour), in the row's order: each one's squad colour as floats, and the
// Flash HUD squad list's 0x00RRGGBB (green's as it always was: 0.30, 1.0, 0.36 times 255, cut).
struct Colour {
  const char* value;
  float rgb[3];
  uint32_t flash;
};
constexpr int kOriginal = 1;
constexpr Colour VisionSquad(const char* name, bf1943::cv::Vision v) {
  const uint32_t c = bf1943::cv::kPalettes[v][bf1943::cv::kSquad].rgb;
  return {name, {float((c >> 16) & 255) / 255.0f, float((c >> 8) & 255) / 255.0f, float(c & 255) / 255.0f}, c};
}
constexpr int kVisionFirst = 4;  // kColours' first colour vision entry (Vision 1)
constexpr Colour kColours[] = {
    {"green", {0.30f, 1.0f, 0.36f}, 0x4CFF5Bu},
    {"original", {0.510f, 0.663f, 0.875f}, 0x82A9DFu},  // its floats in guest memory are kSquadBlue's words
    {"water", {0x7D / 255.0f, 0xB1 / 255.0f, 0xA2 / 255.0f}, 0x7DB1A2u},
    {"palm", {0x60 / 255.0f, 0x6E / 255.0f, 0x3A / 255.0f}, 0x606E3Au},
    // Colour vision (colour_vision.h, 17 Dec 2026): with a mode on, its palette's squad colour, whatever the Squad
    // colour row says (the palette's colours are checked against each other; a squad colour of the player's would not
    // be). One each, so a change from one mode to another finds the last one's colour in guest memory.
    VisionSquad("protanopia", bf1943::cv::kProtanopia),
    VisionSquad("deuteranopia", bf1943::cv::kDeuteranopia),
    VisionSquad("tritanopia", bf1943::cv::kTritanopia),
};
constexpr int kColourCount = int(sizeof(kColours) / sizeof(kColours[0]));

uint32_t Bits(float f) {
  uint32_t v;
  std::memcpy(&v, &f, 4);
  return v;
}
// A choice's colour for the squad (player false) or the player's own (true), as the game's float words.
void Words(int choice, bool player, uint32_t (&out)[3]) {
  if (choice == kOriginal) {
    for (int c = 0; c < 3; ++c) out[c] = player ? kPlayerOlive[c] : kSquadBlue[c];
    return;
  }
  for (int c = 0; c < 3; ++c) out[c] = Bits(kColours[choice].rgb[c]);
  if (player) out[2] ^= 1u;  // one bit apart from the squad's: drawn the same, told apart when it changes again
}
void StoreWords(uint8_t* base, uint32_t a, const uint32_t (&w)[3]) {
  for (int c = 0; c < 3; ++c) {
    uint8_t* p = base + a + 4 * c;
    p[0] = uint8_t(w[c] >> 24), p[1] = uint8_t(w[c] >> 16), p[2] = uint8_t(w[c] >> 8), p[3] = uint8_t(w[c]);
  }
}

// The choice now (kept by the Tick, from the cvar; -1 before the first look), and each choice that has been put into
// guest memory in this run (a bit each; the original's colours are always there to be found).
std::atomic<int> g_choice{-1};
std::atomic<uint32_t> g_used{1u << kOriginal};

int ChoiceFromCvar() {
  if (const bf1943::cv::Vision v = bf1943::cv::Chosen(); v != bf1943::cv::kOff) return kVisionFirst + int(v) - 1;
  if (!REXCVAR_GET(bf_hud_squad_bright_green)) return kOriginal;
  const std::string v = REXCVAR_GET(bf_hud_squad_colour);
  for (int i = 0; i < kColourCount; ++i)
    if (v == kColours[i].value) return i;
  return 0;  // anything else: the default green
}
int ChoiceNow() {
  int c = g_choice.load(std::memory_order_relaxed);
  if (c < 0) g_choice.store(c = ChoiceFromCvar(), std::memory_order_relaxed);
  return c;
}

// The colours to look for when `target` goes in: the original's and those of each other choice used in this run, for
// the squad and for the player.
struct Known {
  uint32_t words[2 * kColourCount][3];
  bool player[2 * kColourCount];
  uint32_t flash[kColourCount];
  int n = 0, flashes = 0;
};
Known KnownColours(int target, uint32_t used) {
  Known k{};
  for (int i = 0; i < kColourCount; ++i) {
    if (i == target || !(used & (1u << i))) continue;
    for (int pl = 0; pl < 2; ++pl) Words(i, pl != 0, k.words[k.n]), k.player[k.n++] = pl != 0;
    k.flash[k.flashes++] = kColours[i].flash;
  }
  return k;
}
int Find(const uint8_t* base, uint32_t a, const Known& k) {
  for (int i = 0; i < k.n; ++i)
    if (Is(base, a, k.words[i])) return i;
  return -1;
}

// Every copy of the squad's and the player's colours in guest memory (the original's, or a choice's from before in
// this run), made the chosen one's.
void Scan(uint8_t* base, int target, uint32_t used) {
  const auto t0 = std::chrono::steady_clock::now();
  const Known known = KnownColours(target, used);
  uint32_t squad_to[3], player_to[3];
  Words(target, false, squad_to), Words(target, true, player_to);
  const uint32_t flash_to = kColours[target].flash;
  int squad = 0, player = 0, flash = 0, team = 0, team_flash = 0;
  uint64_t read = 0;  // bytes
  // Colour vision (colour_vision.h): the friendly and enemy colours too, the palette's or back to the game's.
  const bf1943::cv::TeamSwap team_swap = bf1943::cv::TeamSwapNow();
  // Ours: the first byte of every word that can begin one of these colours (the floats' 0x3E and 0x3F, the Flash words'
  // 0xFF and 0x00), and whether a zero word can. All other words cost one look, and that is nearly all of the memory.
  bool begins[256] = {}, zero_begins = false;
  begins[0x00] = begins[0xFF] = true;
  for (int i = 0; i < known.n; ++i) begins[known.words[i][0] >> 24] = true, zero_begins |= known.words[i][0] == 0;
  for (int i = 0; i < known.flashes; ++i) zero_begins |= known.flash[i] == 0;
  for (int i = 0; i < team_swap.n; ++i) {  // SwapTeamAt takes a colour that is up to 0.0006 off
    const float least = std::max(0.0f, team_swap.from[i][0] - 0.001f), most = team_swap.from[i][0] + 0.001f;
    for (uint32_t b = Bits(least) >> 24; b <= Bits(most) >> 24; ++b) begins[b] = true;
    zero_begins |= least == 0.0f;
  }
  // One writable range of guest memory [start, end): every copy of a known colour in it made the chosen one's.
  auto scan_range = [&](uint64_t start, uint64_t end) {
    read += end - start;
    for (uint64_t p = start; p + 12 <= end; p += 4) {
      const uint32_t at = uint32_t(p);
      if (const uint32_t first = Load32(base, at); !begins[first >> 24] || (first == 0 && !zero_begins)) continue;
      if (const int t = bf1943::cv::SwapTeamAt(base, at, team_swap)) {
        ++(t == 1 ? team : team_flash);
        continue;
      }
      // The Flash HUD's own copies (run hud_names3): its text fields' colour 0xFF82A9DF (alpha, red, green, blue;
      // the squad list's names) and its scripts' value 0x0082A9DF (the colour the HUD's script gives the list).
      // A choice's own as the same two words, its alpha 0xFF or 0x00.
      if (const uint32_t v = Load32(base, at); (v >> 24) == 0xFF || (v >> 24) == 0x00) {
        bool hit = false;
        for (int i = 0; i < known.flashes && !hit; ++i) hit = (v & 0xFFFFFFu) == known.flash[i];
        if (hit) {
          const uint32_t nv = (v & 0xFF000000u) | flash_to;
          uint8_t* q = base + at;
          q[0] = uint8_t(nv >> 24), q[1] = uint8_t(nv >> 16), q[2] = uint8_t(nv >> 8), q[3] = uint8_t(nv);
          ++flash;
          continue;
        }
      }
      const int which = Find(base, at, known);
      if (which < 0) continue;
      const bool pl = known.player[which];
      StoreWords(base, at, pl ? player_to : squad_to);
      ++(pl ? player : squad);
    }
  };
#if defined(_WIN32)
  // Ours: only what the game holds, and its physical memory once, as Linux reads it below. Every committed page of the
  // guest's 4 GB is far more: all 512 MB of physical memory, three times. Reading that took 4 s of a processor at each
  // level's start, gave memory to 160 MB that the game never touched, and put 1.2 GB on top of what Windows shows.
  uint64_t asked_to = 0;  // the end of the region that Windows was last asked about
  bool writable = false;
  auto scan_writable = [&](uint64_t a, uint64_t to) {
    while (a < to) {
      if (a >= asked_to) {
        MEMORY_BASIC_INFORMATION mbi{};
        if (!VirtualQuery(base + a, &mbi, sizeof(mbi))) break;
        asked_to = uint64_t(static_cast<const uint8_t*>(mbi.BaseAddress) - base) + mbi.RegionSize;
        const bool image = a >= 0x80000000ull && a < 0xA0000000ull;
        writable = mbi.State == MEM_COMMIT && !(mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) && !image &&
                   (mbi.Protect & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE | PAGE_WRITECOPY));
      }
      const uint64_t end = std::min(asked_to, to);
      if (writable) scan_range(a, end);
      a = end;
    }
  };
  std::vector<bf::reborn::GuestRange> held;
  if (auto* state = rex::system::kernel_state(); state && state->memory()) held = bf::reborn::held_memory(*state->memory());
  for (const auto& [from, to] : held) scan_writable(from, to);
  if (held.empty()) scan_writable(0x00010000, 0x100000000ull);
#else
  // Linux (ally-0486): the process's mappings (/proc/self/maps) inside the guest's 4 GB, read and write, outside the
  // image; the same ranges VirtualQuery gives on Windows (pages held read-only for the renderer's write watch are
  // left out on both).
  // Only pages already in memory are read (mincore): a page the game never touched holds no colour, and reading it
  // would make the kernel give it memory (the guest's memory is a shared mapping): the first version read every
  // mapped page, took 10 s and 1.9 GB of the ROG Ally's memory (run a_new_1). The physical memory's 0xC0000000 and
  // 0xE0000000 views are the same pages as 0xA0000000's, so only that one is read.
  const long page = std::max(4096L, sysconf(_SC_PAGESIZE));
  #if defined(__APPLE__)
  using MincoreVec = char*;  // macOS's mincore takes char*, Linux's unsigned char*
  #else
  using MincoreVec = unsigned char*;
  #endif
  std::vector<unsigned char> resident;
  auto scan_resident = [&](uint64_t start, uint64_t end) {
    start = (start + uint64_t(page) - 1) & ~uint64_t(page - 1);
    for (uint64_t chunk = start; chunk < end;) {
      const uint64_t chunk_end = std::min<uint64_t>(end, chunk + (64ull << 20));
      const size_t pages = size_t((chunk_end - chunk + uint64_t(page) - 1) / uint64_t(page));
      resident.assign(pages, 0);
      if (mincore(base + chunk, size_t(chunk_end - chunk), reinterpret_cast<MincoreVec>(resident.data())) == 0) {
        for (size_t i = 0; i < pages;) {
          if (!(resident[i] & 1)) {
            ++i;
            continue;
          }
          size_t j = i;
          while (j < pages && (resident[j] & 1)) ++j;
          scan_range(chunk + uint64_t(i) * uint64_t(page), std::min<uint64_t>(chunk_end, chunk + uint64_t(j) * uint64_t(page)));
          i = j;
        }
      }
      chunk = chunk_end;
    }
  };
  if (FILE* maps = std::fopen("/proc/self/maps", "r")) {
    const uint64_t lo = uint64_t(reinterpret_cast<uintptr_t>(base)), hi = lo + 0x100000000ull;
    char line[512];
    while (std::fgets(line, sizeof(line), maps)) {
      unsigned long long from = 0, to = 0;
      char perms[8] = {};
      if (std::sscanf(line, "%llx-%llx %7s", &from, &to, perms) != 3 || perms[0] != 'r' || perms[1] != 'w') continue;
      if (to <= lo || from >= hi) continue;
      const uint64_t start = std::max<uint64_t>(from, lo + 0x00010000) - lo, end = std::min<uint64_t>(to, hi) - lo;
      if (end <= start || (start >= 0x80000000ull && start < 0xA0000000ull) || start >= 0xC0000000ull) continue;
      scan_resident(start, std::min<uint64_t>(end, 0xC0000000ull));
    }
    std::fclose(maps);
  }
#endif
  REXLOG_INFO("BF HUD: the squad's colour made {} in {} places and {} of the Flash HUD's, the player's in {}, the "
              "team colours (friendly #{:06X}, enemy #{:06X}) in {} and {} of the Flash HUD's, in {:.0f} ms ({} MB read)",
              kColours[target].value, squad, flash, player, team_swap.to_rgb[0], team_swap.to_rgb[1], team, team_flash,
              std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(), read >> 20);
}

// A client player's soldier's feet as they are now (its soldier at +0x138, its vtable 0x82007518, its feet at +0x3D0;
// map_players.cpp): `at` left as it is without one.
void SoldierNow(const uint8_t* base, uint32_t player, float (&at)[3]) {
  if (!base || !Mapped(base, player + 0x138, 4)) return;
  const uint32_t so = Load32(base, player + 0x138);
  if (Mapped(base, so, 0x3E0) && Load32(base, so) == 0x82007518)
    for (int i = 0; i < 3; ++i) at[i] = LoadF(base, so + 0x3D0 + 4 * i);
}

std::atomic<bool> g_scanning{false};
}  // namespace

namespace bf1943 {

// The Squad colour chosen, 0 to 255, for our own drawing (comms_ui.cpp's squad chat, game_menu_map.inc's squad mates,
// hud_glyphs.cpp's kit badges): false for Radar green, the default, which each keeps its own green for, as before.
bool SquadColourChosen(uint8_t (&rgb)[3]) {
  const int c = ChoiceNow();
  if (c == 0) return false;
  const uint32_t f = kColours[c].flash;
  rgb[0] = uint8_t(f >> 16), rgb[1] = uint8_t(f >> 8), rgb[2] = uint8_t(f);
  return true;
}
// The same for the player's own arrow (game_menu_map.inc): Original's is the game's olive, as its HUD draws it.
bool PlayerColourChosen(uint8_t (&rgb)[3]) {
  if (ChoiceNow() != kOriginal) return SquadColourChosen(rgb);
  rgb[0] = 112, rgb[1] = 143, rgb[2] = 82;  // kPlayerOlive's 0.439 0.561 0.322
  return true;
}
// Whether the squad's colour is drawn over the game's own (hud_glyphs.cpp: the squad list's kit badges in the HUD's
// atlas, drawn from the game's blue), and the choice's number (its pictures are drawn again when it changes).
bool SquadBrightGreen() { return !REXCVAR_GET(server) && ChoiceNow() != kOriginal; }
int SquadColourIndex() { return ChoiceNow(); }

// An icon a map is about to draw (flash_mouse.cpp's hook on sub_8241FA58: r4 its colour, four floats, a copy for
// this draw): the squad's or the player's colour drawn in the chosen one. A vehicle's icon takes the colour of who is
// in it (run hud_kit7: the player's own jeep drawn in his colour, so green), so a squad mate's vehicle is too.
void SquadColorsMapIcon(uint8_t* base, uint32_t vec) {
  const int target = ChoiceNow();
  const uint32_t used = g_used.load(std::memory_order_relaxed);
  if (used == (1u << target) || !Mapped(base, vec, 16)) return;  // Original, never changed: nothing to do
  const Known known = KnownColours(target, used);
  const int which = Find(base, vec, known);
  if (which < 0) return;
  uint32_t to[3];
  Words(target, known.player[which], to);
  StoreWords(base, vec, to);
}

// A marker in the world about to be placed on the screen (capture_points.cpp's hook on the icon lookup from
// sub_8246F960; its item, its place at +0x40, is projected right after, by sub_8241DF90). A squad mate's icon (the
// user, 18 Nov 2026: "the in-world squadmate names are nice and smooth when following the squadmates, but the in-world
// kit icons are not") is placed 1.6 m over his feet, but its place moves only now and then while his soldier moves on
// every frame (run hud_kit7: up to a tenth of a metre behind, then caught up). The place of a marker 1.2 to 2.0 m over
// a team mate whose feet are within 1.5 m of it, the nearest team mate being in the squad, is his feet now plus that
// height (1.6 m when within 0.15 of it).
void SquadColorsWorldMarker(uint8_t* base, uint32_t item) {
  if (!REXCVAR_GET(bf_hud_squad_icons_smooth) || REXCVAR_GET(server) || !Mapped(base, item + 0x40, 12)) return;
  const float x = LoadF(base, item + 0x40), y = LoadF(base, item + 0x44), z = LoadF(base, item + 0x48);
  // The team mates' feet, found once a frame for every marker of it (the user, 20 Nov 2026: 27 FPS on US Central's bot
  // server: this ran for each marker over every player, copying the list and checking each soldier's memory twice, so
  // with a dozen friendly bots round the player it cost the game's thread 10 to 25 ms a frame; runs fpsab_*).
  struct Mate {
    float at[3];
    bool squad;
  };
  thread_local std::vector<Mate> mates;
  thread_local std::chrono::steady_clock::time_point built{};
  if (const auto now = std::chrono::steady_clock::now(); now - built > std::chrono::milliseconds(3)) {
    built = now;
    mates.clear();
    for (const MapPlayer& m : MapPlayers()) {
      if (m.enemy) continue;
      Mate mate{{m.x, m.y, m.z}, m.squad};
      SoldierNow(base, m.id, mate.at);
      mates.push_back(mate);
    }
  }
  float best = 1.5f, feet[3] = {};
  bool squad = false;
  for (const Mate& m : mates) {
    const float d = std::hypot(m.at[0] - x, m.at[2] - z), up = y - m.at[1];
    if (d >= best || up < 1.2f || up > 2.0f) continue;
    best = d, squad = m.squad;
    std::copy(m.at, m.at + 3, feet);
  }
  if (!squad) return;
  const float up = y - feet[1];
  StoreF(base, item + 0x40, feet[0]);
  StoreF(base, item + 0x44, feet[1] + (std::fabs(up - 1.6f) < 0.15f ? 1.6f : up));
  StoreF(base, item + 0x48, feet[2]);
}

// From the pad hook (auto_join.cpp), each frame: a few seconds after a level is up, the scan, once a level, and again
// at once when the Squad colour is changed in a match (Settings, Gameplay; the pause menu's Settings too).
void SquadColorsTick(uint8_t* base) {
  if (REXCVAR_GET(server)) return;
  const int target = ChoiceFromCvar();
  g_choice.store(target, std::memory_order_relaxed);
  static bool was_up = false;
  static std::chrono::steady_clock::time_point up_at{};
  static bool done = false;
  static int scanned = -1;  // the choice this level's memory was last scanned for
  const bool up = InMatch() && LevelLoaded();
  if (up && !was_up) up_at = std::chrono::steady_clock::now(), done = false;
  was_up = up;
  if (!up || g_scanning.load() || (done && scanned == target)) return;
  if (!done && std::chrono::steady_clock::now() - up_at < std::chrono::seconds(4)) return;
  const bool changed = done;
  done = true, scanned = target;
  const uint32_t used = g_used.load();
  if (used == (1u << target)) return;  // Original, never changed in this run: the game's own colours, as they are
  g_used.store(used | (1u << target));
  if (changed) REXLOG_INFO("BF HUD: Squad colour changed to {} in the match", kColours[target].value);
  g_scanning = true;
  std::thread([base, target, used] {
    // Ours: below the game's threads. It reads 380 MB in 0.3 s, a second or two after the player stands in the world, and on
    // a PC with few processors the game stood still for up to four pictures of 50 to 140 ms.
    SDL_SetCurrentThreadPriority(SDL_THREAD_PRIORITY_LOW);
    Scan(base, target, used);
    g_scanning = false;
  }).detach();
}

}  // namespace bf1943
