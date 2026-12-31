// Coverage counter runtime (task T-0001). See bf_coverage.h and README.md.
//
// Each recompiled function calls bf_coverage_hit once, the first time it runs, with its own name: "__imp__sub_XXXXXXXX"
// for most, or the name of an ABI helper such as "__imp____savegprlr_22" (the generated table gives their addresses,
// bf_coverage_names.inc, written by scripts/coverage/setup.py). The address is turned into one bit of a bitmap over
// the image, and new addresses go into a list in the order they first ran, with the milliseconds since the first hit.
//
// The list is written to <BF_COVERAGE_DIR>/cov_<pid>.tsv every BF_COVERAGE_FLUSH seconds (30 by default) and at exit.
// Without BF_COVERAGE_DIR it goes to the working folder. Each write goes to a temporary file first, then replaces the
// old one, so a run that is stopped hard leaves the last complete file.

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>

#if defined(_WIN32)
#include <process.h>
#define BF_COVERAGE_PID() static_cast<unsigned>(_getpid())
#else
#include <unistd.h>
#define BF_COVERAGE_PID() static_cast<unsigned>(getpid())
#endif

namespace {

constexpr uint32_t kImageBase = 0x82000000u;
constexpr uint32_t kImageSize = 0x00DB0000u;
constexpr uint32_t kSlots = kImageSize / 4;
constexpr uint32_t kWords = (kSlots + 63) / 64;
constexpr uint32_t kLogCapacity = 1u << 17;
constexpr uint32_t kUnresolvedCapacity = 1024;

struct NameAddress {
    const char *name;
    uint32_t address;
};

#if __has_include("bf_coverage_names.inc")
constexpr NameAddress kNames[] = {
#include "bf_coverage_names.inc"
};
#else
constexpr NameAddress kNames[] = {{"", 0}};
#endif

struct Entry {
    std::atomic<uint32_t> address;
    std::atomic<uint32_t> ms;
};

std::atomic<uint64_t> g_bits[kWords];
Entry g_log[kLogCapacity];
std::atomic<uint32_t> g_log_count{0};
std::atomic<uint32_t> g_log_dropped{0};
std::atomic<const char *> g_unresolved[kUnresolvedCapacity];
std::atomic<uint32_t> g_unresolved_count{0};
std::once_flag g_start_once;
std::chrono::steady_clock::time_point g_start;
uint64_t g_start_unix = 0;
std::mutex g_write_mutex;

int HexDigit(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

// "__imp__sub_82160FF8" or "sub_82160FF8" gives 0x82160FF8. Anything else is looked up in the generated table.
uint32_t AddressOf(const char *name)
{
    const char *p = name;
    if (std::strncmp(p, "__imp__", 7) == 0) p += 7;
    if (std::strncmp(p, "sub_", 4) == 0) {
        uint32_t value = 0;
        int digits = 0;
        for (const char *q = p + 4; *q; ++q, ++digits) {
            int d = HexDigit(*q);
            if (d < 0 || digits == 8) return 0;
            value = (value << 4) | static_cast<uint32_t>(d);
        }
        return digits == 8 ? value : 0;
    }
    for (const NameAddress &n : kNames) {
        if (n.address != 0 && std::strcmp(n.name, p) == 0) return n.address;
    }
    return 0;
}

std::filesystem::path OutputPath()
{
    const char *dir = std::getenv("BF_COVERAGE_DIR");
    std::filesystem::path base = (dir && *dir) ? std::filesystem::path(dir) : std::filesystem::current_path();
    return base / ("cov_" + std::to_string(BF_COVERAGE_PID()) + ".tsv");
}

void WriteFile()
{
    std::lock_guard<std::mutex> lock(g_write_mutex);
    std::error_code ec;
    std::filesystem::path out = OutputPath();
    std::filesystem::create_directories(out.parent_path(), ec);
    std::filesystem::path tmp = out;
    tmp += ".tmp";
    FILE *f = std::fopen(tmp.string().c_str(), "wb");
    if (!f) return;
    uint32_t count = std::min(g_log_count.load(std::memory_order_acquire), kLogCapacity);
    auto now = std::chrono::steady_clock::now();
    std::fprintf(f, "# bf_coverage 1\n# pid %u\n# started_unix %llu\n# seconds %lld\n# dropped %u\n", BF_COVERAGE_PID(),
                 static_cast<unsigned long long>(g_start_unix),
                 static_cast<long long>(std::chrono::duration_cast<std::chrono::seconds>(now - g_start).count()),
                 g_log_dropped.load());
    std::fprintf(f, "address\tms\n");
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t address = g_log[i].address.load(std::memory_order_acquire);
        if (address == 0) continue;  // reserved by a thread that has not stored it yet; the next write has it
        std::fprintf(f, "0x%08X\t%u\n", address, g_log[i].ms.load(std::memory_order_relaxed));
    }
    uint32_t unresolved = std::min(g_unresolved_count.load(std::memory_order_acquire), kUnresolvedCapacity);
    for (uint32_t i = 0; i < unresolved; ++i) {
        const char *name = g_unresolved[i].load(std::memory_order_acquire);
        if (name) std::fprintf(f, "# unresolved %s\n", name);
    }
    bool ok = std::fflush(f) == 0;
    ok = (std::fclose(f) == 0) && ok;
    if (!ok) return;
    std::filesystem::rename(tmp, out, ec);
}

void FlushLoop()
{
    int seconds = 30;
    if (const char *s = std::getenv("BF_COVERAGE_FLUSH")) {
        int v = std::atoi(s);
        if (v > 0) seconds = v;
    }
    for (;;) {
        std::this_thread::sleep_for(std::chrono::seconds(seconds));
        WriteFile();
    }
}

void Start()
{
    g_start = std::chrono::steady_clock::now();
    g_start_unix = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count());
    std::atexit(WriteFile);
    std::thread(FlushLoop).detach();
}

}  // namespace

extern "C" void bf_coverage_hit(const char *name)
{
    std::call_once(g_start_once, Start);
    uint32_t address = AddressOf(name);
    if (address < kImageBase || address - kImageBase >= kImageSize) {
        uint32_t slot = g_unresolved_count.fetch_add(1, std::memory_order_acq_rel);
        if (slot < kUnresolvedCapacity) g_unresolved[slot].store(name, std::memory_order_release);
        return;
    }
    uint32_t index = (address - kImageBase) / 4;
    uint64_t mask = uint64_t{1} << (index % 64);
    uint64_t old = g_bits[index / 64].fetch_or(mask, std::memory_order_acq_rel);
    if (old & mask) return;  // another thread recorded it first
    uint32_t slot = g_log_count.fetch_add(1, std::memory_order_acq_rel);
    if (slot >= kLogCapacity) {
        g_log_dropped.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - g_start).count();
    g_log[slot].ms.store(static_cast<uint32_t>(ms), std::memory_order_relaxed);
    g_log[slot].address.store(address, std::memory_order_release);
}
