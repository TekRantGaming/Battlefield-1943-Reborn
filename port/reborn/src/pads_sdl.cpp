// Controllers through SDL3, as XInput gives them (NOTICE.md).
#if defined(BF_REBORN_LAYER)

#define BF_REBORN_LOG_CATEGORY "hid" // SDK 0.12's

#include <bf/reborn/input.h>
#include <bf/reborn/log.h>
#include <bf/reborn/pad_in_hand.h>
#include <bf/reborn/pad_keystrokes.h>
#include <bf/reborn/pad_motion.h>
#include <bf/reborn/pointer.h>
#include <bf/reborn/resting_menu.h>
#include <bf/reborn/settings.h>
#include <bf/reborn/split_screen.h>
#include <bf/reborn/trigger_rumble.h>
#include <bf/reborn/window.h>

#include "platform/core/thread_name.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

REXCVAR_DEFINE_STRING(hid_mappings_file, "gamecontrollerdb.txt", "Input",
                      "SDL's file of controller mappings, from the program's folder on");
REXCVAR_DEFINE_BOOL(bf_trigger_rumble, true, "BF1943/Controls", "A shot is felt in the trigger, on controllers with motors there");
REXCVAR_DEFINE_BOOL(bf_dualsense, false, "BF1943/Controls", "A DualSense's triggers resist, and its light shows a hit");
REXCVAR_DEFINE_BOOL(guide_button, false, "Input", "Enable guide button pass through");

namespace bf::reborn
{
namespace
{

namespace input = rex::input;

using Clock = std::chrono::steady_clock;

constexpr auto kLookEvery = std::chrono::milliseconds(2);   // a controller tells of itself 125 to 1000 times a second
constexpr auto kWantedFor = std::chrono::milliseconds(500); // after the last GetDeviceNow
constexpr std::uint32_t kRumbleMs = 0xFFFF; // SDL's most: XInput's rumble holds until it is changed

// The file of hid.sdl.mappings_file. A relative path starts at the program's folder, as in SDK 0.12, whatever the
// working folder is. SDL's paths are UTF-8.
std::string mappings_file()
{
    const std::string &setting = REXCVAR_GET(hid_mappings_file);
    const std::filesystem::path given(std::u8string(setting.begin(), setting.end()));
    const char *base = SDL_GetBasePath();
    if (setting.empty() || given.is_absolute() || !base)
        return setting;
    const std::filesystem::path folder(std::u8string(base, base + std::strlen(base)));
    const std::u8string file = (folder / given).generic_u8string();
    return {file.begin(), file.end()};
}

// The number XInput gave the pad, or -1. SDL names such a pad's path XInput#n and takes n as its player.
int xinput_slot([[maybe_unused]] SDL_Gamepad *pad)
{
#if defined(_WIN32)
    const char *path = SDL_GetGamepadPath(pad);
    const int slot = path && std::string_view(path).starts_with("XInput#") ? SDL_GetGamepadPlayerIndex(pad) : -1;
    if (slot >= 0 && slot < static_cast<int>(input::kMaxGuestUsers))
        return slot;
#endif
    return -1;
}

// In SDL's order of buttons.
constexpr std::uint16_t kButtons[] = {
    input::X_INPUT_GAMEPAD_A,           input::X_INPUT_GAMEPAD_B,
    input::X_INPUT_GAMEPAD_X,           input::X_INPUT_GAMEPAD_Y,
    input::X_INPUT_GAMEPAD_BACK,        input::X_INPUT_GAMEPAD_GUIDE,
    input::X_INPUT_GAMEPAD_START,       input::X_INPUT_GAMEPAD_LEFT_THUMB,
    input::X_INPUT_GAMEPAD_RIGHT_THUMB, input::X_INPUT_GAMEPAD_LEFT_SHOULDER,
    input::X_INPUT_GAMEPAD_RIGHT_SHOULDER, input::X_INPUT_GAMEPAD_DPAD_UP,
    input::X_INPUT_GAMEPAD_DPAD_DOWN,   input::X_INPUT_GAMEPAD_DPAD_LEFT,
    input::X_INPUT_GAMEPAD_DPAD_RIGHT,  input::X_INPUT_GAMEPAD_GUIDE, // the 16th
    input::X_INPUT_GAMEPAD_Y,           input::X_INPUT_GAMEPAD_B,     // the four paddles
    input::X_INPUT_GAMEPAD_X,           input::X_INPUT_GAMEPAD_A,
    input::X_INPUT_GAMEPAD_GUIDE, // a touch pad's button
};
static_assert(SDL_GAMEPAD_BUTTON_SOUTH == 0 && SDL_GAMEPAD_BUTTON_DPAD_RIGHT == 14);

// What a DualSense takes in one piece (SDL_SendGamepadEffect): its triggers' resistance. The rest of it stays as it is, for
// only the bits of the two triggers are set.
struct DualSenseTriggers
{
    std::uint8_t which = 0x04 | 0x08, unused1[9] = {};
    std::uint8_t right[11] = {}, left[11] = {}; // how, and ten numbers for it
    std::uint8_t unused2[15] = {};
};
static_assert(sizeof(DualSenseTriggers) == 47);

DualSenseTriggers dualsense_triggers(bool on)
{
    DualSenseTriggers out;
    out.right[0] = out.left[0] = 0x05; // none
    if (!on)
        return out;
    // The right one as a gun's: it gives way between the third and the sixth of its ten steps.
    constexpr int kFrom = 3, kTo = 6, kForce = 4;
    constexpr int kSteps = 1 << kFrom | 1 << kTo;
    out.right[0] = 0x25;
    out.right[1] = kSteps & 0xFF, out.right[2] = kSteps >> 8, out.right[3] = kForce - 1;
    // The left one resists a little from its second step on.
    std::uint32_t forces = 0;
    int steps = 0;
    for (int step = 1; step < 10; ++step)
        steps |= 1 << step, forces |= 1u << 3 * step;
    out.left[0] = 0x21;
    out.left[1] = steps & 0xFF, out.left[2] = steps >> 8;
    for (int i = 0; i < 4; ++i)
        out.left[3 + i] = static_cast<std::uint8_t>(forces >> 8 * i);
    return out;
}

struct Motors
{
    std::uint16_t low = 0, high = 0, left = 0, right = 0;
};

struct Pad
{
    SDL_Gamepad *sdl = nullptr;
    SDL_JoystickID joystick = 0;
    input::DeviceId id = input::DeviceId::kInvalid;
    int xinput_slot = -1;
    input::X_INPUT_STATE state{};
    bool changed = true; // XInput starts at packet 1
    bool active = false;
    PadKeystrokes keys; // pad_keystrokes.h
    PadMotion motion;
    bool has_gyro = false, gyro_runs = false;
    bool dualsense = false, resists = false;
    std::uint64_t gyro_at = 0; // the sensor's own clock, in nanoseconds
};

class SdlPads final : public input::InputDriver, public rex::ui::WindowListener
{
public:
    SdlPads() : InputDriver(nullptr, 0) {}

    ~SdlPads() override
    {
        stop_looking();
        if (watching_)
            SDL_RemoveEventWatch(watch, this);
    }

    rex::X_STATUS Setup() override { return X_STATUS_SUCCESS; }

    void OnWindowAvailable(rex::ui::Window *window) override
    {
        if (!window || attached_)
            return;
        attached_ = window;
        look_ends_ = false;
        window->AddListener(this);
        window->app_context().CallInUIThreadSynchronous([this] { start(); });
    }

    void OnClosing(rex::ui::UIEvent &) override
    {
        rex::ui::Window *window = attached_;
        if (!window)
            return;
        window->RemoveListener(this);
        window->app_context().ExecutePendingFunctionsFromUIThread();
        stop_looking();
        std::lock_guard lock(pads_mutex_);
        ready_ = false;
        ++revision_;
        for (Pad &pad : pads_)
        {
            if (pad.resists)
            {
                const DualSenseTriggers none = dualsense_triggers(false);
                SDL_SendGamepadEffect(pad.sdl, &none, sizeof(none));
            }
            SDL_CloseGamepad(pad.sdl);
        }
        pads_.clear();
        attached_ = nullptr;
        if (watching_)
            SDL_RemoveEventWatch(watch, this);
        watching_ = false;
        SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
    }

    std::uint64_t DeviceRevision() override { return revision_.load(); }

    void EnumerateDevices(std::vector<input::DeviceInfo> &out) override
    {
        if (!ready_)
            return; // the game can ask before the window is there
        const auto lock = drain();
        for (const Pad &pad : pads_)
        {
            input::DeviceInfo info;
            info.id = pad.id;
            const char *name = SDL_GetGamepadName(pad.sdl);
            info.name = name ? name : "";
            char guid[33] = {};
            SDL_GUIDToString(SDL_GetJoystickGUID(SDL_GetGamepadJoystick(pad.sdl)), guid, sizeof(guid));
            info.guid = guid;
            info.xinput_slot = pad.xinput_slot;
            out.push_back(std::move(info));
        }
    }

    rex::X_RESULT GetDeviceState(input::DeviceId id, input::X_INPUT_STATE *out) override
    {
        const bool active = is_active();
        if (active)
            pump();
        const auto lock = drain();
        Pad *pad = find(id);
        if (!pad)
            return X_ERROR_DEVICE_NOT_CONNECTED;
        resist(*pad);
        if (active != pad->active || (active && pad->changed))
        {
            pad->state.packet_number += 1; // one, however much changed
            pad->active = active;
            pad->changed = false;
        }
        if (out)
        {
            *out = pad->state;
            if (!active)
                out->gamepad = {};
        }
        return X_ERROR_SUCCESS;
    }

    bool GetDeviceNow(input::DeviceId id, bool gyro, PadNow &out) override
    {
        if (!ready_ || !is_active())
            return false;
        look_closely();
        const auto lock = drain();
        Pad *pad = find(id);
        if (!pad)
            return false;
        if (pad->has_gyro && pad->gyro_runs != gyro)
        {
            pad->gyro_runs = gyro;
            pad->gyro_at = 0;
            pad->motion = {};
            for (const SDL_SensorType sensor : {SDL_SENSOR_GYRO, SDL_SENSOR_ACCEL})
                SDL_SetGamepadSensorEnabled(pad->sdl, sensor, gyro);
        }
        const input::X_INPUT_GAMEPAD &now = pad->state.gamepad;
        out = {{now.thumb_lx, now.thumb_ly, now.thumb_rx, now.thumb_ry}, pad->motion.take(), pad->has_gyro};
        return true;
    }

    rex::X_RESULT GetDeviceCapabilities(input::DeviceId id, std::uint32_t,
                                        input::X_INPUT_CAPABILITIES *out) override
    {
        if (!out)
            return X_ERROR_BAD_ARGUMENTS;
        pump();
        const auto lock = drain();
        Pad *pad = find(id);
        if (!pad)
            return X_ERROR_DEVICE_NOT_CONNECTED;
        std::uint16_t flags = 0;
        if (SDL_GetJoystickConnectionState(SDL_GetGamepadJoystick(pad->sdl)) == SDL_JOYSTICK_CONNECTION_WIRELESS)
            flags |= input::X_INPUT_CAPS_WIRELESS;
        for (const SDL_GamepadButton button :
             {SDL_GAMEPAD_BUTTON_START, SDL_GAMEPAD_BUTTON_BACK, SDL_GAMEPAD_BUTTON_DPAD_UP,
              SDL_GAMEPAD_BUTTON_DPAD_DOWN, SDL_GAMEPAD_BUTTON_DPAD_LEFT, SDL_GAMEPAD_BUTTON_DPAD_RIGHT})
        {
            if (!SDL_GamepadHasButton(pad->sdl, button))
                flags |= input::X_INPUT_CAPS_NO_NAVIGATION;
        }
        *out = {};
        out->type = input::XINPUT_DEVTYPE_GAMEPAD;
        out->sub_type = 1;
        out->flags = flags;
        out->gamepad.buttons = static_cast<std::uint16_t>(
            0xF3FF | (REXCVAR_GET(guide_button) ? std::uint16_t{input::X_INPUT_GAMEPAD_GUIDE} : std::uint16_t{0}));
        out->gamepad.left_trigger = out->gamepad.right_trigger = 0xFF;
        out->gamepad.thumb_lx = out->gamepad.thumb_ly = static_cast<std::int16_t>(0xFFFF);
        out->gamepad.thumb_rx = out->gamepad.thumb_ry = static_cast<std::int16_t>(0xFFFF);
        out->vibration.left_motor_speed = out->vibration.right_motor_speed = 0xFFFF;
        return X_ERROR_SUCCESS;
    }

    rex::X_RESULT SetDeviceVibration(input::DeviceId id, input::X_INPUT_VIBRATION *vibration) override
    {
        pump();
        const auto lock = drain();
        Pad *pad = find(id);
        if (!pad)
            return X_ERROR_DEVICE_NOT_CONNECTED;
        if (!vibration)
            return X_ERROR_FUNCTION_FAILED;
        const std::uint16_t low = vibration->left_motor_speed, high = vibration->right_motor_speed;
        const bool done = SDL_RumbleGamepad(pad->sdl, low, high, kRumbleMs);
        in_the_triggers(*pad, low, high);
        if (pad->resists) // its light: a calm blue, and red with a strong rumble
            SDL_SetGamepadLED(pad->sdl, static_cast<Uint8>(std::max(low, high) >> 8), 0,
                              static_cast<Uint8>(0x50 - (std::max(low, high) >> 8) * 0x50 / 0xFF));
        return done ? X_ERROR_SUCCESS : X_ERROR_FUNCTION_FAILED;
    }

    rex::X_RESULT GetDeviceKeystroke(input::DeviceId id, std::uint32_t, input::X_INPUT_KEYSTROKE *out) override
    {
        if (!out)
            return X_ERROR_BAD_ARGUMENTS;
        const bool active = is_active();
        if (active)
            pump();
        const auto lock = drain();
        Pad *pad = find(id);
        if (!pad)
            return X_ERROR_DEVICE_NOT_CONNECTED;

        return pad->keys.next(pad->state.gamepad, active, out);
    }

private:
    // The game knows two motors and shakes both for a shot, a hit and an engine alike. What comes while the right trigger is
    // pulled is felt in it too.
    void in_the_triggers(const Pad &pad, std::uint16_t low, std::uint16_t high)
    {
        Motors all{low, high, 0, 0};
        if (REXCVAR_GET(bf_trigger_rumble) && pad.state.gamepad.right_trigger > 30)
            all.right = static_cast<std::uint16_t>(std::max<int>(high, low / 2) * 7 / 10);
        if (SDL_GetBooleanProperty(SDL_GetGamepadProperties(pad.sdl), SDL_PROP_GAMEPAD_CAP_TRIGGER_RUMBLE_BOOLEAN, false))
            SDL_RumbleGamepadTriggers(pad.sdl, all.left, all.right, kRumbleMs);
        else if (pad.xinput_slot >= 0)
        {
            {
                std::lock_guard lock(look_mutex_);
                motors_ = all;
                motors_new_ = motors_new_ || all.right || triggers_run_ || grips_left_;
                if (!motors_new_)
                    return;
            }
            look_closely(); // the Classic controller input does not run the thread by itself
        }
    }

    void resist(Pad &pad)
    {
        const bool wanted = pad.dualsense && REXCVAR_GET(bf_dualsense);
        if (pad.resists == wanted)
            return;
        pad.resists = wanted;
        const DualSenseTriggers triggers = dualsense_triggers(wanted);
        SDL_SendGamepadEffect(pad.sdl, &triggers, sizeof(triggers));
        SDL_SetGamepadLED(pad.sdl, 0, 0, wanted ? 0x50 : 0x40); // 0x40: SDL's own for the first player
    }

    static bool SDLCALL watch(void *user, SDL_Event *event)
    {
        if (event->type < SDL_EVENT_JOYSTICK_AXIS_MOTION || event->type >= SDL_EVENT_FINGER_DOWN)
            return false;
        auto *self = static_cast<SdlPads *>(user);
        // Nobody reads these from SDL's queue, so it is emptied now and then.
        if (++self->unflushed_ > 64)
        {
            SDL_FlushEvents(SDL_EVENT_JOYSTICK_AXIS_MOTION, SDL_EVENT_FINGER_DOWN - 1);
            self->unflushed_ = 0;
        }
        // Kept only: the pads' lock inside SDL's joystick lock would deadlock.
        {
            std::lock_guard lock(self->events_mutex_);
            self->events_.push_back(*event);
            if (self->by_a_hand(*event))
                resting_menu::touched(), pointer::controller_used();
        }
        // After the event is kept: who sees the new number finds the pad.
        if (event->type == SDL_EVENT_GAMEPAD_ADDED || event->type == SDL_EVENT_GAMEPAD_REMOVED)
            ++self->revision_;
        return false;
    }

    // With the events' lock held. Asked at once and not when the game reads its pads: a resting menu does so 30 times a second.
    bool by_a_hand(const SDL_Event &event)
    {
        switch (event.type)
        {
        case SDL_EVENT_GAMEPAD_BUTTON_DOWN: return true;
        case SDL_EVENT_GAMEPAD_AXIS_MOTION:
            return event.gaxis.axis < SDL_GAMEPAD_AXIS_COUNT &&
                   ways_[event.gaxis.which][event.gaxis.axis].moved(event.gaxis.value, resting_menu::Clock::now());
        case SDL_EVENT_GAMEPAD_REMOVED: ways_.erase(event.gdevice.which); return false;
        default: return false;
        }
    }

    void start()
    {
        SDL_AddEventWatch(watch, this);
        watching_ = true;
        SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1"); // the program's own handlers stay
        if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD))
        {
            REXLOG_ERROR("SDL: Failed to init gamecontroller subsystem: {}", SDL_GetError());
            return;
        }
        // A pad that was there already told whoever opened the subsystem first.
        int count = 0;
        if (SDL_JoystickID *ids = SDL_GetGamepads(&count))
        {
            std::lock_guard lock(events_mutex_);
            for (int i = 0; i < count; ++i)
            {
                SDL_Event added{};
                added.type = SDL_EVENT_GAMEPAD_ADDED;
                added.gdevice.which = ids[i];
                events_.push_back(added);
            }
            SDL_free(ids);
        }
        if (const std::string mappings = mappings_file(); !mappings.empty())
        {
            std::error_code error;
            if (!std::filesystem::exists(std::u8string(mappings.begin(), mappings.end()), error))
                REXLOG_WARN("SDL GameControllerDB: file '{}' does not exist.", mappings);
            else if (const int added = SDL_AddGamepadMappingsFromFile(mappings.c_str()); added < 0)
                REXLOG_ERROR("SDL GameControllerDB: error loading file '{}': {}.", mappings, SDL_GetError());
            else
                REXLOG_INFO("SDL GameControllerDB: loaded {} mappings.", added);
        }
        ready_ = true;
        ++revision_;
        REXLOG_INFO("SDL input driver initialized");
    }

    // SDL looks at the controllers when the windows' thread asks for its events, and that thread is asked by the game's reads,
    // so a read gives the controller of the picture before. For GetDeviceNow a thread of its own asks SDL, which any may.
    void look_closely()
    {
        std::lock_guard lock(look_mutex_);
        wanted_until_ = Clock::now() + kWantedFor;
        if (!looker_.joinable() && !look_ends_)
            looker_ = std::thread([this] { look(); });
        else if (look_rests_)
            look_wakes_.notify_one();
    }

    void look()
    {
        bf::name_this_thread("BF Pads");
        std::unique_ptr<TriggerRumble> xbox;
        Clock::time_point triggers_until{};
        std::unique_lock lock(look_mutex_);
        while (!look_ends_)
        {
            if (Clock::now() > wanted_until_ && !motors_new_)
            {
                // Windows lets motors run until it hears otherwise, so none is left running behind the player's back.
                if (triggers_run_.exchange(false) || grips_left_)
                    xbox->set(0, 0, 0, 0);
                grips_left_ = false;
                look_rests_ = true;
                look_wakes_.wait(lock, [this] { return look_ends_ || Clock::now() <= wanted_until_; });
                look_rests_ = false;
                continue;
            }
            const bool felt = std::exchange(motors_new_, false);
            const Motors motors = motors_;
            lock.unlock();
            SDL_UpdateGamepads();
            // XInput has set the grips' motors already. Only when a trigger's begins or ends is there more to do. SDL ends its
            // rumble after kRumbleMs when no other comes, and so does this.
            bool runs = triggers_run_, grips = grips_left_;
            if (felt)
            {
                if (!xbox)
                    xbox = xbox_trigger_rumble();
                const bool set = xbox && xbox->set(motors.low, motors.high, motors.left, motors.right);
                runs = set && motors.right;
                // This way into the controller has the grips' motors as well, and XInput's stop does not reach it.
                grips = set && (motors.low || motors.high);
                triggers_until = Clock::now() + std::chrono::milliseconds(kRumbleMs);
            }
            else if ((runs || grips) && Clock::now() > triggers_until)
            {
                xbox->set(0, 0, 0, 0);
                runs = grips = false;
            }
            SDL_DelayNS(std::chrono::nanoseconds(kLookEvery).count());
            lock.lock();
            triggers_run_ = runs;
            grips_left_ = grips;
        }
        if (triggers_run_ || grips_left_)
            xbox->set(0, 0, 0, 0);
        triggers_run_ = false;
    }

    void stop_looking()
    {
        {
            std::lock_guard lock(look_mutex_);
            look_ends_ = true;
        }
        look_wakes_.notify_one();
        if (looker_.joinable())
            looker_.join();
    }

    void pump()
    {
        rex::ui::Window *window = attached_;
        if (!window || pump_queued_.exchange(true))
            return;
        const bool sent = window->app_context().CallInUIThread([this] {
            SDL_PumpEvents();
            pump_queued_ = false;
        });
        if (!sent)
            pump_queued_ = false;
    }

    std::unique_lock<std::mutex> drain()
    {
        std::vector<SDL_Event> events;
        {
            std::lock_guard lock(events_mutex_);
            events.swap(events_);
        }
        std::unique_lock lock(pads_mutex_);
        for (const SDL_Event &event : events)
            take(event);
        return lock;
    }

    Pad *find(input::DeviceId id)
    {
        for (Pad &pad : pads_)
            if (pad.id == id)
                return &pad;
        return nullptr;
    }

    Pad *find_joystick(SDL_JoystickID joystick)
    {
        for (Pad &pad : pads_)
            if (pad.joystick == joystick)
                return &pad;
        return nullptr;
    }

    void take(const SDL_Event &event)
    {
        switch (event.type)
        {
        case SDL_EVENT_JOYSTICK_ADDED:
            if (const SDL_JoystickID id = event.jdevice.which; !SDL_IsGamepad(id))
            {
                const char *name = SDL_GetJoystickNameForID(id);
                REXLOG_WARN("SDL JoystickAdded: \"{}\", VendorID(0x{:04X}), ProductID(0x{:04X}), has no gamepad "
                            "mapping, so it will not be usable. Add one to the file named by hid.sdl.mappings_file.",
                            name ? name : "?", SDL_GetJoystickVendorForID(id), SDL_GetJoystickProductForID(id));
            }
            return;
        case SDL_EVENT_GAMEPAD_ADDED:
        {
            if (find_joystick(event.gdevice.which) || !split_screen::mine(event.gdevice.which))
                return;
            SDL_Gamepad *sdl = SDL_OpenGamepad(event.gdevice.which);
            if (!sdl)
                return;
            Pad pad;
            pad.sdl = sdl;
            pad.joystick = event.gdevice.which;
            pad.id = static_cast<input::DeviceId>(next_id_++);
            pad.xinput_slot = xinput_slot(sdl);
            pad.dualsense = SDL_GetGamepadType(sdl) == SDL_GAMEPAD_TYPE_PS5;
            pad.has_gyro = SDL_GamepadHasSensor(sdl, SDL_SENSOR_GYRO);
            if (pad.xinput_slot < 0 && SDL_GetGamepadPlayerIndex(sdl) < 0)
            {
                // The light, where SDL gave none: the lowest free one. It stays when another pad goes.
                int free = 0;
                while (std::any_of(pads_.begin(), pads_.end(), [free](const Pad &other) {
                    return SDL_GetGamepadPlayerIndex(other.sdl) == free;
                }))
                    ++free;
                SDL_SetGamepadPlayerIndex(sdl, free);
            }
            pads_.push_back(pad);
            const char *name = SDL_GetGamepadName(sdl);
            REXLOG_INFO("SDL OnControllerDeviceAdded: \"{}\", VendorID(0x{:04X}), ProductID(0x{:04X})",
                        name ? name : "", SDL_GetGamepadVendor(sdl), SDL_GetGamepadProduct(sdl));
            return;
        }
        case SDL_EVENT_GAMEPAD_REMOVED:
            for (std::size_t i = 0; i < pads_.size(); ++i)
            {
                if (pads_[i].joystick != event.gdevice.which)
                    continue;
                SDL_CloseGamepad(pads_[i].sdl);
                pads_.erase(pads_.begin() + static_cast<std::ptrdiff_t>(i));
                REXLOG_INFO("SDL OnControllerDeviceRemoved: {} device(s) remain.", pads_.size());
                return;
            }
            return;
        case SDL_EVENT_GAMEPAD_AXIS_MOTION:
            if (Pad *pad = find_joystick(event.gaxis.which))
            {
                input::X_INPUT_GAMEPAD &state = pad->state.gamepad;
                const std::int16_t value = event.gaxis.value;
                const auto inverted = static_cast<std::int16_t>(~value); // SDL's down is positive
                const auto trigger = static_cast<std::uint8_t>(value >> 7);
                switch (event.gaxis.axis)
                {
                case SDL_GAMEPAD_AXIS_LEFTX: state.thumb_lx = value; break;
                case SDL_GAMEPAD_AXIS_LEFTY: state.thumb_ly = inverted; break;
                case SDL_GAMEPAD_AXIS_RIGHTX: state.thumb_rx = value; break;
                case SDL_GAMEPAD_AXIS_RIGHTY: state.thumb_ry = inverted; break;
                case SDL_GAMEPAD_AXIS_LEFT_TRIGGER: state.left_trigger = trigger; break;
                case SDL_GAMEPAD_AXIS_RIGHT_TRIGGER: state.right_trigger = trigger; break;
                default: return;
                }
                pad->changed = true;
            }
            return;
        case SDL_EVENT_GAMEPAD_SENSOR_UPDATE:
            if (Pad *pad = find_joystick(event.gsensor.which))
            {
                const float by[3] = {event.gsensor.data[0], event.gsensor.data[1], event.gsensor.data[2]};
                if (event.gsensor.sensor == SDL_SENSOR_ACCEL)
                    pad->motion.accelerated(by);
                else if (event.gsensor.sensor == SDL_SENSOR_GYRO)
                {
                    // Some controllers have no clock of their own, and SDL gives the time of the message then.
                    const std::uint64_t at = event.gsensor.sensor_timestamp;
                    if (pad->gyro_at && at > pad->gyro_at)
                        pad->motion.turned(by, double(at - pad->gyro_at) * 1e-9);
                    pad->gyro_at = at;
                }
            }
            return;
        case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        case SDL_EVENT_GAMEPAD_BUTTON_UP:
            if (Pad *pad = find_joystick(event.gbutton.which))
            {
                if (event.gbutton.button >= sizeof(kButtons) / sizeof(kButtons[0]))
                    return; // one SDL learned later
                const std::uint16_t bit = kButtons[event.gbutton.button];
                std::uint16_t buttons = pad->state.gamepad.buttons;
                if (event.gbutton.down)
                {
                    if (bit == input::X_INPUT_GAMEPAD_GUIDE && !REXCVAR_GET(guide_button))
                        return;
                    buttons = static_cast<std::uint16_t>(buttons | bit);
                }
                else
                {
                    buttons = static_cast<std::uint16_t>(buttons & ~bit);
                }
                pad->state.gamepad.buttons = buttons;
                pad->changed = true;
            }
            return;
        default:
            return;
        }
    }

    rex::ui::Window *attached_ = nullptr;
    std::atomic<bool> ready_{false};
    bool watching_ = false;
    std::atomic<std::uint64_t> revision_{1};
    std::atomic<int> unflushed_{0};
    std::atomic<bool> pump_queued_{false};
    std::mutex events_mutex_;
    std::vector<SDL_Event> events_;
    std::map<SDL_JoystickID, std::array<resting_menu::Way, SDL_GAMEPAD_AXIS_COUNT>> ways_;
    std::mutex pads_mutex_;
    std::vector<Pad> pads_;
    std::uint64_t next_id_ = 1;

    std::mutex look_mutex_;
    std::condition_variable look_wakes_;
    std::thread looker_;
    Clock::time_point wanted_until_{};
    bool look_rests_ = false, look_ends_ = false;
    Motors motors_; // for the thread, of the controller that Windows numbered
    bool motors_new_ = false;
    std::atomic<bool> triggers_run_{false};
    bool grips_left_ = false; // the grips' motors were set by the way that has the triggers; under look_mutex_
};

} // namespace

namespace
{

// A handheld that is no Steam Deck has an Xbox controller's letters on its buttons, but its system may show it to programs as
// another maker's controller (Bazzite can choose one). That one keeps an Xbox controller's pictures, and one in the handheld's
// socket has its own. The names are from memory, all but the ROG Ally's; one that is missing gives the pictures of the
// controller that the system shows.
bool other_handheld()
{
#if defined(__linux__)
    static const bool found = [] {
        std::string names;
        for (const char *file : {"sys_vendor", "product_name", "product_version"})
        {
            std::ifstream in(std::string("/sys/class/dmi/id/") + file);
            std::string line;
            std::getline(in, line);
            names += line + '\n';
        }
        for (const char *name : {"ROG Ally", "ROG Xbox Ally", "Legion Go", "Claw ", "AYANEO", "AYADEVICE", "AYN", "GPD",
                                 "ONE-NETBOOK", "ONE-NETCOOK", "AOKZOE"})
            if (names.find(name) != std::string::npos)
                return true;
        return false;
    }();
    return found;
#else
    return false;
#endif
}

int kind_of(SDL_JoystickID id)
{
    // The second player's is made up by our own first game, after the real one.
    const auto built_in = [id] {
        return !split_screen::second() && other_handheld() && made_by_a_program(SDL_GetGamepadPathForID(id));
    };
    if (SDL_GetGamepadVendorForID(id) == 0x28DE) // Valve
    {
        // Steam makes up a controller of its own with this number, whatever is behind it. On a Deck it says so.
        const char *deck = std::getenv("SteamDeck");
        const bool made_up = SDL_GetGamepadProductForID(id) == 0x11FF;
        return built_in() || (made_up && !(deck && *deck == '1')) ? 0 : 2;
    }
    switch (SDL_GetGamepadTypeForID(id))
    {
    case SDL_GAMEPAD_TYPE_PS3:
    case SDL_GAMEPAD_TYPE_PS4:
    case SDL_GAMEPAD_TYPE_PS5: return built_in() ? 0 : 1;
    default: return 0;
    }
}

bool touched(SDL_Gamepad *pad)
{
    for (int button = 0; button < SDL_GAMEPAD_BUTTON_COUNT; ++button)
        if (SDL_GetGamepadButton(pad, static_cast<SDL_GamepadButton>(button)))
            return true;
    for (int axis = 0; axis < SDL_GAMEPAD_AXIS_COUNT; ++axis)
        if (std::abs(int{SDL_GetGamepadAxis(pad, static_cast<SDL_GamepadAxis>(axis))}) > 16000)
            return true;
    return false;
}

} // namespace

bool made_by_a_program(const char *device)
{
    const std::string_view path = device ? device : "";
    const std::string name(path.substr(path.rfind('/') + 1)); // all of it without a "/"
    if (name.empty())
        return true;
    std::error_code error;
    const std::filesystem::path real =
        std::filesystem::canonical((name.starts_with("hidraw") ? "/sys/class/hidraw/" : "/sys/class/input/") + name, error);
    return error || real.generic_string().find("/virtual/") != std::string::npos;
}

int pad_in_hand(int before)
{
    int count = 0, kind = before;
    SDL_JoystickID *const ids = SDL_GetGamepads(&count);
    if (ids) // in a split screen each game's own alone
        count = int(std::remove_if(ids, ids + count, [](SDL_JoystickID id) { return !split_screen::mine(id); }) - ids);
    for (int i = 0; ids && i < count; ++i)
    {
        SDL_Gamepad *const pad = SDL_GetGamepadFromID(ids[i]);
        if (count != 1 && !(pad && touched(pad)))
            continue;
        kind = kind_of(ids[i]);
        break;
    }
    SDL_free(ids);
    return kind;
}

std::unique_ptr<rex::input::InputDriver> create_sdl_pads()
{
    return std::make_unique<SdlPads>();
}

} // namespace bf::reborn

#endif
