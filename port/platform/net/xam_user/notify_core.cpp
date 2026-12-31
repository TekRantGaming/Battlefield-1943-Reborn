// Platform net, XAM users group (task T-0102): our notification listeners and their broadcast. See notify_core.h.
#include "notify_core.h"

namespace bf::net::xam_user {

// KernelState::RegisterNotifyListener's startup notices, in its order.
const std::pair<uint32_t, uint32_t> kStartupNotices[8] = {
    {0x09, 1}, {0x09, 0},  // XN_SYS_UI on, off
    {0x0A, 1}, {0x0A, 1},  // XN_SYS_SIGNINCHANGED twice
    {0x12, 0}, {0x12, 0},  // XN_SYS_INPUTDEVICESCHANGED twice
    {0x13, 0}, {0x13, 0},  // XN_SYS_INPUTDEVICECONFIGCHANGED twice
};

void NotifyHub::enqueue(Listener &l, uint32_t id, uint32_t data)
{
    // XNotifyListener::EnqueueNotification: the mask, then the version.
    if ((l.mask & (uint64_t(1) << notification_mask_index(id))) == 0)
        return;
    if (notification_version(id) > l.max_version)
        return;
    l.queue.emplace_back(id, data);
    if (l.signal)
        l.signal->set();
}

NotifyHub::Listener *NotifyHub::find(uint32_t handle)
{
    for (auto &l : listeners_) {
        if (l.handle == handle)
            return &l;
    }
    return nullptr;
}

const NotifyHub::Listener *NotifyHub::find(uint32_t handle) const
{
    for (const auto &l : listeners_) {
        if (l.handle == handle)
            return &l;
    }
    return nullptr;
}

bool NotifyHub::add(uint32_t handle, uint64_t mask, uint32_t max_version, ListenerSignal *signal)
{
    std::lock_guard<std::mutex> guard(lock_);
    if (find(handle))
        return false;
    Listener l;
    l.handle = handle;
    l.mask = mask;
    l.max_version = max_version;
    l.signal = signal;
    // ReXGlue tests the low bit of the mask for the startup notices, then queues them by the usual rule.
    if (!startup_given_ && (mask & 1)) {
        startup_given_ = true;
        for (const auto &[id, data] : kStartupNotices)
            enqueue(l, id, data);
    }
    listeners_.push_back(std::move(l));
    return true;
}

bool NotifyHub::remove(uint32_t handle)
{
    std::lock_guard<std::mutex> guard(lock_);
    for (auto it = listeners_.begin(); it != listeners_.end(); ++it) {
        if (it->handle == handle) {
            listeners_.erase(it);
            return true;
        }
    }
    return false;
}

bool NotifyHub::has(uint32_t handle) const
{
    std::lock_guard<std::mutex> guard(lock_);
    return find(handle) != nullptr;
}

size_t NotifyHub::size() const
{
    std::lock_guard<std::mutex> guard(lock_);
    return listeners_.size();
}

void NotifyHub::broadcast(uint32_t id, uint32_t data)
{
    std::lock_guard<std::mutex> guard(lock_);
    for (auto &l : listeners_)
        enqueue(l, id, data);
}

void NotifyHub::startup_given()
{
    std::lock_guard<std::mutex> guard(lock_);
    startup_given_ = true;
}

bool NotifyHub::startup_was_given() const
{
    std::lock_guard<std::mutex> guard(lock_);
    return startup_given_;
}

std::optional<bool> NotifyHub::dequeue(uint32_t handle, uint32_t match_id, uint32_t *id, uint32_t *param)
{
    std::lock_guard<std::mutex> guard(lock_);
    Listener *l = find(handle);
    if (!l)
        return std::nullopt;
    if (l->queue.empty())
        return false;
    auto it = l->queue.begin();
    if (match_id) {
        while (it != l->queue.end() && it->first != match_id)
            ++it;
        if (it == l->queue.end())
            return false;
    }
    *id = it->first;
    *param = it->second;
    l->queue.erase(it);
    // XNotifyListener resets its wait handle only when a dequeue empties the queue.
    if (l->queue.empty() && l->signal)
        l->signal->reset();
    return true;
}

std::vector<std::pair<uint32_t, uint32_t>> NotifyHub::queued(uint32_t handle) const
{
    std::lock_guard<std::mutex> guard(lock_);
    const Listener *l = find(handle);
    if (!l)
        return {};
    return {l->queue.begin(), l->queue.end()};
}

}  // namespace bf::net::xam_user
