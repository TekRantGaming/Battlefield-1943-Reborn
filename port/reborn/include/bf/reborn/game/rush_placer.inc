// The placing tool for Rush (docs/r2d/rush.md, "The placing tool"): whoever makes the mode's maps stands or flies in the game's own
// level, points at a place and presses a key, and that is where the station or a side's start is to be. A part of Reborn's
// ctf_ui.cpp, behind rush_ui.inc, whose letters and marks it takes. Only in a developers' build, and only with
//   BF_RUSH_PLACE=wake (guadalcanal, iwo, sea, arran)
// The program then opens a match of its own on that island (offline_page.inc), for this PC alone, without bots. The sea map has no other
// mode, so there it is a round of Rush, with all that the mode has built. On the Isle of Arran it is Conquest, as on the islands.
//
// A station is asked for, then the other one, then where each side starts, then the next base. The crate's outline stands where
// the crosshair points, its face to whoever looks at it. Every press is saved at once, in the player's folder:
//   rush_places_<map>.txt      the places as they are now, one line each: base, what, x, y, z, the way it looks in degrees
//   rush_places_history.txt    every press ever made, so that none is lost
// The words "a", "b", "attack" and "defend" and the numbers are those of a map's own text (rush_layout.h).
#if defined(BF_DEV_TOOLS)
#include "free_cam.h"
#include "guest_readable.h"
#include "world_sync.h"

namespace bf1943 {
bool LauncherShowing();               // game_menu.cpp
std::filesystem::path MenuUserDir();  // game_menu.cpp
bool LocalOnFoot();                   // look.cpp
std::string LastLevelFolder();        // level_variants.cpp
// bots.cpp: the game's own ray against the level, in the world that the soldier stands in. False when it meets nothing.
bool DevLevelRay(PPCContext& ctx, uint8_t* base, uint32_t soldier, const float from[3], const float to[3], float hit[3], bool* failed);
}  // namespace bf1943

namespace bf::reborn::rush {
namespace {
constexpr int kPlaceBases = 5, kPlaceKinds = 4;
constexpr const char* kPlaceWord[kPlaceKinds] = {"a", "b", "attack", "defend"};
constexpr float kDegree = 3.14159265f / 180;
struct Placed {
  bool set = false;
  float x = 0, y = 0, z = 0, heading = 0;
};
struct Aimed {
  bool on = false, tight = false, steep = false;
  float at[3] = {}, look = 0;  // `look`: the way the eyes look, in degrees from +z towards +x
  double when = -10;
};
struct {
  std::mutex mutex;
  Aimed aim;
} g_placer;
double place_clock() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
uint32_t word_at(const uint8_t* base, uint32_t a) {
  const uint8_t* p = base + a;
  return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}
bool is_there(uint32_t address, uint32_t size) {
  if (address < 0x00100000u || address >= 0xFFF00000u || (address & 3)) return false;
  auto* state = rex::system::kernel_state();
  return state && state->memory() && bf1943::GuestCommittedReadable(state->memory(), address, size);
}

// Which island: its level's folder and its name in the files. Nothing when the tool is not asked for.
const Map* place_map() {
  static const Map* map = []() -> const Map* {
    const char* v = std::getenv("BF_RUSH_PLACE");
    if (!v || !*v) return nullptr;
    for (const Map& m : kMaps)
      if (std::string(v) + "-rush" == m.key) return &m;
    return nullptr;
  }();
  return map;
}
bool place_here() {
  const Map* map = place_map();
  if (!map || !bf1943::InMatch()) return false;
  const std::string level = bf1943::LastLevelFolder();
  if (arran::is_folder(map->folder)) return arran::is_folder(level);
  return map->own_sea ? map_of(level) == map : level.rfind(std::string(map->base).substr(0, 8), 0) == 0;
}

// The files and the order of the places.
struct Places {
  Placed item[kPlaceBases][kPlaceKinds];
  int now = 0;  // base * 4 + kind
  std::vector<int> last;  // what was placed, in turn, for taking back
  bool read = false;
  Placed& at(int i) { return item[i / kPlaceKinds][i % kPlaceKinds]; }
  static std::filesystem::path file(const char* tail) { return bf1943::MenuUserDir() / (std::string("rush_places_") + tail + ".txt"); }
  static std::string name() {
    const std::string key = place_map()->key;
    return key.substr(0, key.size() - 5);
  }
  void load() {
    if (std::exchange(read, true)) return;
    std::ifstream in(file(name().c_str()));
    int base = 0, count = 0;
    std::string word;
    Placed p;
    for (std::string line; std::getline(in, line);) {
      std::istringstream s(line);
      if (!(s >> base >> word >> p.x >> p.y >> p.z >> p.heading) || base < 1 || base > kPlaceBases) continue;
      for (int k = 0; k < kPlaceKinds; ++k)
        if (word == kPlaceWord[k]) p.set = true, item[base - 1][k] = p, ++count;
    }
    now = next_free(-1);
    REXLOG_INFO("BF rush places: the tool is on, {} places read from {}", count, file(name().c_str()).string());
  }
  // The next one that has no place yet, behind `from`; the one behind it when all have theirs.
  int next_free(int from) {
    constexpr int all = kPlaceBases * kPlaceKinds;
    for (int i = 1; i <= all; ++i)
      if (const int k = (from + i) % all; !at(k).set) return k;
    return (from + 1) % all;
  }
  int count() {
    int n = 0;
    for (auto& base : item)
      for (const Placed& p : base) n += p.set;
    return n;
  }
  bool save(const std::string& event) {
    std::string text = std::format("# {}: the places for Rush. One line each: base, what, x, y, z, the way it looks in degrees.\n", place_map()->title);
    for (int i = 0; i < kPlaceBases * kPlaceKinds; ++i)
      if (const Placed& p = at(i); p.set)
        text += std::format("{} {} {:.2f} {:.2f} {:.2f} {:.0f}\n", i / kPlaceKinds + 1, kPlaceWord[i % kPlaceKinds], p.x, p.y, p.z, p.heading);
    // Beside the old file first, then in its place: whatever happens meanwhile, one of the two is whole.
    const std::filesystem::path path = file(name().c_str()), part = std::filesystem::path(path).concat(".new");
    bool ok = false;
    {
      std::ofstream out(part, std::ios::binary | std::ios::trunc);
      out << text;
      ok = bool(out.flush());
    }
    std::error_code error;
    if (ok) std::filesystem::rename(part, path, error), ok = !error;
    std::ofstream history(file("history"), std::ios::binary | std::ios::app);
    history << std::format("{:%Y-%m-%d %H:%M:%S} UTC  {}  {}\n", std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()), name(), event);
    REXLOG_INFO("BF rush places: {} ({})", event, ok ? path.string() : "NOT SAVED");
    return ok;
  }
};
Places g_places;
std::atomic<float> g_place_turn{0};  // how far the wheel has turned what is being placed, in degrees
std::atomic<bool> g_place_start{false};  // a side's start is being placed, not a crate

// ---- the game's thread: where the crosshair points, and whether a crate fits there

float heading_of(float x, float z) {
  const float h = std::atan2(x, z) / kDegree;
  return h < 0 ? h + 360 : h;
}
// The crate's corners stand at these (metres; the crate is 1.70 x 0.74 and 0.73 high, with the radios 1.1).
constexpr float kCrateX = 0.85f, kCrateZ = 0.37f;

}  // namespace

// Once a pad read, before the free camera has it. What the tool needs of the pad: nothing that would hide it.
void place_tick(PPCContext& ctx, uint8_t* base, uint8_t* pad) {
  if (!place_map()) return;
  if (bf1943::freecam::Active()) pad[0] &= uint8_t(~0x80);  // Y, which hides every overlay
  Aimed aim;
  float eye[3], right[3], back[3];
  if (place_here() && bf1943::comms::Camera(eye, right, back)) {
    constexpr uint32_t kManager = 0x82AF3AE4, kSoldierVtable = 0x82007518;
    const uint32_t manager = word_at(base, kManager), player = is_there(manager, 0xBC) ? word_at(base, manager + 0xB8) : 0;
    const uint32_t soldier = is_there(player, 0x13C) ? word_at(base, player + 0x138) : 0;
    if (is_there(soldier, 0x3E0) && word_at(base, soldier) == kSoldierVtable) {
      const float l = std::max(1e-4f, std::hypot(back[0], back[1], back[2]));
      const float look[3] = {-back[0] / l, -back[1] / l, -back[2] / l};
      bool failed = false;
      const auto ray = [&](const float (&from)[3], const float (&to)[3], float (&hit)[3]) { return bf1943::DevLevelRay(ctx, base, soldier, from, to, hit, &failed); };
      float far[3], hit[3];
      for (int i = 0; i < 3; ++i) far[i] = eye[i] + look[i] * 600;
      if (ray(eye, far, hit)) {
        // A little before what it met, then down to what one stands on. Where that lies lower, it met a wall: the crate stands at
        // the wall's foot, half its own depth away from it.
        const float flat = std::max(0.05f, std::hypot(look[0], look[2]));
        const auto down = [&](float away, float over, float (&ground)[3]) {
          const float top[3] = {hit[0] - look[0] / flat * away, hit[1] + over, hit[2] - look[2] / flat * away}, foot[3] = {top[0], top[1] - 40, top[2]};
          return ray(top, foot, ground);
        };
        float ground[3];
        bool there = down(0.03f, 0.1f, ground);
        if (!there || hit[1] - ground[1] > 0.25f) there = down(g_place_start.load() ? 0.5f : kCrateZ + 0.1f, 0.1f, ground);
        if (there) {
          aim.on = true;
          std::copy(ground, ground + 3, aim.at);
          aim.look = heading_of(look[0], look[2]);
          if (!g_place_start.load()) {
            const float h = (aim.look + 180 + g_place_turn.load()) * kDegree, c = std::cos(h), s = std::sin(h);
            float low = 1e9f, high = -1e9f;
            for (int i = 0; i < 8; ++i) {
              constexpr float around[8][2] = {{1, 1}, {1, -1}, {-1, 1}, {-1, -1}, {1, 0}, {-1, 0}, {0, 1}, {0, -1}};
              const float x = around[i][0] * kCrateX, z = around[i][1] * kCrateZ;
              const float px = ground[0] + x * c + z * s, pz = ground[2] - x * s + z * c;
              float met[3];
              for (const float up : {0.45f, 0.95f}) {
                const float from[3] = {ground[0], ground[1] + up, ground[2]}, to[3] = {px, ground[1] + up, pz};
                aim.tight = aim.tight || ray(from, to, met);
              }
              const float over[3] = {px, ground[1] + 0.45f, pz}, under[3] = {px, ground[1] - 2, pz};
              const float y = ray(over, under, met) ? met[1] : ground[1] - 2;
              low = std::min(low, y), high = std::max(high, y);
            }
            aim.steep = high - low > 0.45f;
          }
        }
      }
      static int said = -1;
      if (const int now = failed; std::exchange(said, now) != now) REXLOG_INFO("BF rush places: the level's rays {}", failed ? "DO NOT WORK" : "work");
    }
  }
  aim.when = place_clock();
  std::lock_guard lock(g_placer.mutex);
  g_placer.aim = aim;
}

namespace {
// ---- the screen

// A line of the world, cut off at the eye's own plane.
void WorldLine(ImDrawList* d, const ui::Cam& cam, const float (&a)[3], const float (&b)[3], ImU32 colour, float thick) {
  const auto depth = [&](const float (&p)[3]) { return (p[0] - cam.pos[0]) * cam.fwd[0] + (p[1] - cam.pos[1]) * cam.fwd[1] + (p[2] - cam.pos[2]) * cam.fwd[2]; };
  float p[2][3] = {{a[0], a[1], a[2]}, {b[0], b[1], b[2]}};
  const float za = depth(a), zb = depth(b);
  constexpr float kNear = 0.55f;
  if (za < kNear && zb < kNear) return;
  for (int i = 0; i < 2; ++i)
    if ((i ? zb : za) < kNear) {
      const float t = (kNear - za) / (zb - za);
      for (int q = 0; q < 3; ++q) p[i][q] = a[q] + (b[q] - a[q]) * t;
    }
  ImVec2 s[2];
  float away = 0;
  if (ui::Project(cam, p[0], s[0], &away) && ui::Project(cam, p[1], s[1], &away)) d->AddLine(s[0], s[1], colour, thick);
}
// A shape that stands at a place and looks a way: x to its right, y up, z to its front.
struct Standing {
  const Placed& p;
  float c = std::cos(p.heading * kDegree), s = std::sin(p.heading * kDegree);
  void at(float x, float y, float z, float (&o)[3]) const { o[0] = p.x + x * c + z * s, o[1] = p.y + y, o[2] = p.z - x * s + z * c; }
  void line(ImDrawList* d, const ui::Cam& cam, std::array<float, 3> a, std::array<float, 3> b, ImU32 colour, float thick) const {
    float u[3], v[3];
    at(a[0], a[1], a[2], u), at(b[0], b[1], b[2], v);
    WorldLine(d, cam, u, v, IM_COL32(0, 0, 0, (colour >> 24) * 150 / 255), thick * 2.2f);
    WorldLine(d, cam, u, v, colour, thick);
  }
  void side(ImDrawList* d, const ui::Cam& cam, const std::array<std::array<float, 3>, 4>& q, ImU32 colour) const {
    ImVec2 s2[4];
    float w[3], away = 0;
    for (size_t i = 0; i < 4; ++i)
      if (at(q[i][0], q[i][1], q[i][2], w); !ui::Project(cam, w, s2[i], &away)) return;
    d->AddQuadFilled(s2[0], s2[1], s2[2], s2[3], colour);
  }
  void box(ImDrawList* d, const ui::Cam& cam, float x, float z, float y0, float y1, ImU32 colour, float thick) const {
    for (const float y : {y0, y1}) {
      line(d, cam, {-x, y, -z}, {x, y, -z}, colour, thick), line(d, cam, {x, y, -z}, {x, y, z}, colour, thick);
      line(d, cam, {x, y, z}, {-x, y, z}, colour, thick), line(d, cam, {-x, y, z}, {-x, y, -z}, colour, thick);
    }
    for (const float a : {-x, x})
      for (const float b : {-z, z}) line(d, cam, {a, y0, b}, {a, y1, b}, colour, thick);
  }
  void arrow(ImDrawList* d, const ui::Cam& cam, float from, float to, float wide, ImU32 colour, float thick) const {
    line(d, cam, {0, 0.06f, from}, {0, 0.06f, to}, colour, thick);
    line(d, cam, {0, 0.06f, to}, {-wide, 0.06f, to - wide}, colour, thick), line(d, cam, {0, 0.06f, to}, {wide, 0.06f, to - wide}, colour, thick);
  }
};
void DrawCrate(ImDrawList* d, const ui::Cam& cam, const Placed& p, ImU32 colour, float thick) {
  const Standing s{p};
  constexpr float x = kCrateX, z = kCrateZ, h = 0.73f;
  s.side(d, cam, {{{-x, 0, z}, {x, 0, z}, {x, h, z}, {-x, h, z}}}, Faded(colour, 90));
  s.side(d, cam, {{{-x, h, z}, {x, h, z}, {x, h, -z}, {-x, h, -z}}}, Faded(colour, 50));
  s.box(d, cam, x, z, 0, h, colour, thick), s.box(d, cam, x * 0.62f, z * 0.6f, h, 1.1f, Faded(colour, 190), thick * 0.7f);
  s.line(d, cam, {x * 0.7f, 1.1f, 0}, {x * 0.7f, 2.6f, 0}, Faded(colour, 190), thick * 0.7f);  // the antenna
  s.arrow(d, cam, z + 0.25f, z + 1.1f, 0.25f, colour, thick);                                   // its face
}
// Where a side starts: room for six round the middle, a man's height, and the way they look.
void DrawStart(ImDrawList* d, const ui::Cam& cam, const Placed& p, ImU32 colour, float thick) {
  const Standing s{p};
  constexpr int n = 28;
  for (int i = 0; i < n; ++i) {
    const float a = 6.2831853f * float(i) / n, b = 6.2831853f * float(i + 1) / n;
    s.line(d, cam, {3.5f * std::cos(a), 0.06f, 3.5f * std::sin(a)}, {3.5f * std::cos(b), 0.06f, 3.5f * std::sin(b)}, colour, thick);
  }
  s.box(d, cam, 0.25f, 0.18f, 0, 1.8f, colour, thick);
  s.arrow(d, cam, 0.5f, 5.0f, 0.8f, colour, thick);
}

std::string PlaceName(int i) {
  const bool japan = place_map()->attackers == 2;
  switch (i % kPlaceKinds) {
    case 0: return "M-COM A";
    case 1: return "M-COM B";
    case 2: return std::string("ATTACKERS START (") + (japan ? "JAPAN)" : "US)");
  }
  return std::string("DEFENDERS START (") + (japan ? "US)" : "JAPAN)");
}
ImU32 PlaceColour(int kind) { return kind < 2 ? kAmber : kind == 2 ? IM_COL32(240, 110, 90, 255) : IM_COL32(110, 180, 255, 255); }

struct {
  double at = -100;
  bool good = true;
  std::string text;
} g_place_told;
void Tell(bool good, const std::string& text) { g_place_told = {ImGui::GetTime(), good, text}; }

enum class Press { kNone, kPlace, kBack, kNext, kLast, kFly, kTurn };

// A test's own hands: BF_DEV_PLACE_STEPS="<s>:<what>;..." with place, back, next, last, fly, turn/<degrees> and view/<x>,<y>,<z>,<yaw>,<pitch>,
// so many seconds after the soldier first stood in the world.
Press ScriptedPress(float* turn) {
  static std::string steps = [] { const char* v = std::getenv("BF_DEV_PLACE_STEPS"); return std::string(v ? v : ""); }();
  static double first = -1;
  if (steps.empty()) return Press::kNone;
  if (first < 0 && bf1943::LocalOnFoot()) first = ImGui::GetTime();
  if (first < 0 || ImGui::GetTime() - first < std::atof(steps.c_str())) return Press::kNone;
  const size_t end = steps.find(';'), colon = steps.find(':');
  const std::string what = colon == std::string::npos ? "" : steps.substr(colon + 1, end == std::string::npos ? end : end - colon - 1);
  steps = end == std::string::npos ? "" : steps.substr(end + 1);
  REXLOG_INFO("BF rush places: the test presses {}", what);
  if (float v[5]; std::sscanf(what.c_str(), "view/%f,%f,%f,%f,%f", v, v + 1, v + 2, v + 3, v + 4) == 5) bf1943::freecam::Put(v, v[3] * kDegree, v[4] * kDegree);
  if (std::sscanf(what.c_str(), "turn/%f", turn) == 1) return Press::kTurn;
  return what == "place" ? Press::kPlace : what == "back" ? Press::kBack : what == "next" ? Press::kNext : what == "last" ? Press::kLast : what == "fly" ? Press::kFly : Press::kNone;
}

void Do(Press press, float turn, const Aimed& aim, const Placed& ghost) {
  Places& all = g_places;
  constexpr int count = kPlaceBases * kPlaceKinds;
  const auto label = [&](int i) { return std::format("BASE {}, {}", i / kPlaceKinds + 1, PlaceName(i)); };
  switch (press) {
    case Press::kNone: return;
    case Press::kFly: bf1943::freecam::Set(!bf1943::freecam::Active()); return;
    case Press::kTurn: g_place_turn.store(std::remainder(g_place_turn.load() + turn, 360.0f)); return;
    case Press::kNext: all.now = (all.now + 1) % count, g_place_turn.store(0); return;
    case Press::kLast: all.now = (all.now + count - 1) % count, g_place_turn.store(0); return;
    case Press::kPlace: {
      if (!aim.on) return Tell(false, "POINT AT THE GROUND FIRST");
      const int i = all.now;
      all.at(i) = ghost;
      std::erase(all.last, i), all.last.push_back(i);
      const bool ok = all.save(std::format("{} {} {:.2f} {:.2f} {:.2f} {:.0f}", i / kPlaceKinds + 1, kPlaceWord[i % kPlaceKinds], ghost.x, ghost.y, ghost.z, ghost.heading));
      Tell(ok, label(i) + (ok ? " IS SAVED" : " COULD NOT BE SAVED"));
      all.now = all.next_free(i), g_place_turn.store(0);
      return;
    }
    case Press::kBack: {
      // The one that is chosen if it has a place, else the one that was placed last.
      int i = all.now;
      if (!all.at(i).set && !all.last.empty()) i = all.last.back();
      if (!all.at(i).set) return Tell(false, "NOTHING TO TAKE BACK");
      all.at(i) = {}, std::erase(all.last, i), all.now = i;
      const bool ok = all.save(std::format("{} {} taken back", i / kPlaceKinds + 1, kPlaceWord[i % kPlaceKinds]));
      return Tell(ok, label(i) + " IS TAKEN BACK");
    }
  }
}
}  // namespace

void place_overlay(ImGuiIO& io, bool deploy) {
  if (!place_map() || bf1943::LauncherShowing() || !place_here() || io.DisplaySize.x < 16) return;
  Places& all = g_places;
  all.load();
  const bool busy = bf1943::GameMenuOpen() || bf1943::comms::Typing() || bf1943::world::AdminPanelOpen();
  if (busy || deploy) return;
  Aimed aim;
  {
    std::lock_guard lock(g_placer.mutex);
    aim = g_placer.aim;
  }
  aim.on = aim.on && place_clock() - aim.when < 0.5;
  float turn = 0;
  Press press = ScriptedPress(&turn);
  if (ImGui::IsKeyPressed(ImGuiKey_F5, false)) press = Press::kPlace;
  if (ImGui::IsKeyPressed(ImGuiKey_F6, false)) press = Press::kBack;
  if (ImGui::IsKeyPressed(ImGuiKey_PageDown, true)) press = Press::kNext;
  if (ImGui::IsKeyPressed(ImGuiKey_PageUp, true)) press = Press::kLast;
  if (ImGui::IsKeyPressed(ImGuiKey_F3, false)) press = Press::kFly;
  static float wheel = 0;  // a fine wheel gives parts of a step
  wheel += io.MouseWheel;
  if (const float steps = std::trunc(wheel); steps != 0) press = Press::kTurn, turn = steps * 15, wheel -= steps;
  const bool start = all.now % kPlaceKinds >= 2;
  g_place_start.store(start);
  float heading = aim.look + (start ? 0 : 180) + g_place_turn.load();
  heading = std::fmod(heading + 720, 360.0f);
  const Placed ghost{true, aim.at[0], aim.at[1], aim.at[2], heading};
  Do(press, turn, aim, ghost);

  ImDrawList* d = ImGui::GetForegroundDrawList();
  const ui::Stage st = ui::StageOf(io);
  // ---- in the world
  if (ui::Cam cam; ui::MakeCam(cam, io)) {
    const int base = all.now / kPlaceKinds;
    const bool known = all.now % kPlaceKinds >= 2 == start;  // (a press has just chosen the next one: its outline comes with the next picture)
    if (aim.on && known) {
      const ImU32 colour = !start && (aim.tight || aim.steep) ? IM_COL32(255, 90, 70, 255) : IM_COL32(150, 235, 110, 255);
      start ? DrawStart(d, cam, ghost, colour, st(1.5f)) : DrawCrate(d, cam, ghost, colour, st(1.5f));
    }
    for (int i = 0; i < kPlaceBases * kPlaceKinds; ++i) {
      const Placed& p = all.at(i);
      if (!p.set) continue;
      const int kind = i % kPlaceKinds;
      const bool mine = i / kPlaceKinds == base;
      const float far = std::hypot(p.x - cam.pos[0], p.y - cam.pos[1], p.z - cam.pos[2]);
      const ImU32 colour = Faded(PlaceColour(kind), mine ? 255 : 130);
      if (far < 150) kind < 2 ? DrawCrate(d, cam, p, colour, st(1.2f)) : DrawStart(d, cam, p, colour, st(1.2f));
      const float over[3] = {p.x, p.y + (kind < 2 ? 3.0f : 2.4f), p.z};
      ImVec2 c;
      float away = 0;
      if (!ui::Project(cam, over, c, &away)) continue;
      if (kind < 2) StationMark(d, c, st(mine ? 13 : 10), false, kLetter[kind], {mine ? 255 : 150});
      else Word(d, st(9), c.x, c.y - st(5), colour, kind == 2 ? "ATTACKERS" : "DEFENDERS");
      Word(d, st(8), c.x, c.y + st(kind < 2 ? 18 : 8), Faded(kit::kStripText, mine ? 255 : 150), std::format("BASE {}   {} M", i / kPlaceKinds + 1, int(std::lround(away))));
    }
    const ImVec2 middle(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f);
    if (bf1943::freecam::Active()) d->AddCircleFilled(middle, st(3.4f), IM_COL32(0, 0, 0, 160)), d->AddCircleFilled(middle, st(2.2f), IM_COL32(255, 255, 255, 255));
  }

  // ---- the list
  const auto text = [&](float cap, float x, float y, ImU32 colour, const std::string& t) { return hud::Text(d, hud::Face::kText, cap, ImVec2(x, y), colour, t, cap * 0.03f); };
  const float x = st(22), w = st(262), pad = st(12);
  float y = st(70);
  const int base = all.now / kPlaceKinds;
  const Placed* item = all.item[base];
  const float high = st(bf1943::freecam::Active() ? 332 : 284);
  d->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + high), IM_COL32(18, 20, 14, 214), st(3));
  d->AddRect(ImVec2(x, y), ImVec2(x + w, y + high), IM_COL32(217, 207, 174, 60), st(3));
  float cy = y + pad;
  std::string title = place_map()->title;
  for (char& c : title) c = char(std::toupper(static_cast<unsigned char>(c)));
  text(st(10), x + pad, cy, kit::kKhaki, title + ": YOUR PLACES FOR RUSH");
  cy += st(21);
  text(st(16), x + pad, cy, kit::kCream, std::format("BASE {} OF {}", base + 1, kPlaceBases));
  // The five bases at a glance: a small square for each place, filled when it is set.
  for (int b = 0; b < kPlaceBases; ++b)
    for (int k = 0; k < kPlaceKinds; ++k) {
      const float s = st(5), gx = x + w - pad - st(18) * float(kPlaceBases - b) + st(4) + (k % 2) * st(7), gy = cy + st(1) + (k / 2) * st(7);
      const bool set = all.item[b][k].set;
      d->AddRectFilled(ImVec2(gx, gy), ImVec2(gx + s, gy + s), set ? PlaceColour(k) : IM_COL32(217, 207, 174, b == base ? 90 : 40));
    }
  cy += st(28);
  for (int k = 0; k < kPlaceKinds; ++k) {
    const bool chosen = all.now % kPlaceKinds == k, set = item[k].set;
    if (chosen) d->AddRectFilled(ImVec2(x + st(5), cy - st(5)), ImVec2(x + w - st(5), cy + st(16)), IM_COL32(93, 138, 50, 235), st(2));
    d->AddRectFilled(ImVec2(x + pad, cy + st(1)), ImVec2(x + pad + st(9), cy + st(10)), set ? PlaceColour(k) : IM_COL32(217, 207, 174, 60));
    text(st(11), x + pad + st(17), cy, chosen || set ? kit::kCream : kit::kKhakiDim, PlaceName(all.now - all.now % kPlaceKinds + k));
    const std::string state = set ? "SAVED" : k >= 2 ? "IF YOU LIKE" : "";
    const float sw = hud::Width(hud::Face::kText, st(8), state, st(0.24f));
    text(st(8), x + w - pad - sw, cy + st(2), chosen ? kit::kCream : set ? kit::kGreenBright : kit::kKhakiDim, state);
    cy += st(24);
  }
  const auto apart = [&](const Placed& a, const Placed& b) { return int(std::lround(std::hypot(a.x - b.x, a.z - b.z))); };
  if (item[0].set && item[1].set) text(st(9), x + pad, cy, kit::kKhaki, std::format("A AND B ARE {} M APART", apart(item[0], item[1])));
  else if (item[0].set && all.now % kPlaceKinds == 1 && aim.on) text(st(9), x + pad, cy, kit::kKhaki, std::format("{} M FROM M-COM A", apart(item[0], ghost)));
  else if (start && aim.on && item[0].set) text(st(9), x + pad, cy, kit::kKhaki, std::format("{} M FROM M-COM A", apart(item[0], ghost)));
  cy += st(19);
  d->AddLine(ImVec2(x + pad, cy), ImVec2(x + w - pad, cy), IM_COL32(217, 207, 174, 60));
  cy += st(10);
  const bool fly = bf1943::freecam::Active();
  const std::pair<const char*, const char*> keys[] = {{"F5", "PUT IT WHERE I POINT"},
                                                      {"WHEEL", "TURN IT"},
                                                      {"F6", "TAKE IT BACK"},
                                                      {"PAGE UP, PAGE DOWN", "CHOOSE ANOTHER"},
                                                      {"F3", fly ? "WALK AGAIN" : "FLY"},
                                                      {fly ? "W A S D" : "", fly ? "MOVE" : ""},
                                                      {fly ? "SPACE, E" : "", fly ? "UP, DOWN" : ""},
                                                      {fly ? "RIGHT MOUSE" : "", fly ? "FASTER" : ""}};
  for (const auto& [key, what] : keys) {
    if (!*key) continue;
    const float kw = text(st(9), x + pad, cy, kit::kCream, key);
    text(st(9), std::max(x + st(64), x + pad + kw + st(10)), cy, kit::kKhakiText, what);
    cy += st(16);
  }
  // ---- what has just happened, and what is wrong with the place
  const float line = io.DisplaySize.y * 0.5f + st(200);
  if (const double since = ImGui::GetTime() - g_place_told.at; since < 3.5)
    Word(d, st(14), io.DisplaySize.x * 0.5f, line, Faded(g_place_told.good ? IM_COL32(170, 240, 130, 255) : IM_COL32(255, 130, 100, 255), int(255 * std::clamp((3.5 - since) * 2, 0.0, 1.0))), g_place_told.text);
  const std::string warn = !aim.on ? "NO GROUND THERE" : start ? "" : aim.tight ? "IT TOUCHES A WALL HERE" : aim.steep ? "THE GROUND IS STEEP HERE" : "";
  if (!warn.empty()) Word(d, st(10), io.DisplaySize.x * 0.5f, line + st(24), IM_COL32(255, 170, 120, 230), warn);
}
}  // namespace bf::reborn::rush
#else
namespace bf::reborn::rush {
void place_tick(PPCContext&, uint8_t*, uint8_t*) {}
void place_overlay(ImGuiIO&, bool) {}
}  // namespace bf::reborn::rush
#endif
