// The game's own button prompts in the chosen style (TekRantGaming, 8 Nov 2026: "button glyphs follow the setting in the game
// and the launcher, using Kong's lag-free approach"). Battlefield draws every controller prompt of its menus, pause
// and HUD from four uncompressed UI atlases (research in the session scratchpad glyph_research/notes.md: each picture's
// rectangle from the atlas's own metadata, atlas_meta.dbx, checked by eye):
//   Menu/menu_common_textures_Xenon   256x128  the menus' bottom bar ("A SELECT", "B BACK")
//   Menu/main_popups (= hud_popups)   128x128  dialogs
//   Menu/hud_root_cq_textures_Xenon   512x512  the HUD's hints (d-pad, sticks, triggers)
//   Menu/igm_mp_cq_textures_Xenon     512x256  the pause and deploy screens
// A fifth atlas has no prompts: menu/minimap/icons0 (512x256), the HUD's and the maps' icons. Its capture point flags
// get their letters here (capture_points.cpp: lettered copies drawn into its empty side), whatever the prompt style.
// King Kong found its sheet by scanning guest memory (its freezes, issue 11). Here nothing is scanned: NativeXRenderer
// hands each k_8_8_8_8 texture it loads (D142); one of those sizes is hashed, and a known atlas gets the chosen
// style's pictures (port/reborn/data/glyphs, Xelu's CC0 prompts) drawn over its own, in the Xbox 360 style too
// (TekRantGaming, 28 Dec 2026).
// The keyboard style names the key that presses each button where the player is (GitHub issue 1: in a landing boat
// "THROTTLE TO RELEASE BOAT" showed the mouse, the zoom key on foot, while W throttles there): of the controller
// buttons the remapping turns into that button, the keys bound to them, on foot or in a vehicle (input_settings.cpp's
// vehicle keys), the first one with a picture. The pad hook tells us the seat (HudGlyphsTick); when what the prompts
// show changes (the seat, the style, a key or a remap), NativeXRenderer offers the atlases again (D160) and they are
// drawn again before the next draw.

#include <algorithm>
#include <cctype>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <bf/reborn/disk_turn.h>  // ours
#include <bf/reborn/smaller_picture.h>  // ours
#include <native_x_renderer/native_x_renderer.h>
#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/ui/image_decode.h>

#include "mnk_actions.h"
#include "capture_points.h"
#include "ctf.h"
#include "vehicle_binds.h"
#include "colour_vision.h"

namespace bf1943 {

std::filesystem::path ExecutableDir();  // shader_prep.cpp
bool LauncherKeyboardLast();            // game_menu.cpp: the keyboard or mouse was used last in our menus
std::string PadFamily();                // game_menu.cpp: the controller in use (xbox_series, ps5, steam_deck)
// input_settings.cpp: the controller buttons the remapping turns into a game button, and the keys that press one.
std::vector<std::string> ButtonsPressing(const std::string& game_button);
std::vector<const char*> KeybindsPressing(const std::string& button, bool seated);
std::string ActiveBind(std::string_view infantry_cvar);  // vehicle_binds.cpp: the keys of the seat's binding set
unsigned PlaneMouseFlies();  // plane_mouse.cpp: what the mouse flies in a plane (1 roll, 2 pitch, 4 yaw)
bool SquadBrightGreen();  // squad_colors.cpp: the squad's colour drawn over the game's own (all but Original)
bool SquadColourChosen(uint8_t (&rgb)[3]);  // squad_colors.cpp: the Squad colour chosen (false: Radar green)
int SquadColourIndex();                     // squad_colors.cpp: the Squad colour row's choice

namespace {

std::atomic<bool> g_seated{false};  // the local soldier sits in a vehicle (HudGlyphsTick, from the pad hook)

struct Rect {
  const char* button;  // a, b, x, y, lb, rb, lt, rt, start, back, dpad_up/down/left/right, ls, rs, ls_click, ...
  int x, y, w, h;
};
struct Atlas {
  const char* name;
  uint32_t width, height;
  uint64_t hash;  // FNV-1a 64 of its guest data (width * height * 4 bytes)
  std::vector<Rect> rects;
};

constexpr const char* kFlagAtlas = "minimap_icons";
// The squad list's kit badges in hud_root_cq (Infantry's bullet, the Rifleman's scope, the Engineer's wrench: blue
// rings, run hud_kit3's dump of the atlas), x, y, width, height: drawn in the squad's green (squad_colors.cpp; the
// user, 18 Nov 2026, the squad list's kit icons green "Yes, those too").
constexpr int kKitBadges[3][4] = {{341, 133, 24, 24}, {353, 91, 24, 24}, {185, 315, 24, 24}};

const std::vector<Atlas>& Atlases() {
  static const std::vector<Atlas> atlases = {
      {"menu_common", 256, 128, 0x1099BEF8DCBBF9FBull,
       {{"a", 86, 54, 26, 26}, {"b", 86, 28, 26, 26}, {"x", 90, 0, 26, 26}, {"y", 0, 88, 26, 26},
        {"start", 112, 46, 24, 22}, {"back", 86, 80, 24, 22}, {"lt", 0, 30, 28, 30}, {"rt", 28, 30, 28, 30},
        {"rs", 30, 0, 30, 30}, {"lb", 30, 60, 30, 24}, {"rb", 56, 30, 30, 24}}},
      {"popups", 128, 128, 0x25ACE164CCA0161Bull, {{"a", 0, 90, 26, 26}, {"b", 0, 64, 26, 26}, {"y", 26, 64, 26, 26}}},
      {"igm_mp_cq", 512, 256, 0x733675E0481EB2C5ull,
       {{"a", 106, 0, 26, 26}, {"b", 106, 26, 26, 26}, {"y", 88, 60, 26, 26}, {"rs", 76, 0, 30, 30},
        {"ls", 0, 88, 30, 30}}},
      {"hud_root_cq", 512, 512, 0x2E9696CC53BF9110ull,
       {{"start", 344, 178, 24, 22}, {"back", 292, 261, 24, 22}, {"y", 371, 28, 26, 26}, {"a", 374, 0, 26, 26},
        {"x", 318, 180, 26, 26}, {"b", 120, 340, 26, 26}, {"dpad_up", 212, 182, 30, 30},
        {"dpad_down", 264, 118, 30, 30}, {"dpad_left", 64, 294, 30, 30}, {"dpad_right", 203, 214, 30, 30},
        {"lt", 324, 102, 28, 30}, {"lb", 90, 340, 30, 24}, {"rt", 343, 28, 28, 30}, {"rb", 201, 275, 30, 24},
        {"ls_click", 141, 264, 30, 30}, {"rs_click", 262, 150, 30, 30}, {"ls_lr", 0, 312, 30, 30},
        {"ls_ud", 242, 180, 30, 30}, {"rs_lr", 313, 0, 30, 30}, {"rs_ud", 301, 72, 30, 30}, {"rs", 94, 294, 30, 30},
        {"ls", 30, 312, 30, 30}}},
      // The HUD's and the maps' icons: no prompts, the capture point flags' letters (kFlagAtlas).
      {kFlagAtlas, 512, 256, 0x189F8B5D47F80C8Full, {}},
  };
  return atlases;
}

uint64_t Fnv(const uint8_t* p, size_t n) {
  uint64_t h = 0xcbf29ce484222325ull;
  for (size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 0x100000001b3ull;
  return h;
}

// Xenos 2D tiling (as bf_font.cpp's, for 4 byte texels): the texel (x, y)'s index in the tiled data.
uint32_t TiledIndex(uint32_t x, uint32_t y, uint32_t width) {
  const uint32_t tp = 4, aligned = (width + 31) & ~31u;
  const uint32_t lb = (tp >> 2) + ((tp >> 1) >> (tp >> 2));
  const uint32_t macro = ((x >> 5) + (y >> 5) * (aligned >> 5)) << (lb + 7);
  const uint32_t micro = ((x & 7) + ((y & 6) << 2)) << lb;
  const uint32_t off = macro + ((micro & ~15u) << 1) + (micro & 15) + ((y & 8) << (3 + lb)) + ((y & 1) << 4);
  return (((off & ~511u) << 3) + ((off & 448) << 2) + (off & 63) + ((y & 16) << 7) +
          (((((y & 8) >> 2) + (x >> 3)) & 3) << 6)) >>
         lb;
}

struct Picture {
  int w = 0, h = 0;
  std::vector<uint8_t> rgba;
};
std::mutex g_mutex;
std::map<std::string, Picture> g_pictures;
std::atomic<bool> g_read{false};  // ReadPictures is through: what is not in g_pictures has no file

// Windows finds a file whatever the case of its name, so the map does too.
std::string PictureKey(const std::string& set, std::string name) {
  for (char& ch : name) ch = char(std::tolower(static_cast<unsigned char>(ch)));
  return set + "/" + name;
}

Picture ReadPicture(const std::filesystem::path& file, bool by_turns = false) {
  Picture p;
  std::vector<uint8_t> bytes;
  {
    const bf::reborn::DiskTurn turn(by_turns);  // on a hard disk one after the other with whoever reads the archives
    std::ifstream f(file, std::ios::binary);
    bytes.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
  }
  if (!bytes.empty()) p.rgba = rex::ui::DecodeImageRGBA(bytes.data(), bytes.size(), p.w, p.h);
  return p;
}

// BF_DEV_GLYPHS_NOT_AHEAD=1 (tests, developer builds): as before, each picture read where it is first asked for.
bool NotAhead() {
#if defined(BF_DEV_TOOLS)
  static const bool off = std::getenv("BF_DEV_GLYPHS_NOT_AHEAD") != nullptr;
  return off;
#else
  return false;
#endif
}

const Picture* Load(const std::string& set, const std::string& name) {
  const std::string key = PictureKey(set, name);
  auto it = g_pictures.find(key);
  if (it == g_pictures.end()) {
    if (g_read.load(std::memory_order_acquire)) return nullptr;
    it = g_pictures.emplace(key, ReadPicture(ExecutableDir() / "glyphs" / set / (name + ".png"))).first;
  }
  return it->second.rgba.empty() ? nullptr : &it->second;
}

// Every style's pictures, on a thread of its own at the program's start. The game's main thread asks for them inside
// its read of the pad (HudGlyphsTick): at the first change from a controller to the keyboard it opened some sixty files
// one after the other there, and stood 1.35 s in the middle of a match while other programs kept the disk busy.
void ReadPictures() {
  const auto began = std::chrono::steady_clock::now();
  const bool by_turns = bf::reborn::reads_by_turns(ExecutableDir());
  int count = 0;
  for (const char* set : {"keyboard", "xbox_series", "ps5", "ps2", "steam_deck", "xbox360"}) {
    std::error_code error;
    std::filesystem::directory_iterator it(ExecutableDir() / "glyphs" / set, error), end;
    for (; !error && it != end; it.increment(error)) {
      if (it->path().extension() != ".png") continue;
      const std::u8string name = it->path().stem().u8string();
      const std::string key = PictureKey(set, std::string(name.begin(), name.end()));
      {
        std::lock_guard lock(g_mutex);
        if (g_pictures.count(key)) continue;
      }
      Picture p = ReadPicture(it->path(), by_turns);  // with nothing held
      std::lock_guard lock(g_mutex);
      g_pictures.emplace(key, std::move(p));
      ++count;
    }
  }
  g_read.store(true, std::memory_order_release);
  REXLOG_INFO("BF prompts: {} pictures read ahead in {} ms", count,
              std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - began).count());
}

// A key's picture name: the SDK's key names (rex/ui keybinds.cpp), a few as the set calls them.
std::string PictureName(std::string_view key) {
  if (key == "Return") return "Enter";
  if (key == "Escape") return "Esc";
  if (key == "Control") return "Ctrl";
  return std::string(key);
}

// The key that presses a game button (an atlas rectangle's name) now, as a picture name, empty for none: of the
// controller buttons the remapping turns into it (the button itself first), the keys bound to them where the player
// is (on foot or in a vehicle), the first with a picture. A bind lists keys separated by commas ("Up,V": the first
// with a picture); a key that needs a modifier ("Shift+W") has no picture of its own and is passed over.
// A bind's first key with a picture, empty for none.
std::string PicturedKey(const std::string& keys) {
  for (size_t at = 0; at <= keys.size();) {
    size_t comma = keys.find(',', at);
    if (comma == std::string::npos) comma = keys.size();
    std::string_view key(keys.data() + at, comma - at);
    at = comma + 1;
    while (!key.empty() && key.front() == ' ') key.remove_prefix(1);
    while (!key.empty() && key.back() == ' ') key.remove_suffix(1);
    if (key.empty() || key.find_first_of("+./\\") != std::string_view::npos) continue;  // a combination, no name
    const std::string name = PictureName(key);
    if (Load("keyboard", name)) return name;
  }
  return {};
}

// A plane's pilot (Plane flight, 23 Nov 2026): the sticks' pictures say what flies the plane now. The right stick is
// its pitch (up and down) and roll (left and right), the left stick's left and right its rudder: the mouse while it
// flies them (plane_mouse.cpp), else their keys (the Air vehicles set's). As they start, the same as anywhere else
// (the mouse, WASD); the left stick's up and down stay the throttle's WASD. Empty: not a plane's stick.
std::string PlaneStickKey(const std::string& button) {
  const bool rs = button == "rs" || button == "rs_lr" || button == "rs_ud";
  if (!rs && button != "ls_lr") return {};
  const unsigned mouse = PlaneMouseFlies();
  const unsigned want = button == "rs_lr" ? 1u : button == "rs_ud" ? 2u : button == "ls_lr" ? 4u : 3u;
  if (mouse & want) return "Mouse_Simple";
  // Native keyboard and mouse (mnk_actions.cpp): the action map's keys of what the stick's axis does in this seat.
  for (const char* axis : button == "ls_lr" ? std::vector<const char*>{"ls_lr"}
                          : button == "rs_lr" ? std::vector<const char*>{"rs_lr"}
                          : button == "rs_ud" ? std::vector<const char*>{"rs_ud"}
                                              : std::vector<const char*>{"rs_ud", "rs_lr"}) {
    std::string keys;
    if (!mnk::KeysForPadButton(axis, keys)) continue;
    if (std::string key = PicturedKey(keys); !key.empty()) return key;
  }
  if (!rs) {
    const std::string left = ActiveBind("keybind_lstick_left"), right = ActiveBind("keybind_lstick_right");
    if (left == "A" && right == "D") return "WASD";
    std::string key = PicturedKey(left);
    return key.empty() ? PicturedKey(right) : key;
  }
  const std::vector<const char*> binds =
      button == "rs_lr" ? std::vector<const char*>{"keybind_rstick_left", "keybind_rstick_right"}
      : button == "rs_ud" ? std::vector<const char*>{"keybind_rstick_up", "keybind_rstick_down"}
                          : std::vector<const char*>{"keybind_rstick_up", "keybind_rstick_down", "keybind_rstick_left",
                                                     "keybind_rstick_right"};
  for (const char* bind : binds)
    if (std::string key = PicturedKey(ActiveBind(bind)); !key.empty()) return key;
  return "Mouse_Simple";  // nothing bound: the mouse's picture, as before
}

std::string KeyFor(const std::string& button, bool seated) {
  if (seated && ActiveBindSet() == kBindAir)
    if (std::string key = PlaneStickKey(button); !key.empty()) return key;
  if (button == "ls" || button == "ls_lr" || button == "ls_ud") return "WASD";
  if (button == "rs" || button == "rs_lr" || button == "rs_ud") return "Mouse_Simple";
  std::string game = button;  // the atlas's names as input_settings.cpp's
  if (button.rfind("dpad_", 0) == 0) game = button.substr(5);
  if (button == "ls_click") game = "ls";
  if (button == "rs_click") game = "rs";
  // Native keyboard and mouse (mnk_actions.cpp): the keys of the actions the game's layout has on this button here.
  if (std::string keys; mnk::KeysForPadButton(game, keys))
    if (std::string key = PicturedKey(keys); !key.empty()) return key;
  for (const std::string& pad : ButtonsPressing(game))
    for (const char* bind : KeybindsPressing(pad, seated))
      if (std::string key = PicturedKey(ActiveBind(bind)); !key.empty())  // the seat's binding set's (vehicle_binds.cpp)
        return key;
  return {};
}

// The picture a button gets in a style: the set's own, else Xbox Series'. The d-pad's directions are its up turned.
struct Choice {
  std::string set, name;
  int turns = 0;
};
bool Choose(const std::string& set, const std::string& button, bool seated, Choice& out) {
  if (set == "keyboard") {
    if (std::string key = KeyFor(button, seated); !key.empty()) {
      out = {"keyboard", key, 0};
      return true;
    }
    return Choose("xbox_series", button, seated, out);
  }
  std::string name = button, general;
  int turns = 0;
  if (button.rfind("dpad_", 0) == 0) {
    name = "dpad_up";
    turns = button == "dpad_right" ? 1 : button == "dpad_down" ? 2 : button == "dpad_left" ? 3 : 0;
  } else if (button == "ls" || button == "rs") {
    // The right stick's own picture and each move's direction where the set has them (Kenney's Input Prompts,
    // TekRantGaming 16 Nov 2026), else the one picture for both sticks.
    name = button == "rs" ? "stick_r" : "stick", general = "stick";
  } else if (button == "ls_click" || button == "rs_click") {
    name = button == "rs_click" ? "stick_r_click" : "stick_click", general = "stick_click";
  } else if (button == "ls_lr" || button == "ls_ud" || button == "rs_lr" || button == "rs_ud") {
    name = std::string(button[0] == 'r' ? "stick_r_" : "stick_") + button.substr(3), general = "stick_move";
  }
  if (!general.empty() && !Load(set, name)) name = general;
  if (Load(set, name)) {
    out = {set, name, turns};
    return true;
  }
  return set != "xbox_series" && Choose("xbox_series", button, seated, out);
}

// `p` drawn into the rectangle, fitted and centred, bilinear, over a cleared rectangle. A tenth of the rectangle is
// left clear on each side (18 Nov 2026, the user: "Press B to enter boat"'s round B was cut flat at its top, bottom and
// sides): our pictures are trimmed to their edges, and the HUD shows a little less than the atlas's rectangle (the
// game's own B leaves a pixel clear round it in its 26 pixels).
void Draw(std::vector<uint8_t>& rgba, uint32_t width, const Rect& r, const Picture& whole, int turns) {
  for (int y = r.y; y < r.y + r.h; ++y)
    for (int x = r.x; x < r.x + r.w; ++x) std::fill_n(&rgba[(size_t(y) * width + x) * 4], 4, uint8_t(0));
  const float margin = 0.1f * float(std::min(r.w, r.h));
  const auto fit = [&](const Picture& p) {
    return std::min((float(r.w) - 2 * margin) / float(turns & 1 ? p.h : p.w),
                    (float(r.h) - 2 * margin) / float(turns & 1 ? p.w : p.h));
  };
  // A larger picture is brought to its size first: four of its pixels for one of the atlas would leave the most out.
  Picture small;
  if (const float less = fit(whole); less < 1.0f) {
    small.w = std::max(1, int(std::lround(float(whole.w) * less))), small.h = std::max(1, int(std::lround(float(whole.h) * less)));
    small.rgba = bf::reborn::smaller_picture(whole.rgba, whole.w, whole.h, small.w, small.h);
  }
  const Picture& p = small.w ? small : whole;
  const int pw = turns & 1 ? p.h : p.w, ph = turns & 1 ? p.w : p.h;
  const float k = fit(p);
  const float dw = pw * k, dh = ph * k, ox = r.x + (r.w - dw) * 0.5f, oy = r.y + (r.h - dh) * 0.5f;
  auto texel = [&](int sx, int sy, int c) -> float {  // the picture turned by `turns` quarter turns clockwise
    sx = std::clamp(sx, 0, pw - 1), sy = std::clamp(sy, 0, ph - 1);
    int u = sx, v = sy;
    if (turns == 1) u = sy, v = p.h - 1 - sx;
    else if (turns == 2) u = p.w - 1 - sx, v = p.h - 1 - sy;
    else if (turns == 3) u = p.w - 1 - sy, v = sx;
    return p.rgba[(size_t(v) * p.w + u) * 4 + c];
  };
  for (int y = r.y; y < r.y + r.h; ++y)
    for (int x = r.x; x < r.x + r.w; ++x) {
      const float fx = (x + 0.5f - ox) / k - 0.5f, fy = (y + 0.5f - oy) / k - 0.5f;
      if (fx < -0.5f || fy < -0.5f || fx > pw - 0.5f || fy > ph - 0.5f) continue;
      const int x0 = int(std::floor(fx)), y0 = int(std::floor(fy));
      const float ax = fx - x0, ay = fy - y0;
      uint8_t* out = &rgba[(size_t(y) * width + x) * 4];
      float px[4];
      for (int c = 0; c < 4; ++c) {
        const float top = texel(x0, y0, c) * (1 - ax) + texel(x0 + 1, y0, c) * ax;
        const float bottom = texel(x0, y0 + 1, c) * (1 - ax) + texel(x0 + 1, y0 + 1, c) * ax;
        px[c] = top * (1 - ay) + bottom * ay;
      }
      // premultiplied while filtering would be better; the glyphs' edges are soft enough
      for (int c = 0; c < 4; ++c) out[c] = uint8_t(std::clamp(px[c] + 0.5f, 0.0f, 255.0f));
    }
}

// The style for the game's prompts (bf_button_prompts; automatic follows the device used last in our menus).
std::string StyleSet() {
  std::string v = rex::cvar::GetFlagByName("bf_button_prompts");
  // The keyboard's keys whenever the keyboard or mouse was used last, whatever controller style was chosen; the
  // chosen style (or, automatic, the controller in use) as soon as the controller is used again (TekRantGaming, 12
  // Nov 2026; launcher_kit.cpp StyleFor is the same rule for our menus).
  if (LauncherKeyboardLast()) v = "keyboard";
  else if (v == "auto") v = PadFamily();  // the controller in use
  if (v == "ps3" || v == "ps2") return "ps2";  // King Kong's DualShock set
  if (v == "ps5" || v == "xbox_series" || v == "steam_deck" || v == "keyboard") return v;
  return "xbox360";
}

// What the prompts show now, every atlas's buttons in the style for the seat: drawn again when it changes (a seat
// changes only the keyboard's).
std::string Shown(const std::string& set, bool seated) {
  // The Squad colour too (GitHub issue 102): the kit badges are drawn again in a new one at once.
  std::string shown = (set.empty() ? std::string("xbox360") : set) + " squad" + std::to_string(SquadColourIndex());
  if (set.empty()) return shown;
  for (const Atlas& atlas : Atlases())
    for (const Rect& r : atlas.rects) {
      Choice c;
      shown += Choose(set, r.button, seated, c) ? " " + c.set + "/" + c.name + "/" + std::to_string(c.turns) : " -";
    }
  return shown;
}

// The game's texels of each atlas (A, R, G, B bytes, tiled) as RGBA, made once: an atlas is known by its data's hash.
std::map<const Atlas*, std::vector<uint8_t>> g_untouched;
const std::vector<uint8_t>& Untouched(const Atlas& atlas, const uint8_t* guest) {
  std::vector<uint8_t>& rgba = g_untouched[&atlas];
  if (!rgba.empty()) return rgba;
  rgba.resize(size_t(atlas.width) * atlas.height * 4);
  for (uint32_t y = 0; y < atlas.height; ++y)
    for (uint32_t x = 0; x < atlas.width; ++x) {
      const uint8_t* s = guest + size_t(TiledIndex(x, y, atlas.width)) * 4;
      uint8_t* d = &rgba[(size_t(y) * atlas.width + x) * 4];
      d[0] = s[1], d[1] = s[2], d[2] = s[3], d[3] = s[0];
    }
  return rgba;
}

// The kit badges' blue (130, 169, 223 at full strength, mixed with white and dark at their edges) as the squad's
// green, R, G, B, A texels `s` times the game's size: each texel's share of blue (its red below its blue) made green.
void GreenKitBadges(std::vector<uint8_t>& rgba, uint32_t width, int s) {
  constexpr float kBlue[3] = {130.0f, 169.0f, 223.0f};
  float kGreen[3] = {77.0f, 255.0f, 92.0f};  // Radar green; another Squad colour in its place (GitHub issue 102)
  if (uint8_t chosen[3]; SquadColourChosen(chosen))
    for (int c = 0; c < 3; ++c) kGreen[c] = chosen[c];
  for (const auto& r : kKitBadges)
    for (int y = r[1] * s; y < (r[1] + r[3]) * s; ++y)
      for (int x = r[0] * s; x < (r[0] + r[2]) * s; ++x) {
        uint8_t* t = &rgba[(size_t(y) * width * s + x) * 4];
        const float red = t[0], blue = t[2];
        if (t[3] == 0 || blue < 24 || blue < red + 8 || blue < t[1]) continue;
        // The texel as grey (blue, blue, blue) mixed with the blue at the texel's brightness, `share` of it.
        const float share = std::clamp((1.0f - red / blue) * kBlue[2] / (kBlue[2] - kBlue[0]), 0.0f, 1.0f);
        const float bright = blue / kBlue[2];
        for (int c = 0; c < 3; ++c)
          t[c] = uint8_t(std::clamp(blue + (kGreen[c] * bright - blue) * share, 0.0f, 255.0f));
      }
}

// The seats the prompts are made ahead for (NativeXRenderer's PrepareTexturePictures, 29 Nov 2026: a keyboard
// player's first vehicle of a run drew its seated prompts' HD atlases on the renderer's thread, one frame of about 80
// ms, run kbm_boat3 of the 0.4.8.5 sweep): a variant names a seat, 1 + seated + 2 * driving (ThrottleSeat) + 4 * its
// binding set (vehicle_binds.h). Never 0 (the game's own state).
uint32_t SeatVariant(bool seated, bool throttle, int set) {
  return 1 + (seated ? 1u : 0u) + (throttle ? 2u : 0u) + 4u * uint32_t(set);
}
bool VariantSeat(uint32_t variant, bool& seated, bool& throttle, int& set) {
  if (!variant) return false;
  --variant;
  seated = variant & 1, throttle = variant & 2, set = int(variant >> 2);
  return set >= kBindInfantry && set < kBindSetCount;
}
// Every seat a keyboard player's prompts can show: on foot, and seated in each set, driving or not (a gunner's).
std::vector<uint32_t> PromptSeats() {
  std::vector<uint32_t> out{SeatVariant(false, true, kBindInfantry)};
  for (int set = kBindInfantry; set < kBindSetCount; ++set)
    for (const bool throttle : {true, false}) out.push_back(SeatVariant(true, throttle, set));
  return out;
}

// NativeXRenderer's patcher (D142): a known atlas gets the chosen style's pictures. Each one is taken in every style
// (D160), so a later style or seat draws it again (`again`: offered again, its data unchanged since, so it is not
// hashed again); in the Xbox 360 style a first load is left as it is and a texture offered again gets its own
// pictures back.
// 13 Nov 2026 (HD packs): with `scale` above 1 the same pictures are drawn into the pack's picture of the atlas
// (`hd_base`, R, G, B, A, `scale` times the size), each rectangle `scale` times as large, from the same prompt
// pictures (they are larger than either size).
// 29 Nov 2026: on NativeXRenderer's worker (TexturePatchVariant not 0) the prompts of the seat the variant names, made
// ahead; nothing logged, the flags' atlas left to the renderer's thread. The pictures are chosen under the lock and
// drawn after it, so the worker's HD drawing never holds up the pad hook's check (HudGlyphsTick) or another patch.
bool Patch(uint32_t width, uint32_t height, const uint8_t* guest, std::vector<uint8_t>& rgba, bool again,
           uint32_t scale, const uint8_t* hd_base) {
  const bool hd = scale > 1 && hd_base;
  const int s = hd ? int(scale) : 1;
  auto start = [&](const Atlas& a) {  // the picture the prompts are drawn into
    if (hd) rgba.assign(hd_base, hd_base + size_t(width) * s * height * s * 4);
    else rgba = Untouched(a, guest);
  };
  const Atlas* atlas = nullptr;
  int sized = 0;
  for (const Atlas& a : Atlases())
    if (a.width == width && a.height == height) atlas = &a, ++sized;
  if (!atlas) return false;
  // Known by its data's hash: on a first load (another texture can have that size), and whenever two atlases share
  // the size (the pause screens' and the icons' are both 512 x 256).
  if (!again || sized > 1) {
    const uint64_t hash = Fnv(guest, size_t(width) * height * 4);
    atlas = nullptr;
    for (const Atlas& a : Atlases())
      if (a.width == width && a.height == height && a.hash == hash) atlas = &a;
    if (!atlas) {
#if defined(BF_DEV_TOOLS)
      if (!again && width == 512 && height == 256) REXLOG_INFO("BF prompts: a 512 x 256 texture that is no atlas of ours (hash {:016X})", hash);
#endif
      return false;
    }
  }
  const uint32_t variant = native_x_renderer::TexturePatchVariant();
  bool seated = g_seated.load(std::memory_order_relaxed), throttle = true;
  int seat_set = kBindInfantry;
  if (variant && (atlas->name == kFlagAtlas || !VariantSeat(variant, seated, throttle, seat_set))) return false;
  std::optional<SeatPreview> preview;
  if (variant) preview.emplace(seat_set, throttle);
  if (atlas->name == kFlagAtlas) {  // the icons: the capture point flags' letters, in every prompt style
    std::lock_guard lock(g_mutex);
    start(*atlas);
    cv::RecolourFlags(rgba, width * s, s);  // colour_vision.cpp: friendly and enemy flags in its palette, first
    const int drawn = DrawFlagLetters(rgba, width * s, height * s, s);
    if (!drawn) return false;
    ctf::DrawNationalFlags(rgba, width * s, height * s, s);  // ctf_ui.cpp: Capture the Flag's flags on the maps (D322)
    if (!hd) FlagLettersReady();
    for (size_t i = 0; i < rgba.size(); i += 4) std::swap(rgba[i], rgba[i + 2]);  // as below
    if (!again && !hd) REXLOG_INFO("BF flags: {} lettered flags drawn into the game's icon atlas", drawn);
    return true;
  }
  const std::string set = StyleSet();
  const bool kits = atlas->name == std::string_view("hud_root_cq") && SquadBrightGreen();
  if (set.empty() && !again && !hd && !kits) return true;
  struct Drawing {
    Rect at;
    const Picture* picture;  // g_pictures' (never dropped)
    int turns;
  };
  std::vector<Drawing> drawings;
  std::string keys;  // the keyboard's choices for the log: the HUD's hints are what the issue was about
  {
    std::lock_guard lock(g_mutex);
    if (!hd) rgba = Untouched(*atlas, guest);
    if (!set.empty())
      for (const Rect& r : atlas->rects) {
        Choice c;
        if (!Choose(set, r.button, seated, c)) continue;
        if (const Picture* p = Load(c.set, c.name))
          drawings.push_back({Rect{r.button, r.x * s, r.y * s, r.w * s, r.h * s}, p, c.turns});
      }
    if (set == "keyboard" && !hd && !variant)
      for (const char* b : {"a", "b", "x", "y", "lb", "rb", "lt", "rt", "dpad_up", "rs_ud", "rs_lr", "ls_lr"}) {
        Choice c;
        keys += std::string(" ") + b + "=" + (Choose(set, b, seated, c) ? c.name : "-");
      }
  }
  if (hd) rgba.assign(hd_base, hd_base + size_t(width) * s * height * s * 4);
  if (kits) GreenKitBadges(rgba, width, s);
  for (const Drawing& d : drawings) Draw(rgba, width * s, d.at, *d.picture, d.turns);
  const size_t drawn = drawings.size();
  // The host texture holds each guest word byte swapped (B, G, R, A, as the loader writes it; run glyph1 showed the
  // flags red for blue with R, G, B, A).
  for (size_t i = 0; i < rgba.size(); i += 4) std::swap(rgba[i], rgba[i + 2]);
  if (hd || variant) return true;  // said once, at the game's own size, for the game's own state
  if (set.empty()) {
    if (again) REXLOG_INFO("BF prompts: the game's {} atlas has its own pictures again", atlas->name);
    if (kits) REXLOG_INFO("BF HUD: the squad list's kit badges drawn green");
  } else {
    REXLOG_INFO("BF prompts: {} of {} buttons in the game's {} atlas in the {} style{}{}{}", drawn,
                atlas->rects.size(), atlas->name, set, seated ? ", seated" : "", keys.empty() ? "" : ":", keys);
  }
  return true;
}

}  // namespace

std::string PromptKeyName(const char* row, const char* button) {
  auto upper = [](std::string t) {
    for (char& ch : t) ch = char(std::toupper(static_cast<unsigned char>(ch)));
    return t;
  };
  const std::string set = StyleSet();
  if (set == "keyboard") {
    // The infantry's row (native keyboard and mouse), else the keys the game's layout puts on the button.
    std::string keys = mnk::Enabled() ? rex::cvar::GetFlagByName(std::string("bf_keys_infantry_") + row) : std::string();
    if (keys.empty()) mnk::KeysForPadButton(button, keys);
    for (size_t at = 0; at < keys.size();) {
      size_t comma = keys.find(',', at);
      if (comma == std::string::npos) comma = keys.size();
      std::string key = keys.substr(at, comma - at);
      at = comma + 1;
      while (!key.empty() && key.front() == ' ') key.erase(key.begin());
      while (!key.empty() && key.back() == ' ') key.pop_back();
      if (!key.empty() && key.find('+') == std::string::npos) return upper(key);  // a combination's name is too long
    }
  }
  if (set == "ps5" || set == "ps2") {  // the shapes' names
    const std::string_view b = button;
    if (b == "a") return "CROSS";
    if (b == "b") return "CIRCLE";
    if (b == "x") return "SQUARE";
    if (b == "y") return "TRIANGLE";
  }
  return upper(button);
}

bool LocalSeatedNow() { return g_seated.load(std::memory_order_relaxed); }  // fov.cpp: the vehicle's own field of view

void InstallHudGlyphs() {
  native_x_renderer::SetTexturePatcher(&Patch);
  if (!NotAhead()) std::thread(ReadPictures).detach();
}

// From the pad hook (auto_join.cpp), at each of the game's pad reads: whether the local soldier sits in a vehicle. What
// the prompts show is checked at once when the seat changes and twice a second otherwise (a key, a remap or the style
// changed in our menus); a change has NativeXRenderer offer the atlases again (D160).
void HudGlyphsTick(bool seated) {
  using Clock = std::chrono::steady_clock;
  if (!g_read.load(std::memory_order_acquire) && !NotAhead()) return;  // the style stays until the pictures are there
  static std::mutex mutex;
  std::unique_lock lock(mutex, std::try_to_lock);  // the game reads the pad from more than one thread
  if (!lock.owns_lock()) return;
  static bool was_seated = false;
  static Clock::time_point checked{};
  static std::string shown;
  const auto now = Clock::now();
#if defined(BF_DEV_TOOLS)
  // BF_DEV_PROMPT_FLIP=1 (tests of the patched pictures' cache, guest_textures.cpp): seated and on foot by turns every
  // 2 s, as getting in and out of a vehicle does.
  static const bool flip = std::getenv("BF_DEV_PROMPT_FLIP") != nullptr;
  if (flip) seated = (std::chrono::duration_cast<std::chrono::seconds>(now.time_since_epoch()).count() / 2) % 2 == 1;
#endif
  if (seated == was_seated && checked.time_since_epoch().count() && now - checked < std::chrono::milliseconds(500))
    return;
  was_seated = seated, checked = now;
  g_seated.store(seated, std::memory_order_relaxed);
  std::string next;
  const auto began = Clock::now();
  {
    std::lock_guard pictures(g_mutex);
    next = Shown(StyleSet(), seated);
  }
  if (next == shown) return;
  REXLOG_INFO("BF prompts: the pictures chosen in {} ms",
              std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - began).count());
  shown = std::move(next);
  const std::string style = StyleSet();
  REXLOG_INFO("BF prompts: the game's atlases drawn again in the {} style{}", style.empty() ? "xbox360" : style,
              seated ? ", seated" : "");
  native_x_renderer::RepatchTextures(seated ? "the button prompts, seated in a vehicle" : "the button prompts");
  // Only the keyboard's prompts follow the seat: in that style every seat's pictures are made ahead on the renderer's
  // worker (the ones kept already cost it the game's size only), so getting in or out puts kept ones back at once.
  // Given again at each change (a key, a remap, the Squad colour): the seats' pictures may have changed with it.
  static bool ahead = false;
  if (style == "keyboard") native_x_renderer::PrepareTexturePictures(PromptSeats()), ahead = true;
  else if (ahead) native_x_renderer::PrepareTexturePictures({}), ahead = false;
}

}  // namespace bf1943
