// SDK 0.12's drivers and driver modules (rex/driver.h, driver_context.h, driver_registration.h, driver_module.h of
// SDK 0.12), as far as Reborn 0.4.8.7's code uses them, and SDK 0.12's pad driver (rex/hid/pad.h,
// rex/hid/input_driver.h). Task T-0243.
//
// A driver module lists drivers by type and name. SDK 0.12 selects the drivers a setting names (hid.drivers for
// input) from the connected modules. On our layer TitleApp does the same for input only, the one type a module of
// Reborn's gives (dev_pad.cpp): each pad driver it selects is read through an adapter of our input system
// (bf::reborn::wrap_pad_driver), in the order hid.drivers names them.
#pragma once

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "module.h"
#include "result.h"

namespace rex
{

// The graphics family a title needs. Our layer has one renderer; kept for the registration's field.
enum class GraphicsFamily : std::uint8_t
{
    kNone,
    kXenos,
};

enum class DriverType : std::uint8_t
{
    kGraphics,
    kAudio,
    kInput, // a rex::hid::IInputDriver. Several may be selected
    kUI,
};

// What a driver gets at Initialize. Reborn's one driver reads nothing of it, so our layer gives no call here.
REX_DECLARE_INTERFACE(IDriverContext, 2)
};

// The calls every driver has.
class IDriver
{
public:
    virtual ~IDriver() = default;
    // The name a setting selects it by, such as "devpad".
    virtual std::string_view GetName() const = 0;
    // Called once when selected. A failure leaves the driver out (SDK 0.12 fails the system's selection).
    virtual Result<void> Initialize(IDriverContext &context) = 0;
    // Called once at the end.
    virtual void Shutdown() = 0;
};

struct DriverRegistration
{
    DriverType type;
    std::string_view name;
    GraphicsFamily family; // kNone for every type but graphics
    // Makes the driver. Called only when it is selected.
    std::unique_ptr<IDriver> (*create)();
};

// A module that gives drivers.
REX_DECLARE_INTERFACE(IDriverModule, 1)
    virtual std::span<const DriverRegistration> GetDrivers() const = 0;
};

} // namespace rex

namespace rex::hid
{

enum PadButton : std::uint16_t
{
    kPadDPadUp = 0x0001,
    kPadDPadDown = 0x0002,
    kPadDPadLeft = 0x0004,
    kPadDPadRight = 0x0008,
    kPadStart = 0x0010,
    kPadBack = 0x0020,
    kPadLeftThumb = 0x0040,
    kPadRightThumb = 0x0080,
    kPadLeftShoulder = 0x0100,
    kPadRightShoulder = 0x0200,
    kPadGuide = 0x0400,
    kPadA = 0x1000,
    kPadB = 0x2000,
    kPadX = 0x4000,
    kPadY = 0x8000,
};

// A pad's state in host order. The triggers go from 0 to 255.
struct PadState
{
    std::uint16_t buttons = 0;
    std::uint8_t left_trigger = 0;
    std::uint8_t right_trigger = 0;
    std::int16_t thumb_lx = 0;
    std::int16_t thumb_ly = 0;
    std::int16_t thumb_rx = 0;
    std::int16_t thumb_ry = 0;
};

struct PadVibration
{
    std::uint16_t left_motor = 0;  // the low frequency motor
    std::uint16_t right_motor = 0; // the high frequency motor
};

struct PadCapabilities
{
    std::uint8_t subtype = 0x01; // the title's device subtype: 0x01 is a gamepad
    std::uint16_t flags = 0;     // the title's capability bits, such as wireless
    PadState supported;          // the buttons there, and each axis at its full resolution
    PadVibration motors;         // each motor there at its full resolution
};

enum class PadType : std::uint8_t
{
    kUnknown,
    kStandard,
    kX360,
    kXOne,
    kPS3,
    kPS4,
    kPS5,
    kSwitchPro,
    kSwitchJoyCon,
};

struct PadInfo
{
    PadType type = PadType::kUnknown;
    std::uint16_t vendor = 0;
    std::uint16_t product = 0;
};

struct PadDeviceID
{
    std::uint64_t value = 0;
    constexpr bool operator==(const PadDeviceID &) const = default;
};
inline constexpr PadDeviceID kInvalidPadDeviceID{};

struct PadIdentity
{
    std::int32_t xinput_slot = -1;
    std::uint16_t vendor = 0;
    std::uint16_t product = 0;
    std::string serial;
};

struct PadDevice
{
    PadDeviceID id = kInvalidPadDeviceID;
    std::string name;
    PadInfo info;
    PadIdentity identity;
};

// SDK 0.12's pad driver.
class IInputDriver : public IDriver
{
public:
    // Changes whenever a pad comes or goes.
    virtual std::uint64_t GetDeviceRevision() const = 0;
    // Clears out, then lists the pads there.
    virtual void EnumerateDevices(std::vector<PadDevice> &out) = 0;
    // A failure (SDK 0.12: kNotFound) means the pad is gone.
    virtual Result<PadState> GetDeviceState(PadDeviceID id) = 0;
    virtual Result<PadCapabilities> GetDeviceCapabilities(PadDeviceID id) = 0;
    virtual Result<void> SetDeviceVibration(PadDeviceID id, const PadVibration &vibration) = 0;
    // The buttons that went down since the last call. 0 by default: the presses then come from the states.
    virtual std::uint16_t TakeDevicePresses(PadDeviceID id)
    {
        (void)id;
        return 0;
    }
};

} // namespace rex::hid
