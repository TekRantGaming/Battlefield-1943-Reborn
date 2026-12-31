// The keystrokes of one pad from its states (bf/reborn/pad_keystrokes.h). Moved out of pads_sdl.cpp unchanged, so the
// pad drivers of SDK 0.12's modules make them the same way. Task T-0243.

#include <bf/reborn/pad_keystrokes.h>
#include <bf/reborn/virtual_key.h>

#include <chrono>

namespace bf::reborn
{
namespace
{

namespace input = rex::input;
using rex::ui::VirtualKey;

constexpr std::int16_t kStickPressed = 0x4E00;
constexpr std::uint8_t kTriggerPressed = 0x1F;
constexpr std::int64_t kRepeatDelayMs = 400;
constexpr std::int64_t kRepeatEveryMs = 100;

// The bits of a keystroke: XInput's 16 buttons, the triggers, then eight ways for each stick.
constexpr VirtualKey kKeys[] = {
    VirtualKey::kXInputPadDpadUp,          VirtualKey::kXInputPadDpadDown,
    VirtualKey::kXInputPadDpadLeft,        VirtualKey::kXInputPadDpadRight,
    VirtualKey::kXInputPadStart,           VirtualKey::kXInputPadBack,
    VirtualKey::kXInputPadLThumbPress,     VirtualKey::kXInputPadRThumbPress,
    VirtualKey::kXInputPadLShoulder,       VirtualKey::kXInputPadRShoulder,
    VirtualKey::kNone, /* guide */         VirtualKey::kNone,
    VirtualKey::kXInputPadA,               VirtualKey::kXInputPadB,
    VirtualKey::kXInputPadX,               VirtualKey::kXInputPadY,
    VirtualKey::kXInputPadLTrigger,        VirtualKey::kXInputPadRTrigger,
    VirtualKey::kXInputPadLThumbUp,        VirtualKey::kXInputPadLThumbDown,
    VirtualKey::kXInputPadLThumbRight,     VirtualKey::kXInputPadLThumbLeft,
    VirtualKey::kXInputPadLThumbUpLeft,    VirtualKey::kXInputPadLThumbUpRight,
    VirtualKey::kXInputPadLThumbDownRight, VirtualKey::kXInputPadLThumbDownLeft,
    VirtualKey::kXInputPadRThumbUp,        VirtualKey::kXInputPadRThumbDown,
    VirtualKey::kXInputPadRThumbRight,     VirtualKey::kXInputPadRThumbLeft,
    VirtualKey::kXInputPadRThumbUpLeft,    VirtualKey::kXInputPadRThumbUpRight,
    VirtualKey::kXInputPadRThumbDownRight, VirtualKey::kXInputPadRThumbDownLeft,
};
constexpr int kKeyCount = static_cast<int>(sizeof(kKeys) / sizeof(kKeys[0]));

std::uint64_t stick_keys(std::int16_t x, std::int16_t y)
{
    bool up = y > kStickPressed;
    bool down = y < ~kStickPressed;
    bool right = x > kStickPressed;
    bool left = x < ~kStickPressed;
    std::uint64_t bits = 0;
    if (up && left)
        bits |= 1u << 4;
    if (up && right)
        bits |= 1u << 5;
    if (down && right)
        bits |= 1u << 6;
    if (down && left)
        bits |= 1u << 7;
    if (bits)
        return bits;
    return (up ? 1u : 0u) | (down ? 2u : 0u) | (right ? 4u : 0u) | (left ? 8u : 0u);
}

std::uint64_t pressed_keys(const input::X_INPUT_GAMEPAD &pad)
{
    std::uint64_t bits = pad.buttons.get();
    bits |= std::uint64_t{pad.left_trigger > kTriggerPressed} << 16;
    bits |= std::uint64_t{pad.right_trigger > kTriggerPressed} << 17;
    bits |= stick_keys(pad.thumb_lx, pad.thumb_ly) << 18;
    bits |= stick_keys(pad.thumb_rx, pad.thumb_ry) << 26;
    return bits;
}

std::int64_t now_ms()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

} // namespace

rex::X_RESULT PadKeystrokes::next(const input::X_INPUT_GAMEPAD &pad, bool active, input::X_INPUT_KEYSTROKE *out)
{
    const std::uint64_t now_pressed = active ? pressed_keys(pad) : 0;
    const std::int64_t now = now_ms();
    if (repeat_ == Repeat::kWaiting && repeat_time_ + kRepeatDelayMs < now)
        repeat_ = Repeat::kRepeating;
    if (repeat_ == Repeat::kRepeating && repeat_time_ + kRepeatEveryMs < now)
    {
        repeat_time_ = now;
        *out = {};
        out->virtual_key = static_cast<std::uint16_t>(kKeys[repeat_key_]);
        out->flags = static_cast<std::uint16_t>(input::X_INPUT_KEYSTROKE_KEYDOWN | input::X_INPUT_KEYSTROKE_REPEAT);
        return X_ERROR_SUCCESS;
    }

    const std::uint64_t changed = now_pressed ^ keys_told_;
    // The releases first, as XInput: up and left goes before left comes.
    for (const bool down : {false, true})
    {
        for (int key = 0; key < kKeyCount; ++key)
        {
            const std::uint64_t bit = std::uint64_t{1} << key;
            if (!(changed & bit) || kKeys[key] == VirtualKey::kNone || ((now_pressed & bit) != 0) != down)
                continue;
            *out = {};
            out->virtual_key = static_cast<std::uint16_t>(kKeys[key]);
            out->flags =
                static_cast<std::uint16_t>(down ? input::X_INPUT_KEYSTROKE_KEYDOWN : input::X_INPUT_KEYSTROKE_KEYUP);
            keys_told_ ^= bit;
            repeat_ = down ? Repeat::kWaiting : Repeat::kIdle;
            if (down)
            {
                repeat_key_ = key;
                repeat_time_ = now;
            }
            return X_ERROR_SUCCESS;
        }
    }
    return X_ERROR_EMPTY;
}

} // namespace bf::reborn
