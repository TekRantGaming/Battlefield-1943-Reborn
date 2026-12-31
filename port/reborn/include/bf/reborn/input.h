// Controllers as the game reads them, and who feeds which of the four guest users.
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "pads_now.h"
#include "types.h"

namespace rex::ui
{
class Window;
}

namespace rex::hid
{
class IInputDriver; // driver.h: a pad driver of SDK 0.12's modules
}

namespace rex::input
{

enum X_INPUT_CAPS
{
    X_INPUT_CAPS_WIRELESS = 0x0002,
    X_INPUT_CAPS_NO_NAVIGATION = 0x0010,
};

enum X_INPUT_DEVTYPE
{
    XINPUT_DEVTYPE_GAMEPAD = 1,
    XINPUT_DEVTYPE_KEYBOARD = 2,
};

enum X_INPUT_GAMEPAD_BUTTON
{
    X_INPUT_GAMEPAD_DPAD_UP = 0x0001,
    X_INPUT_GAMEPAD_DPAD_DOWN = 0x0002,
    X_INPUT_GAMEPAD_DPAD_LEFT = 0x0004,
    X_INPUT_GAMEPAD_DPAD_RIGHT = 0x0008,
    X_INPUT_GAMEPAD_START = 0x0010,
    X_INPUT_GAMEPAD_BACK = 0x0020,
    X_INPUT_GAMEPAD_LEFT_THUMB = 0x0040,
    X_INPUT_GAMEPAD_RIGHT_THUMB = 0x0080,
    X_INPUT_GAMEPAD_LEFT_SHOULDER = 0x0100,
    X_INPUT_GAMEPAD_RIGHT_SHOULDER = 0x0200,
    X_INPUT_GAMEPAD_GUIDE = 0x0400,
    X_INPUT_GAMEPAD_A = 0x1000,
    X_INPUT_GAMEPAD_B = 0x2000,
    X_INPUT_GAMEPAD_X = 0x4000,
    X_INPUT_GAMEPAD_Y = 0x8000,
};

enum X_INPUT_KEYSTROKE_FLAGS
{
    X_INPUT_KEYSTROKE_KEYDOWN = 0x0001,
    X_INPUT_KEYSTROKE_KEYUP = 0x0002,
    X_INPUT_KEYSTROKE_REPEAT = 0x0004,
};

// The guest's layouts.
struct X_INPUT_GAMEPAD
{
    be<std::uint16_t> buttons;
    std::uint8_t left_trigger;
    std::uint8_t right_trigger;
    be<std::int16_t> thumb_lx;
    be<std::int16_t> thumb_ly;
    be<std::int16_t> thumb_rx;
    be<std::int16_t> thumb_ry;
};
static_assert(sizeof(X_INPUT_GAMEPAD) == 12);

struct X_INPUT_STATE
{
    be<std::uint32_t> packet_number;
    X_INPUT_GAMEPAD gamepad;
};
static_assert(sizeof(X_INPUT_STATE) == 16);

struct X_INPUT_VIBRATION
{
    be<std::uint16_t> left_motor_speed;
    be<std::uint16_t> right_motor_speed;
};
static_assert(sizeof(X_INPUT_VIBRATION) == 4);

struct X_INPUT_CAPABILITIES
{
    std::uint8_t type;
    std::uint8_t sub_type;
    be<std::uint16_t> flags;
    X_INPUT_GAMEPAD gamepad;
    X_INPUT_VIBRATION vibration;
};
static_assert(sizeof(X_INPUT_CAPABILITIES) == 20);

struct X_INPUT_KEYSTROKE
{
    be<std::uint16_t> virtual_key;
    be<std::uint16_t> unicode;
    be<std::uint16_t> flags;
    std::uint8_t user_index;
    std::uint8_t hid_code;
};
static_assert(sizeof(X_INPUT_KEYSTROKE) == 8);

inline constexpr std::uint32_t kMaxGuestUsers = 4;

// Never used again in one run.
enum class DeviceId : std::uint64_t
{
    kInvalid = 0,
};

struct DeviceInfo
{
    DeviceId id = DeviceId::kInvalid;
    std::uint32_t ordinal = 0; // the pad's number, given by the InputSystem
    std::string name;
    std::string guid;
    bool synthetic = false; // the keyboard and mouse, or the stand in
    bool counts = true;     // whoever it feeds has a controller. Not so the stand in
    int xinput_slot = -1;   // 0 to 3 for a pad that Windows gave a number (XInput)
};

class InputDriver
{
public:
    virtual ~InputDriver() = default;

    virtual X_STATUS Setup() = 0;
    // Another number whenever EnumerateDevices would answer something else. 0: not known, so it is asked each time.
    virtual std::uint64_t DeviceRevision() { return 0; }
    virtual void EnumerateDevices(std::vector<DeviceInfo> &out) = 0;
    virtual X_RESULT GetDeviceState(DeviceId id, X_INPUT_STATE *out) = 0;
    virtual X_RESULT GetDeviceCapabilities(DeviceId id, std::uint32_t flags, X_INPUT_CAPABILITIES *out) = 0;
    virtual X_RESULT SetDeviceVibration(DeviceId id, X_INPUT_VIBRATION *vibration) = 0;
    virtual X_RESULT GetDeviceKeystroke(DeviceId id, std::uint32_t flags, X_INPUT_KEYSTROKE *out) = 0;
    // The device as it is now, for bf::reborn::pad_now. `gyro`: its motion sensors are wanted.
    virtual bool GetDeviceNow(DeviceId, [[maybe_unused]] bool gyro, bf::reborn::PadNow &) { return false; }
    virtual void OnWindowAvailable(rex::ui::Window *) {}

    void set_is_active_callback(std::function<bool()> callback) { is_active_ = std::move(callback); }

protected:
    InputDriver(rex::ui::Window *window, std::size_t z_order) : window_(window), z_order_(z_order) {}

    rex::ui::Window *window() const { return window_; }
    std::size_t window_z_order() const { return z_order_; }
    bool is_active() const { return !is_active_ || is_active_(); }

private:
    rex::ui::Window *window_;
    std::size_t z_order_;
    std::function<bool()> is_active_;
};

class DeviceAssignment
{
public:
    virtual ~DeviceAssignment() = default;
    virtual void OnDevicesChanged(const std::vector<DeviceInfo> &devices) = 0; // by ordinal
    virtual void DevicesForUser(std::uint32_t user, std::vector<DeviceId> &out) const = 0;
};

// Pad N feeds user N, and the synthetic devices feed user 0, as in SDK 0.12. One thing is ours: with no pad 0 the
// lowest one there feeds user 0, who is the only player. SDK 0.12 leaves such a pad without a player (one that Windows
// calls the second, with nothing in the first place).
class SlotAssignment final : public DeviceAssignment
{
public:
    void OnDevicesChanged(const std::vector<DeviceInfo> &devices) override;
    void DevicesForUser(std::uint32_t user, std::vector<DeviceId> &out) const override;

private:
    std::array<std::vector<DeviceId>, kMaxGuestUsers> users_;
};

// Every device feeds user 0.
class SharedAssignment final : public DeviceAssignment
{
public:
    void OnDevicesChanged(const std::vector<DeviceInfo> &devices) override;
    void DevicesForUser(std::uint32_t user, std::vector<DeviceId> &out) const override;

private:
    std::vector<DeviceId> first_user_;
};

} // namespace rex::input

namespace rex::system
{

// What the four XamInput imports ask.
class IInputSystem
{
public:
    virtual ~IInputSystem() = default;
    virtual X_STATUS Setup() = 0;
    virtual void Shutdown() = 0;

    virtual X_RESULT GetCapabilities(std::uint32_t user, std::uint32_t flags, input::X_INPUT_CAPABILITIES *out) = 0;
    virtual X_RESULT GetState(std::uint32_t user, input::X_INPUT_STATE *out) = 0;
    virtual X_RESULT SetState(std::uint32_t user, input::X_INPUT_VIBRATION *vibration) = 0;
    virtual X_RESULT GetKeystroke(std::uint32_t user, std::uint32_t flags, input::X_INPUT_KEYSTROKE *out) = 0;
    virtual void AttachWindow(rex::ui::Window *window) = 0;
    virtual void SetActiveCallback(std::function<bool()> callback) = 0;
};

} // namespace rex::system

namespace rex::input
{

class InputSystem : public system::IInputSystem
{
public:
    explicit InputSystem(rex::ui::Window *window) : window_(window) {}
    ~InputSystem() override;

    X_STATUS Setup() override { return X_STATUS_SUCCESS; }
    void Shutdown() override;
    rex::ui::Window *window() const { return window_; }

    void AddDriver(std::unique_ptr<InputDriver> driver);
    void AttachWindow(rex::ui::Window *window) override;
    void SetActiveCallback(std::function<bool()> callback) override;
    void SetDeviceAssignment(std::unique_ptr<DeviceAssignment> assignment);

    // Hears of a user who got a first controller or lost the last one (DeviceInfo::counts), on the thread that asked
    // for a pad and without the lock. Set before the first read.
    using ConnectionListener = std::function<void(std::uint32_t user, bool connected)>;
    void SetConnectionListener(ConnectionListener listener) { connection_listener_ = std::move(listener); }

    X_RESULT GetCapabilities(std::uint32_t user, std::uint32_t flags, X_INPUT_CAPABILITIES *out) override;
    X_RESULT GetState(std::uint32_t user, X_INPUT_STATE *out) override;
    X_RESULT SetState(std::uint32_t user, X_INPUT_VIBRATION *vibration) override;
    X_RESULT GetKeystroke(std::uint32_t user, std::uint32_t flags, X_INPUT_KEYSTROKE *out) override;
    void AnswerPadNow(); // this one is the program's
    // bf::reborn::pad_now for one player. No device is looked for: that is the game's own reads' part.
    bool Now(std::uint32_t user, bool gyro, bf::reborn::PadNow &out);

private:
    // The devices of one user and their drivers, taken under the lock. The drivers are called without it.
    struct Routed
    {
        DeviceInfo info;
        InputDriver *driver;
    };
    struct Connection
    {
        std::uint32_t user;
        bool connected;
    };
    std::vector<Routed> route(std::uint32_t user);
    bool devices_stand();
    void refresh(std::vector<Connection> &changes);

    rex::ui::Window *window_;
    std::mutex mutex_;
    std::vector<std::unique_ptr<InputDriver>> drivers_;
    std::unique_ptr<DeviceAssignment> assignment_;
    std::vector<DeviceInfo> devices_;
    std::vector<InputDriver *> owners_;
    std::array<DeviceId, kMaxGuestUsers> in_hand_{}; // the last device that gave real input
    ConnectionListener connection_listener_;
    std::vector<std::uint64_t> revisions_; // the drivers', at the last listing
    std::array<bool, kMaxGuestUsers> connected_{};

    // What the game was last told of each user: the packet number goes up by one when it changes.
    struct Told
    {
        std::uint32_t packet = 0;
        X_INPUT_GAMEPAD pad{};
        std::vector<DeviceId> from;
    };
    std::array<Told, kMaxGuestUsers> told_;
};

// The pad drivers hid.drivers names, in its order (SDK 0.12's setting: names separated by commas, empty names, none
// and repeats skipped). sdl3 is our SDL pads, and so is xinput, which SDL reads too. Any other name is asked of
// find: a driver of an app module (TitleApp), or null when none has that name, which is logged and skipped as SDK
// 0.12 does. Then the keyboard and mouse, and a stand in so that the game always sees a pad. In tool mode only the
// stand in. shared_pads (hid.shared_pads): every pad feeds user 0.
using FindPadDriver = std::function<std::unique_ptr<InputDriver>(std::string_view name)>;
std::unique_ptr<InputSystem> CreateInputSystem(bool tool_mode, std::string_view drivers, bool shared_pads,
                                               const FindPadDriver &find);

// The larger of each, and the newer packet.
void MergeInto(X_INPUT_STATE &into, const X_INPUT_STATE &from);

} // namespace rex::input

namespace bf::reborn
{
std::unique_ptr<rex::input::InputDriver> create_idle_pad(); // the stand in
std::unique_ptr<rex::input::InputDriver> create_sdl_pads(); // pads_sdl.cpp
// A pad driver of SDK 0.12 read as one of ours (input_module_pads.cpp). Its Shutdown is called when ours ends.
std::unique_ptr<rex::input::InputDriver> wrap_pad_driver(std::unique_ptr<rex::hid::IInputDriver> driver);
// What the three XamInput imports ask (input_imports.cpp). Null: no pad is there.
void set_game_input(rex::system::IInputSystem *input);
} // namespace bf::reborn
