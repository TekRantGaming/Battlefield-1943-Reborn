// Platform net, XAM users group (task T-0102): our notification listeners as objects of the sync group (T-0036).
// No ReXGlue here.
//
// A listener of XamNotifyCreateListener is a manual reset event of the sync group's dispatcher, not set when made,
// as ReXGlue's XNotifyListener holds one. Its handle is the event's handle, in the sync group's block
// 0xF4000000 to 0xF4FFFFFC, so a wait of the game on it goes to the sync group's wait entries. The hub sets the
// event when a notice is queued and resets it when a dequeue empties the queue.
//
// The close. The game closes a listener with NtClose, which the sync group (or ReXGlue, when the threads group is
// off) answers; nothing tells us. So a listener is looked at when it is used: when its handle no longer names the
// same event (the serial number of the dispatcher's objects is never given twice), the guest closed it and the hub
// forgets it.
// The signal looks the same way before each set or reset, so a closed listener never touches an object it does
// not own. ReXGlue keeps a closed listener in its list forever (KernelState holds a reference), but no handle
// reaches it any more, so the game cannot see the difference.
#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <mutex>

#include "notify_core.h"

#include "../../core/sync/sync_core.h"

namespace bf::net::xam_user {

class SyncListeners {
public:
    SyncListeners(NotifyHub &hub, bf::platform::sync::Dispatcher &dispatcher) : hub_(hub), d_(dispatcher) {}

    // A new listener. Returns its handle.
    uint32_t create(uint64_t mask, uint32_t max_version);
    // True when `handle` names an open listener of ours. A listener whose handle was closed is forgotten here.
    bool open(uint32_t handle);
    // Listeners the hub still holds (tests and the log).
    size_t count();

private:
    // The wait object of one listener: the event behind its handle, while the handle still names it.
    struct Signal final : ListenerSignal {
        Signal(bf::platform::sync::Dispatcher &d, uint32_t handle, uint64_t serial)
            : d(d), handle(handle), serial(serial)
        {
        }
        bf::platform::sync::Object *object() const;
        void set() override;
        void reset() override;

        bf::platform::sync::Dispatcher &d;
        uint32_t handle;
        uint64_t serial;  // the dispatcher's number of the event
    };

    void forget(uint32_t handle);

    std::mutex lock_;
    NotifyHub &hub_;
    bf::platform::sync::Dispatcher &d_;
    std::map<uint32_t, std::unique_ptr<Signal>> signals_;
};

}  // namespace bf::net::xam_user
