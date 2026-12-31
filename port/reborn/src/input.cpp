// Who feeds which guest user, and the stand in pad.

#include <bf/reborn/input.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace rex::input
{
namespace
{

constexpr int kStickDeadZone = 7849; // XInput's
constexpr std::uint8_t kTriggerThreshold = 30;
constexpr std::uint32_t kSyntheticOrdinal = UINT32_MAX; // behind every pad, so it takes no user from one

bool past_dead_zone(std::int16_t axis)
{
    return std::abs(static_cast<int>(axis)) >= kStickDeadZone;
}

bool gives_input(const X_INPUT_GAMEPAD &pad)
{
    return static_cast<std::uint16_t>(pad.buttons) || pad.left_trigger >= kTriggerThreshold ||
           pad.right_trigger >= kTriggerThreshold || past_dead_zone(pad.thumb_lx) || past_dead_zone(pad.thumb_ly) ||
           past_dead_zone(pad.thumb_rx) || past_dead_zone(pad.thumb_ry);
}

std::int16_t further(std::int16_t a, std::int16_t b)
{
    return std::abs(static_cast<int>(a)) >= std::abs(static_cast<int>(b)) ? a : b;
}

} // namespace

void MergeInto(X_INPUT_STATE &into, const X_INPUT_STATE &from)
{
    X_INPUT_GAMEPAD &a = into.gamepad;
    const X_INPUT_GAMEPAD &b = from.gamepad;
    a.buttons = static_cast<std::uint16_t>(a.buttons.get() | b.buttons.get());
    a.left_trigger = std::max(a.left_trigger, b.left_trigger);
    a.right_trigger = std::max(a.right_trigger, b.right_trigger);
    a.thumb_lx = further(a.thumb_lx, b.thumb_lx);
    a.thumb_ly = further(a.thumb_ly, b.thumb_ly);
    a.thumb_rx = further(a.thumb_rx, b.thumb_rx);
    a.thumb_ry = further(a.thumb_ry, b.thumb_ry);
}

void SlotAssignment::OnDevicesChanged(const std::vector<DeviceInfo> &devices)
{
    for (auto &user : users_)
        user.clear();
    std::uint32_t lowest = kSyntheticOrdinal;
    for (const DeviceInfo &device : devices)
        if (!device.synthetic)
            lowest = std::min(lowest, device.ordinal);
    for (const DeviceInfo &device : devices)
    {
        if (device.synthetic || device.ordinal == lowest)
            users_[0].push_back(device.id);
        else if (device.ordinal < kMaxGuestUsers)
            users_[device.ordinal].push_back(device.id);
    }
}

void SlotAssignment::DevicesForUser(std::uint32_t user, std::vector<DeviceId> &out) const
{
    out.clear();
    if (user < kMaxGuestUsers)
        out = users_[user];
}

void SharedAssignment::OnDevicesChanged(const std::vector<DeviceInfo> &devices)
{
    first_user_.clear();
    for (const DeviceInfo &device : devices)
        first_user_.push_back(device.id);
}

void SharedAssignment::DevicesForUser(std::uint32_t user, std::vector<DeviceId> &out) const
{
    out.clear();
    if (user == 0)
        out = first_user_;
}

namespace
{
std::mutex g_players_mutex;
InputSystem *g_players = nullptr; // the program's, for bf::reborn::pad_now
} // namespace

void InputSystem::AnswerPadNow()
{
    std::lock_guard lock(g_players_mutex);
    g_players = this;
}

InputSystem::~InputSystem()
{
    std::lock_guard lock(g_players_mutex);
    if (g_players == this)
        g_players = nullptr;
}

bool InputSystem::Now(std::uint32_t user, bool gyro, bf::reborn::PadNow &out)
{
    std::vector<DeviceId> ids;
    std::vector<std::pair<DeviceId, InputDriver *>> devices;
    {
        std::lock_guard lock(mutex_);
        if (!assignment_)
            return false;
        assignment_->DevicesForUser(user, ids);
        for (const DeviceId id : ids)
            for (std::size_t i = 0; i < devices_.size(); ++i)
                if (devices_[i].id == id && !devices_[i].synthetic)
                    devices.push_back({id, owners_[i]});
    }
    bool any = false;
    for (const auto &[id, driver] : devices)
    {
        bf::reborn::PadNow one;
        if (!driver->GetDeviceNow(id, gyro, one))
            continue;
        any = true;
        for (int i = 0; i < 4; ++i)
            if (std::abs(one.sticks[i]) > std::abs(out.sticks[i]))
                out.sticks[i] = one.sticks[i];
        out.moved.yaw += one.moved.yaw;
        out.moved.pitch += one.moved.pitch;
        out.has_gyro = out.has_gyro || one.has_gyro;
    }
    return any;
}

void InputSystem::Shutdown()
{
    std::lock_guard lock(mutex_);
    devices_.clear();
    owners_.clear();
    drivers_.clear();
}

void InputSystem::AddDriver(std::unique_ptr<InputDriver> driver)
{
    std::lock_guard lock(mutex_);
    drivers_.push_back(std::move(driver));
    revisions_.clear();
}

void InputSystem::AttachWindow(rex::ui::Window *window)
{
    window_ = window;
    for (const auto &driver : drivers_)
        driver->OnWindowAvailable(window);
}

void InputSystem::SetActiveCallback(std::function<bool()> callback)
{
    for (const auto &driver : drivers_)
        driver->set_is_active_callback(callback);
}

void InputSystem::SetDeviceAssignment(std::unique_ptr<DeviceAssignment> assignment)
{
    std::lock_guard lock(mutex_);
    assignment_ = std::move(assignment);
    if (assignment_)
        assignment_->OnDevicesChanged(devices_);
    revisions_.clear();
}

// True when no driver has another list of devices than at the last listing. The game reads its four pads many times in
// a frame.
bool InputSystem::devices_stand()
{
    bool same = revisions_.size() == drivers_.size();
    revisions_.resize(drivers_.size());
    for (std::size_t i = 0; i < drivers_.size(); ++i)
    {
        const std::uint64_t now = drivers_[i]->DeviceRevision();
        same = same && now && now == revisions_[i];
        revisions_[i] = now;
    }
    return same;
}

void InputSystem::refresh(std::vector<Connection> &changes)
{
    struct Seen
    {
        DeviceInfo info;
        InputDriver *owner;
        bool placed;
    };
    std::vector<Seen> seen;
    for (const auto &driver : drivers_)
    {
        std::vector<DeviceInfo> found;
        driver->EnumerateDevices(found);
        for (DeviceInfo &info : found)
            seen.push_back({std::move(info), driver.get(), false});
    }

    // A device keeps its number, so a pad pulled out does not renumber the others.
    for (Seen &entry : seen)
    {
        for (const DeviceInfo &old : devices_)
        {
            if (old.id == entry.info.id)
            {
                entry.info.ordinal = old.ordinal;
                entry.placed = true;
            }
        }
    }
    const auto taken = [&](std::uint32_t number) {
        return std::any_of(seen.begin(), seen.end(), [&](const Seen &other) {
            return other.placed && !other.info.synthetic && other.info.ordinal == number;
        });
    };
    // A pad that Windows gave a number keeps it, whatever order the pads are listed in: with a pad of another kind
    // beside it, the one Windows calls the first is the first player's.
    for (Seen &entry : seen)
    {
        const int slot = entry.info.xinput_slot;
        if (entry.placed || entry.info.synthetic || slot < 0 || slot >= static_cast<int>(kMaxGuestUsers) ||
            taken(static_cast<std::uint32_t>(slot)))
            continue;
        entry.info.ordinal = static_cast<std::uint32_t>(slot);
        entry.placed = true;
    }
    for (Seen &entry : seen)
    {
        if (entry.placed)
            continue;
        if (entry.info.synthetic)
        {
            entry.info.ordinal = kSyntheticOrdinal;
        }
        else
        {
            // The lowest free one: a pad put back in comes as a new device.
            std::uint32_t free = 0;
            while (taken(free))
                ++free;
            entry.info.ordinal = free;
        }
        entry.placed = true;
    }
    for (const DeviceInfo &old : devices_)
    {
        if (std::none_of(seen.begin(), seen.end(), [&](const Seen &now) { return now.info.id == old.id; }))
        {
            for (DeviceId &held : in_hand_)
                if (held == old.id)
                    held = DeviceId::kInvalid;
        }
    }
    std::stable_sort(seen.begin(), seen.end(),
                     [](const Seen &a, const Seen &b) { return a.info.ordinal < b.info.ordinal; });
    devices_.clear();
    owners_.clear();
    for (Seen &entry : seen)
    {
        devices_.push_back(std::move(entry.info));
        owners_.push_back(entry.owner);
    }
    assignment_->OnDevicesChanged(devices_);

    std::vector<DeviceId> ids;
    for (std::uint32_t user = 0; user < kMaxGuestUsers; ++user)
    {
        assignment_->DevicesForUser(user, ids);
        const bool now = std::any_of(devices_.begin(), devices_.end(), [&](const DeviceInfo &device) {
            return device.counts && std::find(ids.begin(), ids.end(), device.id) != ids.end();
        });
        if (now == connected_[user])
            continue;
        connected_[user] = now;
        changes.push_back({user, now});
    }
}

std::vector<InputSystem::Routed> InputSystem::route(std::uint32_t user)
{
    std::vector<Routed> out;
    std::vector<Connection> changes;
    {
        std::lock_guard lock(mutex_);
        if (!assignment_)
            return out;
        if (!devices_stand())
            refresh(changes);
        std::vector<DeviceId> ids;
        assignment_->DevicesForUser(user, ids);
        for (const DeviceId id : ids)
            for (std::size_t i = 0; i < devices_.size(); ++i)
                if (devices_[i].id == id)
                {
                    out.push_back({devices_[i], owners_[i]});
                    break;
                }
    }
    for (const Connection &change : changes)
        if (connection_listener_)
            connection_listener_(change.user, change.connected);
    return out;
}

X_RESULT InputSystem::GetCapabilities(std::uint32_t user, std::uint32_t flags, X_INPUT_CAPABILITIES *out)
{
    if (!out)
        return X_ERROR_DEVICE_NOT_CONNECTED;
    const std::vector<Routed> devices = route(user);
    if (devices.empty())
        return X_ERROR_DEVICE_NOT_CONNECTED;
    // The pad in the player's hands, so that the button pictures follow it.
    DeviceId held = DeviceId::kInvalid;
    if (user < kMaxGuestUsers)
    {
        std::lock_guard lock(mutex_);
        held = in_hand_[user];
    }
    const Routed *chosen = &devices.front();
    for (const Routed &device : devices)
        if (device.info.id == held)
            chosen = &device;
    return chosen->driver->GetDeviceCapabilities(chosen->info.id, flags, out);
}

X_RESULT InputSystem::GetState(std::uint32_t user, X_INPUT_STATE *out)
{
    X_INPUT_STATE merged{};
    bool any = false;
    std::vector<DeviceId> from;
    for (const Routed &device : route(user))
    {
        from.push_back(device.info.id);
        X_INPUT_STATE state{};
        if (device.driver->GetDeviceState(device.info.id, &state) != X_ERROR_SUCCESS)
            continue;
        if (user < kMaxGuestUsers && gives_input(state.gamepad))
        {
            std::lock_guard lock(mutex_);
            in_hand_[user] = device.info.id;
        }
        if (any)
            MergeInto(merged, state);
        else
            merged = state;
        any = true;
    }
    if (!any)
        return X_ERROR_DEVICE_NOT_CONNECTED;
    {
        std::lock_guard lock(mutex_);
        Told &told = told_[user]; // only a user below kMaxGuestUsers has a device
        if (std::memcmp(&told.pad, &merged.gamepad, sizeof(told.pad)) != 0 || told.from != from)
        {
            ++told.packet;
            told.pad = merged.gamepad;
            told.from = std::move(from);
        }
        merged.packet_number = told.packet;
    }
    if (out)
        *out = merged;
    return X_ERROR_SUCCESS;
}

X_RESULT InputSystem::SetState(std::uint32_t user, X_INPUT_VIBRATION *vibration)
{
    // Every pad of the user rumbles. Only pads decide the result: the synthetic devices take anything.
    bool pad = false, synthetic = false, rumbled = false;
    X_RESULT failure = X_ERROR_DEVICE_NOT_CONNECTED;
    for (const Routed &device : route(user))
    {
        const X_RESULT result = device.driver->SetDeviceVibration(device.info.id, vibration);
        if (device.info.synthetic)
        {
            synthetic = true;
            continue;
        }
        pad = true;
        if (result == X_ERROR_SUCCESS)
            rumbled = true;
        else
            failure = result;
    }
    if (pad)
        return rumbled ? X_ERROR_SUCCESS : failure;
    return synthetic ? X_ERROR_SUCCESS : X_ERROR_DEVICE_NOT_CONNECTED;
}

X_RESULT InputSystem::GetKeystroke(std::uint32_t user, std::uint32_t flags, X_INPUT_KEYSTROKE *out)
{
    bool connected = false;
    for (const Routed &device : route(user))
    {
        const X_RESULT result = device.driver->GetDeviceKeystroke(device.info.id, flags, out);
        if (result == X_ERROR_SUCCESS)
        {
            if (out)
                out->user_index = static_cast<std::uint8_t>(user);
            return result;
        }
        connected = connected || result != X_ERROR_DEVICE_NOT_CONNECTED;
    }
    return connected ? X_ERROR_EMPTY : X_ERROR_DEVICE_NOT_CONNECTED;
}

} // namespace rex::input

namespace bf::reborn
{

bool pad_now(bool gyro, PadNow &out, std::uint32_t player)
{
    out = {};
    std::lock_guard lock(rex::input::g_players_mutex);
    return rex::input::g_players && rex::input::g_players->Now(player, gyro, out);
}

namespace
{

namespace input = rex::input;

constexpr input::DeviceId kIdlePad = static_cast<input::DeviceId>(0x4E4F5000);

// A pad nobody touches, so that the game does not stop and ask for one.
class IdlePad final : public input::InputDriver
{
public:
    IdlePad() : InputDriver(nullptr, 1) {}

    rex::X_STATUS Setup() override { return X_STATUS_SUCCESS; }

    std::uint64_t DeviceRevision() override { return 1; }

    void EnumerateDevices(std::vector<input::DeviceInfo> &out) override
    {
        input::DeviceInfo info;
        info.id = kIdlePad;
        info.name = "None";
        info.synthetic = true;
        info.counts = false;
        out.push_back(std::move(info));
    }

    rex::X_RESULT GetDeviceState(input::DeviceId id, input::X_INPUT_STATE *out) override
    {
        if (id != kIdlePad)
            return X_ERROR_DEVICE_NOT_CONNECTED;
        if (out)
            *out = {};
        return X_ERROR_SUCCESS;
    }

    rex::X_RESULT GetDeviceCapabilities(input::DeviceId id, std::uint32_t,
                                        input::X_INPUT_CAPABILITIES *out) override
    {
        if (id != kIdlePad)
            return X_ERROR_DEVICE_NOT_CONNECTED;
        if (out)
        {
            *out = {};
            out->type = input::XINPUT_DEVTYPE_GAMEPAD;
            out->sub_type = 1;
            out->gamepad.buttons = 0xFFFF;
            out->gamepad.left_trigger = out->gamepad.right_trigger = 0xFF;
            out->gamepad.thumb_lx = out->gamepad.thumb_ly = 0x7FFF;
            out->gamepad.thumb_rx = out->gamepad.thumb_ry = 0x7FFF;
            out->vibration.left_motor_speed = out->vibration.right_motor_speed = 0xFFFF;
        }
        return X_ERROR_SUCCESS;
    }

    rex::X_RESULT SetDeviceVibration(input::DeviceId id, input::X_INPUT_VIBRATION *) override
    {
        return id == kIdlePad ? X_ERROR_SUCCESS : X_ERROR_DEVICE_NOT_CONNECTED;
    }

    rex::X_RESULT GetDeviceKeystroke(input::DeviceId id, std::uint32_t, input::X_INPUT_KEYSTROKE *) override
    {
        return id == kIdlePad ? X_ERROR_EMPTY : X_ERROR_DEVICE_NOT_CONNECTED;
    }
};

} // namespace

std::unique_ptr<rex::input::InputDriver> create_idle_pad()
{
    return std::make_unique<IdlePad>();
}

} // namespace bf::reborn
