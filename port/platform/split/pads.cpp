// The second player's controller, from the first game to the second (pads.h).
#include "pads.h"

#include <algorithm>
#include <cstring>

namespace bf::split
{

static_assert(SDL_GAMEPAD_BUTTON_COUNT <= 32 && SDL_GAMEPAD_AXIS_COUNT == 6);

// ---- the first game ----

void PadSender::set(SDL_JoystickID id)
{
    if (id == id_)
        return;
    if (pad_)
    {
        SDL_RumbleGamepad(pad_, 0, 0, 0);
        SDL_CloseGamepad(pad_);
    }
    pad_ = id ? SDL_OpenGamepad(id) : nullptr; // SDL counts who has it open
    id_ = pad_ ? id : 0;
    state_ = {};
    to_.rumble = 0, to_.trigger_rumble = 0, to_.light = 0;
    rumble_ = trigger_rumble_ = light_ = sensors_ = 0;
    effects_ = to_.effects.load();
    if (pad_)
    {
        state_.connection = ++connections_;
        state_.vendor = SDL_GetGamepadVendor(pad_);
        state_.product = SDL_GetGamepadProduct(pad_);
        state_.type = std::uint16_t(SDL_GetJoystickType(SDL_GetGamepadJoystick(pad_)));
        state_.wireless = SDL_GetGamepadConnectionState(pad_) == SDL_JOYSTICK_CONNECTION_WIRELESS;
        state_.touchpad = SDL_GetNumGamepadTouchpads(pad_) > 0;
        state_.gyro = SDL_GamepadHasSensor(pad_, SDL_SENSOR_GYRO);
        state_.accelerometer = SDL_GamepadHasSensor(pad_, SDL_SENSOR_ACCEL);
        const SDL_PropertiesID can = SDL_GetGamepadProperties(pad_);
        state_.light = SDL_GetBooleanProperty(can, SDL_PROP_GAMEPAD_CAP_RGB_LED_BOOLEAN, false);
        state_.trigger_motors = SDL_GetBooleanProperty(can, SDL_PROP_GAMEPAD_CAP_TRIGGER_RUMBLE_BOOLEAN, false);
        for (int b = 0; b < SDL_GAMEPAD_BUTTON_COUNT; ++b)
            if (SDL_GamepadHasButton(pad_, SDL_GamepadButton(b)))
                state_.has |= 1u << b;
        if (const char *const name = SDL_GetGamepadName(pad_))
            SDL_strlcpy(state_.name, name, sizeof(state_.name));
    }
    pass();
}

bool PadSender::pass()
{
    const bool there = pad_ && SDL_GamepadConnected(pad_);
    if (pad_ && !there)
    {
        SDL_CloseGamepad(pad_);
        pad_ = nullptr;
        id_ = 0;
        state_ = {};
    }
    if (there)
    {
        state_.buttons = 0;
        for (int b = 0; b < SDL_GAMEPAD_BUTTON_COUNT; ++b)
            state_.buttons |= std::uint32_t(SDL_GetGamepadButton(pad_, SDL_GamepadButton(b))) << b;
        for (int a = 0; a < SDL_GAMEPAD_AXIS_COUNT; ++a)
            state_.axes[a] = SDL_GetGamepadAxis(pad_, SDL_GamepadAxis(a));
        const int fingers = state_.touchpad ? std::min(SDL_GetNumGamepadTouchpadFingers(pad_, 0), 2) : 0;
        for (int f = 0; f < fingers; ++f)
        {
            bool down = false;
            PadState::Finger &finger = state_.fingers[f];
            SDL_GetGamepadTouchpadFinger(pad_, 0, f, &down, &finger.x, &finger.y, &finger.pressure);
            finger.down = down;
        }
        if (sensors_ && state_.gyro && SDL_GetGamepadSensorData(pad_, SDL_SENSOR_GYRO, state_.turn, 3))
            state_.turn_at = SDL_GetTicksNS();
        if (sensors_ && state_.accelerometer && SDL_GetGamepadSensorData(pad_, SDL_SENSOR_ACCEL, state_.pull, 3))
            state_.pull_at = SDL_GetTicksNS();
    }
    to_.written.fetch_add(1);
    std::atomic_thread_fence(std::memory_order_seq_cst);
    std::memcpy(&to_.state, &state_, sizeof(state_));
    std::atomic_thread_fence(std::memory_order_seq_cst);
    to_.written.fetch_add(1);
    if (!there)
        return id_ != 0;

    if (const std::uint32_t now = to_.rumble; now != rumble_)
        SDL_RumbleGamepad(pad_, Uint16(now), Uint16(now >> 16), 0xFFFF), rumble_ = now;
    if (const std::uint32_t now = to_.trigger_rumble; now != trigger_rumble_)
        SDL_RumbleGamepadTriggers(pad_, Uint16(now), Uint16(now >> 16), 0xFFFF), trigger_rumble_ = now;
    if (const std::uint32_t now = to_.light; now != light_)
        SDL_SetGamepadLED(pad_, Uint8(now >> 16), Uint8(now >> 8), Uint8(now)), light_ = now;
    if (const std::uint32_t now = to_.sensors; now != sensors_)
    {
        for (const SDL_SensorType kind : {SDL_SENSOR_GYRO, SDL_SENSOR_ACCEL})
            if (SDL_GamepadHasSensor(pad_, kind))
                SDL_SetGamepadSensorEnabled(pad_, kind, now != 0);
        sensors_ = now;
    }
    if (const std::uint32_t now = to_.effects; now != effects_ && !(now & 1))
    {
        std::uint8_t effect[sizeof(to_.effect)];
        std::memcpy(effect, to_.effect, sizeof(effect));
        const std::uint32_t size = to_.effect_size;
        if (to_.effects == now && size <= sizeof(effect))
            SDL_SendGamepadEffect(pad_, effect, int(size));
        effects_ = now;
    }
    return true;
}

// ---- the second game ----

void PadMirror::hide_real_ones()
{
    for (const char *const driver : {SDL_HINT_JOYSTICK_HIDAPI, SDL_HINT_XINPUT_ENABLED, SDL_HINT_JOYSTICK_RAWINPUT, SDL_HINT_JOYSTICK_WGI,
                                     SDL_HINT_JOYSTICK_DIRECTINPUT, SDL_HINT_JOYSTICK_GAMEINPUT})
        SDL_SetHintWithPriority(driver, "0", SDL_HINT_OVERRIDE);
    // Linux has one driver for all, which no hint turns off: there whoever opens controllers asks `SDL_IsJoystickVirtual`.
    // Its window is hidden and never has the focus.
    SDL_SetHintWithPriority(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1", SDL_HINT_OVERRIDE);
}

bool PadMirror::read(PadState &out) const
{
    for (int i = 0; i < 100; ++i)
    {
        const std::uint32_t before = from_.written;
        std::atomic_thread_fence(std::memory_order_seq_cst);
        std::memcpy(&out, &from_.state, sizeof(out));
        std::atomic_thread_fence(std::memory_order_seq_cst);
        if (!(before & 1) && from_.written == before)
            return true;
    }
    return false; // the next time
}

void PadMirror::look()
{
    PadState now;
    if (!read(now) || now.connection == connection_)
        return;
    detach();
    if (now.connection)
        attach(now);
    connection_ = now.connection;
}

void PadMirror::attach(const PadState &now)
{
    SDL_VirtualJoystickDesc pad;
    SDL_INIT_INTERFACE(&pad);
    pad.type = now.type;
    pad.vendor_id = now.vendor;
    pad.product_id = now.product;
    pad.naxes = SDL_GAMEPAD_AXIS_COUNT;
    pad.axis_mask = (1u << SDL_GAMEPAD_AXIS_COUNT) - 1;
    pad.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    pad.button_mask = now.has;
    pad.name = now.name;
    const SDL_VirtualJoystickTouchpadDesc touchpad{2, {}};
    pad.ntouchpads = now.touchpad;
    pad.touchpads = &touchpad;
    SDL_VirtualJoystickSensorDesc sensors[2];
    for (const auto &[there, kind] : {std::pair{now.gyro, SDL_SENSOR_GYRO}, {now.accelerometer, SDL_SENSOR_ACCEL}})
        if (there)
            sensors[pad.nsensors++] = {kind, 250.0f};
    pad.sensors = sensors;
    pad.userdata = this;
    pad.Update = [](void *self) { static_cast<PadMirror *>(self)->update(); };
    pad.Rumble = [](void *self, Uint16 low, Uint16 high) {
        static_cast<PadMirror *>(self)->from_.rumble = low | std::uint32_t(high) << 16;
        return true;
    };
    if (now.trigger_motors)
        pad.RumbleTriggers = [](void *self, Uint16 left, Uint16 right) {
            static_cast<PadMirror *>(self)->from_.trigger_rumble = left | std::uint32_t(right) << 16;
            return true;
        };
    if (now.light)
        pad.SetLED = [](void *self, Uint8 red, Uint8 green, Uint8 blue) {
            static_cast<PadMirror *>(self)->from_.light = 1u << 24 | std::uint32_t(red) << 16 | std::uint32_t(green) << 8 | blue;
            return true;
        };
    pad.SendEffect = [](void *self, const void *data, int size) {
        Pads &to = static_cast<PadMirror *>(self)->from_;
        if (size <= 0 || std::size_t(size) > sizeof(to.effect))
            return SDL_Unsupported();
        to.effects.fetch_add(1);
        std::memcpy(to.effect, data, std::size_t(size));
        to.effect_size = std::uint32_t(size);
        to.effects.fetch_add(1);
        return true;
    };
    pad.SetSensorsEnabled = [](void *self, bool on) {
        static_cast<PadMirror *>(self)->from_.sensors = on;
        return true;
    };
    last_ = {};
    id_ = SDL_AttachVirtualJoystick(&pad);
    stick_ = id_ ? SDL_OpenJoystick(id_) : nullptr;
    if (!stick_)
        SDL_LogWarn(SDL_LOG_CATEGORY_INPUT, "split screen: no controller for the second player: %s", SDL_GetError());
    last_.has = now.has;
    for (int trigger : {SDL_GAMEPAD_AXIS_LEFT_TRIGGER, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER})
        SDL_SetJoystickVirtualAxis(stick_, trigger, SDL_JOYSTICK_AXIS_MIN); // at rest
}

void PadMirror::detach()
{
    if (stick_)
        SDL_CloseJoystick(stick_);
    if (id_)
        SDL_DetachVirtualJoystick(id_);
    stick_ = nullptr;
    id_ = 0;
}

// SDL asks for the state each time it looks at the controllers.
void PadMirror::update()
{
    PadState now;
    if (!stick_ || !read(now) || now.connection != connection_)
        return;
    int place = 0; // SDL counts the buttons that it has
    for (int b = 0; b < SDL_GAMEPAD_BUTTON_COUNT; ++b)
        if (last_.has >> b & 1)
        {
            if ((now.buttons ^ last_.buttons) >> b & 1)
                SDL_SetJoystickVirtualButton(stick_, place, now.buttons >> b & 1);
            ++place;
        }
    for (int a = 0; a < SDL_GAMEPAD_AXIS_COUNT; ++a)
        if (now.axes[a] != last_.axes[a])
            // A trigger's 0 to 32767 is SDL's whole axis, which it rounds down on the way back.
            SDL_SetJoystickVirtualAxis(stick_, a, a < SDL_GAMEPAD_AXIS_LEFT_TRIGGER ? now.axes[a]
                                                      : Sint16((now.axes[a] * 65535 + 32766) / 32767 + SDL_JOYSTICK_AXIS_MIN));
    for (int f = 0; f < 2 && now.touchpad; ++f)
        if (std::memcmp(&now.fingers[f], &last_.fingers[f], sizeof(now.fingers[f])))
            SDL_SetJoystickVirtualTouchpad(stick_, 0, f, now.fingers[f].down != 0, now.fingers[f].x, now.fingers[f].y, now.fingers[f].pressure);
    if (now.turn_at != last_.turn_at)
        SDL_SendJoystickVirtualSensorData(stick_, SDL_SENSOR_GYRO, now.turn_at, now.turn, 3);
    if (now.pull_at != last_.pull_at)
        SDL_SendJoystickVirtualSensorData(stick_, SDL_SENSOR_ACCEL, now.pull_at, now.pull, 3);
    now.has = last_.has;
    last_ = now;
}

} // namespace bf::split
