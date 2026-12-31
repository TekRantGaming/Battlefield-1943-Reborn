// Host tests of our notification listeners (task T-0102), without the game.
//
// The reference is ReXGlue's XNotifyListener and the listener list of its KernelState, written again here from
// their sources (`src/system/xnotifylistener.cpp`, `KernelState::RegisterNotifyListener`,
// `UnregisterNotifyListener` and `BroadcastNotification` in `src/system/kernel_state.cpp` of the SDK copy) in
// their own form: the id read through the XNotificationKey bit fields, a vector of pairs, a manual reset wait
// handle. Random sequences of creates, broadcasts, dequeues and closes run through both, and every result, every
// queue and every wait handle state must be equal after each step.
#include <cstdint>
#include <cstdio>
#include <memory>
#include <optional>
#include <random>
#include <utility>
#include <vector>

#include "../notify_core.h"

namespace xu = bf::net::xam_user;

namespace {

int g_checks = 0;
int g_failed = 0;

void check(bool ok, const char *what, uint64_t a = 0, uint64_t b = 0)
{
    ++g_checks;
    if (!ok && ++g_failed <= 20)
        std::printf("FAIL %s (%llX, %llX)\n", what, (unsigned long long)a, (unsigned long long)b);
}

// ReXGlue's form.
namespace ref {

union XNotificationKey {
    uint32_t id;
    struct {
        uint32_t local_id : 16;
        uint32_t version : 9;
        uint32_t mask_index : 6;
        uint32_t : 1;
    };
};

struct XNotifyListener {
    uint32_t handle = 0;
    uint64_t mask_ = 0;
    uint32_t max_version_ = 0;
    bool wait_handle_ = false;  // a manual reset event, false when made
    std::vector<std::pair<uint32_t, uint32_t>> notifications_;

    void EnqueueNotification(uint32_t id, uint32_t data)
    {
        XNotificationKey key;
        key.id = id;
        if ((mask_ & uint64_t(1ULL << key.mask_index)) == 0)
            return;
        if (key.version > max_version_)
            return;
        notifications_.push_back(std::pair<uint32_t, uint32_t>(id, data));
        wait_handle_ = true;
    }
    bool DequeueNotification(uint32_t *out_id, uint32_t *out_data)
    {
        bool dequeued = false;
        if (notifications_.size()) {
            dequeued = true;
            auto it = notifications_.begin();
            *out_id = it->first;
            *out_data = it->second;
            notifications_.erase(it);
            if (!notifications_.size())
                wait_handle_ = false;
        }
        return dequeued;
    }
    bool DequeueNotification(uint32_t id, uint32_t *out_data)
    {
        if (!notifications_.size())
            return false;
        bool dequeued = false;
        for (auto it = notifications_.begin(); it != notifications_.end(); ++it) {
            if (it->first != id)
                continue;
            dequeued = true;
            *out_data = it->second;
            notifications_.erase(it);
            if (!notifications_.size())
                wait_handle_ = false;
            break;
        }
        return dequeued;
    }
};

struct KernelState {
    std::vector<std::shared_ptr<XNotifyListener>> notify_listeners_;
    bool has_notified_startup_ = false;

    void RegisterNotifyListener(const std::shared_ptr<XNotifyListener> &listener)
    {
        notify_listeners_.push_back(listener);
        if (!has_notified_startup_ && listener->mask_ & 0x00000001) {
            has_notified_startup_ = true;
            listener->EnqueueNotification(0x00000009, 1);
            listener->EnqueueNotification(0x00000009, 0);
            listener->EnqueueNotification(0x0000000A, 1);
            listener->EnqueueNotification(0x0000000A, 1);
            listener->EnqueueNotification(0x00000012, 0);
            listener->EnqueueNotification(0x00000012, 0);
            listener->EnqueueNotification(0x00000013, 0);
            listener->EnqueueNotification(0x00000013, 0);
        }
    }
    void UnregisterNotifyListener(uint32_t handle)
    {
        for (auto it = notify_listeners_.begin(); it != notify_listeners_.end(); ++it) {
            if ((*it)->handle == handle) {
                notify_listeners_.erase(it);
                break;
            }
        }
    }
    void BroadcastNotification(uint32_t id, uint32_t data)
    {
        auto snapshot = notify_listeners_;
        for (const auto &l : snapshot)
            l->EnqueueNotification(id, data);
    }
    std::shared_ptr<XNotifyListener> Lookup(uint32_t handle)
    {
        for (const auto &l : notify_listeners_) {
            if (l->handle == handle)
                return l;
        }
        return nullptr;
    }
};

}  // namespace ref

struct TestSignal final : xu::ListenerSignal {
    bool state = false;
    int sets = 0;
    void set() override
    {
        state = true;
        ++sets;
    }
    void reset() override { state = false; }
};

// Ids the game and ReXGlue use, and made up ones over every mask index and versions around the limits.
uint32_t random_id(std::mt19937 &rng)
{
    static const uint32_t known[] = {0x09, 0x0A, 0x11, 0x12, 0x13, 0x0B, 0x02000001, 0x02000002, 0x0200000A,
                                     0x0A000001, 0x0A000002, 0x06000003, 0x0A020001, 0x0A0A0001};
    switch (rng() % 3) {
    case 0:
        return known[rng() % (sizeof(known) / sizeof(known[0]))];
    case 1: {
        const uint32_t index = rng() % 64;
        const uint32_t version = rng() % 13;
        return (index << 25) | (version << 16) | (rng() % 0x20);
    }
    default:
        return rng();
    }
}

uint64_t random_mask(std::mt19937 &rng)
{
    switch (rng() % 4) {
    case 0:
        return 0xFFFFFFFFFFFFFFFFull;
    case 1:
        return uint64_t(rng()) & 0xFFFFFFFFu;  // the low word only, as ReXGlue's hook passes it
    case 2:
        return (uint64_t(1) << (rng() % 64)) | (rng() % 2);
    default:
        return (uint64_t(rng()) << 32) | rng();
    }
}

void compare_listener(xu::NotifyHub &hub, ref::KernelState &ks, uint32_t handle, const TestSignal *signal)
{
    const auto r = ks.Lookup(handle);
    check(hub.has(handle) == bool(r), "listener known", handle, bool(r));
    if (!r)
        return;
    const auto ours = hub.queued(handle);
    check(ours == r->notifications_, "queue", ours.size(), r->notifications_.size());
    check(signal->state == r->wait_handle_, "wait handle", signal->state, r->wait_handle_);
}

void run_sequence(uint32_t seed, int steps, bool rexglue_startup_first)
{
    std::mt19937 rng(seed);
    xu::NotifyHub hub;
    ref::KernelState ks;
    std::vector<std::pair<uint32_t, std::unique_ptr<TestSignal>>> made;
    uint32_t next_handle = 0xF4000000u;
    if (rexglue_startup_first) {
        // Another listener took the startup notices before: ours get none.
        hub.startup_given();
        ks.has_notified_startup_ = true;
    }
    for (int step = 0; step < steps; ++step) {
        const uint32_t op = rng() % 100;
        if (op < 12 || made.empty()) {
            const uint64_t mask = random_mask(rng);
            const uint32_t max_version = rng() % 11;  // the binding clamps the version to 10
            const uint32_t handle = next_handle;
            next_handle += 4;
            auto signal = std::make_unique<TestSignal>();
            check(hub.add(handle, mask, max_version, signal.get()), "add", handle);
            auto l = std::make_shared<ref::XNotifyListener>();
            l->handle = handle;
            l->mask_ = mask;
            l->max_version_ = max_version;
            ks.RegisterNotifyListener(l);
            compare_listener(hub, ks, handle, signal.get());
            check(!hub.add(handle, mask, max_version, nullptr), "add twice", handle);
            made.emplace_back(handle, std::move(signal));
        } else if (op < 50) {
            const uint32_t id = random_id(rng);
            const uint32_t data = (rng() % 4) ? rng() % 3 : rng();
            hub.broadcast(id, data);
            ks.BroadcastNotification(id, data);
        } else if (op < 92) {
            const auto &pick = made[rng() % made.size()];
            const uint32_t handle = (rng() % 20) ? pick.first : pick.first + 2;  // now and then no listener
            const auto r = ks.Lookup(handle);
            uint32_t match = 0;
            if (rng() % 3 == 0) {
                match = random_id(rng);
                if (r && !r->notifications_.empty() && rng() % 2)
                    match = r->notifications_[rng() % r->notifications_.size()].first;
            }
            uint32_t id = 0xDEAD, param = 0xBEEF;
            const auto got = hub.dequeue(handle, match, &id, &param);
            if (!r) {
                check(!got.has_value(), "dequeue no listener", handle);
                continue;
            }
            uint32_t rid = 0xDEAD, rparam = 0xBEEF;
            bool taken;
            if (match) {
                taken = r->DequeueNotification(match, &rparam);
                if (taken)
                    rid = match;
            } else {
                taken = r->DequeueNotification(&rid, &rparam);
            }
            check(got.has_value() && *got == taken, "dequeue result", got.value_or(2), taken);
            if (taken) {
                check(id == rid, "dequeue id", id, rid);
                check(param == rparam, "dequeue param", param, rparam);
            }
            compare_listener(hub, ks, pick.first, pick.second.get());
        } else {
            const size_t i = rng() % made.size();
            const uint32_t handle = made[i].first;
            const bool had = bool(ks.Lookup(handle));
            check(hub.remove(handle) == had, "remove", handle, had);
            ks.UnregisterNotifyListener(handle);
            check(!hub.has(handle), "removed", handle);
        }
        for (const auto &[handle, signal] : made)
            compare_listener(hub, ks, handle, signal.get());
    }
    check(hub.startup_was_given() == ks.has_notified_startup_, "startup flag", hub.startup_was_given(),
          ks.has_notified_startup_);
}

void fixed_cases()
{
    // The first listener with the system bit gets the eight notices; the next one none.
    xu::NotifyHub hub;
    TestSignal a, b, c;
    check(hub.add(0x10, 0x2, 10, &a), "add live");  // no system bit: nothing, and the notices stay for later
    check(hub.queued(0x10).empty() && !a.state, "live listener empty");
    check(hub.add(0x14, 0x1, 10, &b), "add system");
    check(hub.queued(0x14).size() == 8 && b.state, "system listener startup", hub.queued(0x14).size());
    check(hub.add(0x18, 0x1, 10, &c), "add system again");
    check(hub.queued(0x18).empty() && !c.state, "second system listener empty");
    // Version above the listener's maximum: dropped.
    hub.broadcast(0x00010009, 7);
    check(hub.queued(0x14).size() == 9, "version 1 taken at 10");
    xu::NotifyHub low;
    TestSignal d;
    low.startup_given();
    check(low.add(0x20, 0x1, 0, &d), "add version 0");
    low.broadcast(0x00010009, 7);
    check(low.queued(0x20).empty() && !d.state, "version 1 dropped at 0");
    // A dequeue by id leaves the others and keeps the signal while any remain.
    low.broadcast(0x09, 1);
    low.broadcast(0x0A, 2);
    uint32_t id = 0, param = 0;
    check(low.dequeue(0x20, 0x0A, &id, &param) == std::optional<bool>(true) && id == 0x0A && param == 2,
          "dequeue by id");
    check(d.state, "signal kept");
    check(low.dequeue(0x20, 0x0A, &id, &param) == std::optional<bool>(false), "no second 0xA");
    check(low.dequeue(0x20, 0, &id, &param) == std::optional<bool>(true) && id == 0x09 && param == 1, "next");
    check(!d.state, "signal reset when empty");
    check(!low.dequeue(0x24, 0, &id, &param).has_value(), "unknown handle");
    // Mask index 63 is bit 63 of the mask.
    TestSignal e;
    check(low.add(0x28, 0x8000000000000000ull, 10, &e), "add area 63");
    low.broadcast(0x7E000001, 3);
    check(low.queued(0x28).size() == 1 && e.state, "area 63");
}

}  // namespace

int main()
{
    fixed_cases();
    for (uint32_t seed = 1; seed <= 400; ++seed)
        run_sequence(seed, 400, seed % 4 == 0);
    std::printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
