// SDK 0.12's input system as Reborn's app keeps it (TitleApp::GetInput): it sends the rumble's stop at a switch between
// pad and keys (input_device.cpp).
#pragma once

#include <atomic>
#include <cstdint>

#include "driver.h"
#include "input.h"
#include "result.h"

namespace rex::hid
{

// There from the app's start. The pads are there from the title's load on, and before that nobody has one.
class IInputSystem
{
public:
    static constexpr std::uint32_t kMaxUsers = input::kMaxGuestUsers;

    // An error when the user has no pad.
    Result<void> SetVibration(std::uint32_t user, const PadVibration &motors);

    void attach(system::IInputSystem *input) { input_.store(input, std::memory_order_release); }

private:
    std::atomic<system::IInputSystem *> input_{nullptr};
};

} // namespace rex::hid
