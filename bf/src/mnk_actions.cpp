// Native keyboard and mouse (mnk_actions.h, docs/native-input.md). Our own code; Bad Company 2 was read only as a
// guide to the engine's PC shape (one action map per device feeding the same concepts as the pad).

#include "mnk_actions.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <fmt/format.h>

#include <rex/cvar.h>
#include <rex/input/mnk/mnk_input_driver.h>
#include <rex/logging.h>

#include "comms.h"
#include "flash_keys.h"
#include "free_cam.h"
#include "lang.h"
#include "seat_info.h"
#include "vehicle_binds.h"

REXCVAR_DEFINE_BOOL(bf_mnk_native, true, "BF1943/Controls",
                    "Keyboard and mouse straight into the game's actions in a match (false: the keys press a "
                    "controller's buttons, as before 0.4.9)");
REXCVAR_DEFINE_BOOL(bf_debug_mnk_native, false, "BF1943/Controls",
                    "Log each change of the keys' native actions and the live layout of each seat (bf1943.log)");
REXCVAR_DECLARE(bool, mnk_mode);
REXCVAR_DECLARE(bool, bf_mouse_toggle_aim);  // input_settings.cpp
REXCVAR_DECLARE(bool, bf_wheel_bindable);    // game_menu.cpp

// Every row's keys in every set: bf_keys_<set>_<row>. Empty by default: the first start seeds them (SeedKeys), Reset
// puts RowDefault back.
#define BF_KEYS(id)                                                                                                  \
  REXCVAR_DEFINE_STRING(bf_keys_infantry_##id, "", "BF1943/Controls/Keys/Infantry", "Infantry keys: " #id);       \
  REXCVAR_DEFINE_STRING(bf_keys_ground_##id, "", "BF1943/Controls/Keys/Ground vehicles", "Ground vehicle keys: " #id); \
  REXCVAR_DEFINE_STRING(bf_keys_air_##id, "", "BF1943/Controls/Keys/Air vehicles", "Air vehicle keys: " #id);      \
  REXCVAR_DEFINE_STRING(bf_keys_boat_##id, "", "BF1943/Controls/Keys/Boats", "Boat keys: " #id)
BF_KEYS(move_forward); BF_KEYS(move_back); BF_KEYS(move_left); BF_KEYS(move_right);
BF_KEYS(fire); BF_KEYS(zoom); BF_KEYS(alt_fire); BF_KEYS(reload); BF_KEYS(jump); BF_KEYS(change_pose);
BF_KEYS(sprint); BF_KEYS(interact); BF_KEYS(change_vehicle); BF_KEYS(change_entry); BF_KEYS(primary_inventory);
BF_KEYS(secondary_inventory); BF_KEYS(melee); BF_KEYS(weapon_1); BF_KEYS(weapon_2); BF_KEYS(weapon_3);
BF_KEYS(weapon_4); BF_KEYS(give_order); BF_KEYS(scoreboard); BF_KEYS(parachute); BF_KEYS(toggle_camera);
BF_KEYS(snap_view); BF_KEYS(brake); BF_KEYS(handbrake); BF_KEYS(yaw_left); BF_KEYS(yaw_right); BF_KEYS(pitch_up);
BF_KEYS(pitch_down); BF_KEYS(roll_left); BF_KEYS(roll_right); BF_KEYS(countermeasure); BF_KEYS(gear_up);
BF_KEYS(gear_down); BF_KEYS(horn); BF_KEYS(radio_channel); BF_KEYS(ingame_menu); BF_KEYS(map_zoom);
BF_KEYS(select_all); BF_KEYS(select_1); BF_KEYS(select_2); BF_KEYS(select_3);
#undef BF_KEYS

namespace bf1943 {
void NoteMatchDevice(bool keyboard);  // game_menu.cpp: the HUD's prompts follow the device used
bool GameMenuOpen();                  // game_menu.cpp
bool GameMenuPassing();               // game_menu.cpp: the game's own page from our pause has the input
bool LocalOnFoot();                   // look.cpp
// input_settings.cpp: the old route of a key to a game button (the prompts used it too, hud_glyphs.cpp).
std::vector<std::string> ButtonsPressing(const std::string& game_button);
std::vector<const char*> KeybindsPressing(const std::string& button, bool seated);
}  // namespace bf1943

namespace bf1943::mnk {
namespace {
using Clock = std::chrono::steady_clock;

// The rows, in the order the bindings show them. The names in brackets are the game's own (EntryInputActionEnum).
const std::vector<Row> kRows = {
    {"move_forward", 0, +1, N_("Move forward"), N_("Throttle / forward")},
    {"move_back", 0, -1, N_("Move back"), N_("Reverse / back")},
    {"move_left", 1, -1, N_("Move left"), N_("Steer left")},
    {"move_right", 1, +1, N_("Move right"), N_("Steer right")},
    {"fire", 7, 0, N_("Fire"), N_("Fire")},
    {"zoom", 11, 0, N_("Aim down sights (Zoom)"), N_("Zoom")},
    {"alt_fire", 9, 0, N_("Alternative fire (AltFire)"), N_("Alternative fire (AltFire)")},
    {"reload", 20, 0, N_("Reload"), N_("Reload")},
    {"jump", 12, 0, N_("Jump"), N_("Jump")},
    {"change_pose", 15, 0, N_("Crouch (ChangePose)"), N_("Crouch (ChangePose)")},
    {"sprint", 22, 0, N_("Sprint"), N_("Sprint")},
    {"interact", 16, 0, N_("Use, pick up (Interact)"), N_("Use (Interact)")},
    {"change_vehicle", 13, 0, N_("Enter vehicle (ChangeVehicle)"), N_("Exit vehicle (ChangeVehicle)")},
    {"change_entry", 14, 0, N_("Change seat (ChangeEntry)"), N_("Change seat (ChangeEntry)")},
    {"primary_inventory", 17, 0, N_("Toggle weapon (CyclePrimaryInventory)"),
     N_("Second weapon (CyclePrimaryInventory)")},
    {"secondary_inventory", 18, 0, N_("Grenade, explosives (CycleSecondaryInventory)"),
     N_("CycleSecondaryInventory")},
    {"melee", 19, 0, N_("Knife (SelectMeleeWeapon)"), N_("SelectMeleeWeapon")},
    {"weapon_1", 30, 0, N_("Weapon 1 (SelectWeapon1)"), N_("Weapon 1 (SelectWeapon1)")},
    {"weapon_2", 31, 0, N_("Weapon 2 (SelectWeapon2)"), N_("Weapon 2 (SelectWeapon2)")},
    {"weapon_3", 32, 0, N_("Weapon 3 (SelectWeapon3)"), N_("Weapon 3 (SelectWeapon3)")},
    {"weapon_4", 33, 0, N_("Weapon 4 (SelectWeapon4)"), N_("Weapon 4 (SelectWeapon4)")},
    {"give_order", 28, 0, N_("Command (tap), score (hold) (GiveOrder)"), N_("Command (tap), score (hold) (GiveOrder)")},
    {"scoreboard", 24, 0, N_("Scoreboard (ScoreboardMenu)"), N_("Scoreboard (ScoreboardMenu)")},
    {"parachute", 29, 0, N_("Parachute (ToggleParachute)"), N_("Parachute (ToggleParachute)")},
    {"toggle_camera", 21, 0, N_("Camera view (ToggleCamera)"), N_("Camera view (ToggleCamera)")},
    {"snap_view", 35, 0, N_("Look back (SnapView)"), N_("Look back (SnapView)")},
    {"brake", 2, 0, N_("Brake"), N_("Brake")},
    {"handbrake", 3, 0, N_("Handbrake"), N_("Handbrake")},
    {"yaw_left", 4, -1, N_("Turn left (Yaw)"), N_("Yaw left")},
    {"yaw_right", 4, +1, N_("Turn right (Yaw)"), N_("Yaw right")},
    {"pitch_up", 5, +1, N_("Look up (Pitch)"), N_("Pitch: stick up")},
    {"pitch_down", 5, -1, N_("Look down (Pitch)"), N_("Pitch: stick down")},
    {"roll_left", 6, -1, N_("Roll left"), N_("Roll left")},
    {"roll_right", 6, +1, N_("Roll right"), N_("Roll right")},
    {"countermeasure", 8, 0, N_("Countermeasure (FireCountermeasure)"), N_("Countermeasure (FireCountermeasure)")},
    {"gear_up", 26, 0, N_("Gear up"), N_("Gear up")},
    {"gear_down", 27, 0, N_("Gear down"), N_("Gear down")},
    {"horn", 25, 0, N_("Horn (CarHorn)"), N_("Horn (CarHorn)")},
    {"radio_channel", 10, 0, N_("Radio channel (CycleRadioChannel)"), N_("Radio channel (CycleRadioChannel)")},
    {"ingame_menu", 23, 0, N_("The game's own pause (IngameMenu)"), N_("The game's own pause (IngameMenu)")},
    {"map_zoom", 34, 0, N_("Map zoom (MapZoom)"), N_("Map zoom (MapZoom)")},
    {"select_all", 36, 0, N_("SelectAll"), N_("SelectAll")},
    {"select_1", 37, 0, N_("Select1"), N_("Select1")},
    {"select_2", 38, 0, N_("Select2"), N_("Select2")},
    {"select_3", 39, 0, N_("Select3"), N_("Select3")},
};

constexpr const char* kSetNames[kBindSetCount] = {"infantry", "ground", "air", "boat"};

// ---- The game's console layouts, per kind of seat, read from its own mapping (native_input.cpp's log of the seat's
// bindings, input type 0; runs mnk_tank / mnk_ground / mnk_air / mnk_boat of 6 Dec 2026; docs/native-input.md): for
// each concept, the pad input it reads. A set has the layouts of its seats (vehicle_binds.cpp SetOfSeat: gunners use
// their vehicle's set), its main seat first (the driver's, the pilot's): an action's role in a set is the input its
// concept reads there, and in the set's other seats the keys feed the concepts that read that input (as Bad Company 2's
// rebindable actions feed each seat's own action map). `throttle`: a driver's or a pilot's seat, where the old keys
// pressed the throttle and the brake with the walk keys (input_settings.cpp KeyboardInVehicle).
struct Layout {
  int set;
  bool throttle;
  const char* text;  // "c0=ly c1=lx ..." (pad inputs as input_settings.cpp's names; lx..ry the sticks' axes)
};
const Layout kLayouts[] = {
    // On foot (runs of 14 Nov 2026 on, 118 times the same).
    {kBindInfantry, false,
     "c0=ly c1=lx c4=rx c5=ry c7=rt c9=y c11=lt c12=a c13=b c15=rs c16=b c17=rb c18=lb c19=y c20=x c22=ls c28=back c29=a"},
    // A land vehicle's driver (the Sherman, the Willys): the throttle on LeftTrigger1 (LT), the brake on LeftTrigger2
    // (LB), steering on LeftThumbX, the turret on RightThumbXSquared / RightThumbYSquared.
    {kBindGround, true,
     "c0=lt c2=lb c4=lx c5=ry c6=rx c7=rt c8=rb c10=left c13=b c14=a c21=up c23=start c25=ls c28=back c35=down"},
    // A gun's seat or a passenger's (a vehicle's set: ground or boat): the gun turns on RightThumbX (c4 and c6).
    {kBindGround, false,
     "c4=rx c5=ry c6=rx c7=rt c11=lt c13=b c14=a c17=rb c18=lb c19=y c20=x c21=up c28=back c29=a c35=down"},
    // A boat's driver (the LCVP): the land driver's layout.
    {kBindBoat, true,
     "c0=lt c2=lb c4=lx c5=ry c6=rx c7=rt c8=rb c10=left c13=b c14=a c21=up c23=start c25=ls c28=back c35=down"},
    {kBindBoat, false,
     "c4=rx c5=ry c6=rx c7=rt c11=lt c13=b c14=a c17=rb c18=lb c19=y c20=x c21=up c28=back c29=a c35=down"},
    // A plane's pilot (the Corsair): the throttle on LT, LB on c11, the rudder on LeftThumbX, pitch and roll on the
    // right stick (squared).
    {kBindAir, true, "c0=lt c4=lx c5=ry c6=rx c7=rt c8=rb c11=lb c13=b c14=a c21=up c23=start c28=back c35=down"},
    // The air raid's bombers.
    {kBindAir, false, "c4=lx c7=rt c21=up c23=start"},
};

// A pad input's name from the input manager's id: the game's own input node enum (its mapping's entries name them:
// LeftTrigger1 12, RightThumbXSquared 24, ...; Bad Company 2's InputNodeType, two lower). A stick's variants (squared,
// normalized, one half) are that axis.
const char* PadInput(uint32_t id) {
  switch (id) {
    case 2: return "start";  // Start
    case 3: return "back";   // Alt
    case 4: return "y";      // ButtonUp
    case 5: return "a";      // ButtonDown
    case 6: return "x";      // ButtonLeft
    case 7: return "b";      // ButtonRight
    case 8: return "up";
    case 9: return "down";
    case 10: return "left";
    case 11: return "right";
    case 12: return "lt";  // LeftTrigger1
    case 13: return "lb";  // LeftTrigger2
    case 14: return "rt";  // RightTrigger1
    case 15: return "rb";  // RightTrigger2
    case 16: return "ls";
    case 17: return "rs";
    case 18: case 20: case 28: case 29: case 32: case 33: return "lx";
    case 19: case 21: case 30: case 31: case 34: case 35: return "ly";
    case 22: case 24: case 26: case 36: case 37: case 40: case 41: case 44: case 45: return "rx";
    case 23: case 25: case 27: case 38: case 39: case 42: case 43: case 46: case 47: return "ry";
    default: return "";
  }
}
bool IsAxis(std::string_view input) { return input == "lx" || input == "ly" || input == "rx" || input == "ry"; }

// The pad input of each concept in a layout's text.
std::array<std::string, 40> ParseLayout(const char* text) {
  std::array<std::string, 40> out;
  for (std::string_view rest = text; !rest.empty();) {
    const size_t space = rest.find(' ');
    std::string_view item = rest.substr(0, space);
    rest = space == std::string_view::npos ? std::string_view{} : rest.substr(space + 1);
    const size_t eq = item.find('=');
    if (item.size() < 4 || item[0] != 'c' || eq == std::string_view::npos) continue;
    const int c = std::atoi(std::string(item.substr(1, eq - 1)).c_str());
    if (c >= 0 && c < 40) out[size_t(c)] = std::string(item.substr(eq + 1));
  }
  return out;
}

std::vector<std::string> Tokens(std::string_view value) {
  std::vector<std::string> out;
  for (std::string_view rest = value; !rest.empty();) {
    const size_t comma = rest.find(',');
    std::string_view k = rest.substr(0, comma);
    rest = comma == std::string_view::npos ? std::string_view{} : rest.substr(comma + 1);
    while (!k.empty() && k.front() == ' ') k.remove_prefix(1);
    while (!k.empty() && k.back() == ' ') k.remove_suffix(1);
    if (!k.empty()) out.emplace_back(k);
  }
  return out;
}
void AddTokens(std::vector<std::string>& to, std::string_view value) {
  for (std::string& k : Tokens(value))
    if (std::find(to.begin(), to.end(), k) == to.end()) to.push_back(std::move(k));
}
std::string Join(const std::vector<std::string>& keys) {
  std::string out;
  for (const std::string& k : keys) out += (out.empty() ? "" : ",") + k;
  return out;
}

// The keybind_* names the old fake pad pressed a pad input's way with (a stick's half by `sign`), in a seat that
// throttles or not: the sticks' keys, or every keybind whose button reaches that game button through the controller's
// remapping (input_settings.cpp ButtonsPressing, KeybindsPressing; the set and seat taken from the SeatPreview).
std::vector<std::string> OldBinds(const std::string& input, int sign, bool throttle) {
  std::vector<std::string> out;
  if (IsAxis(input)) {
    // In a throttle seat the walk keys pressed the throttle and the brake instead (KeyboardInVehicle).
    if (throttle && input == "ly") return out;
    const bool left = input[0] == 'l';
    const bool x = input[1] == 'x';
    const char* half = x ? (sign < 0 ? "left" : "right") : (sign < 0 ? "down" : "up");
    out.push_back(fmt::format("keybind_{}stick_{}", left ? "l" : "r", half));
    return out;
  }
  for (const std::string& pad : ButtonsPressing(input))
    for (const char* bind : KeybindsPressing(pad, true))
      if (std::find(out.begin(), out.end(), bind) == out.end()) out.emplace_back(bind);
  return out;
}

// An analog action's role in a set: the pad input its concept reads in the set's main seat ("lx", "lt", ...), or ""
// when none of the set's seats binds it.
std::string RowRole(int set, const Row& row) {
  for (const Layout& layout : kLayouts)
    if (layout.set == set) {
      std::string input = ParseLayout(layout.text)[size_t(row.input_concept)];
      if (!input.empty()) return input;
    }
  return {};
}

// A row's keys as the old fake pad pressed it in a set, from the keybind settings' values (`defaults`: their
// defaults, for Reset).
std::string KeysFromLayouts(int set, const Row& row, bool defaults) {
  std::vector<std::string> keys;
  // The game's own pause never had a key: Start and Esc open ours (auto_join.cpp), and the game never got them.
  if (row.input_concept == 23) return {};
  // The first of the set's layouts that binds the concept (its main seat's where it has it): the other seats get the
  // keys through the role (Apply), not keys of their own for the same concept.
  for (const Layout& layout : kLayouts) {
    if (layout.set != set) continue;
    const std::string input = ParseLayout(layout.text)[size_t(row.input_concept)];
    if (input.empty()) continue;
    // A trigger or a button gives a concept only its positive half (a driver's throttle, c0=lt): the negative half's
    // row gets none of its keys, which would cancel the positive one's.
    if (row.sign < 0 && !IsAxis(input)) continue;
    // A one-sided concept on an axis (none seen) takes its up or right half.
    const int sign = row.sign ? row.sign : 1;
    const SeatPreview preview(set, layout.throttle);
    for (const std::string& bind : OldBinds(input, sign, layout.throttle)) {
      const std::string name = BindCvar(set, bind);
      if (defaults) {
        if (const auto* info = rex::cvar::GetFlagInfo(name)) AddTokens(keys, info->default_value);
      } else {
        AddTokens(keys, rex::cvar::GetFlagByName(name));
      }
    }
    break;
  }
  // The wheel toggled the weapon on foot before the bindings had it (look.cpp WheelNotch, bf_wheel_bindable).
  if (set == kBindInfantry && std::string_view(row.id) == "primary_inventory" &&
      (defaults || !REXCVAR_GET(bf_wheel_bindable)))
    AddTokens(keys, "WheelUp,WheelDown");
  // The wheel never pressed the right bumper in a vehicle (look.cpp WheelNotch).
  if (set != kBindInfantry)
    keys.erase(std::remove_if(keys.begin(), keys.end(), [](const std::string& k) { return k.rfind("Wheel", 0) == 0; }),
               keys.end());
  return Join(keys);
}

// ---- The live layout (for the prompts and the log): the seat's mapping read at each change.
std::mutex g_live_mutex;
std::array<std::string, 40> g_live;
uint32_t g_live_mapping = 0;

uint32_t Load32(const uint8_t* base, uint32_t a) {
  const uint8_t* p = base + a;
  return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}
void Store32(uint8_t* base, uint32_t a, uint32_t v) {
  uint8_t* p = base + a;
  p[0] = uint8_t(v >> 24), p[1] = uint8_t(v >> 16), p[2] = uint8_t(v >> 8), p[3] = uint8_t(v);
}
float LoadF(const uint8_t* base, uint32_t a) { return std::bit_cast<float>(Load32(base, a)); }
void StoreF(uint8_t* base, uint32_t a, float v) { Store32(base, a, std::bit_cast<uint32_t>(v)); }
bool Guest(uint32_t a) { return a >= 0x10000 && a < 0xF0000000; }

void ReadLive(const uint8_t* base, uint32_t mapper) {
  if (!Guest(mapper)) return;
  const uint32_t mapping = Load32(base, mapper + 12);
  {
    std::lock_guard lock(g_live_mutex);
    if (mapping == g_live_mapping) return;
  }
  std::array<std::string, 40> live, all_inputs;
  if (Guest(mapping)) {
    const uint32_t begin = Load32(base, mapping + 4), end = Load32(base, mapping + 8);
    if (Guest(begin) && end >= begin && end - begin <= 64 * 16)
      for (uint32_t c = 0; c < (end - begin) / 16 && c < 40; ++c) {
        const uint32_t eb = Load32(base, begin + 16 * c), ee = Load32(base, begin + 16 * c + 4);
        if (!Guest(eb) || ee <= eb || ee - eb > 64 * 8) continue;
        // Each input the concept reads (8 bytes an entry, the id at +4); the first one known names it. The log has
        // them all, an unknown id as #<id>.
        std::string all;
        for (uint32_t e = eb; e < ee; e += 8) {
          const uint32_t id = Load32(base, e + 4);
          const std::string name = PadInput(id);
          if (live[c].empty()) live[c] = name;
          all += fmt::format("{}{}", all.empty() ? "" : "+", name.empty() ? fmt::format("#{}", id) : name);
        }
        if (all != live[c]) all_inputs[c] = all;
      }
  }
  std::string text;
  for (int c = 0; c < 40; ++c) {
    const std::string& shown = all_inputs[size_t(c)].empty() ? live[size_t(c)] : all_inputs[size_t(c)];
    if (!shown.empty()) text += fmt::format(" c{}={}", c, shown);
  }
  // (The binding set changes after this, at the seat's pad read: it is not named here.)
  REXLOG_INFO("BF native keys: the seat's console layout (mapping {:08X}):{}", mapping, text.empty() ? " none" : text);
  std::lock_guard lock(g_live_mutex);
  g_live = live;
  g_live_mapping = mapping;
}

// ---- State
std::atomic<bool> g_active{false};
std::atomic<bool> g_hidden{false};
std::mutex g_pulse_mutex;
std::vector<std::pair<std::string, Clock::time_point>> g_pulses;  // a row's setting pressed by the wheel until then
bool g_aim_raised = false, g_zoom_was = false;
// The rows held as the game's input came back (our menu or the chat closed): kept from the game until let go, as
// auto_join.cpp does for the pad (the click on Resume must not fire, the Enter that sends a chat line not act).
bool g_was_hidden = true;
std::set<std::string> g_held_over;
uint64_t g_logged_down = ~0ull;
}  // namespace

const std::vector<Row>& Rows() { return kRows; }

std::string RowCvar(int set, const Row& row) {
  return fmt::format("bf_keys_{}_{}", kSetNames[std::clamp(set, 0, int(kBindSetCount) - 1)], row.id);
}

const char* RowLabel(int set, const Row& row) {
  if (set == kBindInfantry) return row.foot;
  // A land vehicle's or a boat's driver steers with c4 and turns the turret with c5 and c6 (a gunner's gun: their
  // role, the right stick).
  if (set == kBindGround || set == kBindBoat) {
    static const std::pair<std::string_view, const char*> kSeated[] = {
        {"yaw_left", N_("Steer left")},     {"yaw_right", N_("Steer right")}, {"roll_left", N_("Turret left")},
        {"roll_right", N_("Turret right")}, {"pitch_up", N_("Turret up")},    {"pitch_down", N_("Turret down")}};
    for (const auto& [id, label] : kSeated)
      if (id == row.id) return label;
  }
  return row.vehicle;
}

// A trigger's negative half does nothing (run mnk_tank, 6 Dec 2026: c0 = -1 with the throttle on LT, no reverse; the
// brake reverses): Reverse is the brake's row there.
bool NegativeOfTrigger(const std::string& role, const Row& row) { return row.sign < 0 && !role.empty() && !IsAxis(role); }

bool RowShown(int set, const Row& row) {
  if (row.input_concept >= 8) return true;
  const std::string role = RowRole(set, row);
  return !role.empty() && !NegativeOfTrigger(role, row);
}

std::string RowDefault(int set, const Row& row) { return KeysFromLayouts(set, row, true); }

bool Enabled() { return REXCVAR_GET(bf_mnk_native) && REXCVAR_GET(mnk_mode); }

void PadRead(bool hidden, bool in_world) {
  // Not under the admin's free camera: it reads the keys through the pad.
  const bool active = Enabled() && in_world && !freecam::Active();
  // Out of the world the game's own screens take the keys as their buttons (flash_keys.cpp): the pad none there either.
  const bool feed_off = active || flash_keys::Active();
  if (rex::input::mnk::PadFeed() == feed_off) rex::input::mnk::SetPadFeed(!feed_off);
  if (g_active.exchange(active) != active)
    REXLOG_INFO("BF native keys: {}", active ? "the keys and mouse are the game's actions (the pad the controller's alone)"
                                             : "the keys are not the soldier's (out of the world, or native input off)");
  // (And while the game's own page from our pause has the keys: they are its buttons then, not the soldier's.)
  g_hidden.store(hidden || comms::Typing() || GameMenuOpen() || GameMenuPassing());
}

bool Active() { return g_active.load(); }

bool Playing() { return g_active.load() && !g_hidden.load(); }

std::string ScoreboardKeys() {
  std::vector<std::string> keys;
  const int set = ActiveBindSet();
  for (const Row& row : kRows)
    if (row.input_concept == 28 || row.input_concept == 24) AddTokens(keys, rex::cvar::GetFlagByName(RowCvar(set, row)));
  return Join(keys);
}

void Apply(uint8_t* base, uint32_t state, uint32_t mapper) {
  ReadLive(base, mapper);
  if (!g_active.load() || g_hidden.load() || !Guest(state)) {
    g_aim_raised = g_zoom_was = false;
    g_was_hidden = true;
    return;
  }
  const bool came_back = g_was_hidden;
  g_was_hidden = false;
  const int set = ActiveBindSet();
  const auto now = Clock::now();
  std::vector<std::string> pulsed;
  {
    std::lock_guard lock(g_pulse_mutex);
    std::erase_if(g_pulses, [&](const auto& p) { return p.second < now; });
    for (const auto& p : g_pulses) pulsed.push_back(p.first);
  }
  float analog[8] = {};
  uint64_t down = 0;  // the concepts the keys hold, bit c
  bool any = false;
  // The seat's own layout (the game's mapping, ReadLive) and each analog action's role in the set: the keys feed the
  // concepts this seat reads that input with (a gunner's c4 and c6 for the driver's turret keys; none for the
  // driver's steering keys), as Bad Company 2's rebindable actions feed each seat's action map.
  std::array<std::string, 40> live;
  {
    std::lock_guard lock(g_live_mutex);
    live = g_live;
  }
  const bool live_known = std::any_of(live.begin(), live.begin() + 8, [](const std::string& i) { return !i.empty(); });
  static const auto kRoles = [] {
    std::array<std::vector<std::string>, kBindSetCount> roles;
    for (int s = 0; s < int(kBindSetCount); ++s)
      for (const Row& r : kRows) roles[size_t(s)].push_back(RowRole(s, r));
    return roles;
  }();
  for (size_t i = 0; i < kRows.size(); ++i) {
    const Row& row = kRows[i];
    const std::string cvar = RowCvar(set, row);
    const std::string keys = rex::cvar::GetFlagByName(cvar);
    const bool held = rex::input::mnk::KeysHeld(keys) ||
                      std::find(pulsed.begin(), pulsed.end(), cvar) != pulsed.end();
    if (came_back && held) g_held_over.insert(cvar);
    if (!held) g_held_over.erase(cvar);
    if (!held || g_held_over.count(cvar)) continue;
    any = true;
    if (row.input_concept < 8) {
      const float v = row.sign ? float(row.sign) : 1.0f;
      const std::string& role = kRoles[size_t(std::clamp(set, 0, int(kBindSetCount) - 1))][i];
      if (NegativeOfTrigger(role, row)) {
        // nothing: the game takes no negative throttle
      } else if (role.empty() || !live_known) {
        analog[row.input_concept] += v;  // no seat's mapping read yet, or an action none of the set's seats binds
      } else {
        for (int c = 0; c < 8; ++c)
          if (live[size_t(c)] == role) analog[c] += v;
      }
    } else {
      down |= uint64_t(1) << row.input_concept;
    }
  }
  if (any) NoteMatchDevice(true);
  // Aim toggle for the keys and mouse (Settings > Controls, bf_mouse_toggle_aim; input_settings.cpp has the
  // controller's): on foot a press of the zoom's key raises the sights and the next lowers them.
  const bool zoom = down >> 11 & 1;
  if (REXCVAR_GET(bf_mouse_toggle_aim) && set == kBindInfantry && LocalOnFoot()) {
    if (zoom && !g_zoom_was) {
      g_aim_raised = !g_aim_raised;
      REXLOG_INFO("BF aim: toggled {} by the keyboard or mouse", g_aim_raised ? "up" : "down");
    }
    down = g_aim_raised ? down | uint64_t(1) << 11 : down & ~(uint64_t(1) << 11);
  } else {
    g_aim_raised = false;
  }
  g_zoom_was = zoom;
  // The digital concepts: the keys' added to the controller's (the word is big endian: bit i in byte 7 - i / 8).
  const uint32_t hi = Load32(base, state + 120), lo = Load32(base, state + 124);
  uint64_t word = uint64_t(hi) << 32 | lo;
  const uint64_t flags = word & 0xFF;  // bits 0..7: the analog concepts this seat binds (a button's too: c2=lb)
  word |= down & ~uint64_t(0xFF);
  Store32(base, state + 120, uint32_t(word >> 32)), Store32(base, state + 124, uint32_t(word));
  // The analog concepts this seat binds: the keys' value where it is the stronger (a controller pushed further keeps
  // its own). Pitch is written as the controller's stick, before the game's FlipY (N4).
  for (int c = 0; c < 8; ++c) {
    if (!(flags >> c & 1) || analog[c] == 0.0f) continue;
    const float v = std::clamp(analog[c], -1.0f, 1.0f);
    if (std::fabs(v) >= std::fabs(LoadF(base, state + 8 + 4 * c))) StoreF(base, state + 8 + 4 * c, v);
  }
  if (REXCVAR_GET(bf_debug_mnk_native)) {
    uint64_t sig = down;
    for (int c = 0; c < 8; ++c) sig |= uint64_t(analog[c] > 0 ? 1 : analog[c] < 0 ? 2 : 0) << (40 + 2 * (c % 8));
    if (sig != g_logged_down) {
      g_logged_down = sig;
      std::string text;
      for (int c = 0; c < 8; ++c)
        if (analog[c] != 0) text += fmt::format(" c{}={:+.0f}", c, analog[c]);
      for (int c = 8; c < 40; ++c)
        if (down >> c & 1) text += fmt::format(" c{}", c);
      REXLOG_INFO("BF native keys: {} keys hold{}", BindSetName(set), text.empty() ? " nothing" : text);
    }
  }
}

bool WheelNotch(int direction) {
  if (!g_active.load()) return false;
  const std::string token = direction > 0 ? "WheelUp" : "WheelDown";
  const int set = ActiveBindSet();
  // 120 ms: past the next game tick (30 Hz), as the old pad pulse.
  const auto until = Clock::now() + std::chrono::milliseconds(120);
  std::lock_guard lock(g_pulse_mutex);
  for (const Row& row : kRows) {
    const std::string cvar = RowCvar(set, row);
    const std::vector<std::string> keys = Tokens(rex::cvar::GetFlagByName(cvar));
    if (std::find(keys.begin(), keys.end(), token) != keys.end()) g_pulses.emplace_back(cvar, until);
  }
  return true;
}

bool KeysForPadButton(std::string_view button, std::string& keys) {
  if (!g_active.load()) return false;
  // A stick's direction ("rs_lr": the right stick's left and right) or a button.
  std::string input(button);
  if (button == "ls_lr") input = "lx";
  else if (button == "ls_ud") input = "ly";
  else if (button == "rs_lr") input = "rx";
  else if (button == "rs_ud") input = "ry";
  std::array<std::string, 40> live;
  {
    std::lock_guard lock(g_live_mutex);
    live = g_live;
  }
  const int set = ActiveBindSet();
  std::vector<std::string> out;
  for (const Row& row : kRows)
    if (live[size_t(row.input_concept)] == input) AddTokens(out, rex::cvar::GetFlagByName(RowCvar(set, row)));
  keys = Join(out);
  return !keys.empty();
}

bool SeedKeys(std::map<std::string, std::string>& values) {
  if (values.count("native_keys_seeded")) return false;
  // Never from keys that could not be read (as vehicle_binds.cpp): the next start tries again.
  if (rex::cvar::GetFlagByName("keybind_right_trigger").empty() && rex::cvar::GetFlagByName("keybind_a").empty()) {
    REXLOG_WARN("BF native keys: the keybind settings read as none: not seeded this start");
    return false;
  }
  int rows = 0, changed = 0;
  for (int set = 0; set < kBindSetCount; ++set)
    for (const Row& row : kRows) {
      const std::string name = RowCvar(set, row);
      if (values.count("cvar." + name)) continue;  // set already (a test profile, the command line)
      const std::string keys = KeysFromLayouts(set, row, false);
      ++rows;
      if (keys.empty()) continue;
      values["cvar." + name] = keys;
      rex::cvar::SetFlagByName(name, keys);
      if (keys != RowDefault(set, row)) ++changed;
    }
  values["native_keys_seeded"] = "1";
  REXLOG_INFO("BF native keys: the action map seeded from the keybind settings ({} rows, {} not the defaults)", rows,
              changed);
  return true;
}

}  // namespace bf1943::mnk
