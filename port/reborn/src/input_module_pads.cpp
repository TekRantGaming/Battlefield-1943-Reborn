// A pad driver of SDK 0.12 (bf/reborn/driver.h), read as one of our input system's drivers. Task T-0243.
//
// Reborn 0.4.8.7's developer build gives one such driver, BF_DEV_PAD's scripted pad (dev_pad.cpp), from an app module.
// SDK 0.12's input system reads it for XamInputGetState and GetCapabilities and makes the keystrokes from its states.
// So does this adapter: the packet number goes up by one whenever the state changes (from 1 at the first read, as
// XInput), and the keystrokes come from the states as for our SDL pads (pad_keystrokes.h). The driver is read
// whether or not the window is active, as SDK 0.12 reads a driver; the scripted pad needs no window focus.

#include <bf/reborn/driver.h>
#include <bf/reborn/input.h>
#include <bf/reborn/pad_keystrokes.h>

#include <algorithm>
#include <atomic>
#include <mutex>
#include <utility>

namespace bf::reborn
{
namespace
{

namespace input = rex::input;
namespace hid = rex::hid;

// Our ids for these pads: far from the SDL pads' (counted from 1) and the synthetic devices'. Never used twice.
std::atomic<std::uint64_t> g_next_id{0xD000000000000001ull};

void to_guest(const hid::PadState &from, input::X_INPUT_GAMEPAD &to)
{
    to.buttons = from.buttons;
    to.left_trigger = from.left_trigger;
    to.right_trigger = from.right_trigger;
    to.thumb_lx = from.thumb_lx;
    to.thumb_ly = from.thumb_ly;
    to.thumb_rx = from.thumb_rx;
    to.thumb_ry = from.thumb_ry;
}

bool same(const input::X_INPUT_GAMEPAD &a, const input::X_INPUT_GAMEPAD &b)
{
    return a.buttons.get() == b.buttons.get() && a.left_trigger == b.left_trigger &&
           a.right_trigger == b.right_trigger && a.thumb_lx.get() == b.thumb_lx.get() &&
           a.thumb_ly.get() == b.thumb_ly.get() && a.thumb_rx.get() == b.thumb_rx.get() &&
           a.thumb_ry.get() == b.thumb_ry.get();
}

class ModulePads final : public input::InputDriver
{
public:
    explicit ModulePads(std::unique_ptr<hid::IInputDriver> driver)
        : InputDriver(nullptr, 0), driver_(std::move(driver))
    {
    }

    ~ModulePads() override { driver_->Shutdown(); }

    rex::X_STATUS Setup() override { return X_STATUS_SUCCESS; }

    std::uint64_t DeviceRevision() override { return driver_->GetDeviceRevision(); }

    void EnumerateDevices(std::vector<input::DeviceInfo> &out) override
    {
        std::vector<hid::PadDevice> found;
        driver_->EnumerateDevices(found);
        std::lock_guard lock(mutex_);
        // A pad gone is forgotten; one that comes back is a new device, as our SDL pads do.
        std::erase_if(pads_, [&](const Pad &pad) {
            return std::none_of(found.begin(), found.end(), [&](const hid::PadDevice &d) { return d.id == pad.pad; });
        });
        for (const hid::PadDevice &device : found)
        {
            Pad *pad = by_pad(device.id);
            if (!pad)
            {
                Pad added;
                added.pad = device.id;
                added.id = static_cast<input::DeviceId>(g_next_id.fetch_add(1));
                pads_.push_back(std::move(added));
                pad = &pads_.back();
            }
            input::DeviceInfo info;
            info.id = pad->id;
            info.name = device.name;
            info.guid = device.identity.serial;
            info.xinput_slot = device.identity.xinput_slot;
            out.push_back(std::move(info));
        }
    }

    rex::X_RESULT GetDeviceState(input::DeviceId id, input::X_INPUT_STATE *out) override
    {
        hid::PadDeviceID pad_id;
        if (!pad_of(id, pad_id))
            return X_ERROR_DEVICE_NOT_CONNECTED;
        auto state = driver_->GetDeviceState(pad_id);
        if (!state.has_value())
            return X_ERROR_DEVICE_NOT_CONNECTED;
        std::lock_guard lock(mutex_);
        Pad *pad = by_id(id);
        if (!pad)
            return X_ERROR_DEVICE_NOT_CONNECTED;
        input::X_INPUT_GAMEPAD now{};
        to_guest(*state, now);
        if (pad->first || !same(now, pad->state.gamepad))
        {
            pad->state.packet_number += 1; // one, however much changed
            pad->state.gamepad = now;
            pad->first = false;
        }
        if (out)
            *out = pad->state;
        return X_ERROR_SUCCESS;
    }

    rex::X_RESULT GetDeviceCapabilities(input::DeviceId id, std::uint32_t, input::X_INPUT_CAPABILITIES *out) override
    {
        if (!out)
            return X_ERROR_BAD_ARGUMENTS;
        hid::PadDeviceID pad_id;
        if (!pad_of(id, pad_id))
            return X_ERROR_DEVICE_NOT_CONNECTED;
        auto caps = driver_->GetDeviceCapabilities(pad_id);
        if (!caps.has_value())
            return X_ERROR_DEVICE_NOT_CONNECTED;
        *out = {};
        out->type = input::XINPUT_DEVTYPE_GAMEPAD;
        out->sub_type = caps->subtype;
        out->flags = caps->flags;
        to_guest(caps->supported, out->gamepad);
        out->vibration.left_motor_speed = caps->motors.left_motor;
        out->vibration.right_motor_speed = caps->motors.right_motor;
        return X_ERROR_SUCCESS;
    }

    rex::X_RESULT SetDeviceVibration(input::DeviceId id, input::X_INPUT_VIBRATION *vibration) override
    {
        hid::PadDeviceID pad_id;
        if (!pad_of(id, pad_id))
            return X_ERROR_DEVICE_NOT_CONNECTED;
        if (!vibration)
            return X_ERROR_BAD_ARGUMENTS;
        hid::PadVibration motors;
        motors.left_motor = vibration->left_motor_speed;
        motors.right_motor = vibration->right_motor_speed;
        return driver_->SetDeviceVibration(pad_id, motors).has_value() ? X_ERROR_SUCCESS
                                                                         : X_ERROR_DEVICE_NOT_CONNECTED;
    }

    rex::X_RESULT GetDeviceKeystroke(input::DeviceId id, std::uint32_t, input::X_INPUT_KEYSTROKE *out) override
    {
        if (!out)
            return X_ERROR_BAD_ARGUMENTS;
        std::lock_guard lock(mutex_);
        Pad *pad = by_id(id);
        if (!pad)
            return X_ERROR_DEVICE_NOT_CONNECTED;
        // From the state the game last read, as our SDL pads.
        return pad->keys.next(pad->state.gamepad, true, out);
    }

private:
    struct Pad
    {
        hid::PadDeviceID pad;
        input::DeviceId id = input::DeviceId::kInvalid;
        input::X_INPUT_STATE state{};
        bool first = true; // XInput starts at packet 1
        PadKeystrokes keys;
    };

    Pad *by_pad(hid::PadDeviceID pad)
    {
        for (Pad &entry : pads_)
            if (entry.pad == pad)
                return &entry;
        return nullptr;
    }

    Pad *by_id(input::DeviceId id)
    {
        for (Pad &entry : pads_)
            if (entry.id == id)
                return &entry;
        return nullptr;
    }

    bool pad_of(input::DeviceId id, hid::PadDeviceID &out)
    {
        std::lock_guard lock(mutex_);
        const Pad *pad = by_id(id);
        if (!pad)
            return false;
        out = pad->pad;
        return true;
    }

    std::unique_ptr<hid::IInputDriver> driver_;
    std::mutex mutex_;
    std::vector<Pad> pads_;
};

} // namespace

std::unique_ptr<rex::input::InputDriver> wrap_pad_driver(std::unique_ptr<rex::hid::IInputDriver> driver)
{
    if (!driver)
        return nullptr;
    return std::make_unique<ModulePads>(std::move(driver));
}

} // namespace bf::reborn
