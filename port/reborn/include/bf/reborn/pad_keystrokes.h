// The keystrokes of one pad, made from its states as XInput makes them. Shared by our SDL pads (pads_sdl.cpp) and
// the pad drivers of SDK 0.12's modules (input_module_pads.cpp). Task T-0243 moved it out of pads_sdl.cpp unchanged.
#pragma once

#include <cstdint>

#include "input.h"

namespace bf::reborn
{

// One pad's keystroke state. The releases come first, then the presses ("up and left" goes before "left" comes). A
// key held repeats after 400 ms, then every 100 ms. The guide button gives no keystroke.
class PadKeystrokes
{
public:
    // The next keystroke for the pad's state now. X_ERROR_EMPTY when there is none. When the pad is not active every
    // key counts as up. out must not be null.
    rex::X_RESULT next(const rex::input::X_INPUT_GAMEPAD &pad, bool active, rex::input::X_INPUT_KEYSTROKE *out);

private:
    enum class Repeat
    {
        kIdle,
        kWaiting,
        kRepeating,
    };
    std::uint64_t keys_told_ = 0;
    Repeat repeat_ = Repeat::kIdle;
    int repeat_key_ = 0;
    std::int64_t repeat_time_ = 0;
};

} // namespace bf::reborn
