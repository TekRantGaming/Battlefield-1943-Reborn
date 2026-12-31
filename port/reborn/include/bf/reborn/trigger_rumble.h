// Rumble in the triggers of an Xbox controller on Windows. SDL reads such a controller through XInput, which knows the two motors
// in the grips alone. Windows.Gaming.Input knows all four.
#pragma once

#include <cstdint>
#include <memory>

namespace bf::reborn
{

class TriggerRumble
{
public:
    virtual ~TriggerRumble() = default;
    // The four motors, 0 to 65535. The grips' own come along, for the call sets all of them. False when it cannot be done: no
    // Xbox controller there, or more than one, and nothing says which of them the player holds.
    virtual bool set(std::uint16_t low, std::uint16_t high, std::uint16_t left, std::uint16_t right) = 0;
};

// For one thread, which calls it, uses it and lets it go. Null on Linux, where SDL has the triggers itself.
std::unique_ptr<TriggerRumble> xbox_trigger_rumble();

} // namespace bf::reborn
