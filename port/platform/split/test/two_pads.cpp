// Two programs, a controller each: the test of pads.h. This program starts itself a second time. The first has two controllers, made
// up by SDL inside it (no real one is looked at), and hands one of them on. The second has a hidden window without focus, as split
// screen's second game, and tells in the block's words for rumble and light what it sees.
#include "../pads.h"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

using namespace bf::split;

namespace
{

int g_checks = 0, g_failed = 0;
void check(bool good, const char *what)
{
    ++g_checks;
    g_failed += !good;
    std::printf("%s  %s\n", good ? "ok    " : "FAILED", what);
    std::fflush(stdout);
}

struct Made
{
    SDL_JoystickID id = 0;
    SDL_Joystick *stick = nullptr;
    Uint16 low = 0, high = 0, left = 0, right = 0;
    int light = -1, effect = 0;
    bool sensors = false;
    void make(const char *name, Uint16 vendor, Uint16 product, bool full)
    {
        SDL_VirtualJoystickDesc d;
        SDL_INIT_INTERFACE(&d);
        d.type = SDL_JOYSTICK_TYPE_GAMEPAD;
        d.vendor_id = vendor, d.product_id = product, d.name = name, d.userdata = this;
        d.naxes = SDL_GAMEPAD_AXIS_COUNT, d.nbuttons = full ? 21 : 15;
        d.button_mask = full ? (1u << 21) - 1 : (1u << 15) - 1;
        const SDL_VirtualJoystickTouchpadDesc touch{2, {}};
        const SDL_VirtualJoystickSensorDesc sensor[2] = {{SDL_SENSOR_GYRO, 250}, {SDL_SENSOR_ACCEL, 250}};
        if (full)
            d.ntouchpads = 1, d.touchpads = &touch, d.nsensors = 2, d.sensors = sensor;
        d.Rumble = [](void *u, Uint16 l, Uint16 h) { return static_cast<Made *>(u)->low = l, static_cast<Made *>(u)->high = h, true; };
        d.RumbleTriggers = [](void *u, Uint16 l, Uint16 r) { return static_cast<Made *>(u)->left = l, static_cast<Made *>(u)->right = r, true; };
        d.SetLED = [](void *u, Uint8 r, Uint8 g, Uint8 b) { return static_cast<Made *>(u)->light = r << 16 | g << 8 | b, true; };
        d.SendEffect = [](void *u, const void *data, int size) { return static_cast<Made *>(u)->effect = size + static_cast<const Uint8 *>(data)[0] * 1000, true; };
        d.SetSensorsEnabled = [](void *u, bool on) { return static_cast<Made *>(u)->sensors = on, true; };
        id = SDL_AttachVirtualJoystick(&d);
        stick = SDL_OpenJoystick(id);
        SDL_SetJoystickVirtualAxis(stick, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, -32768);
        SDL_SetJoystickVirtualAxis(stick, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, -32768);
    }
};

// What the second program saw, in the picture's fields of the block, which this test has no other use for.
struct Seen
{
    std::uint32_t count, buttons, kind, vendor, product, focus, touch;
    std::int32_t axes[6];
    float turn;
    char name[40];
};
static_assert(sizeof(Seen) <= sizeof(bf::split::Made));

int second()
{
    Link link;
    std::string error;
    if (!link.open(&error))
        return std::printf("second: %s\n", error.c_str()), 2;
    Block &b = *link.block();
    PadMirror::hide_real_ones();
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD))
        return std::printf("second: %s\n", SDL_GetError()), 3;
    SDL_Window *const window = SDL_CreateWindow("second", 320, 180, SDL_WINDOW_HIDDEN);
    PadMirror mirror(b.pads);
    SDL_Gamepad *pad = nullptr;
    SDL_JoystickID had = 0;
    std::uint32_t asked = 0;
    while (!(b.asks.load() & kAskEnd))
    {
        mirror.look();
        for (SDL_Event e; SDL_PollEvent(&e);)
            ;
        if (mirror.id() != had)
        {
            if (pad)
                SDL_CloseGamepad(pad);
            had = mirror.id();
            pad = had ? SDL_OpenGamepad(had) : nullptr;
            asked = 0;
        }
        Seen seen{};
        int count = 0;
        SDL_JoystickID *const ids = SDL_GetGamepads(&count);
        for (int i = 0; i < count; ++i)
            seen.count += SDL_IsJoystickVirtual(ids[i]) ? 1 : 0;
        SDL_free(ids);
        seen.focus = window && SDL_GetKeyboardFocus() != nullptr;
        if (pad)
        {
            for (int i = 0; i < SDL_GAMEPAD_BUTTON_COUNT; ++i)
                seen.buttons |= std::uint32_t(SDL_GetGamepadButton(pad, SDL_GamepadButton(i))) << i;
            for (int i = 0; i < 6; ++i)
                seen.axes[i] = SDL_GetGamepadAxis(pad, SDL_GamepadAxis(i));
            seen.kind = SDL_GetGamepadType(pad), seen.vendor = SDL_GetGamepadVendor(pad), seen.product = SDL_GetGamepadProduct(pad);
            bool down = false;
            float x = 0, y = 0, p = 0, turn[3] = {};
            SDL_GetGamepadTouchpadFinger(pad, 0, 1, &down, &x, &y, &p);
            seen.touch = down ? std::uint32_t(x * 100) : 0;
            SDL_GetGamepadSensorData(pad, SDL_SENSOR_GYRO, turn, 3);
            seen.turn = turn[1];
            SDL_strlcpy(seen.name, SDL_GetGamepadName(pad), sizeof(seen.name));
            if (!asked++)
            {
                SDL_RumbleGamepad(pad, 0x1234, 0x5678, 0xFFFF);
                SDL_RumbleGamepadTriggers(pad, 0x1111, 0x2222, 0xFFFF);
                SDL_SetGamepadLED(pad, 1, 2, 3);
                SDL_SetGamepadSensorEnabled(pad, SDL_SENSOR_GYRO, true);
                const Uint8 effect[47] = {7};
                SDL_SendGamepadEffect(pad, effect, sizeof(effect));
            }
        }
        b.made.fetch_add(1);
        std::memcpy(static_cast<void *>(&b.pictures), &seen, sizeof(seen));
        b.made.fetch_add(1);
        std::this_thread::sleep_for(std::chrono::microseconds(500));
    }
    SDL_Quit();
    return 0;
}

int first()
{
    for (const char *const driver : {SDL_HINT_JOYSTICK_HIDAPI, SDL_HINT_XINPUT_ENABLED, SDL_HINT_JOYSTICK_RAWINPUT, SDL_HINT_JOYSTICK_WGI,
                                     SDL_HINT_JOYSTICK_DIRECTINPUT, SDL_HINT_JOYSTICK_GAMEINPUT})
        SDL_SetHintWithPriority(driver, "0", SDL_HINT_OVERRIDE); // this PC's real ones stay alone
    Link link;
    std::string error;
    if (!link.make(&error) || !SDL_Init(SDL_INIT_GAMEPAD))
        return std::printf("%s %s\n", error.c_str(), SDL_GetError()), 2;
    Block &b = *link.block();
    Made sony, xbox;
    sony.make("a PlayStation's", 0x054C, 0x0CE6, true);
    xbox.make("an Xbox's", 0x045E, 0x0B12, false);
    PadSender sender(b.pads);
    Link::Start start;
    start.words = {"--second"};
    check(link.start(start, &error), "the second program starts");

    Seen seen{};
    const auto step = [&] {
        SDL_UpdateGamepads();
        const bool there = sender.pass();
        for (std::uint32_t before = 1; before & 1 || b.made != before;)
        {
            before = b.made;
            std::memcpy(&seen, static_cast<const void *>(&b.pictures), sizeof(seen));
        }
        return there;
    };
    const auto until = [&](auto &&good) { // how long it took in ms, or -1
        const auto from = std::chrono::steady_clock::now();
        for (;;)
        {
            step();
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
            if (good())
                return ms;
            if (ms > 5000 || !link.runs())
                return -1.0;
            std::this_thread::sleep_for(std::chrono::microseconds(200));
        }
    };
    until([&] { return b.made.load() > 2; });
    check(seen.count == 0 && link.runs(), "it has no controller before one is given to it");
    sender.set(sony.id);
    check(until([&] { return seen.count == 1; }) >= 0, "then it has one");
    check(until([&] { return seen.kind == SDL_GAMEPAD_TYPE_PS5; }) >= 0, "of the kind of the real one, for its buttons' pictures");
    check(seen.vendor == 0x054C && seen.product == 0x0CE6 && std::string(seen.name).size() > 0, "with its maker and name");
    check(!seen.focus, "and no focus");
    std::printf("        it calls itself %s\n", seen.name);
    std::vector<int> bad;
    for (int button = 0; button < 21; ++button)
    {
        SDL_SetJoystickVirtualButton(sony.stick, button, true);
        const bool down = until([&] { return seen.buttons == 1u << button; }) >= 0;
        SDL_SetJoystickVirtualButton(sony.stick, button, false);
        if (!down || until([&] { return seen.buttons == 0; }) < 0)
            bad.push_back(button);
        if (bad.size() > 2)
            break;
    }
    for (const int button : bad)
        std::printf("        button %d is not that button there (%08X)\n", button, seen.buttons);
    check(bad.empty(), "each of the 21 buttons, down and up");
    double longest = 0, all = 0;
    bool exact = true;
    int steps = 0;
    for (int axis = 0; axis < 4; ++axis)
        for (const int value : {32767, -32768, 1, -12345, 0})
        {
            SDL_SetJoystickVirtualAxis(sony.stick, axis, Sint16(value));
            const double ms = until([&] { return seen.axes[axis] == value; });
            exact = exact && ms >= 0;
            longest = std::max(longest, ms), all += ms, ++steps;
        }
    check(exact, "the sticks, to the last of 65536 steps");
    std::printf("        there after %.2f ms, %.2f ms at the longest, with a look every 0.5 ms on the other side\n", all / steps, longest);
    exact = true;
    for (const int value : {32767, 0, -32768})
    {
        SDL_SetJoystickVirtualAxis(sony.stick, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, Sint16(value));
        const int want = (value + 32768) / 2;
        exact = until([&] { return std::abs(seen.axes[SDL_GAMEPAD_AXIS_RIGHT_TRIGGER] - want) <= 1; }) >= 0 && exact;
    }
    check(exact, "a trigger, up, half and down");
    SDL_SetJoystickVirtualTouchpad(sony.stick, 0, 1, true, 0.75f, 0.5f, 1.0f);
    check(until([&] { return seen.touch == 75; }) >= 0, "a finger on the touch pad");
    check(until([&] { return sony.sensors; }) >= 0, "the gyroscope is asked for");
    const float turn[3] = {0, 1.5f, 0};
    check(until([&] { return SDL_SendJoystickVirtualSensorData(sony.stick, SDL_SENSOR_GYRO, SDL_GetTicksNS(), turn, 3), seen.turn == 1.5f; }) >= 0,
          "and turns");
    check(until([&] { return sony.low == 0x1234 && sony.high == 0x5678; }) >= 0, "rumble comes back");
    check(until([&] { return sony.left == 0x1111 && sony.right == 0x2222; }) >= 0, "the triggers' rumble too");
    check(until([&] { return sony.light == 0x010203; }) >= 0, "the light");
    check(until([&] { return sony.effect == 7047; }) >= 0, "a DualSense's own message");
    SDL_SetJoystickVirtualButton(xbox.stick, 0, true);
    for (int i = 0; i < 100; ++i)
        step(), std::this_thread::sleep_for(std::chrono::milliseconds(1));
    check(seen.buttons == 0, "nothing of the first player's controller");
    sender.set(xbox.id);
    check(until([&] { return seen.vendor == 0x045E && seen.buttons == 1; }) >= 0, "another one instead, with its button held");
    check(sony.low == 0 && sony.high == 0, "the one given back stands still");
    SDL_CloseJoystick(xbox.stick);
    SDL_DetachVirtualJoystick(xbox.id);
    check(until([&] { return seen.count == 0 && sender.id() == 0; }) >= 0, "pulled out: it is gone there too");
    sender.set(sony.id);
    check(until([&] { return seen.count == 1 && seen.vendor == 0x054C; }) >= 0, "and given again");
    link.end(3000);
    check(link.exit_code() == 0, "the second ends when it is asked to");
    std::printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}

} // namespace

int main(int argc, char **argv) { return argc > 1 && !std::strcmp(argv[1], "--second") ? second() : first(); }
