// Host tests of the XNet and online messages group (task T-0050), without the game. Each check states the
// Reborn 0.4.8 or ReXGlue behaviour it holds the code to. Run: python -I port/platform/net/xnet/tests/run.py
//
// With BF_HAVE_REXGLUE_APPS the runner has read ReXGlue's xgi_app.cpp and xlivebase_app.cpp of the private SDK
// copy into rexglue_apps.inc (every case of their switch and the result it returns), and every one is compared
// with our tables.

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <thread>
#include <vector>

#include "../../common/guest.h"
#include "../online_config.h"
#include "../xmsg_apps.h"
#include "../xnet_core.h"

namespace {

int g_checks = 0;
int g_failures = 0;

void check(bool ok, const char *what, int line)
{
    ++g_checks;
    if (!ok) {
        ++g_failures;
        std::printf("FAIL line %d: %s\n", line, what);
    }
}

#define CHECK(x) check((x), #x, __LINE__)

using namespace bf::net;
using namespace bf::net::xnet;

// A small guest memory: guest address 0 is the start of the vector.
struct Guest {
    std::vector<uint8_t> bytes = std::vector<uint8_t>(0x20000, 0);
    uint8_t *base() { return bytes.data(); }
    uint32_t load(uint32_t a) { return load_be32(base(), a); }
    void store(uint32_t a, uint32_t v) { store_be32(base(), a, v); }
};

// What the runtime saw.
struct FakeRuntime final : Runtime {
    std::map<std::pair<uint32_t, uint32_t>, uint32_t> app_answers;  // (app, message) -> result
    std::vector<std::vector<uint32_t>> dispatched;
    std::vector<uint32_t> events_set, events_waited, last_errors, freed;
    std::vector<std::vector<uint32_t>> apcs;
    std::vector<std::string> logs;
    uint32_t thread_handle = 0xF8000123u;
    uint32_t next_alloc = 0x10000;
    std::vector<uint32_t> allocs;
    std::mutex mutex;

    uint32_t app_dispatch(uint32_t app, uint32_t message, uint32_t buffer, uint32_t length) override
    {
        std::lock_guard lock(mutex);
        dispatched.push_back({app, message, buffer, length});
        if (app != 0xFA && app != 0xFB && app != 0xFC && app != 0xFE)
            return result::e_notfound;
        auto it = app_answers.find({app, message});
        return it == app_answers.end() ? result::e_fail : it->second;
    }
    uint32_t current_thread_handle() override { return thread_handle; }
    void set_event(uint32_t h) override
    {
        std::lock_guard lock(mutex);
        events_set.push_back(h);
    }
    void wait_event(uint32_t h) override { events_waited.push_back(h); }
    void queue_apc(uint32_t t, uint32_t r, uint32_t a1, uint32_t a2, uint32_t a3) override
    {
        apcs.push_back({t, r, a1, a2, a3});
    }
    void set_last_error(uint32_t c) override
    {
        std::lock_guard lock(mutex);
        last_errors.push_back(c);
    }
    uint32_t system_heap_alloc(uint32_t size) override
    {
        allocs.push_back(size);
        const uint32_t a = next_alloc;
        next_alloc += (size + 0x1F) & ~0x1Fu;
        return a;
    }
    void system_heap_free(uint32_t a) override { freed.push_back(a); }
    void log(LogLevel, const char *text) override
    {
        std::lock_guard lock(mutex);
        logs.push_back(text);
    }
    std::vector<uint32_t> sleeps;  // sleep_unless_main_thread
    void sleep_unless_main_thread(uint32_t ms) override
    {
        std::lock_guard lock(mutex);
        sleeps.push_back(ms);
    }
    int count_log(const char *needle)
    {
        int n = 0;
        for (const auto &l : logs)
            n += l.find(needle) != std::string::npos;
        return n;
    }
};

// The environment of the tests.
std::map<std::string, std::string> g_env;
const char *fake_getenv(const char *name)
{
    auto it = g_env.find(name);
    return it == g_env.end() ? nullptr : it->second.c_str();
}
std::string g_setting = "127.0.0.1";
std::string fake_setting() { return g_setting; }
int g_resolves = 0;
bool fake_resolve(const std::string &name, uint32_t *host)
{
    ++g_resolves;
    if (name == "backend.test") {
        *host = 0x0A000005u;
        return true;
    }
    return false;
}
std::vector<std::string> g_online_logs;
void fake_log(bool info, const std::string &text) { g_online_logs.push_back((info ? "I " : "W ") + text); }

// ---------------------------------------------------------------------------------------------------------------

void test_online_config()
{
    uint32_t h = 0;
    // online_services.cpp OnlineHost: sscanf("%u.%u.%u.%u") == 4 and each part below 256.
    CHECK(OnlineConfig::parse_dotted("1.2.3.4", &h) && h == 0x01020304u);
    CHECK(OnlineConfig::parse_dotted("127.0.0.1", &h) && h == 0x7F000001u);
    CHECK(OnlineConfig::parse_dotted("10.0.0.5:18250", &h) && h == 0x0A000005u);  // the rest is ignored by sscanf
    CHECK(OnlineConfig::parse_dotted(" 1.2.3.4", &h) && h == 0x01020304u);        // %u skips white space
    CHECK(!OnlineConfig::parse_dotted("256.1.1.1", &h));
    CHECK(!OnlineConfig::parse_dotted("1.2.3", &h));
    CHECK(!OnlineConfig::parse_dotted("backend.test", &h));
    CHECK(!OnlineConfig::parse_dotted("", &h));
    CHECK(!OnlineConfig::parse_dotted("-1.2.3.4", &h));  // %u takes the sign; the huge number fails the test

    {  // the setting
        g_env.clear();
        g_setting = "192.168.1.20";
        OnlineConfig c(&fake_setting, &fake_getenv, &fake_resolve, &fake_log);
        CHECK(c.host() == 0xC0A80114u);
    }
    {  // BF_ONLINE_HOST wins when set and not empty
        g_env = {{"BF_ONLINE_HOST", "127.0.0.5"}};
        OnlineConfig c(&fake_setting, &fake_getenv, &fake_resolve, &fake_log);
        CHECK(c.host() == 0x7F000005u);
        g_env = {{"BF_ONLINE_HOST", ""}};
        OnlineConfig d(&fake_setting, &fake_getenv, &fake_resolve, &fake_log);
        CHECK(d.host() == 0xC0A80114u);
    }
    {  // a name: looked up once, logged; later changes are not seen (resolved once)
        g_env = {{"BF_ONLINE_HOST", "backend.test"}};
        g_resolves = 0;
        g_online_logs.clear();
        OnlineConfig c(&fake_setting, &fake_getenv, &fake_resolve, &fake_log);
        CHECK(c.host() == 0x0A000005u);
        g_env = {{"BF_ONLINE_HOST", "1.1.1.1"}};
        CHECK(c.host() == 0x0A000005u);
        CHECK(g_resolves == 1);
        CHECK(g_online_logs.size() == 1 && g_online_logs[0] == "I BF online: the main backend backend.test is 10.0.0.5");
    }
    {  // not found, and empty: 127.0.0.1 with a warning
        g_env = {{"BF_ONLINE_HOST", "nowhere.test"}};
        g_online_logs.clear();
        OnlineConfig c(&fake_setting, &fake_getenv, &fake_resolve, &fake_log);
        CHECK(c.host() == 0x7F000001u);
        CHECK(g_online_logs.size() == 1 && g_online_logs[0][0] == 'W');
        g_env.clear();
        g_setting = "";
        g_resolves = 0;
        OnlineConfig d(&fake_setting, &fake_getenv, &fake_resolve, &fake_log);
        CHECK(d.host() == 0x7F000001u);
        CHECK(g_resolves == 0);  // an empty name is not looked up
        g_setting = "127.0.0.1";
    }
    {  // ports: BF_ONLINE_PORT_<id> first, then BF_ONLINE_PORT, read at every call, strtoul base 0, 16 bits
        OnlineConfig c(&fake_setting, &fake_getenv, &fake_resolve, &fake_log);
        g_env.clear();
        CHECK(c.port(0x45410004) == 0);
        g_env = {{"BF_ONLINE_PORT", "18390"}};
        CHECK(c.port(0x45410004) == 18390);
        g_env = {{"BF_ONLINE_PORT", "18390"}, {"BF_ONLINE_PORT_45410004", "0x4000"}};
        CHECK(c.port(0x45410004) == 0x4000);
        CHECK(c.port(0x45410805) == 18390);
        g_env = {{"BF_ONLINE_PORT", "70000"}};
        CHECK(c.port(1) == uint16_t(70000));
        g_env = {{"BF_ONLINE_PORT", ""}, {"BF_ONLINE_PORT_00000001", ""}};
        CHECK(c.port(1) == 0);
        g_env = {{"BF_ONLINE_PORT_ABCDEF01", "7"}};
        CHECK(c.port(0xABCDEF01) == 7);  // the id in upper case hex
        g_env.clear();
    }
}

struct Fixture {
    Guest g;
    FakeRuntime rt;
    OnlineConfig online{&fake_setting, &fake_getenv, &fake_resolve, &fake_log};
    XnetGroup group{rt, online};
};

void test_xnet_basics()
{
    Fixture f;
    uint8_t *b = f.g.base();
    // XNetStartup keeps the 13 parameter bytes; a null pointer keeps the old ones.
    for (int i = 0; i < 16; ++i)
        b[0x100 + i] = uint8_t(i + 13);
    CHECK(f.group.xnet_startup(b, 0x100) == 0);
    uint8_t p[13];
    f.group.startup_params(p);
    CHECK(p[0] == 13 && p[12] == 25);
    CHECK(f.group.xnet_startup(b, 0) == 0);
    f.group.startup_params(p);
    CHECK(p[0] == 13);
    CHECK(f.group.xnet_cleanup() == 0);

    // XNetRandom: the bytes 0xBB, exactly `length` of them.
    std::memset(b + 0x200, 0x11, 64);
    CHECK(f.group.xnet_random(b, 0x204, 20) == 0);
    CHECK(b[0x203] == 0x11 && b[0x204] == 0xBB && b[0x217] == 0xBB && b[0x218] == 0x11);
    CHECK(f.group.xnet_random(b, 0, 0) == 0);

    // Reborn: XNetConnect made at once (logged once per address), the status connected.
    CHECK(f.group.xnet_connect(0x7F000002u) == 0);
    CHECK(f.group.xnet_connect(0x7F000002u) == 0);
    CHECK(f.rt.count_log("secure connection to 127.0.0.2 answered as made") == 1);
    CHECK(f.group.xnet_get_connect_status(0x7F000002u) == 2);

    // XNetQosListen fails as ReXGlue's.
    CHECK(f.group.xnet_qos_listen() == 0x65Bu);
}

void test_secure_address()
{
    Fixture f;
    uint8_t *b = f.g.base();
    // Reborn: the XNADDR's own address is the address, and the reverse lookup gives back the XNADDR and key id.
    for (uint32_t i = 0; i < 36; ++i)
        b[0x300 + i] = uint8_t(0x40 + i);
    b[0x300] = 127, b[0x301] = 0, b[0x302] = 0, b[0x303] = 2;
    for (uint32_t i = 0; i < 8; ++i)
        b[0x340 + i] = uint8_t(0xA0 + i);
    CHECK(f.group.xnet_xnaddr_to_inaddr(b, 0x300, 0x340, 0x360) == 0);
    CHECK(f.g.load(0x360) == 0x7F000002u);
    CHECK(f.rt.count_log("secure address 127.0.0.2 used as is") == 1);
    CHECK(f.group.xnet_xnaddr_to_inaddr(b, 0, 0x340, 0x360) == 0x80070057u);
    CHECK(f.group.xnet_xnaddr_to_inaddr(b, 0x300, 0x340, 0) == 0x80070057u);
    CHECK(f.group.xnet_inaddr_to_xnaddr(b, 0x7F000002u, 0x400, 0x440) == 0);
    CHECK(std::memcmp(b + 0x400, b + 0x300, 36) == 0 && std::memcmp(b + 0x440, b + 0x340, 8) == 0);
    CHECK(f.group.xnet_inaddr_to_xnaddr(b, 0x7F000009u, 0x400, 0x440) == 0x80070057u);

    // Many threads at once.
    std::vector<std::thread> threads;
    std::atomic<int> bad{0};
    for (int t = 0; t < 8; ++t) {
        threads.emplace_back([&, t] {
            for (int i = 0; i < 500; ++i) {
                const uint32_t x = 0x1000 + uint32_t(t) * 0x100;
                uint8_t *p = b + x;
                p[0] = 10, p[1] = uint8_t(t), p[2] = uint8_t(i >> 8), p[3] = uint8_t(i);
                if (f.group.xnet_xnaddr_to_inaddr(b, x, 0, x + 0x40) != 0)
                    ++bad;
                if (f.group.xnet_inaddr_to_xnaddr(b, load_be32(b, x), x + 0x50, 0) != 0)
                    ++bad;
            }
        });
    }
    for (auto &th : threads)
        th.join();
    CHECK(bad == 0);
}

void test_dns_qos()
{
    Fixture f;
    uint8_t *b = f.g.base();
    // XNetDnsLookup: a 40 byte block with status 1, its address in *pdns, the event set, result 0.
    std::memset(b + 0x10000, 0x55, 64);
    CHECK(f.group.xnet_dns_lookup(b, 0x500, 0xF8000040u, 0x600) == 0);
    CHECK(f.rt.allocs.size() == 1 && f.rt.allocs[0] == 40);
    CHECK(f.g.load(0x600) == 0x10000 && f.g.load(0x10000) == 1);
    CHECK(f.rt.events_set.size() == 1 && f.rt.events_set[0] == 0xF8000040u);
    // No pointer: no block; no event: none set.
    CHECK(f.group.xnet_dns_lookup(b, 0x500, 0, 0) == 0);
    CHECK(f.rt.allocs.size() == 1 && f.rt.events_set.size() == 1);
    // XNetDnsRelease: null is X_STATUS_INVALID_PARAMETER; else the block is freed.
    CHECK(f.group.xnet_dns_release(0) == 0xC000000Du);
    CHECK(f.group.xnet_dns_release(0x10000) == 0);
    CHECK(f.rt.freed.size() == 1 && f.rt.freed[0] == 0x10000);

    // XNetQosServiceLookup: a 32 byte block with both counts 0.
    f.g.store(0x10020, 0x12345678);
    f.g.store(0x10024, 0x12345678);
    CHECK(f.group.xnet_qos_service_lookup(b, 0, 0xF8000044u, 0x610) == 0);
    CHECK(f.rt.allocs.size() == 2 && f.rt.allocs[1] == 32);
    CHECK(f.g.load(0x610) == 0x10040);
    CHECK(f.g.load(0x10040) == 0 && f.g.load(0x10044) == 0);
    CHECK(f.rt.events_set.size() == 2 && f.rt.events_set[1] == 0xF8000044u);
    CHECK(f.group.xnet_qos_release(0) == 0xC000000Du);
    CHECK(f.group.xnet_qos_release(0x10040) == 0);
    CHECK(f.rt.freed.size() == 2 && f.rt.freed[1] == 0x10040);
}

void test_sessions()
{
    Fixture f;
    uint8_t *b = f.g.base();
    CHECK(f.group.session_create_handle(b, 0x700) == 0 && f.g.load(0x700) == 0xCAFEDEADu);
    CHECK(f.group.session_ref_obj_by_handle(b, 0xCAFEDEADu, 0x704) == 0 && f.g.load(0x704) == 0xDEADF00Du);
    CHECK(f.group.session_ref_obj_by_handle(b, 0x12345678u, 0x708) == 0 && f.g.load(0x708) == 0xDEADF00Du);
}

void test_in_process_call()
{
    Fixture f;
    uint8_t *b = f.g.base();
    Answered who = Answered::runtime;
    g_env = {{"BF_ONLINE_PORT_45410004", "18300"}};
    g_setting = "127.0.0.1";
    // Reborn: XOnlineGetServiceInfo gives the service at the backend.
    std::memset(b + 0x800, 0xEE, 16);
    CHECK(f.group.xmsg_in_process_call(b, 0xFC, 0x58007, 0x45410004, 0x800, &who) == 0 && who == Answered::ours);
    CHECK(f.g.load(0x800) == 0x45410004u && f.g.load(0x804) == 0x7F000001u);
    CHECK(load_be16(b, 0x808) == 18300 && load_be16(b, 0x80A) == 0 && b[0x80C] == 0xEE);
    CHECK(f.rt.count_log("service 45410004 is at 127.0.0.1 port 18300") == 1);
    // Without the info pointer Reborn hands it on: ReXGlue's app says not logged on.
    CHECK(f.group.xmsg_in_process_call(b, 0xFC, 0x58007, 0x45410004, 0, &who) == 0x80151802u);
    CHECK(who == Answered::ours);
    // Reborn: the logon result and the NAT type.
    CHECK(f.group.xmsg_in_process_call(b, 0xFC, 0x58003, 0, 0, &who) == 0x001510F0u);
    f.g.store(0x810, 7);
    CHECK(f.group.xmsg_in_process_call(b, 0xFC, 0x58006, 0x810, 0, &who) == 0 && f.g.load(0x810) == 1);
    // ReXGlue's XLive base answers.
    f.g.store(0x814, 0);
    CHECK(f.group.xmsg_in_process_call(b, 0xFC, 0x58004, 0x814, 4, &who) == 0 && f.g.load(0x814) == 1);
    CHECK(f.group.xmsg_in_process_call(b, 0xFC, 0x58020, 0x814, 0x818, &who) == 0x80004005u);
    CHECK(f.group.xmsg_in_process_call(b, 0xFC, 0x58046, 0, 0, &who) == 0);
    CHECK(f.group.xmsg_in_process_call(b, 0xFC, 0x5000E, 0, 0, &who) == 0x80004005u && who == Answered::ours);
    CHECK(f.group.xmsg_in_process_call(b, 0xFC, 0x5000E, 0, 0, &who) == 0x80004005u);
    CHECK(f.rt.count_log("app 000000FC has no message 0005000E") == 1);
    // Other apps go to the runtime's app manager. As in ReXGlue, an unknown app (X_E_NOTFOUND) is not logged, and
    // an app that answers X_ERROR_NOT_FOUND (0x490) is.
    f.rt.app_answers[{0xFE, 0x7001B}] = 0;
    CHECK(f.group.xmsg_in_process_call(b, 0xFE, 0x7001B, 1, 2, &who) == 0 && who == Answered::runtime);
    CHECK(f.rt.dispatched.size() == 1 && f.rt.dispatched[0] == std::vector<uint32_t>({0xFE, 0x7001B, 1, 2}));
    CHECK(f.group.xmsg_in_process_call(b, 0x99, 1, 0, 0, &who) == 0x80070490u && who == Answered::runtime);
    CHECK(f.rt.count_log("XMsgInProcessCall: app 00000099 undefined") == 0);
    f.rt.app_answers[{0xFE, 0x70099}] = 0x490u;
    CHECK(f.group.xmsg_in_process_call(b, 0xFE, 0x70099, 0, 0, &who) == 0x490u && who == Answered::runtime);
    CHECK(f.rt.count_log("XMsgInProcessCall: app 000000FE undefined") == 1);
    CHECK(f.rt.last_errors.empty());  // InProcessCall never sets the last error
    g_env.clear();
}

void test_xgi_messages()
{
    Fixture f;
    uint8_t *b = f.g.base();
    Answered who = Answered::runtime;
    // The messages Reborn's traces show (docs/platform-net.md): all succeed and write nothing.
    std::vector<uint8_t> before(f.g.bytes);
    for (uint32_t m : {0x000B0006u, 0x000B0010u, 0x000B0011u, 0x000B0012u, 0x000B0018u}) {
        CHECK(f.group.app_message(b, 0xFB, m, 0x900, 28, &who) == 0 && who == Answered::ours);
    }
    CHECK(f.g.bytes == before);
    CHECK(f.group.app_message(b, 0xFB, 0x000B0036, 0, 0, &who) == 0x80004005u);
    // XGIUserGetContext: the value of the context at +4 becomes 0, the result X_E_FAIL.
    f.g.store(0x910, 0x980);
    f.g.store(0x980, 0x1234);
    f.g.store(0x984, 0x5678);
    CHECK(f.group.app_message(b, 0xFB, 0x000B0041, 0x900, 32, &who) == 0x80004005u);
    CHECK(f.g.load(0x980) == 0x1234 && f.g.load(0x984) == 0);
    f.g.store(0x910, 0);
    before = f.g.bytes;
    CHECK(f.group.app_message(b, 0xFB, 0x000B0041, 0x900, 32, &who) == 0x80004005u);
    CHECK(f.g.bytes == before);
    // XGIUserWriteAchievements stays with ReXGlue (it unlocks in its kernel state).
    f.rt.app_answers[{0xFB, 0x000B0008}] = 0;
    CHECK(f.group.app_message(b, 0xFB, 0x000B0008, 0x900, 8, &who) == 0 && who == Answered::runtime);
    // An unknown message: X_E_FAIL as ReXGlue's default.
    CHECK(f.group.app_message(b, 0xFB, 0x000B7777, 0x900, 8, &who) == 0x80004005u && who == Answered::ours);
}

void test_xmp_messages()
{
    // XMPGetPlaybackController (app 0xFA, message 0x0007001B), the one XMP message the game sends (task T-0174).
    // ReXGlue's XmpApp: the buffer {client 2, controller pointer, locked pointer}; both words get 0, X_E_SUCCESS,
    // then a sleep of 10 ms when the caller is not the main thread. No other byte changes.
    Fixture f;
    uint8_t *b = f.g.base();
    Answered who = Answered::runtime;
    f.g.store(0x900, 2);
    f.g.store(0x904, 0x980);
    f.g.store(0x908, 0x984);
    f.g.store(0x980, 0x11111111);
    f.g.store(0x984, 0x22222222);
    f.g.store(0x988, 0x33333333);
    std::vector<uint8_t> expected(f.g.bytes);
    store_be32(expected.data(), 0x980, 0);
    store_be32(expected.data(), 0x984, 0);
    CHECK(f.group.app_message(b, 0xFA, 0x0007001B, 0x900, 12, &who) == 0 && who == Answered::ours);
    CHECK(f.g.bytes == expected);
    CHECK(f.rt.sleeps == std::vector<uint32_t>({10}));
    CHECK(f.rt.dispatched.empty());
    CHECK(f.rt.logs.empty());  // a known message: nothing logged

    // The same answer through both XMsg entries the game uses (sync and async share the app's answer).
    f.g.store(0x980, 5);
    f.g.store(0x984, 6);
    CHECK(f.group.xmsg_in_process_call(b, 0xFA, 0x0007001B, 0x900, 12, &who) == 0 && who == Answered::ours);
    CHECK(f.g.load(0x980) == 0 && f.g.load(0x984) == 0);
    CHECK(f.rt.last_errors.empty());  // InProcessCall never sets the last error
    f.g.store(0x980, 7);
    f.g.store(0x984, 8);
    CHECK(f.group.xmsg_start_io_request(b, 0xFA, 0x0007001B, 0, 0x900, 12, &who) == 0 && who == Answered::ours);
    CHECK(f.g.load(0x980) == 0 && f.g.load(0x984) == 0);
    CHECK(f.rt.last_errors == std::vector<uint32_t>({0}));
    CHECK(f.rt.sleeps == std::vector<uint32_t>({10, 10, 10}));
    CHECK(f.rt.dispatched.empty());

    // Null pointers: ReXGlue would write at guest address 0; ours writes nothing.
    f.g.store(0x904, 0);
    f.g.store(0x908, 0);
    std::vector<uint8_t> before(f.g.bytes);
    CHECK(f.group.app_message(b, 0xFA, 0x0007001B, 0x900, 12, &who) == 0 && who == Answered::ours);
    CHECK(f.g.bytes == before);
    CHECK(f.group.app_message(b, 0xFA, 0x0007001B, 0, 0, &who) == 0 && who == Answered::ours);
    CHECK(f.g.bytes == before);

    // ReXGlue reads the locked pointer after it stored the controller word: a controller pointer at the locked
    // pointer's own word makes it 0 first, so nothing more is written.
    f.g.store(0x904, 0x908);
    f.g.store(0x908, 0x984);
    f.g.store(0x984, 0x44444444);
    CHECK(f.group.app_message(b, 0xFA, 0x0007001B, 0x900, 12, &who) == 0);
    CHECK(f.g.load(0x908) == 0 && f.g.load(0x984) == 0x44444444u);

    // Every other XMP message, and the XAM app 0xFE, stay with the runtime's app (ReXGlue's inside Reborn, the
    // logged failure on the host of T-0166).
    f.rt.dispatched.clear();
    f.rt.sleeps.clear();
    f.rt.app_answers[{0xFA, 0x0007001A}] = 0;
    CHECK(f.group.app_message(b, 0xFA, 0x0007001A, 0x900, 12, &who) == 0 && who == Answered::runtime);
    CHECK(f.group.app_message(b, 0xFA, 0x00070009, 0x900, 8, &who) == 0x80004005u && who == Answered::runtime);
    CHECK(f.group.app_message(b, 0xFE, 0x00020001, 0x900, 8, &who) == 0x80004005u && who == Answered::runtime);
    CHECK(f.group.app_message(b, 0xFE, 0x0007001B, 0x900, 12, &who) == 0x80004005u && who == Answered::runtime);
    CHECK(f.rt.dispatched.size() == 4 && f.rt.dispatched[0] == std::vector<uint32_t>({0xFA, 0x0007001A, 0x900, 12}));
    CHECK(f.rt.sleeps.empty());

    // app_answer itself: known, success, the pause; false for the others and nothing written.
    uint32_t r = 1, pause = 0;
    AppMessage kind = AppMessage::unknown;
    f.g.store(0x904, 0x980);
    f.g.store(0x908, 0x984);
    f.g.store(0x980, 9);
    CHECK(app_answer(b, app_xmp, xmp_get_playback_controller, 0x900, 12, &r, &kind, &pause));
    CHECK(r == 0 && kind == AppMessage::known && pause == xmp_poll_pause_ms && f.g.load(0x980) == 0);
    CHECK(app_answer(b, app_xmp, xmp_get_playback_controller, 0x900, 12, &r, &kind));  // no pause asked
    before = f.g.bytes;
    pause = 77;
    CHECK(!app_answer(b, app_xmp, 0x0007001A, 0x900, 12, &r, &kind, &pause) && pause == 0);
    CHECK(!app_answer(b, app_xam, 0x0007001B, 0x900, 12, &r, &kind, &pause));
    CHECK(f.g.bytes == before);
    // The other apps' answers give no pause.
    pause = 77;
    CHECK(app_answer(b, app_xgi, 0x000B0006, 0x900, 28, &r, &kind, &pause) && pause == 0);
}

void test_start_io_request()
{
    Fixture f;
    uint8_t *b = f.g.base();
    Answered who = Answered::runtime;
    // Without an overlapped: the app's result, the last error 0 on success.
    CHECK(f.group.xmsg_start_io_request(b, 0xFB, 0x000B0006, 0, 0x900, 24, &who) == 0);
    CHECK(f.rt.last_errors == std::vector<uint32_t>({0}));
    f.rt.last_errors.clear();
    // A failure without an overlapped: the result, no last error.
    CHECK(f.group.xmsg_start_io_request(b, 0xFC, 0x0005000E, 0, 0x900, 4, &who) == 0x80004005u);
    CHECK(f.rt.last_errors.empty());
    // Reborn's service answer is for XMsgInProcessCall only: the asynchronous form gets ReXGlue's.
    CHECK(f.group.xmsg_start_io_request(b, 0xFC, 0x58007, 0, 0x900, 12, &who) == 0x80151802u);

    // With an overlapped: completed at once, then ERROR_IO_PENDING and the last error 0.
    const uint32_t ov = 0xA00;
    for (uint32_t i = 0; i < 0x1C; i += 4)
        f.g.store(ov + i, 0x77777777);
    f.g.store(ov + xoverlapped::event, 0xF8000050u);
    f.g.store(ov + xoverlapped::completion_routine, 0);
    CHECK(f.group.xmsg_start_io_request(b, 0xFB, 0x000B0010, ov, 0x900, 28, &who) == 0x3E5u);
    CHECK(f.g.load(ov + 0) == 0 && f.g.load(ov + 4) == 0 && f.g.load(ov + 8) == 0xF8000123u);
    CHECK(f.g.load(ov + 0xC) == 0xF8000050u && f.g.load(ov + 0x14) == 0x77777777u && f.g.load(ov + 0x18) == 0);
    CHECK(f.rt.events_set == std::vector<uint32_t>({0xF8000050u}));
    CHECK(f.rt.apcs.empty());
    CHECK(f.rt.last_errors == std::vector<uint32_t>({0}));
    f.rt.last_errors.clear();
    f.rt.events_set.clear();

    // A failing message with an overlapped: the failure in the overlapped, length 0xFFFFFFFF, still pending; the
    // completion routine queued on the calling thread with result, length and the overlapped.
    f.g.store(ov + xoverlapped::event, 0);
    f.g.store(ov + xoverlapped::completion_routine, 0x82001234u);
    CHECK(f.group.xmsg_start_io_request(b, 0xFC, 0x0005000E, ov, 0x900, 4, &who) == 0x3E5u);
    CHECK(f.g.load(ov + 0) == 0x80004005u && f.g.load(ov + 4) == 0xFFFFFFFFu && f.g.load(ov + 0x18) == 0x80004005u);
    CHECK(f.rt.events_set.empty());
    CHECK(f.rt.apcs.size() == 1 &&
          f.rt.apcs[0] == std::vector<uint32_t>({0xF8000123u, 0x82001234u, 0x80004005u, 0xFFFFFFFFu, ov}));
    CHECK(f.rt.last_errors == std::vector<uint32_t>({0}));
    f.rt.last_errors.clear();

    // An app nobody has: X_E_INVALIDARG and the last error ERROR_NOT_FOUND; with an overlapped that result goes
    // in it and the call is still pending, which sets the last error 0 again.
    CHECK(f.group.xmsg_start_io_request(b, 0x42, 1, 0, 0, 0, &who) == 0x80070057u && who == Answered::runtime);
    CHECK(f.rt.last_errors == std::vector<uint32_t>({0x490}));
    CHECK(f.rt.count_log("XMsgStartIORequestEx: app 00000042 undefined") == 1);
    f.rt.last_errors.clear();
    f.g.store(ov + xoverlapped::completion_routine, 0);
    CHECK(f.group.xmsg_start_io_request(b, 0x42, 1, ov, 0, 0, &who) == 0x3E5u);
    CHECK(f.g.load(ov) == 0x80070057u);
    CHECK(f.rt.last_errors == std::vector<uint32_t>({0x490, 0}));
}

void test_cancel()
{
    Fixture f;
    uint8_t *b = f.g.base();
    f.g.store(0xB00 + xoverlapped::event, 0xF8000060u);
    CHECK(f.group.xmsg_cancel_io_request(b, 0xB00, 1) == 0);
    CHECK(f.rt.events_waited == std::vector<uint32_t>({0xF8000060u}));
    CHECK(f.group.xmsg_cancel_io_request(b, 0xB00, 0) == 0);
    f.g.store(0xB00 + xoverlapped::event, 0);
    CHECK(f.group.xmsg_cancel_io_request(b, 0xB00, 1) == 0);
    CHECK(f.rt.events_waited.size() == 1);
}

void test_guest_ptr()
{
    // Every guest address is at base + address, the physical window from 0xE0000000 too (SDK 0.12's GuestPtr with
    // REX_PHYSICAL_OFFSET_IN_CODE=0, as Reborn 0.4.8.12 is built).
    uint8_t *fake = reinterpret_cast<uint8_t *>(uintptr_t(0x100000));
    CHECK(reinterpret_cast<uintptr_t>(guest_ptr(fake, 0xE0000010u)) - uintptr_t(0x100000) == 0xE0000010u);
    CHECK(reinterpret_cast<uintptr_t>(guest_ptr(fake, 0xDFFFFFF0u)) - uintptr_t(0x100000) == 0xDFFFFFF0u);
}

#if defined(BF_HAVE_REXGLUE_APPS)
struct RexCase {
    uint32_t app;
    uint32_t message;
    uint32_t result;
};
const RexCase kRexCases[] = {
#include "rexglue_apps.inc"
};

void test_against_rexglue_source()
{
    // Every case of ReXGlue's two app switches, read from its source by run.py: our table gives the same result
    // (XGIUserWriteAchievements is left to ReXGlue and so is skipped).
    Fixture f;
    uint8_t *b = f.g.base();
    int compared = 0;
    for (const RexCase &c : kRexCases) {
        if (c.app == 0xFB && c.message == xgi_write_achievements)
            continue;
        uint32_t r = 0;
        AppMessage kind = AppMessage::unknown;
        const bool ours = app_answer(b, c.app, c.message, 0x900, 0, &r, &kind);
        CHECK(ours && kind == AppMessage::known && r == c.result);
        if (!(ours && r == c.result))
            std::printf("  app %02X message %08X: ours %08X, ReXGlue %08X\n", c.app, c.message, r, c.result);
        ++compared;
    }
    CHECK(compared >= 30);
    std::printf("compared %d messages of ReXGlue's xgi and xlivebase apps\n", compared);
}

#include "rexglue_xmp.inc"

void test_against_rexglue_xmp_xam()
{
    // Task T-0174: of ReXGlue's XMP app only 0x0007001B is ours, with its result and its sleep; every other case
    // of the XMP and XAM switches is left to the runtime (app_answer false, nothing written).
    Fixture f;
    uint8_t *b = f.g.base();
    bool seen = false;
    int left = 0;
    for (uint32_t m : kRexXmpCases) {
        uint32_t r = 1, pause = 0;
        AppMessage kind = AppMessage::unknown;
        std::vector<uint8_t> before(f.g.bytes);
        const bool ours = app_answer(b, app_xmp, m, 0x900, 0, &r, &kind, &pause);
        if (m == xmp_get_playback_controller) {
            seen = true;
            CHECK(ours && kind == AppMessage::known && r == kRexXmpGetControllerResult);
            CHECK(pause == kRexXmpGetControllerPauseMs && xmp_poll_pause_ms == kRexXmpGetControllerPauseMs);
            continue;
        }
        CHECK(!ours && pause == 0 && f.g.bytes == before);
        ++left;
    }
    for (uint32_t m : kRexXamCases) {
        uint32_t r = 1;
        AppMessage kind = AppMessage::unknown;
        CHECK(!app_answer(b, app_xam, m, 0x900, 0, &r, &kind));
        ++left;
    }
    CHECK(seen);
    CHECK(left >= 20);
    std::printf("XMP app: 0x0007001B ours; %d cases of ReXGlue's XMP and XAM apps left to the runtime\n", left);
}
#endif

}  // namespace

int main()
{
    test_online_config();
    test_xnet_basics();
    test_secure_address();
    test_dns_qos();
    test_sessions();
    test_in_process_call();
    test_xgi_messages();
    test_xmp_messages();
    test_start_io_request();
    test_cancel();
    test_guest_ptr();
#if defined(BF_HAVE_REXGLUE_APPS)
    test_against_rexglue_source();
    test_against_rexglue_xmp_xam();
#else
    std::printf("note: ReXGlue's app sources not found; the app tables are not compared with them\n");
#endif
    std::printf("%d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
