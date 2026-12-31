// Platform net, XAM users group (task T-0102): our listeners as objects of the sync group. notify_sync.h.
#include "notify_sync.h"

#include <string>

namespace bf::net::xam_user {

namespace psync = bf::platform::sync;

// Known gap, the same as the sync group's own entries (its README, "Known gaps"): the object is looked up without
// a reference, so a set racing an NtClose of the same handle on another thread could touch a freed object.
psync::Object *SyncListeners::Signal::object() const
{
    psync::Object *o = d.lookup_handle(handle);
    if (!o || o->serial != serial || o->kind != psync::Kind::kEvent)
        return nullptr;
    return o;
}

void SyncListeners::Signal::set()
{
    if (psync::Object *o = object())
        d.event_set(o);
}

void SyncListeners::Signal::reset()
{
    if (psync::Object *o = object())
        d.event_reset(o);
}

void SyncListeners::forget(uint32_t handle)
{
    // The hub first: once remove returns, no broadcast still holds the signal.
    hub_.remove(handle);
    signals_.erase(handle);
}

uint32_t SyncListeners::create(uint64_t mask, uint32_t max_version)
{
    std::lock_guard<std::mutex> guard(lock_);
    // XNotifyListener::Initialize: a manual reset event, not set.
    const uint32_t handle = d_.create_event(true, false, std::string());
    const psync::Object *o = d_.lookup_handle(handle);
    const uint64_t serial = o ? o->serial : 0;
    // The dispatcher gives a closed handle out again: a listener the hub still holds under it was closed.
    forget(handle);
    auto signal = std::make_unique<Signal>(d_, handle, serial);
    hub_.add(handle, mask, max_version, signal.get());
    signals_[handle] = std::move(signal);
    return handle;
}

bool SyncListeners::open(uint32_t handle)
{
    std::lock_guard<std::mutex> guard(lock_);
    if (!hub_.has(handle))
        return false;
    const auto it = signals_.find(handle);
    if (it != signals_.end() && it->second->object())
        return true;
    forget(handle);
    return false;
}

size_t SyncListeners::count()
{
    std::lock_guard<std::mutex> guard(lock_);
    return signals_.size();
}

}  // namespace bf::net::xam_user
