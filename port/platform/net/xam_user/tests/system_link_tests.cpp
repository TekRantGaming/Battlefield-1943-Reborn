// Platform net, XAM users group (task T-0170): host tests of what links it to the system group, without the game
// and without ReXGlue, on Windows and Linux.
//
// 1. The achievement enumerator as an object of the system group: our AchievementList through
//    System::create_other_enumerator and XamEnumerate, against the same list written directly (the bytes ReXGlue's
//    XStaticAchievementEnumerator writes, T-0051's tests). Then the private structure and the close.
// 2. The system group's notices (XamShowSigninUI, the device selector) through a runtime whose broadcast is our
//    hub's, as the program's (port/app/src/bind_xam.cpp): every listener of ours gets them by the hub's rules.

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "xam_system/xam_system_core.h"
#include "xam_user/notify_core.h"
#include "xam_user/xam_user_core.h"

namespace xs = bf::net::xam_system;
namespace xu = bf::net::xam_user;

namespace {

int g_checks = 0;
int g_failed = 0;

void check_true(bool ok, int line, const char *what)
{
    ++g_checks;
    if (!ok) {
        ++g_failed;
        std::printf("FAIL line %d: %s\n", line, what);
    }
}

#define CHECK(...) check_true(bool(__VA_ARGS__), __LINE__, #__VA_ARGS__)

// The achievement list as an enumerator, as port/app/src/bind_xam.cpp has it.
class AchievementEnumerator final : public xs::Enumerator {
public:
    AchievementEnumerator(std::vector<xu::Achievement> items, uint32_t flags, uint32_t items_per_enumerate)
    {
        list_.items = std::move(items);
        list_.flags = flags;
        list_.items_per_enumerate = items_per_enumerate;
    }
    uint32_t write_items(uint32_t buffer_address, uint8_t *buffer, uint32_t *written) override
    {
        std::lock_guard<std::mutex> hold(mutex_);
        return list_.write_items(buffer_address, buffer, written);
    }

private:
    std::mutex mutex_;
    xu::AchievementList list_;
};

constexpr uint32_t kOut = 0x100;
constexpr uint32_t kBuffer = 0x10000;
constexpr uint32_t kOverlapped = 0x2000;
constexpr uint32_t kHeap = 0x80000;

// The system group's runtime as the binding gives it, reduced to what these calls use. The broadcast goes to a
// hub when one is given (bf_xam_user_broadcast), else it is kept.
struct LinkRuntime final : xs::Runtime {
    uint32_t next = kHeap;
    bool heap_full = false;
    std::vector<uint32_t> freed;
    xu::NotifyHub *hub = nullptr;
    std::vector<std::pair<uint32_t, uint32_t>> kept;
    struct Later {
        uint32_t overlapped;
        xs::Work work;
        std::function<void()> pre, post;
    };
    std::vector<Later> later;
    uint32_t slept = 0;

    uint32_t alloc(uint32_t size) override
    {
        if (heap_full)
            return 0;
        const uint32_t at = next;
        next += (size + 0x1F) & ~0x1Fu;
        return at;
    }
    void free(uint32_t address) override { freed.push_back(address); }
    uint64_t xuid() override { return 0xB13EBABEBABEBABEull; }
    uint32_t title_id() override { return 0x454108B4; }
    std::filesystem::path content_root() override { return std::filesystem::path("unused"); }
    uint32_t license_mask() override { return 0; }
    xs::VideoMode video_mode() override { return {1280, 720, 60.0f}; }
    uint32_t execution_info(uint32_t *address) override
    {
        *address = 0;
        return 0;
    }
    std::string module_path() override { return "game:\\default.xex"; }
    uint32_t language() override { return 1; }
    void mount(const std::string &, const std::string &, const std::filesystem::path &) override {}
    void unmount(const std::string &, const std::string &) override {}
    void close_files(const std::string &) override {}
    void complete_now(uint32_t, uint32_t, uint32_t, uint32_t) override {}
    void complete_later(uint32_t o, xs::Work work, std::function<void()> pre, std::function<void()> post) override
    {
        later.push_back({o, std::move(work), std::move(pre), std::move(post)});
    }
    void broadcast(uint32_t id, uint32_t data) override
    {
        if (hub)
            hub->broadcast(id, data);
        else
            kept.emplace_back(id, data);
    }
    void sleep_ms(uint32_t ms) override { slept += ms; }
    std::shared_ptr<xs::Enumerator> other_enumerator(uint32_t) override { return nullptr; }
    bool other_private_enumerator(uint32_t, uint32_t *) override { return false; }
    bool headless() override { return true; }
    bool has_dialogs() override { return false; }
    uint32_t module_stack_size() override { return 0x40000; }
    uint32_t start_task_thread(uint32_t, uint32_t, uint32_t) override { return 0; }
    void terminate_title() override {}
    void exit_process(int) override {}
    void warn(const char *) override {}
    void error(const char *) override {}

    // The dispatch thread's part: the oldest deferred call, with its completion values.
    uint32_t dispatch(uint32_t *extended, uint32_t *length)
    {
        Later l = std::move(later.front());
        later.erase(later.begin());
        if (l.pre)
            l.pre();
        const uint32_t result = l.work(*extended, *length);
        if (l.post)
            l.post();
        return result;
    }
};

struct Fixture {
    std::vector<uint8_t> memory = std::vector<uint8_t>(0x100000, 0xCD);
    LinkRuntime rt;
    xs::System sys{rt};
    xs::Guest g{memory.data()};
};

uint32_t rng_state = 1943;
uint32_t rng()
{
    rng_state = rng_state * 1103515245u + 12345u;
    return rng_state >> 8;
}

std::u16string text(size_t length)
{
    std::u16string out;
    for (size_t i = 0; i < length; ++i)
        out.push_back(char16_t(u'A' + rng() % 26));
    return out;
}

std::vector<xu::Achievement> achievements(size_t count)
{
    std::vector<xu::Achievement> out;
    for (size_t i = 0; i < count; ++i) {
        xu::Achievement a;
        a.id = uint32_t(i + 1);
        a.label = text(rng() % 40);
        a.description = text(rng() % 120);
        a.unachieved = text(rng() % 120);
        a.image_id = rng();
        a.gamerscore = rng() % 100;
        a.flags = rng();
        if (rng() % 2)
            xu::set_unlock_time(a, (uint64_t(rng()) << 32) | rng());
        out.push_back(std::move(a));
    }
    return out;
}

// Every page of a list written straight into the guest buffer, as XamEnumerate gives it to the game.
std::vector<std::vector<uint8_t>> direct_pages(const std::vector<xu::Achievement> &items, uint32_t flags,
                                               uint32_t per)
{
    Fixture f;
    xu::AchievementList list;
    list.items = items;
    list.flags = flags;
    list.items_per_enumerate = per;
    std::vector<std::vector<uint8_t>> pages;
    const size_t page = size_t(per) * xu::achievement_item_size(flags);
    for (;;) {
        f.g.fill(kBuffer, 0xEE, page);
        uint32_t written = 0;
        if (list.write_items(kBuffer, f.g.ptr(kBuffer), &written) != 0)
            break;
        pages.emplace_back(f.g.ptr(kBuffer), f.g.ptr(kBuffer) + page);
        pages.back().push_back(uint8_t(written));
    }
    return pages;
}

void test_achievement_enumerator()
{
    for (uint32_t round = 0; round < 60; ++round) {
        const uint32_t flags = round % 3 == 0 ? 0 : (round % 3 == 1 ? 1 : 0x10007);
        const uint32_t per = 1 + rng() % 25;
        const uint32_t user = rng() % 4;
        const auto items = achievements(round == 0 ? 20 : rng() % 40);
        const auto expect = direct_pages(items, flags, per);

        Fixture f;
        uint32_t handle = 0xAAAAAAAA;
        const xs::EnumeratorInfo info{user, 0xFB, 0xB000A, 0xB000B, 0, per};
        CHECK(f.sys.create_other_enumerator(f.g, info, std::make_shared<AchievementEnumerator>(items, flags, per),
                                            &handle) == 0);
        CHECK(handle == 0xF3000000);
        const uint32_t object = kHeap + xs::object_layout::header_size;
        CHECK(f.g.load32(object) == 0xFB && f.g.load32(object + 4) == 0xB000A && f.g.load32(object + 8) == 0xB000B);
        CHECK(f.g.load32(object + 0xC) == user && f.g.load32(object + 0x10) == per && f.g.load32(object + 0x14) == 0);

        // XamEnumerate, the overlapped form every third page.
        const size_t page = size_t(per) * xu::achievement_item_size(flags);
        std::vector<std::vector<uint8_t>> got;
        for (size_t i = 0; i < expect.size() + 2; ++i) {
            f.g.fill(kBuffer, 0xEE, page);
            uint32_t result, count;
            if (i % 3 == 2) {
                CHECK(f.sys.enumerate(f.g, handle, 0, kBuffer, 0, kOverlapped) == 0x3E5);
                uint32_t extended = 0, length = 0;
                result = f.rt.dispatch(&extended, &length);
                // The result says only that it failed, the extended error why.
                CHECK(result ? result == 0x65B && extended == 0x80070012 : extended == 0);
                if (result)
                    result = extended & 0xFFFF;
                count = length;
            } else {
                f.g.store32(kOut, 0xAAAAAAAA);
                result = f.sys.enumerate(f.g, handle, 0, kBuffer, kOut, 0);
                count = f.g.load32(kOut);
            }
            if (result) {
                CHECK(result == 0x12 && count == 0);
                break;
            }
            got.emplace_back(f.g.ptr(kBuffer), f.g.ptr(kBuffer) + page);
            got.back().push_back(uint8_t(count));
        }
        CHECK(got == expect);
        if (round == 0) {
            size_t total = 0;
            for (const auto &p : got)
                total += p.back();
            CHECK(total == 20);
        }

        // The private structure takes a reference; the second close frees the guest object.
        f.g.store32(kOut, 0);
        CHECK(f.sys.get_private_enum_structure(f.g, handle, kOut) == 0 && f.g.load32(kOut) == object);
        uint32_t status = 1;
        CHECK(f.sys.close_handle(handle, &status) && status == 0 && f.rt.freed.empty());
        CHECK(f.sys.close_handle(handle, &status) && status == 0 && f.rt.freed.size() == 2);
        CHECK(f.sys.open_enumerators() == 0);
        CHECK(f.sys.enumerate(f.g, handle, 0, kBuffer, kOut, 0) == 6);
    }

    // No memory: the status of XEnumerator::Initialize, and no handle.
    Fixture f;
    f.rt.heap_full = true;
    uint32_t handle = 0xAAAAAAAA;
    const xs::EnumeratorInfo info{0, 0xFB, 0xB000A, 0xB000B, 0, 4};
    CHECK(f.sys.create_other_enumerator(f.g, info, std::make_shared<AchievementEnumerator>(achievements(3), 0, 4),
                                        &handle) == 0xC0000017);
    CHECK(handle == 0xAAAAAAAA && f.sys.open_enumerators() == 0);
}

struct Flag final : xu::ListenerSignal {
    bool on = false;
    void set() override { on = true; }
    void reset() override { on = false; }
};

void test_notices_to_the_hub()
{
    using Notes = std::vector<std::pair<uint32_t, uint32_t>>;
    Fixture f;
    xu::NotifyHub hub;
    f.rt.hub = &hub;
    Flag system, other, old_version;
    // The first system listener gets the eight startup notices, as before.
    CHECK(hub.add(0xF4000000, 1, 10, &system));
    CHECK(hub.add(0xF4000004, 2, 10, &other));        // the LIVE area only: none of the system notices
    CHECK(hub.add(0xF4000008, ~uint64_t(0), 0, &old_version));
    const Notes startup = hub.queued(0xF4000000);
    CHECK(startup.size() == 8);

    CHECK(f.sys.show_signin_ui() == 0);
    Notes want = startup;
    want.emplace_back(0xA, 1);
    want.emplace_back(9, 0);
    CHECK(hub.queued(0xF4000000) == want && system.on);
    CHECK(hub.queued(0xF4000004).empty() && !other.on);
    CHECK((hub.queued(0xF4000008) == Notes{{0xA, 1}, {9, 0}}) && old_version.on);
    CHECK(f.rt.kept.empty());

    // The device selector, at once and overlapped: 9 (1) before the work, 9 (0) after it.
    CHECK(f.sys.show_device_selector_ui(f.g, kOut, 0) == 0 && f.g.load32(kOut) == 1);
    want.emplace_back(9, 1);
    want.emplace_back(9, 0);
    CHECK(hub.queued(0xF4000000) == want);
    CHECK(f.sys.show_device_selector_ui(f.g, kOut, kOverlapped) == 0x3E5);
    CHECK(hub.queued(0xF4000000) == want);  // nothing before the dispatch thread runs it
    uint32_t extended = 1, length = 1;
    CHECK(f.rt.dispatch(&extended, &length) == 0 && extended == 0 && length == 0);
    want.emplace_back(9, 1);
    want.emplace_back(9, 0);
    CHECK(hub.queued(0xF4000000) == want);

    // XNotifyGetNext's view: the oldest first, and a dequeue by id.
    uint32_t id = 0, param = 0;
    for (size_t i = 0; i < 8; ++i)
        CHECK(hub.dequeue(0xF4000000, 0, &id, &param) == std::optional<bool>(true));
    CHECK(hub.dequeue(0xF4000000, 0, &id, &param) == std::optional<bool>(true) && id == 0xA && param == 1);
    CHECK(hub.dequeue(0xF4000008, 9, &id, &param) == std::optional<bool>(true) && id == 9 && param == 0);
    CHECK((hub.queued(0xF4000008) == Notes{{0xA, 1}, {9, 1}, {9, 0}, {9, 1}, {9, 0}}));

    // A closed listener gets nothing more.
    CHECK(hub.remove(0xF4000008));
    CHECK(f.sys.show_signin_ui() == 0);
    CHECK(!hub.has(0xF4000008) && hub.size() == 2);
}

}  // namespace

int main()
{
    test_achievement_enumerator();
    test_notices_to_the_hub();
    std::printf("system_link_tests: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
