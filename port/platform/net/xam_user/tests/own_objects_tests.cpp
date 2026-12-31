// Host tests of our own objects of the XAM users group (task T-0102), without the game:
//
// 1. The listeners on the sync group's real dispatcher (sync_core.cpp): handles of its block, the event state, a
//    thread that waits on a listener and wakes on a broadcast, the close by NtClose, and a closed handle given out
//    again to a listener or to another event.
// 2. The completion of an overlapped call against KernelState::CompleteOverlappedImmediateEx written again.
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <optional>
#include <random>
#include <thread>
#include <utility>
#include <vector>

#include "../notify_core.h"
#include "../notify_sync.h"
#include "../overlapped_core.h"

namespace xu = bf::net::xam_user;
namespace psync = bf::platform::sync;

namespace {

int g_checks = 0;
int g_failed = 0;

void check(bool ok, const char *what, uint64_t a = 0, uint64_t b = 0)
{
    ++g_checks;
    if (!ok && ++g_failed <= 30)
        std::printf("FAIL %s (%llX, %llX)\n", what, (unsigned long long)a, (unsigned long long)b);
}

// 1. The listeners on the sync group's dispatcher.
void sync_listeners()
{
    psync::Dispatcher d;
    xu::NotifyHub hub;
    xu::SyncListeners listeners(hub, d);

    const uint32_t a = listeners.create(0x1, 10);
    check(psync::is_our_handle(a), "handle in the sync block", a);
    psync::Object *ea = d.lookup_handle(a);
    check(ea && ea->kind == psync::Kind::kEvent && ea->manual_reset, "a manual reset event", a);
    check(d.state_of(ea) == 1 && hub.queued(a).size() == 8, "startup notices set it", d.state_of(ea));
    const uint32_t b = listeners.create(0x2, 10);
    psync::Object *eb = d.lookup_handle(b);
    check(eb && d.state_of(eb) == 0, "made not set", b);
    check(listeners.open(a) && listeners.open(b), "open");

    // The state follows the queue.
    uint32_t id = 0, param = 0;
    for (int i = 0; i < 8; ++i)
        check(hub.dequeue(a, 0, &id, &param) == std::optional<bool>(true), "dequeue startup");
    check(d.state_of(ea) == 0, "reset when empty");

    // A thread waits on the listener's handle, as the game would with NtWaitForSingleObjectEx, and a broadcast
    // wakes it.
    std::atomic<uint32_t> status{0xFFFFFFFF};
    psync::HostParker parker;
    std::thread waiter([&] {
        psync::Object *objects[1] = {d.lookup_handle(b)};
        status = d.wait(0x1000, &parker, objects, 1, false, 5000, false);
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    check(status.load() == 0xFFFFFFFF, "waiter blocks");
    hub.broadcast(0x02000001, 7);
    waiter.join();
    check(status.load() == psync::kStatusSuccess, "waiter woken by the broadcast", status.load());
    check(d.state_of(eb) == 1, "manual reset stays set");
    check(hub.dequeue(b, 0, &id, &param) == std::optional<bool>(true) && id == 0x02000001 && param == 7, "taken");
    check(d.state_of(eb) == 0, "reset after the dequeue");

    // NtClose of a listener: the next look forgets it, and nothing touches the handle any more.
    check(d.close_handle(b) == psync::kStatusSuccess, "close");
    hub.broadcast(0x02000002, 1);  // the hub still holds it until the next look: the signal finds no event
    check(!listeners.open(b), "closed listener not open", b);
    check(!hub.has(b) && !hub.dequeue(b, 0, &id, &param).has_value(), "closed listener unknown");

    // The handle given out again to an event of the game: a stale listener never sets it.
    const uint32_t c = listeners.create(0x4, 10);
    psync::Object *ec = d.lookup_handle(c);
    check(d.close_handle(c) == psync::kStatusSuccess, "close c");
    const uint32_t game_event = d.create_event(true, false, std::string());
    check(game_event == c, "handle given again", game_event, c);
    hub.broadcast(0x04000001, 1);
    check(d.state_of(d.lookup_handle(game_event)) == 0, "stale listener leaves the game's event alone");
    check(!listeners.open(c), "stale listener not open");
    check(d.close_handle(game_event) == psync::kStatusSuccess, "close the game's event");
    (void)ec;

    // The handle given out again to a new listener: it starts empty, not with the old one's queue.
    const uint32_t e = listeners.create(0x4, 10);
    hub.broadcast(0x04000003, 3);
    check(d.close_handle(e) == psync::kStatusSuccess, "close e");
    const uint32_t f = listeners.create(0x4, 10);
    check(f == e, "listener handle given again", f, e);
    check(hub.queued(f).empty(), "new listener empty");
    check(d.state_of(d.lookup_handle(f)) == 0, "new listener not set");
    check(listeners.open(f) && listeners.open(a), "both open");
    check(listeners.count() == 2, "a and f held", listeners.count());

    // Many threads: broadcasts against creates and closes.
    std::atomic<bool> stop{false};
    std::thread sender([&] {
        uint32_t n = 0;
        while (!stop) {
            hub.broadcast(0x04000000 | (n & 0xFF), n);
            ++n;
        }
    });
    for (int i = 0; i < 2000; ++i) {
        const uint32_t h = listeners.create(0x4, 10);
        if (i % 3)
            d.close_handle(h);
        listeners.open(h);
    }
    stop = true;
    sender.join();
    check(listeners.count() >= 667, "listeners left open", listeners.count());
}

// 2. The completion of an overlapped call.
namespace ref_complete {

struct Call {
    int kind;  // 1 event, 2 apc
    uint32_t a, b, c, d, e;
    bool operator==(const Call &o) const
    {
        return kind == o.kind && a == o.a && b == o.b && c == o.c && d == o.d && e == o.e;
    }
};

uint32_t load(const uint8_t *p)
{
    return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}
void store(uint8_t *p, uint32_t v)
{
    p[0] = uint8_t(v >> 24);
    p[1] = uint8_t(v >> 16);
    p[2] = uint8_t(v >> 8);
    p[3] = uint8_t(v);
}

// KernelState::CompleteOverlappedImmediateEx and CompleteOverlappedEx, on a pointer from TranslateVirtual.
void CompleteOverlappedImmediateEx(uint8_t *ptr, uint32_t overlapped_ptr, uint32_t result, uint32_t extended_error,
                                   uint32_t length, uint32_t current_thread, std::vector<Call> &calls)
{
    auto p = reinterpret_cast<uint32_t *>(ptr);
    store(reinterpret_cast<uint8_t *>(&p[2]), current_thread);
    store(reinterpret_cast<uint8_t *>(&p[0]), result);
    store(reinterpret_cast<uint8_t *>(&p[6]), extended_error);
    store(reinterpret_cast<uint8_t *>(&p[1]), length);
    const uint32_t event_handle = load(reinterpret_cast<uint8_t *>(&p[3]));
    if (event_handle)
        calls.push_back({1, event_handle, 0, 0, 0, 0});
    if (load(reinterpret_cast<uint8_t *>(&p[4]))) {
        const uint32_t thread_handle = load(reinterpret_cast<uint8_t *>(&p[2]));
        const uint32_t routine = load(reinterpret_cast<uint8_t *>(&p[4]));
        calls.push_back({2, thread_handle, routine, result, length, overlapped_ptr});
    }
}

}  // namespace ref_complete

struct RecordingRuntime final : xu::CompletionRuntime {
    uint32_t thread = 0;
    std::vector<ref_complete::Call> calls;
    uint32_t current_thread_handle() override { return thread; }
    void set_event(uint32_t handle) override { calls.push_back({1, handle, 0, 0, 0, 0}); }
    void queue_apc(uint32_t thread_handle, uint32_t routine, uint32_t result, uint32_t length,
                   uint32_t overlapped) override
    {
        calls.push_back({2, thread_handle, routine, result, length, overlapped});
    }
};

void completions()
{
    std::mt19937 rng(77);
    // Two windows of guest memory: the heap at 0x40000000 and the physical heap at 0xE0000000.
    constexpr uint32_t kSize = 0x4000;
    std::vector<uint8_t> ours_buf(kSize), theirs_buf(kSize);
    for (int round = 0; round < 20000; ++round) {
        const uint32_t window = (rng() % 2) ? 0xE0000000u : 0x40000000u;
        for (size_t i = 0; i < ours_buf.size(); ++i)
            ours_buf[i] = theirs_buf[i] = uint8_t(rng());
        const uint32_t overlapped = window + ((rng() % (kSize - 0x40)) & ~3u);
        // The host pointer of guest address x is buf + (x - window).
        uint8_t *theirs_ptr = theirs_buf.data() + (overlapped - window);
        uint8_t *ours_base = ours_buf.data() - uintptr_t(window);
        if (rng() % 3 == 0)
            ref_complete::store(theirs_ptr + 0xC, 0), ref_complete::store(ours_base + overlapped + 0xC, 0);
        if (rng() % 3 == 0)
            ref_complete::store(theirs_ptr + 0x10, 0), ref_complete::store(ours_base + overlapped + 0x10, 0);
        xu::Completion c;
        c.overlapped = overlapped;
        c.result = (rng() % 2) ? 0 : rng();
        c.extended_error = (rng() % 2) ? c.result : rng();
        c.length = (rng() % 2) ? (c.result ? 0xFFFFFFFFu : 0u) : rng();
        RecordingRuntime rt;
        rt.thread = 0xF8000000u + (rng() % 0x100) * 4;
        std::vector<ref_complete::Call> expected;
        ref_complete::CompleteOverlappedImmediateEx(theirs_ptr, overlapped, c.result, c.extended_error, c.length,
                                                    rt.thread, expected);
        xu::complete_overlapped_now(xu::CompletionMemory{ours_base}, rt, c);
        check(ours_buf == theirs_buf, "overlapped memory", overlapped, round);
        check(rt.calls == expected, "overlapped calls", rt.calls.size(), expected.size());
    }
    // No overlapped: nothing at all.
    RecordingRuntime rt;
    xu::complete_overlapped_now(xu::CompletionMemory{nullptr}, rt, xu::Completion{});
    check(rt.calls.empty(), "no overlapped");
}

}  // namespace

int main()
{
    sync_listeners();
    completions();
    std::printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
