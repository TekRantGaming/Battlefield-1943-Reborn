// Split screen on Reborn's side (split_screen.h).
#if defined(BF_REBORN_LAYER)

#define BF_REBORN_LOG_CATEGORY "ui"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <shellapi.h>
#else
#include <unistd.h>
#endif

#include <bf/reborn/log.h>
#include <bf/reborn/scripted_run.h>
#include <bf/reborn/settings.h>
#include <bf/reborn/cache_keeper.h>
#include <bf/reborn/display_mode.h>
#include <bf/reborn/split_screen.h>

#include "second_game.h"

#include "platform/core/thread_name.h"
#include "platform/split/pads.h"
#include "platform/split/screen.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

REXCVAR_DECLARE(std::string, user_data_root);
REXCVAR_DECLARE(std::string, cache_root);

namespace bf::reborn::split_screen
{
namespace
{

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
using second_game::Lines, second_game::lend_cache, second_game::read_lines, second_game::unpacked, second_game::utf8,
    second_game::variable, second_game::who_line;
using bf::split::Block;
using bf::split::Moves;
using bf::split::Role;
using namespace std::chrono_literals;

constexpr auto kLookEvery = 2ms; // as the thread of the controllers (pads_sdl.cpp)

static_assert(sizeof(SDL_Event) <= Moves::kBytes);

// One of players 2 to 4 and their game.
struct Other
{
    std::string trouble;
    Player player;
    bool starting = false, started = false;
    bool other_player = false; // the game ends to start again as somebody else
    Clock::time_point started_at{};
    int faults = 0; // ends by a fault, one after the other
    Clock::time_point fault_at{};
    std::string was; // the player's device before a restart: "keyboard", or a controller's own words
    std::atomic<std::uint32_t> given{kNothing};
};

std::mutex g_mutex; // of what follows, but for what is atomic
std::thread g_thread;
Other g_others[kMost + 1]; // by the player's number: 2 to 4
std::string g_first_was;

std::atomic<bool> g_ends{false};
std::atomic<std::uint32_t> g_first{kNothing}; // the first player's
std::atomic<Asks> g_asks{Asks::kNobody};
std::atomic<bool> g_ask_in_menu{false}; // the players are asked for as soon as the menu shows
std::atomic<bool> g_find_first{false}; // which controller is held down now is the first player's
std::atomic<int> g_again{0};           // this player pressed, and their game does not run
std::string g_next;         // the next start's layout
int g_next_players = 2;
bool g_next_said = false;
std::atomic<SDL_WindowID> g_window{0};
std::atomic<bool> g_holds_mouse{false}; // what this game asked for itself while the mouse is the other player's

void set_variable(const char *name, const std::string &value)
{
#if defined(_WIN32)
    _putenv_s(name, value.c_str()); // an empty one is none
#else
    value.empty() ? unsetenv(name) : setenv(name, value.c_str(), 1);
#endif
}

void forget_variable(const char *name) { set_variable(name, ""); }

constexpr const char *kDeviceBefore[kMost + 1] = {"", "BF_SPLIT_FIRST", "BF_SPLIT_SECOND", "BF_SPLIT_THIRD", "BF_SPLIT_FOURTH"};

bool one_of_others(int player) { return player >= 2 && player <= kMost; }

// Whose the keyboard and the mouse are, or 0: the first player's.
int keyboard_player()
{
    for (int i = 2; i <= kMost; ++i)
        if (g_others[i].given.load() == kKeyboardAndMouse)
            return i;
    return 0;
}

// Whose controller this is among players 2 to 4, or 0.
int player_with(std::uint32_t controller)
{
    for (int i = 2; i <= kMost && controller != kNothing; ++i)
        if (g_others[i].given.load() == controller)
            return i;
    return 0;
}

// ---- the other players' folders ----

// Whether a line is each player's own. The picture, the sound and the language are the first player's for both.
bool own_line(std::string_view key)
{
    if (who_line(key) || key.starts_with("vehicle_") || key.starts_with("settings_0") || key == "native_keys_seeded" ||
        key == "two_ways_heard")
        return true;
    if (!key.starts_with("cvar."))
        return false;
    const rex::cvar::FlagEntry *const known = rex::cvar::GetFlagInfo(key.substr(5));
    const std::string_view group = known ? std::string_view(known->category) : std::string_view();
    return group.find("Controls") != std::string_view::npos || group.starts_with("Input") || group.find("Keybind") != std::string_view::npos;
}

// What the second player can choose on their own page beside the controls. It is the first player's until they change it, and
// theirs from then on. A guest's changes end with the guest.
constexpr const char *kChoices[] = {
    "bf_master_volume", "bf_music_volume", "bf_effects_volume", "bf_voices_volume", "bf_fov", "bf_weapon_fov_custom", "bf_weapon_fov",
    "bf_ads_fov", "bf_fov_vehicle", "bf_fov_vehicle_fp", "native_x_renderer_hud_layout", "native_x_renderer_minimap_scale",
    "native_x_renderer_hud_scale", "bf_smg_sights_no_crosshair", "bf_flag_letters", "native_x_renderer_motion_blur",
    "native_x_renderer_motion_blur_strength", "bf_camera_shake", "bf_camera_shake_strength", "bf_head_bob",
    "native_x_renderer_reduce_flashes", "bf_colour_vision", "bf_colour_filter_strength"};

// `now`: what this start gives them. The file beside the settings says what the last one gave, so that a change is seen.
void keep_choices(const fs::path &file, const Lines &before, Lines &now, bool guest)
{
    const auto of = [](const Lines &lines, const std::string &key) {
        const auto at = lines.find(key);
        return at == lines.end() ? std::string() : at->second;
    };
    const Lines given = read_lines(file);
    Lines next;
    for (const char *const name : kChoices)
    {
        const std::string key = std::string("cvar.") + name, theirs = "own." + key;
        std::string chosen = of(given, theirs);
        if (!given.empty() && of(given, "guest") != "1" && !of(before, key).empty() && of(before, key) != of(given, key))
            chosen = of(before, key);
        if (!chosen.empty())
            next[theirs] = chosen;
        if (!chosen.empty() && !guest)
            now[key] = chosen;
        if (const std::string value = of(now, key); !value.empty())
            next[key] = value;
    }
    next["guest"] = guest ? "1" : "0";
    second_game::write_lines(file, next);
}

void write_settings(const fs::path &from, const fs::path &to, const Player &player, int number)
{
    const Lines first = read_lines(from / "bf1943-settings.txt"), before = read_lines(to / "bf1943-settings.txt");
    Lines now;
    for (const auto &[key, value] : first)
        if (!own_line(key) || (before.empty() && !who_line(key)))
            now[key] = value;
    for (const auto &[key, value] : before)
        if (own_line(key) && !who_line(key))
            now[key] = value;
    // Who the second player is, name and career, waits in a file of its own while a guest plays.
    const Lines given = read_lines(to / "given.txt");
    const auto last = given.find("guest");
    Lines who;
    if (last != given.end() && last->second == "1")
        who = read_lines(to / "player.txt");
    else
    {
        for (const auto &[key, value] : before)
            if (who_line(key))
                who[key] = value;
        if (!who.empty())
            second_game::write_lines(to / "player.txt", who);
    }
    if (!player.guest)
        for (const auto &[key, value] : who)
            now[key] = value;
    if (!player.name.empty())
        now["player_name"] = player.name;
    else if (now["player_name"].empty())
        now["player_name"] = "Player " + std::to_string(number);
    now["player_name_chosen"] = "1";
    // One PC has one pair of speakers and one microphone: what both games would play alike comes from the first alone.
    // The announcer and the soldiers' voices are one kind of sound to the game. The second player can turn all of it up again.
    static constexpr std::pair<const char *, const char *> kTheirs[] = {
        {"bf_music_volume", "0"}, {"bf_voices_volume", "0"}, {"bf_voiceover_volume", "0"}, {"bf_weather_volume", "0"},
        {"bf_voice_volume", "0"}, {"bf_menu_sounds", "false"}, {"bf_menu_music", "false"}, {"bf_voice_mode", "off"}, {"bf_discord_status", "false"},
        {"mnk_mode", "true"}}; // the keys reach this game only when they are the second player's
    for (const auto &[key, value] : kTheirs)
        now[std::string("cvar.") + key] = value;
    keep_choices(to / "given.txt", before, now, player.guest);
    second_game::write_lines(to / "bf1943-settings.txt", now);
}

fs::path folder_of(int player)
{
    // BF_SPLIT_FOLDER, for a test: a folder of its own.
    const std::string named = variable("BF_SPLIT_FOLDER");
    fs::path folder = named.empty() ? fs::path(REXCVAR_GET(user_data_root)) / "split_screen" : fs::path(named);
    if (player > 2)
        folder += "_" + std::to_string(player);
    return folder;
}

// ---- the start of another game ----

bool start_it(int number, const Player &player, std::string *why)
{
    const fs::path from = REXCVAR_GET(user_data_root), to = folder_of(number);
    std::error_code error;
    fs::create_directories(to, error);
    if (error)
    {
        *why = "no folder for this player: " + error.message();
        return false;
    }
    lend_cache(REXCVAR_GET(cache_root), to / "cache");
    note_lent_cache(to / "cache");
    write_settings(from, to, player, number);

    bf::split::Link::Start start;
    start.words = second_game::words();
    for (const std::string &word : second_game::hidden_words(to))
        start.words.push_back(word);
    // Our own switches are for one program. A test names the others': BF_SPLIT_2_<name> becomes BF_<name> in player 2's.
    start.drops = second_game::drops;
    start.env = second_game::told_by_test("BF_SPLIT_" + std::to_string(number) + "_");
    if (player.guest)
        start.env.emplace_back("BF_SPLIT_GUEST", "1");
    start.below_normal = false;
    if (Block *const b = bf::split::block(number - 1))
    {
        b->asks.store(0);
        b->again.store(0);
        b->moves.read.store(b->moves.written.load());
    }
    return bf::split::link(number - 1)->start(start, why);
}

void push(std::uint32_t type, std::int32_t data1 = 0, std::int32_t data2 = 0)
{
    const SDL_WindowID window = g_window.load();
    if (!window)
        return;
    SDL_Event event{};
    event.type = type;
    event.window.windowID = window;
    event.window.data1 = data1;
    event.window.data2 = data2;
    SDL_PushEvent(&event);
}

// ---- the first game's thread: the others' controllers, and whether their games live ----

void tell_controller(std::uint32_t type, std::uint32_t which)
{
    if (which == kNothing || which == kKeyboardAndMouse)
        return;
    SDL_Event event{};
    event.type = type;
    event.gdevice.which = which;
    SDL_PushEvent(&event);
}

// The controllers that somebody holds a button of, looked at while a player is asked for.
class Pressed
{
public:
    ~Pressed() { rest(); }
    bool went_back = false; // B went down on one of them
    void rest()
    {
        went_back = false;
        for (const auto &[id, pad] : open_)
            SDL_CloseGamepad(pad.sdl);
        open_.clear();
    }
    // One whose button went down since the last look (`held`: is down), or kNothing.
    std::uint32_t look(const std::function<bool(std::uint32_t)> &but, bool held)
    {
        SDL_UpdateGamepads();
        int count = 0;
        SDL_JoystickID *const ids = SDL_GetGamepads(&count);
        std::uint32_t found = kNothing;
        for (int i = 0; ids && i < count; ++i)
        {
            Pad &pad = open_[ids[i]];
            const bool fresh = !pad.sdl;
            if (fresh)
                pad.sdl = SDL_OpenGamepad(ids[i]);
            bool down = false;
            // B is the way back everywhere, and chooses nobody.
            const bool back = pad.sdl && SDL_GetGamepadButton(pad.sdl, SDL_GAMEPAD_BUTTON_EAST);
            went_back = went_back || (back && !fresh && !pad.back);
            pad.back = back;
            for (int b = 0; pad.sdl && b < SDL_GAMEPAD_BUTTON_COUNT; ++b)
                down = down || (b != SDL_GAMEPAD_BUTTON_EAST && SDL_GetGamepadButton(pad.sdl, SDL_GamepadButton(b)));
            if (down && !(but && but(ids[i])) && (held || (!fresh && !pad.down)))
                found = ids[i];
            pad.down = down;
        }
        SDL_free(ids);
        std::erase_if(open_, [](const auto &one) {
            if (one.second.sdl && SDL_GamepadConnected(one.second.sdl))
                return false;
            SDL_CloseGamepad(one.second.sdl);
            return true;
        });
        return found;
    }

private:
    struct Pad
    {
        SDL_Gamepad *sdl = nullptr;
        bool down = false, back = false;
    };
    std::map<SDL_JoystickID, Pad> open_;
};

// What a device is called in another run of the program.
std::string words_of(std::uint32_t id)
{
    if (id == kNothing || id == kKeyboardAndMouse)
        return id == kNothing ? "" : "keyboard";
    char guid[40] = {};
    SDL_GUIDToString(SDL_GetGamepadGUIDForID(id), guid, sizeof(guid));
    const char *const path = SDL_GetGamepadPathForID(id);
    return std::string(guid) + "|" + (path ? path : "");
}

// The one device with these words, or kNothing.
std::uint32_t of_words(const std::string &words)
{
    if (words.empty() || words == "keyboard")
        return words.empty() ? kNothing : kKeyboardAndMouse;
    int count = 0;
    std::uint32_t found = kNothing;
    SDL_JoystickID *const ids = SDL_GetGamepads(&count);
    for (int i = 0; ids && i < count; ++i)
        if (words_of(ids[i]) == words)
            found = found == kNothing ? ids[i] : kKeyboardAndMouse; // two alike: nobody knows
    SDL_free(ids);
    return found == kKeyboardAndMouse ? kNothing : found;
}

// The device that a player had before a restart, once it is there.
std::uint32_t before_restart(std::string &was)
{
    std::lock_guard lock(g_mutex);
    const std::uint32_t found = of_words(was);
    if (found != kNothing)
        was.clear();
    return found;
}

// Of the first player's game every controller is a new one that it did not take while the second player was asked for.
void all_controllers_again()
{
    int count = 0;
    SDL_JoystickID *const ids = SDL_GetGamepads(&count);
    for (int i = 0; ids && i < count; ++i)
        if (mine(ids[i]))
            tell_controller(SDL_EVENT_GAMEPAD_ADDED, ids[i]);
    SDL_free(ids);
}

// Then the second one is asked for.
void first_is(std::uint32_t device)
{
    g_first.store(device);
    g_asks.store(Asks::kSecond);
    REXLOG_INFO("split screen: the first player has {}", device_name(device));
}

void other_is(int player, std::uint32_t device)
{
    Other &other = g_others[player];
    other.given.store(device);
    REXLOG_INFO("split screen: player {} has {}", player, device_name(device));
    std::lock_guard lock(g_mutex);
    other.was.clear();
    if (!other.started)
        other.starting = true;
    // After a restart the others are asked for as well, one after the other.
    Asks next = Asks::kNobody;
    for (int i = player + 1; i <= players() && next == Asks::kNobody; ++i)
        if (!g_others[i].was.empty())
            next = Asks(i);
    g_asks.store(next);
}

// BF_SPLIT_PADS, for a test: two controllers made up in the first game, or four with the numbers 3 and 4, and what is held on them when, in seconds from the
// start: "0.a@10-10.3,1.start@14-14.3,1.leftx@30-31,1.gone@40-44". Number 2 is a keyboard with a mouse, made up as events
// of the window: "2.return@14-14.2,2.w@30-33,2.mousex@34-35,2.mouseright@36-38".
#if defined(BF_DEV_TOOLS)
class MadeUp
{
public:
    MadeUp()
    {
        const std::string script = variable("BF_SPLIT_PADS");
        if (!script.empty()) // a test's window has no focus
            SDL_SetHintWithPriority(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1", SDL_HINT_OVERRIDE);
        for (std::size_t at = 0; at < script.size();)
        {
            const std::size_t end = std::min(script.find(',', at), script.size());
            Hold h;
            char what[24] = {};
            if (std::sscanf(script.substr(at, end - at).c_str(), "%d.%23[a-z_0-9]@%lf-%lf", &h.pad, what, &h.from, &h.to) == 4 &&
                h.pad >= 0 && h.pad < 5)
                h.what = what, count_ = std::max(count_, h.pad + 1), holds_.push_back(h);
            at = end + 1;
        }
    }
    void look()
    {
        if (holds_.empty())
            return;
        const double now = std::chrono::duration<double>(Clock::now() - began_).count();
        for (const Hold &h : holds_)
            if (h.pad == 2)
                key(h, now >= h.from && now < h.to);
        for (int p = 0; p < std::max(count_, 2); ++p)
        {
            if (p == 2)
                continue; // the keyboard
            bool gone = false;
            for (const Hold &h : holds_)
                gone = gone || (h.pad == p && h.what == "gone" && now >= h.from && now < h.to);
            if (gone && sticks_[p])
            {
                const SDL_JoystickID id = SDL_GetJoystickID(sticks_[p]);
                SDL_CloseJoystick(sticks_[p]);
                SDL_DetachVirtualJoystick(id);
                sticks_[p] = nullptr;
            }
            else if (!gone && !sticks_[p])
            {
                SDL_VirtualJoystickDesc d;
                SDL_INIT_INTERFACE(&d);
                d.type = SDL_JOYSTICK_TYPE_GAMEPAD;
                static constexpr struct { Uint16 vendor, product; const char *name; } kMakers[] = {
                    {0x045e, 0x028e, "Made up Xbox controller"}, {0x054c, 0x0ce6, "Made up PlayStation controller"}, {},
                    {0x057e, 0x2009, "Made up Switch controller"}, {0x045e, 0x0b12, "Another made up Xbox controller"}};
                d.vendor_id = kMakers[p].vendor, d.product_id = kMakers[p].product, d.name = kMakers[p].name;
                d.naxes = SDL_GAMEPAD_AXIS_COUNT, d.nbuttons = 15, d.button_mask = (1u << 15) - 1;
                sticks_[p] = SDL_OpenJoystick(SDL_AttachVirtualJoystick(&d));
            }
            if (!sticks_[p])
                continue;
            for (const Hold &h : holds_)
            {
                if (h.pad != p || h.what == "gone")
                    continue;
                const bool down = now >= h.from && now < h.to;
                if (const SDL_GamepadButton b = SDL_GetGamepadButtonFromString(h.what.c_str()); b != SDL_GAMEPAD_BUTTON_INVALID)
                {
                    if (down != h.down)
                        SDL_SetJoystickVirtualButton(sticks_[p], int(b), down);
                }
                else if (const SDL_GamepadAxis a = SDL_GetGamepadAxisFromString(h.what.c_str()); a != SDL_GAMEPAD_AXIS_INVALID && down != h.down)
                    SDL_SetJoystickVirtualAxis(sticks_[p], int(a), down ? 32767 : 0);
                h.down = down;
            }
        }
    }

private:
    struct Hold
    {
        int pad = 0;
        std::string what;
        double from = 0, to = 0;
        mutable bool down = false;
    };
    static void key(const Hold &h, bool down)
    {
        SDL_Event event{};
        if (h.what == "mousex" && down)
        {
            event.type = SDL_EVENT_MOUSE_MOTION;
            event.motion.windowID = g_window.load();
            event.motion.xrel = 4;
            SDL_PushEvent(&event);
        }
        else if (h.what.starts_with("mouse") && h.what != "mousex" && down != h.down)
        {
            event.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
            event.button.windowID = g_window.load();
            event.button.button = h.what == "mouseright" ? SDL_BUTTON_RIGHT : SDL_BUTTON_LEFT;
            event.button.down = down;
            SDL_PushEvent(&event);
        }
        else if (!h.what.starts_with("mouse") && down != h.down)
        {
            event.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
            event.key.windowID = g_window.load();
            event.key.scancode = SDL_GetScancodeFromName(h.what.c_str());
            event.key.key = SDL_GetKeyFromScancode(event.key.scancode, SDL_KMOD_NONE, false);
            event.key.down = down;
            SDL_PushEvent(&event);
        }
        h.down = down;
    }
    std::vector<Hold> holds_;
    int count_ = 0;
    std::array<SDL_Joystick *, 5> sticks_{};
    const Clock::time_point began_ = Clock::now();
};

// From the program's start on, so that a test also walks the way to the split screen.
void made_up_players()
{
    static std::thread thread;
    if (thread.joinable() || variable("BF_SPLIT_PADS").empty())
        return;
    thread = std::thread([] {
        bf::name_this_thread("BF Made up");
        const bool controllers = SDL_InitSubSystem(SDL_INIT_GAMEPAD);
        for (MadeUp made_up; controllers && !g_ends.load(); SDL_DelayNS(std::chrono::nanoseconds(kLookEvery).count()))
            made_up.look();
    });
    thread.detach();
}
#else
void made_up_players() {}
#endif

// Starts that player's game when it is wanted, and sees its end.
void look_after(int player, bool ready)
{
    Other &other = g_others[player];
    bf::split::Link *const link = bf::split::link(player - 1);
    std::unique_lock lock(g_mutex);
    if (!link || (!other.starting && !other.started))
        return;
    if (other.starting && ready)
    {
        other.starting = false;
        const Player who = other.player;
        lock.unlock();
        std::string why;
        const bool started = start_it(player, who, &why);
        lock.lock();
        other.started = started;
        other.started_at = Clock::now();
        other.trouble = started ? "" : why;
        if (started)
            REXLOG_INFO("split screen: player {}'s game is program {}, its folder {}", player, link->second_pid(), utf8(folder_of(player)));
        else
            REXLOG_ERROR("split screen: player {}'s game did not start: {}", player, why);
    }
    else if (other.started && !link->runs())
    {
        const int code = link->exit_code();
        other.started = false;
        REXLOG_INFO("split screen: player {}'s game ended, code {}", player, code);
        const bool again = link->block()->again.exchange(0) != 0;
        if ((std::exchange(other.other_player, false) || again) && !g_ends.load())
            other.starting = true;
        else if (code)
        {
            // It comes back by itself: nobody has to know the key that brings it back. A game that ends again and again does not, there
            // the line at the window's edge says how.
            constexpr int kMostFaults = 2;
            const auto now = Clock::now();
            if (now - other.fault_at > std::chrono::minutes(5))
                other.faults = 0;
            other.fault_at = now;
            if (++other.faults <= kMostFaults && !g_ends.load())
            {
                other.starting = true;
                REXLOG_INFO("split screen: player {}'s game is started again by itself ({} of {})", player, other.faults, kMostFaults);
            }
            else
                other.trouble = "it ended by itself, code " + std::to_string(code);
        }
    }
}

void first_thread()
{
    bf::name_this_thread("BF Split");
    const bool controllers = SDL_InitSubSystem(SDL_INIT_GAMEPAD);
    Pressed pressed;
    Clock::time_point find_until{};
    Asks before = Asks::kNobody;
    // Of each of the others, once there is a link to their game.
    struct Hand
    {
        std::unique_ptr<bf::split::PadSender> sender;
        std::uint32_t given = kNothing;
        bool start_down = false;
    } hands[kMost + 1];
    Clock::time_point looked{};
    bool ready = false; // the first game's unpacked files can be lent
    while (!g_ends.load())
    {
        for (int i = 2; i <= kMost; ++i)
        {
            Hand &hand = hands[i];
            Block *const b = bf::split::block(i - 1);
            if (b && !hand.sender)
                hand.sender = std::make_unique<bf::split::PadSender>(b->pads);
            if (const std::uint32_t now = g_others[i].given.load(); b && now != hand.given)
            {
                // The controller leaves this game by an event, as if it were pulled out, and the one before comes back.
                tell_controller(SDL_EVENT_GAMEPAD_REMOVED, now);
                if (!player_with(hand.given))
                    tell_controller(SDL_EVENT_GAMEPAD_ADDED, hand.given);
                b->mouse_given.store(now == kKeyboardAndMouse);
                hand.sender->set(now == kKeyboardAndMouse ? 0 : now);
                hand.given = now;
            }
        }
        if (g_find_first.exchange(false))
            find_until = Clock::now() + 200ms;
        const Asks asked = controllers ? g_asks.load() : Asks::kNobody;
        if (Clock::now() < find_until)
        {
            if (const std::uint32_t found = pressed.look({}, true))
            {
                g_first.store(found);
                find_until = {};
                REXLOG_INFO("split screen: the first player has {}", device_name(found));
            }
            else if (Clock::now() + kLookEvery >= find_until)
                g_asks.store(Asks::kFirst); // it was let go: asked for as well
        }
        else if (asked == Asks::kFirst)
        {
            std::uint32_t found = pressed.look({}, false);
            if (found == kNothing)
                found = before_restart(g_first_was);
            if (found != kNothing)
                first_is(found);
            else if (pressed.went_back)
                g_asks.store(Asks::kNobody);
        }
        else if (asked != Asks::kNobody)
        {
            // Of the controllers that are nobody's yet, or their own again.
            const int player = int(asked);
            const auto taken = [player](std::uint32_t id) {
                const int of = player_with(id);
                return id == g_first.load() || (of && of != player);
            };
            std::uint32_t found = pressed.look(taken, false);
            if (found == kNothing)
                found = before_restart(g_others[player].was);
            if (found != kNothing && !taken(found))
                other_is(player, found);
        }
        else if (before != Asks::kNobody)
        {
            pressed.rest();
            all_controllers_again();
        }
        before = asked;
        if (const int again = g_again.exchange(0))
        {
            std::lock_guard lock(g_mutex);
            g_others[again].starting = !g_others[again].started;
        }
        bool any = false;
        for (int i = 2; i <= kMost; ++i)
        {
            Hand &hand = hands[i];
            Other &other = g_others[i];
            if (!hand.sender || !hand.sender->id())
                continue;
            if (!std::exchange(any, true))
                SDL_UpdateGamepads();
            SDL_Gamepad *const pad = SDL_GetGamepadFromID(hand.sender->id());
            const bool down = pad && SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_START);
            if (down && !hand.start_down)
            {
                std::lock_guard lock(g_mutex);
                other.starting = other.starting || !other.started; // it had left
            }
            hand.start_down = down;
            if (!hand.sender->pass())
            {
                REXLOG_WARN("split screen: player {}'s controller is gone: a press on another one takes its place", i);
                g_asks.store(Asks(i));
                std::uint32_t expected = hand.given;
                other.given.compare_exchange_strong(expected, kNothing);
                hand.given = kNothing;
            }
        }
        if (const auto now = Clock::now(); now - looked >= 100ms)
        {
            looked = now;
            ready = ready || unpacked(REXCVAR_GET(cache_root));
            for (int i = 2; i <= kMost; ++i)
                look_after(i, ready);
        }
        SDL_DelayNS(std::chrono::nanoseconds(any || asked != Asks::kNobody || Clock::now() < find_until ? kLookEvery : 20ms).count());
    }
    for (Hand &hand : hands)
        hand.sender.reset();
    if (controllers)
        SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
}

// ---- the second game's: everything that its window would hear ----

void second_thread()
{
    bf::name_this_thread("BF Split");
    Block &b = *bf::split::block();
    bf::split::PadMirror pad(b.pads);
    std::uint32_t width = 0, height = 0, focused = 0;
    bool asked = false;
    // A text's letters live as long as anybody may still read the event.
    static std::array<char[32], 64> texts;
    std::size_t text = 0;
    std::uint32_t keys = 0;
    double way = 0;
    while (!g_ends.load())
    {
        SDL_DelayNS(std::chrono::nanoseconds(kLookEvery).count());
        const SDL_WindowID window = g_window.load();
        if (!window)
            continue;
        if (SDL_WasInit(SDL_INIT_GAMEPAD))
            pad.look();
        if (const std::uint32_t w = b.want_width.load(), h = b.want_height.load(); w && h && (w != width || h != height))
        {
            width = w, height = h;
            push(SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED, std::int32_t(w), std::int32_t(h));
        }
        if (const std::uint32_t now = b.focused.load(); now != focused)
        {
            focused = now;
            push(now ? SDL_EVENT_WINDOW_FOCUS_GAINED : SDL_EVENT_WINDOW_FOCUS_LOST);
        }
        if (!asked && (b.asks.load() & bf::split::kAskEnd))
        {
            asked = true;
            push(SDL_EVENT_WINDOW_CLOSE_REQUESTED);
        }
        for (std::uint32_t at = b.moves.read.load(); at != b.moves.written.load(std::memory_order_acquire); ++at)
        {
            const Moves::Move &move = b.moves.moves[at % Moves::kRoom];
            SDL_Event event{};
            std::memcpy(&event, move.event, sizeof(event));
            switch (event.type)
            {
            case SDL_EVENT_KEY_DOWN: ++keys; [[fallthrough]];
            case SDL_EVENT_KEY_UP: event.key.windowID = window; break;
            case SDL_EVENT_MOUSE_MOTION:
                event.motion.windowID = window;
                way += std::abs(event.motion.xrel) + std::abs(event.motion.yrel);
                break;
            case SDL_EVENT_MOUSE_BUTTON_DOWN:
            case SDL_EVENT_MOUSE_BUTTON_UP: event.button.windowID = window; break;
            case SDL_EVENT_MOUSE_WHEEL: event.wheel.windowID = window; break;
            case SDL_EVENT_TEXT_INPUT:
                std::memcpy(texts[text], move.text, sizeof(move.text));
                event.text.windowID = window;
                event.text.text = texts[text];
                text = (text + 1) % texts.size();
                break;
            default: event.type = 0; break;
            }
            if (event.type)
                SDL_PushEvent(&event);
            b.moves.read.store(at + 1, std::memory_order_release);
        }
    }
    if (keys || way > 0)
        REXLOG_INFO("split screen: {} keys and {:.0f} counts of the mouse came from the first game", keys, way);
}

void refresh_size()
{
    int count = 0;
    if (SDL_Window **const all = SDL_GetWindows(&count))
    {
        for (int i = 0; i < count; ++i)
        {
            int width = 0, height = 0;
            SDL_GetWindowSizeInPixels(all[i], &width, &height);
            if (SDL_GetWindowID(all[i]) == g_window.load())
                push(SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED, width, height);
        }
        SDL_free(all);
    }
}

} // namespace

bool first() { return bf::split::role() == Role::kFirst; }
bool second() { return bf::split::role() == Role::kSecond; }

int number() { return second() ? int(bf::split::block()->player.load()) + 1 : 1; }
int players()
{
    switch (bf::split::role())
    {
    case Role::kFirst: return bf::split::players();
    case Role::kSecond: return std::clamp(int(bf::split::block()->players.load()), 2, kMost);
    default: return 1;
    }
}

Layout layout_of(const std::string &setting)
{
    return setting == "side"      ? Layout::kLeftRight
           : setting == "quarters" ? Layout::kQuarters
           : setting == "screens"  ? Layout::kScreens
                                   : Layout::kTopBottom;
}

Layout fitting(Layout layout, int players)
{
    return Layout(std::uint32_t(bf::split::fitting(bf::split::Layout(std::uint32_t(layout)), players)));
}

bool begin(std::string *why)
{
    if (!bf::split::Link::is_second())
        return true;
    if (!bf::split::begin_second(why))
        return false;
    bf::split::PadMirror::hide_real_ones();
    std::lock_guard lock(g_mutex);
    g_thread = std::thread(second_thread);
    return true;
}

bool turn_on(Layout layout, std::string *why)
{
    if (!bf::split::begin_first(bf::split::Layout(std::uint32_t(layout)), why))
        return false;
    bf::split::set_view(bf::split::View::kFirst);
    {
        std::lock_guard lock(g_mutex);
        if (!g_thread.joinable())
            g_thread = std::thread(first_thread);
    }
    refresh_size();
    return true;
}

// Nobody has that place any more.
static void forget(int player)
{
    Other &other = g_others[player];
    other.given.store(kNothing);
    std::lock_guard lock(g_mutex);
    other.starting = other.other_player = false;
    other.trouble.clear();
    other.was.clear();
}

void turn_off()
{
    if (!first())
        return;
    ask(Asks::kNobody);
    g_first.store(kNothing);
    for (int i = 2; i <= kMost; ++i)
        forget(i);
    bf::split::end_first();
    bf::split::set_view(bf::split::View::kHalves);
    refresh_size();
}

bool set_players(int players, std::string *why)
{
    if (!first())
        return false;
    for (int i = players + 1; i <= kMost; ++i)
    {
        if (g_asks.load() == Asks(i))
            g_asks.store(Asks::kNobody);
        forget(i);
    }
    const bool good = bf::split::set_players(players, why);
    refresh_size();
    return good;
}

void set_layout(Layout layout)
{
    bf::split::set_layout(bf::split::Layout(std::uint32_t(layout)));
    refresh_size();
}

void show(View view, int player)
{
    if (!first() || (shown() == view && (view != View::kSecond || bf::split::viewed() == player - 1)))
        return;
    if (view == View::kSecond)
        REXLOG_INFO("split screen: the window shows player {}'s menu", player);
    else
        REXLOG_INFO("split screen: the window shows {}", view == View::kHalves ? "all players" : "the first player's menu");
    bf::split::set_view(bf::split::View(std::uint32_t(view)), player - 1);
    refresh_size();
}

void alone(bool on)
{
    static bool was = false;
    if (!first() || was == on)
        return;
    was = on;
    REXLOG_INFO("split screen: player 1 {}", on ? "is alone, and has the whole window" : "is not alone any more");
    bf::split::set_alone(on);
    refresh_size();
}

// ---- a monitor for each player ----

namespace
{
std::atomic<int> g_monitors{0};
std::atomic<bool> g_look_again{true}; // at the monitors
SDL_Rect g_covered{};                 // the place that the window had last, and where the first player's monitor began in it.
SDL_Point g_covered_main{};           // The window's thread alone, as all of this

std::vector<bf::split::Part> monitors_now()
{
#if !defined(_WIN32)
    if (const char *const driver = SDL_GetCurrentVideoDriver(); driver && std::strcmp(driver, "wayland") == 0)
        return {};
#endif
    std::vector<bf::split::Part> out;
    for (const rex::ui::DisplayInfo &info : rex::ui::GetDisplays())
        out.push_back({info.x, info.y, std::uint32_t(std::max(info.width, 0)), std::uint32_t(std::max(info.height, 0))});
    return out;
}

// The one that the first player looks at: it has the window, or their part of a window over several.
int main_of(const std::vector<bf::split::Part> &all, SDL_Window *window)
{
    SDL_Rect at{};
    SDL_GetWindowPosition(window, &at.x, &at.y);
    SDL_GetWindowSize(window, &at.w, &at.h);
    int x = at.w / 2, y = at.h / 2;
    main_monitor(at, x, y);
    x += at.x, y += at.y;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (x >= all[i].x && y >= all[i].y && x < all[i].x + std::int32_t(all[i].width) && y < all[i].y + std::int32_t(all[i].height))
            return int(i);
    const int chosen = rex::ui::DisplayOf(0, nullptr).number - 1; // the window's monitor has gone: the primary one
    return chosen >= 0 && chosen < int(all.size()) ? chosen : 0;
}

void plan_monitors(SDL_Window *window)
{
    static int players = 0;
    const bool wanted = first() && bf::split::layout() == bf::split::Layout::kScreens;
    if (!wanted)
    {
        if (std::exchange(players, 0))
            bf::split::set_spread({});
    }
    if (wanted ? !g_look_again.exchange(false) && players == bf::split::players() : !g_look_again.exchange(false))
        return;
    const std::vector<bf::split::Part> all = monitors_now();
    g_monitors.store(int(all.size()));
    if (!wanted)
        return;
    players = bf::split::players();
    const bf::split::Spread now = bf::split::spread_over(all, main_of(all, window), players);
    if (now == bf::split::spread())
        return;
    bf::split::set_spread(now);
    if (!now)
        REXLOG_INFO("split screen: {} monitor{}: all players are in one window", all.size(), all.size() == 1 ? "" : "s");
    for (int i = 0; now && i < players; ++i)
        REXLOG_INFO("split screen: player {} has {} x {} at {},{} of the desktop", i + 1, now.parts[i].width, now.parts[i].height,
                    now.window.x + now.parts[i].x, now.window.y + now.parts[i].y);
}
} // namespace

int monitors() { return g_monitors.load(); }
void monitors_changed() { g_look_again.store(true); }

bool cover(SDL_Rect &place)
{
    const bf::split::Spread over = first() && shown() == View::kHalves && layout() == Layout::kScreens ? bf::split::spread() : bf::split::Spread{};
    if (!over)
        return false;
    place = {over.window.x, over.window.y, int(over.window.width), int(over.window.height)};
    g_covered = place;
    g_covered_main = {over.parts[0].x + int(over.parts[0].width) / 2, over.parts[0].y + int(over.parts[0].height) / 2};
    return true;
}

bool cover_changed()
{
    static SDL_Rect before{};
    SDL_Rect now{};
    cover(now);
    if (now.x == before.x && now.y == before.y && now.w == before.w && now.h == before.h)
        return false;
    before = now;
    return true;
}

bool main_monitor(const SDL_Rect &window, int &x, int &y)
{
    if (!g_covered.w || window.x != g_covered.x || window.y != g_covered.y || window.w != g_covered.w || window.h != g_covered.h)
        return false;
    x = g_covered_main.x, y = g_covered_main.y;
    return true;
}

void match_size(SDL_Window *window, std::uint32_t *width, std::uint32_t *height)
{
    int w = 0, h = 0;
    if (!first() || !window || !SDL_GetWindowSizeInPixels(window, &w, &h))
        return;
    plan_monitors(window);
    const bf::split::Part half = bf::split::match_part(std::uint32_t(w), std::uint32_t(h), 0);
    *width = half.width, *height = half.height;
}

bool free_place(float (&out)[4])
{
    int w = 0, h = 0;
    SDL_Window *const window = first() ? SDL_GetWindowFromID(g_window.load()) : nullptr;
    bf::split::Part free;
    if (!window || !SDL_GetWindowSizeInPixels(window, &w, &h) || !bf::split::free_part(std::uint32_t(w), std::uint32_t(h), free))
        return false;
    const bf::split::Part own = bf::split::own_part(std::uint32_t(w), std::uint32_t(h));
    const float across = float(std::max(own.width, 1u)), down = float(std::max(own.height, 1u));
    out[0] = float(free.x) / across, out[1] = float(free.y) / down;
    out[2] = float(free.width) / across, out[3] = float(free.height) / down;
    return true;
}

View shown() { return View(std::uint32_t(bf::split::view())); }

std::uint32_t done(int player)
{
    const Block *const b = bf::split::block(player - 1);
    return b ? b->done.load() : 0;
}

bool hidden() { return second() && shown() == View::kFirst; }

void tell_done()
{
    if (second())
        bf::split::block()->done.fetch_add(1);
}

void know(int player, const Player &who)
{
    if (!one_of_others(player))
        return;
    std::lock_guard lock(g_mutex);
    g_others[player].player = who;
}

void is_now(int player, const Player &who)
{
    know(player, who);
    std::lock_guard lock(g_mutex);
    if (!first() || !one_of_others(player) || !g_others[player].started)
        return;
    g_others[player].other_player = true;
    g_others[player].started_at = Clock::now();
    bf::split::block(player - 1)->asks.fetch_or(bf::split::kAskEnd);
}

std::string name_of(int player)
{
    const Lines lines = read_lines(folder_of(player) / "bf1943-settings.txt");
    const auto at = lines.find("player_name");
    return at == lines.end() ? "" : at->second;
}

double age(int player)
{
    std::lock_guard lock(g_mutex);
    return one_of_others(player) && g_others[player].started ? std::chrono::duration<double>(Clock::now() - g_others[player].started_at).count() : 0.0;
}

// How this game's window is divided, as one of the others knows it, too.
Layout layout()
{
    if (second())
        return Layout(bf::split::block()->layout.load());
    return Layout(std::uint32_t(bf::split::layout()));
}

void start(int player)
{
    if (!one_of_others(player))
        return;
    std::lock_guard lock(g_mutex);
    g_others[player].trouble.clear();
    g_others[player].starting = true;
}

Second state(int player)
{
    if (!one_of_others(player))
        return Second::kNone;
    std::lock_guard lock(g_mutex);
    const Other &other = g_others[player];
    if (other.starting || other.other_player)
        return Second::kStarts;
    if (!first() || !other.started)
        return Second::kNone;
    switch (bf::split::Second(bf::split::block(player - 1)->state.load()))
    {
    case bf::split::Second::kMenu: return Second::kMenu;
    case bf::split::Second::kJoins: return Second::kJoins;
    case bf::split::Second::kPlays: return Second::kPlays;
    default: return Second::kStarts;
    }
}

std::string trouble(int player)
{
    std::lock_guard lock(g_mutex);
    return one_of_others(player) ? g_others[player].trouble : "";
}

Room room()
{
    Room out;
#if defined(_WIN32)
    MEMORYSTATUSEX now{};
    now.dwLength = sizeof(now);
    if (GlobalMemoryStatusEx(&now))
        out.memory = now.ullAvailPhys >> 20, out.promised = now.ullAvailPageFile >> 20;
#else
    std::ifstream file("/proc/meminfo");
    std::uint64_t swap = 0;
    for (std::string line; std::getline(file, line);)
    {
        unsigned long long kb = 0;
        if (std::sscanf(line.c_str(), "MemAvailable: %llu", &kb) == 1)
            out.memory = kb >> 10;
        else if (std::sscanf(line.c_str(), "SwapFree: %llu", &kb) == 1)
            swap = kb >> 10;
    }
    out.promised = out.memory ? out.memory + swap : 0;
#endif
    out.card = bf::split::card_free() >> 20;
    return out;
}

void give(int player, std::uint32_t device)
{
    if (one_of_others(player))
        g_others[player].given.store(device);
}
std::uint32_t given(int player) { return one_of_others(player) ? g_others[player].given.load() : kNothing; }
std::uint32_t of_first() { return g_first.load(); }

std::string device_name(std::uint32_t device)
{
    if (device == kNothing)
        return "nothing";
    if (device == kKeyboardAndMouse)
        return "the keyboard and mouse";
    const char *const name = SDL_GetGamepadNameForID(device);
    return name && *name ? name : "Controller";
}

void ask(Asks who, const Player &second, bool first_has_controller)
{
    if (!first())
        return;
    {
        std::lock_guard lock(g_mutex);
        const int player = who == Asks::kFirst ? 2 : int(who);
        if (one_of_others(player))
            g_others[player].player = second, g_others[player].trouble.clear();
    }
    // The first player's own device is known already when the first of the others was asked for.
    const bool further = who > Asks::kSecond && g_first.load() != kNothing;
    if (who >= Asks::kSecond && first_has_controller && !further)
        g_find_first.store(true);
    if (who != Asks::kNobody && !further)
        g_first.store(who >= Asks::kSecond && !first_has_controller ? kKeyboardAndMouse : kNothing);
    g_asks.store(who);
}

Asks asks() { return g_asks.load(); }

void ask_as_before(const Player &second)
{
    {
        std::lock_guard lock(g_mutex);
        g_first_was = variable(kDeviceBefore[1]);
        for (int i = 2; i <= kMost; ++i)
            g_others[i].was = variable(kDeviceBefore[i]);
    }
    for (int i = 1; i <= kMost; ++i)
        forget_variable(kDeviceBefore[i]);
    ask(Asks::kFirst, second);
}

void tell_state(Second state)
{
    if (!second())
        return;
    using To = bf::split::Second;
    bf::split::block()->state.store(std::uint32_t(state == Second::kMenu    ? To::kMenu
                                                  : state == Second::kJoins ? To::kJoins
                                                  : state == Second::kPlays ? To::kPlays
                                                                            : To::kStarts));
}

void tell_place(const std::string &place)
{
    for (int i = 1; first() && i < kMost; ++i)
    {
        Block *const b = bf::split::block(i);
        if (!b)
            continue;
        b->place.fetch_add(1);
        std::atomic_thread_fence(std::memory_order_seq_cst);
        SDL_strlcpy(b->where, place.c_str(), sizeof(b->where));
        std::atomic_thread_fence(std::memory_order_seq_cst);
        b->place.fetch_add(1);
    }
}

void tell_team(int team)
{
    for (int i = 1; first() && i < kMost; ++i)
        if (Block *const b = bf::split::block(i))
            b->team.store(std::uint32_t(std::clamp(team, 0, 2)), std::memory_order_relaxed);
}

int wanted_team()
{
    const Block *const b = bf::split::block();
    return second() && b ? int(b->team.load(std::memory_order_relaxed)) : 0;
}

std::uint32_t sounds_here(const float *camera, const float (&places)[2][2])
{
    using Clock = std::chrono::steady_clock;
    if (second())
    {
        Block &b = *bf::split::block();
        const std::uint32_t at[2] = {camera ? std::bit_cast<std::uint32_t>(camera[0]) : 0, camera ? std::bit_cast<std::uint32_t>(camera[2]) | 1 : 0};
        b.ears.store(std::uint64_t(at[0]) << 32 | at[1], std::memory_order_relaxed);
        static std::uint32_t last = 0;
        static Clock::time_point heard;
        const std::uint32_t told = b.sounds.load(std::memory_order_relaxed);
        if (told != last)
            last = told, heard = Clock::now();
        return told && Clock::now() - heard < std::chrono::seconds(1) ? told & 0xFF : ~0U; // the first plays no match: this game goes by itself
    }
    if (!first())
        return ~0U;
    static int whose[2] = {};
    static std::uint32_t turn = 0;
    std::uint32_t bits[kMost] = {};
    for (int p = 0; p < 2; ++p)
    {
        double away[kMost];
        for (int i = 0; i < kMost; ++i)
        {
            const Block *const b = i ? bf::split::block(i) : nullptr;
            const std::uint64_t ears = b ? b->ears.load(std::memory_order_relaxed) : 0;
            away[i] = i ? 1e9 : camera ? std::hypot(camera[0] - places[p][0], camera[2] - places[p][1]) : 1e9;
            if (ears)
                away[i] = std::hypot(std::bit_cast<float>(std::uint32_t(ears >> 32)) - places[p][0], std::bit_cast<float>(std::uint32_t(ears)) - places[p][1]);
        }
        // It stays where it is until somebody else is clearly nearer: two who run side by side do not throw it to and fro.
        const int nearest = int(std::min_element(away, away + kMost) - away);
        if (away[whose[p]] > 1e8 || away[whose[p]] > away[nearest] * 1.2 + 3)
            whose[p] = nearest;
        bits[whose[p]] |= 1U << p;
    }
    ++turn;
    for (int i = 1; i < kMost; ++i)
        if (Block *const b = bf::split::block(i))
            b->sounds.store(turn << 8 | bits[i], std::memory_order_relaxed);
    return bits[0];
}

std::string place(std::uint32_t *number)
{
    const Block *const b = bf::split::block();
    char out[sizeof(b->where)];
    for (;;)
    {
        const std::uint32_t before = b->place.load();
        std::atomic_thread_fence(std::memory_order_seq_cst);
        std::memcpy(out, b->where, sizeof(out));
        std::atomic_thread_fence(std::memory_order_seq_cst);
        if (!(before & 1) && b->place.load() == before)
        {
            *number = before;
            return out;
        }
    }
}

bool read_controllers(Controller &out)
{
    static const bool runs = SDL_InitSubSystem(SDL_INIT_GAMEPAD);
    static std::map<SDL_JoystickID, SDL_Gamepad *> open;
    out = {};
    if (!runs)
        return false;
    SDL_UpdateGamepads();
    int count = 0;
    SDL_JoystickID *const ids = SDL_GetGamepads(&count);
    std::map<SDL_JoystickID, SDL_Gamepad *> now;
    for (int i = 0; ids && i < count; ++i)
    {
        if (!mine(ids[i]))
            continue;
        const auto at = open.find(ids[i]);
        SDL_Gamepad *const pad = at != open.end() ? at->second : SDL_OpenGamepad(ids[i]);
        if (at != open.end())
            open.erase(at);
        if (pad)
            now[ids[i]] = pad;
    }
    SDL_free(ids);
    for (const auto &[id, pad] : open)
        SDL_CloseGamepad(pad);
    open = std::move(now);
    // XInput's bits, in SDL's order of buttons: A B X Y, back, guide, start, the sticks, the shoulders, up down left right.
    static constexpr std::uint16_t kBits[] = {0x1000, 0x2000, 0x4000, 0x8000, 0x0020, 0,      0x0010, 0x0040,
                                              0x0080, 0x0100, 0x0200, 0x0001, 0x0002, 0x0004, 0x0008};
    const auto further = [](std::int16_t &to, int value) {
        if (std::abs(value) > std::abs(int(to)))
            to = std::int16_t(std::clamp(value, -32768, 32767));
    };
    for (const auto &[id, pad] : open)
    {
        for (std::size_t b = 0; b < std::size(kBits); ++b)
            if (SDL_GetGamepadButton(pad, SDL_GamepadButton(b)))
                out.buttons |= kBits[b];
        const auto axis = [pad](SDL_GamepadAxis a) { return int(SDL_GetGamepadAxis(pad, a)); };
        further(out.sticks[0], axis(SDL_GAMEPAD_AXIS_LEFTX));
        further(out.sticks[1], -axis(SDL_GAMEPAD_AXIS_LEFTY));
        further(out.sticks[2], axis(SDL_GAMEPAD_AXIS_RIGHTX));
        further(out.sticks[3], -axis(SDL_GAMEPAD_AXIS_RIGHTY));
        out.left_trigger = std::max(out.left_trigger, std::uint8_t(std::clamp(axis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER) / 128, 0, 255)));
        out.right_trigger = std::max(out.right_trigger, std::uint8_t(std::clamp(axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) / 128, 0, 255)));
    }
    return !open.empty();
}

bool guest()
{
    static const bool is = second() && variable("BF_SPLIT_GUEST") == "1";
    return is;
}

bool mine(std::uint32_t controller)
{
    switch (bf::split::role())
    {
    case Role::kFirst:
        if (const std::uint32_t own = g_first.load(); g_asks.load() >= Asks::kSecond && own != kNothing)
            return controller == own;
        return !player_with(controller);
    case Role::kSecond: return SDL_IsJoystickVirtual(controller);
    default: return true;
    }
}

bool keys_mine()
{
    switch (bf::split::role())
    {
    // Whoever is at the keyboard, the one menu that the window shows is for it.
    case Role::kFirst: return shown() == View::kFirst || !keyboard_player();
    case Role::kSecond: return bf::split::block()->mouse_given.load() != 0;
    default: return true;
    }
}

void pass(SDL_Window *window)
{
    if (!window)
        return;
    g_window.store(SDL_GetWindowID(window));
    if (!second())
        plan_monitors(window);
    if (!first())
        return;
    // A test's window has no focus, and its games go on without it (BF_DEV_SCRIPTED).
    const bool focused = (SDL_GetWindowFlags(window) & SDL_WINDOW_INPUT_FOCUS) != 0 || scripted_run();
    for (int i = 1; i < kMost; ++i)
        if (Block *const b = bf::split::block(i))
            b->focused.store(focused);
    Block &b = *bf::split::block(std::max(keyboard_player(), 2) - 1);
    static bool theirs = false, held = false, shown = true, text = false;
    if (const bool now = !keys_mine(); now != theirs)
    {
        theirs = now;
        held = theirs && b.holds_mouse.load();
        SDL_SetWindowRelativeMouseMode(window, theirs ? held : g_holds_mouse.load());
        shown = true;
        text = false;
    }
    if (!theirs)
        return;
    if (const bool now = b.holds_mouse.load() != 0; now != held)
        SDL_SetWindowRelativeMouseMode(window, held = now);
    if (const bool now = b.shows_cursor.load() != 0; now != shown)
        (shown = now) ? SDL_ShowCursor() : SDL_HideCursor();
    if (const bool now = b.takes_text.load() != 0; now != text)
        (text = now) ? SDL_StartTextInput(window) : SDL_StopTextInput(window);
}

bool take(const SDL_Event &event, SDL_Window *window)
{
    if (!first())
        return false;
    if (g_asks.load() != Asks::kNobody && event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat &&
        (event.key.scancode == SDL_SCANCODE_RETURN || event.key.scancode == SDL_SCANCODE_SPACE))
    {
        if (g_asks.load() == Asks::kFirst)
        {
            first_is(kKeyboardAndMouse);
            return true;
        }
        const int with = keyboard_player(), player = int(g_asks.load());
        if (const std::uint32_t own = g_first.load(); own != kNothing && own != kKeyboardAndMouse && (!with || with == player))
        {
            other_is(player, kKeyboardAndMouse);
            return true;
        }
    }
    if (keys_mine())
        return false;
    if (event.type == SDL_EVENT_KEY_DOWN && event.key.scancode == SDL_SCANCODE_RETURN && state(keyboard_player()) == Second::kNone)
        g_again.store(keyboard_player()); // that player had left
    switch (event.type)
    {
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP:
    case SDL_EVENT_TEXT_INPUT:
    case SDL_EVENT_MOUSE_MOTION:
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
    case SDL_EVENT_MOUSE_WHEEL: break;
    default: return false;
    }
    const int player = std::max(keyboard_player(), 2);
    Moves &to = bf::split::block(player - 1)->moves;
    const std::uint32_t at = to.written.load();
    if (at - to.read.load(std::memory_order_acquire) >= Moves::kRoom)
        return true; // it does not read: lost
    Moves::Move &move = to.moves[at % Moves::kRoom];
    SDL_Event here = event;
    int width = 0, height = 0;
    SDL_GetWindowSizeInPixels(window, &width, &height);
    const bf::split::Part part = bf::split::others_part(std::uint32_t(width), std::uint32_t(height), player - 1);
    const float density = std::max(SDL_GetWindowPixelDensity(window), 0.01f);
    const float x = float(part.x) / density, y = float(part.y) / density;
    move.text[0] = 0;
    switch (event.type)
    {
    case SDL_EVENT_MOUSE_MOTION: here.motion.x -= x, here.motion.y -= y; break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP: here.button.x -= x, here.button.y -= y; break;
    case SDL_EVENT_MOUSE_WHEEL: here.wheel.mouse_x -= x, here.wheel.mouse_y -= y; break;
    case SDL_EVENT_TEXT_INPUT:
        SDL_strlcpy(move.text, event.text.text ? event.text.text : "", sizeof(move.text));
        here.text.text = nullptr;
        break;
    default: break;
    }
    move.type = event.type;
    std::memcpy(move.event, &here, sizeof(here));
    to.written.store(at + 1, std::memory_order_release);
    return true;
}

bool hold_mouse(bool on)
{
    if (second())
    {
        bf::split::block()->holds_mouse.store(on);
        return true;
    }
    g_holds_mouse.store(on);
    return first() && !keys_mine();
}

bool show_cursor(bool on)
{
    if (second())
        bf::split::block()->shows_cursor.store(on);
    return second() || (first() && !keys_mine());
}

bool take_text(bool on)
{
    if (second())
        bf::split::block()->takes_text.store(on);
    return second() || (first() && !keys_mine());
}

void end()
{
    if (bf::split::role() == Role::kAlone && !bf::split::link())
        return;
    g_ends.store(true);
    std::thread thread;
    {
        std::lock_guard lock(g_mutex);
        thread = std::move(g_thread);
    }
    if (thread.joinable())
        thread.join();
    if (first())
        bf::split::end_first();
    else if (second())
        bf::split::block()->state.store(std::uint32_t(bf::split::Second::kEnds));
}

void next_start(const std::string &layout, int players, bool by_controller)
{
    std::string who = by_controller ? "" : "keyboard";
    int count = 0;
    SDL_JoystickID *const ids = by_controller ? SDL_GetGamepads(&count) : nullptr;
    for (int i = 0; ids && i < count; ++i)
        if (SDL_Gamepad *const pad = SDL_OpenGamepad(ids[i]))
        {
            SDL_UpdateGamepads();
            if (mine(ids[i]) && SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_SOUTH))
                who = words_of(ids[i]);
            SDL_CloseGamepad(pad);
        }
    SDL_free(ids);
    set_variable(kDeviceBefore[1], who);
    std::lock_guard lock(g_mutex);
    g_next = layout;
    g_next_players = players;
    g_next_said = true;
}

bool starts_again()
{
    if (second())
    {
        bf::split::block()->again.store(1);
        REXLOG_INFO("split screen: this game ends, and the first starts it again");
        return true;
    }
    std::lock_guard lock(g_mutex);
    const std::string to = g_next_said ? g_next : !first()                       ? ""
                           : layout() == Layout::kLeftRight ? "side"
                           : layout() == Layout::kQuarters  ? "quarters"
                           : layout() == Layout::kScreens   ? "screens"
                                                            : "top";
    set_variable("BF_SPLIT_PLAYERS", std::to_string(g_next_said ? g_next_players : players()));
    set_variable("BF_SPLIT_AT_START", to);
    set_variable("BF_SPLIT_ASK", to.empty() ? "" : "1");
    if (first() && !to.empty()) // nobody has to press again
    {
        if (const std::string own = words_of(g_first.load()); !own.empty())
            set_variable(kDeviceBefore[1], own);
        for (int i = 2; i <= kMost; ++i)
            set_variable(kDeviceBefore[i], words_of(g_others[i].given.load()));
    }
    return false;
}

double taller_view(double aspect, double own)
{
    if ((!first() && !second()) || !(aspect > 0.1) || !(own > 0.0))
        return 1.0;
    constexpr double kGame = 0.52057, kSideways = 0.63707; // the tangents of 27.5 and 32.5 degrees
    constexpr double kHighest = 1.19175;                   // of 50: a wide setting of the player's own stays bearable
    const double wanted = std::clamp(kSideways / (kGame * aspect), 1.0, 1.5);
    return std::clamp(kHighest / own, 1.0, wanted);
}

bool asks_in_menu() { return g_ask_in_menu.load(); }
bool to_ask_in_menu() { return g_ask_in_menu.load() && g_ask_in_menu.exchange(false); }

// BF_SPLIT_AT_START=top, side or quarters, and BF_SPLIT_PLAYERS: of a restart from the page, or of a test, which has the other games
// started with this one.
void start_as_asked()
{
    const std::string asked = variable("BF_SPLIT_AT_START");
    forget_variable("BF_SPLIT_AT_START");
    if (!second())
        made_up_players();
    if (asked.empty() || second())
        return;
    std::string why;
    const std::string many = variable("BF_SPLIT_PLAYERS");
    forget_variable("BF_SPLIT_PLAYERS");
    const int count = std::clamp(std::atoi(many.c_str()), 2, kMost);
    if (!turn_on(layout_of(asked), &why) || (count > 2 && !set_players(count, &why)))
    {
        REXLOG_ERROR("split screen: {}", why);
        return;
    }
    // The menu started the program again for it: the players are asked for there, once it is to be seen.
    if (variable("BF_SPLIT_ASK") == "1")
    {
        forget_variable("BF_SPLIT_ASK");
        g_ask_in_menu.store(true);
        return;
    }
    if (const std::string device = variable("BF_SPLIT_DEVICE"); device == "keyboard")
        give(2, kKeyboardAndMouse);
    for (int i = 2; i <= count; ++i)
        know(i, {i == 2 ? variable("BF_SPLIT_NAME") : "", false}), start(i);
}

} // namespace bf::reborn::split_screen

#endif
