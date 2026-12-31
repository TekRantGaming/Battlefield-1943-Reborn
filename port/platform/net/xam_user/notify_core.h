// Platform net, XAM users group (task T-0102): the notification listeners of XamNotifyCreateListener as our own
// objects, and the broadcast that fills them. No ReXGlue here. Each listener gets its handle and its wait object (a
// manual reset event of the sync group) from outside.
//
// The rules are ReXGlue's (`src/system/xnotifylistener.cpp` and `KernelState::RegisterNotifyListener`,
// `BroadcastNotification` in `src/system/kernel_state.cpp` of the SDK copy):
// - A notification id holds a mask index (bits 25 to 30) and a version (bits 16 to 24). A listener takes it only
//   when its mask has the bit of that index and the version is not above its maximum version.
// - A broadcast goes to every listener in the order they were made.
// - The first listener made whose mask has bit 0 (the system area) gets eight startup notices, once per process:
//   9 (1), 9 (0), 0xA (1), 0xA (1), 0x12 (0), 0x12 (0), 0x13 (0), 0x13 (0), each by the rule above.
// - The wait object is set when a notification is queued and reset when a dequeue empties the queue. A dequeue
//   with an id takes the first queued notification with that id; a dequeue without one takes the oldest.
#pragma once

#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>
#include <utility>
#include <vector>

#include "xam_user_core.h"

namespace bf::net::xam_user {

// The id's fields, as ReXGlue's XNotificationKey bit fields give them on the host.
constexpr uint32_t notification_mask_index(uint32_t id) { return (id >> 25) & 0x3F; }
constexpr uint32_t notification_version(uint32_t id) { return (id >> 16) & 0x1FF; }

// The wait object of one listener (notify_sync.h: an event of the sync group).
struct ListenerSignal {
    virtual ~ListenerSignal() = default;
    virtual void set() = 0;
    virtual void reset() = 0;
};

class NotifyHub final : public ListenerQueue {
public:
    // Registers a listener under `handle`. `signal` may be null and must outlive the
    // listener. False when the handle is taken already.
    bool add(uint32_t handle, uint64_t mask, uint32_t max_version, ListenerSignal *signal);
    // Forgets the listener (its handle was closed). False when there was none.
    bool remove(uint32_t handle);
    bool has(uint32_t handle) const;
    size_t size() const;

    // Every listener, in the order they were made.
    void broadcast(uint32_t id, uint32_t data);
    // The startup notices were given already (by ReXGlue to a listener of its own, for example), so the next
    // system listener gets none.
    void startup_given();
    bool startup_was_given() const;

    // ListenerQueue: XNotifyGetNext's view of a listener.
    std::optional<bool> dequeue(uint32_t handle, uint32_t match_id, uint32_t *id, uint32_t *param) override;
    // The queue of one listener, oldest first (tests and the log).
    std::vector<std::pair<uint32_t, uint32_t>> queued(uint32_t handle) const;

private:
    struct Listener {
        uint32_t handle = 0;
        uint64_t mask = 0;
        uint32_t max_version = 0;
        ListenerSignal *signal = nullptr;
        std::deque<std::pair<uint32_t, uint32_t>> queue;
    };

    static void enqueue(Listener &l, uint32_t id, uint32_t data);
    Listener *find(uint32_t handle);
    const Listener *find(uint32_t handle) const;

    mutable std::mutex lock_;
    std::vector<Listener> listeners_;  // in the order they were made
    bool startup_given_ = false;
};

// The eight startup notices of KernelState::RegisterNotifyListener, in its order (id, data).
extern const std::pair<uint32_t, uint32_t> kStartupNotices[8];

}  // namespace bf::net::xam_user
