// A hand at the PC that a test plays, in the developers' build alone: a key, the mouse and a controller, by the way that
// a real one takes through SDL and our window. Nothing of the PC is touched: the events go to this program's own queue, and
// the controller is SDL's own virtual one, which no other program sees. The controllers of the PC are left out meanwhile.
//
// BF_DEV_HAND=<seconds>:<what>,...   the seconds count from the start of the program
//   key/<name>       a key by SDL's name, pressed for 0.08 s (key/Down, key/Return, key/Escape)
//   text/<word>      typed letter by letter, any alphabet. SDL gives letters only while the program asks for them, so does the
//                    hand, and the log tells when nobody asked
//   at/<x>/<y>       the mouse goes there, in thousandths of the window
//   move/<x>/<y>     the mouse goes so many points from where it is
//   click            its left button, for 0.08 s
//   wheel/<steps>    its wheel, away from the hand where the number is positive
//   pad/<name>       a button of the controller by SDL's name, for 0.08 s (pad/dpdown, pad/a, pad/b)
//   stick/<value>    the left stick's way to the right, of 32767. It stays there
//   look/<x>/<y>     the right stick, of 32767: right and up are positive. It stays there
//   pull/<value>     the left trigger, of 32767. It stays there
//   gyro/<x>/<y>     the controller turns so many thousandths of a radian a second, up and to the left. It goes on
//   worn/<value>     the same, and it trembles there by 1200 for the rest of the run
//   wander/<value>   the same, and it wanders by 6000 to each side in 40 s
// The log has a line for each, "BF hand: key/Down", and a tenth of a second later when the pictures after it were given to
// the screen, in milliseconds. The menus take the keyboard and the mouse in a scripted run too when it is set (patches/0097).
#if defined(BF_REBORN_LAYER) && defined(BF_DEV_TOOLS)

#include <bf/reborn/log.h>

#include <SDL3/SDL.h>

#include <renderer/features/api/api.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <deque>
#include <format>
#include <string>
#include <thread>
#include <vector>

namespace
{

using Clock = std::chrono::steady_clock;
using std::chrono::milliseconds;

struct Move
{
    double at = 0.0;
    std::string what, name; // "key", "Down"
    int x = 0, y = 0;
};

std::vector<Move> read(const std::string &script)
{
    std::vector<Move> out;
    for (std::size_t begin = 0; begin < script.size();)
    {
        const std::size_t end = std::min(script.find(',', begin), script.size());
        const std::string one = script.substr(begin, end - begin);
        begin = end + 1;
        const std::size_t colon = one.find(':');
        if (colon == std::string::npos)
            continue;
        Move move;
        move.at = std::atof(one.c_str());
        move.what = one.substr(colon + 1);
        if (const std::size_t slash = move.what.find('/'); slash != std::string::npos)
        {
            move.name = move.what.substr(slash + 1);
            move.what.resize(slash);
            move.x = std::atoi(move.name.c_str());
            if (const std::size_t second = move.name.find('/'); second != std::string::npos)
                move.y = std::atoi(move.name.c_str() + second + 1);
        }
        out.push_back(move);
    }
    return out;
}

struct Window
{
    SDL_WindowID id = 0;
    int w = 0, h = 0;
};

// SDL tells of the windows on their own thread alone.
Window window()
{
    Window found;
    SDL_RunOnMainThread(
        [](void *to) {
            int count = 0;
            if (SDL_Window **all = SDL_GetWindows(&count))
            {
                if (count > 0)
                {
                    auto *out = static_cast<Window *>(to);
                    out->id = SDL_GetWindowID(all[0]);
                    SDL_GetWindowSize(all[0], &out->w, &out->h);
                }
                SDL_free(all);
            }
        },
        &found, true);
    return found;
}

SDL_Joystick *controller()
{
    static SDL_Joystick *const made = []() -> SDL_Joystick * {
        SDL_VirtualJoystickDesc desc;
        SDL_INIT_INTERFACE(&desc);
        desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
        desc.vendor_id = 0x1943;
        desc.product_id = 0x0001;
        desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
        desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
        desc.name = "a test's controller";
        static const SDL_VirtualJoystickSensorDesc sensors[] = {{SDL_SENSOR_GYRO, 250.0f}, {SDL_SENSOR_ACCEL, 250.0f}};
        desc.nsensors = 2;
        desc.sensors = sensors;
        const SDL_JoystickID id = SDL_AttachVirtualJoystick(&desc);
        SDL_Joystick *const stick = id ? SDL_OpenJoystick(id) : nullptr;
        for (const int trigger : {SDL_GAMEPAD_AXIS_LEFT_TRIGGER, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER}) // at rest at its lowest end
            SDL_SetJoystickVirtualAxis(stick, trigger, -32768);
        return stick;
    }();
    return made;
}

// True while the program asks SDL for letters, which it may ask on the windows' thread alone.
bool letters_are_wanted()
{
    bool wanted = false;
    SDL_RunOnMainThread(
        [](void *to) {
            int count = 0;
            if (SDL_Window **all = SDL_GetWindows(&count))
            {
                *static_cast<bool *>(to) = count > 0 && SDL_TextInputActive(all[0]);
                SDL_free(all);
            }
        },
        &wanted, true);
    return wanted;
}

std::atomic<int> g_worn{0}, g_wanders{0};

std::atomic<int> g_gyro_x{0}, g_gyro_y{0};

void turn()
{
    for (Uint64 at = 1'000'000;; at += 4'000'000)
    {
        std::this_thread::sleep_for(milliseconds(4));
        const float down[3] = {0.0f, 9.8f, 0.0f}, by[3] = {g_gyro_x * 0.001f, g_gyro_y * 0.001f, 0.0f};
        SDL_SendJoystickVirtualSensorData(controller(), SDL_SENSOR_ACCEL, at, down, 3);
        SDL_SendJoystickVirtualSensorData(controller(), SDL_SENSOR_GYRO, at, by, 3);
    }
}

void tremble()
{
    for (int i = 0;; ++i)
    {
        std::this_thread::sleep_for(milliseconds(20));
        if (const int at = g_worn.load())
            SDL_SetJoystickVirtualAxis(controller(), SDL_GAMEPAD_AXIS_LEFTX,
                                       Sint16(at + g_wanders * std::sin(i * 0.02 * 2.0 * 3.14159265 / 40.0) + (i * 7919) % 2401 - 1200));
    }
}

void play(const Move &move, const Window &at)
{
    static float x = 0.0f, y = 0.0f; // the mouse
    constexpr milliseconds kHeld{80};
    SDL_Event event{};
    const auto mouse_to = [&](float to_x, float to_y) {
        event.type = SDL_EVENT_MOUSE_MOTION;
        event.motion.windowID = at.id;
        event.motion.xrel = to_x - x, event.motion.yrel = to_y - y;
        event.motion.x = x = to_x, event.motion.y = y = to_y;
        SDL_PushEvent(&event);
    };
    if (move.what == "key")
    {
        event.type = SDL_EVENT_KEY_DOWN;
        event.key.windowID = at.id;
        event.key.scancode = SDL_GetScancodeFromName(move.name.c_str());
        event.key.down = true;
        SDL_PushEvent(&event);
        std::this_thread::sleep_for(kHeld);
        event.type = SDL_EVENT_KEY_UP;
        event.key.down = false;
        SDL_PushEvent(&event);
    }
    else if (move.what == "text")
    {
        if (!letters_are_wanted())
            REXLOG_INFO("BF hand: nobody asks for letters");
        else
            for (std::size_t i = 0; i < move.name.size();)
            {
                std::size_t end = i + 1;
                while (end < move.name.size() && (move.name[end] & 0xC0) == 0x80)
                    ++end;
                // SDL keeps no copy of a letter that somebody else pushes, so ours stay for good.
                static std::deque<std::string> kept;
                event.type = SDL_EVENT_TEXT_INPUT;
                event.text.windowID = at.id;
                event.text.text = kept.emplace_back(move.name.substr(i, end - i)).c_str();
                SDL_PushEvent(&event);
                std::this_thread::sleep_for(kHeld);
                i = end;
            }
    }
    else if (move.what == "at")
        mouse_to(float(move.x) * float(at.w) / 1000.0f, float(move.y) * float(at.h) / 1000.0f);
    else if (move.what == "move")
        mouse_to(x + float(move.x), y + float(move.y));
    else if (move.what == "wheel")
    {
        event.type = SDL_EVENT_MOUSE_WHEEL;
        event.wheel.windowID = at.id;
        event.wheel.y = float(move.x);
        event.wheel.mouse_x = x, event.wheel.mouse_y = y;
        SDL_PushEvent(&event);
    }
    else if (move.what == "click")
    {
        event.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
        event.button.windowID = at.id;
        event.button.button = SDL_BUTTON_LEFT;
        event.button.down = true;
        event.button.x = x, event.button.y = y;
        SDL_PushEvent(&event);
        std::this_thread::sleep_for(kHeld);
        event.type = SDL_EVENT_MOUSE_BUTTON_UP;
        event.button.down = false;
        SDL_PushEvent(&event);
    }
    else if (move.what == "pad")
    {
        const int button = SDL_GetGamepadButtonFromString(move.name.c_str());
        SDL_SetJoystickVirtualButton(controller(), button, true);
        std::this_thread::sleep_for(kHeld);
        SDL_SetJoystickVirtualButton(controller(), button, false);
    }
    else if (move.what == "stick")
        SDL_SetJoystickVirtualAxis(controller(), SDL_GAMEPAD_AXIS_LEFTX, Sint16(move.x));
    else if (move.what == "look")
    {
        SDL_SetJoystickVirtualAxis(controller(), SDL_GAMEPAD_AXIS_RIGHTX, Sint16(move.x));
        SDL_SetJoystickVirtualAxis(controller(), SDL_GAMEPAD_AXIS_RIGHTY, Sint16(-move.y));
    }
    else if (move.what == "pull")
        SDL_SetJoystickVirtualAxis(controller(), SDL_GAMEPAD_AXIS_LEFT_TRIGGER, Sint16(move.x * 2 - 32768));
    else if (move.what == "gyro")
    {
        g_gyro_x = move.x, g_gyro_y = move.y;
        static std::thread turns(turn);
    }
    else if (move.what == "worn" || move.what == "wander")
    {
        static std::thread trembles(tremble);
        g_wanders = move.what == "wander" ? 6000 : 0;
        g_worn = move.x;
    }
}

// When the pictures after an input were given to the screen. The renderer tells how many it is behind the game, and that
// becomes less with each.
std::string pictures()
{
    const auto from = Clock::now();
    std::string told;
    int count = 0;
    for (std::uint32_t behind = bf::render::api::FramesAheadOfRenderer(); Clock::now() - from < milliseconds(100);)
    {
        const std::uint32_t now = bf::render::api::FramesAheadOfRenderer();
        if (now < behind && ++count <= 6)
            told += std::format(" {:.1f}", std::chrono::duration<double, std::milli>(Clock::now() - from).count());
        behind = now;
        std::this_thread::yield();
    }
    return std::format("{} in 100 ms, the first after{} ms", count, told);
}

struct Hand
{
    Hand()
    {
        const char *const text = std::getenv("BF_DEV_HAND");
        if (!text || !*text)
            return;
        SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");           // a test's window has no keyboard
        SDL_SetHint(SDL_HINT_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT, "0x1943/0x0001"); // the PC's own are left out
        std::thread([moves = read(text), began = Clock::now()] {
            while (!SDL_WasInit(SDL_INIT_GAMEPAD)) // a match's server never has it
                std::this_thread::sleep_for(milliseconds(50));
            for (const Move &move : moves)
            {
                if (move.what == "pad" || move.what == "stick" || move.what == "worn" || move.what == "wander" || move.what == "look" ||
                    move.what == "pull" || move.what == "gyro")
                    controller(); // the game has to find it first
                if (move.what == "stick")
                    g_worn = 0;
                std::this_thread::sleep_until(began + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(move.at)));
                const Window at = window();
                REXLOG_INFO("BF hand: {}{}{}", move.what, move.name.empty() ? "" : "/", move.name);
                std::string seen;
                std::thread watching([&seen] { seen = pictures(); });
                play(move, at);
                watching.join();
                REXLOG_INFO("BF hand: pictures: {}", seen);
            }
        }).detach();
    }
};
const Hand g_hand;

} // namespace

#endif
