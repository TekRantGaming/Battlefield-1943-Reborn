// Swap harness runtime (task T-0010): the switches and counters of our functions inside the private Reborn build.
//
// Switches, read once at start:
//   BF_SWAP=off        every swapped function runs its generated body (the baseline); anything else means on.
//   BF_SWAP_LIST=FILE  only the functions in the file are on. One address per line (0x821CAD88 or 821CAD88);
//                      a leading minus switches that function off; text after # is ignored. Without it, all are on.
// Counters, written to <BF_SWAP_DIR>/swap_<pid>.tsv every BF_SWAP_FLUSH seconds (30 by default) and at exit, through
// a temporary file that then replaces the old one:
//   per swapped function: calls of ours, runs of the generated body while ours is on (should be zero), and while
//   ours is off;
//   generated functions that ran, and those of them with no source yet (the work left), with their addresses in
//   the order they first ran.
// The counters of the generated bodies come from the prologue macro of bf_swap_prologue.h.
#define BF_PPC_FP_EXPORT 1  // this file holds the C entry points of ppc_fp.h that the lowered code calls
#include "bf_swap.h"
#include "ppc_fp.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#if defined(_WIN32)
#include <process.h>
#define BF_SWAP_PID() static_cast<unsigned>(_getpid())
#else
#include <unistd.h>
#define BF_SWAP_PID() static_cast<unsigned>(getpid())
#endif

namespace {

constexpr uint32_t kImageBase = 0x82000000u;
constexpr uint32_t kImageSize = 0x00DB0000u;
constexpr uint32_t kWords = (kImageSize / 4 + 63) / 64;

std::atomic<uint64_t> g_seen[kWords];
std::atomic<uint32_t> g_generated_run{0};
std::atomic<uint32_t> g_no_source{0};
std::atomic<uint32_t> g_source_not_swapped{0};
std::mutex g_left_lock;
std::vector<uint32_t> g_left;
std::string g_mode = "on";
std::string g_list = "-";
unsigned g_list_unknown = 0;
auto g_start = std::chrono::steady_clock::now();
std::mutex g_write_lock;

// The first runs of a generated body while ours is on: which function, and the guest link register at its entry
// (the return address its guest caller set). Kept for the counter file, so such a run can be traced to its caller.
constexpr int kBadRuns = 32;
std::mutex g_bad_lock;
uint32_t g_bad_address[kBadRuns];
uint32_t g_bad_lr[kBadRuns];
int g_bad_count = 0;

int find_sorted(const uint32_t *table, int count, uint32_t address) {
    const uint32_t *end = table + count;
    const uint32_t *at = std::lower_bound(table, end, address);
    return (at != end && *at == address) ? int(at - table) : -1;
}

bool parse_address(const char *text, uint32_t &out) {
    if (text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) text += 2;
    char *end = nullptr;
    unsigned long value = std::strtoul(text, &end, 16);
    if (end == text || end - text != 8) return false;
    out = uint32_t(value);
    return true;
}

// Each generated function is named "__imp__sub_XXXXXXXX". The ABI helpers (__savegprlr_N and the like) have no
// address in the name and are not counted here; the coverage file of T-0001 has them.
bool address_of(const char *name, uint32_t &out) {
    const char *sub = std::strstr(name, "sub_");
    if (!sub) return false;
    return parse_address(sub + 4, out);
}

std::filesystem::path counter_path() {
    const char *dir = std::getenv("BF_SWAP_DIR");
    std::filesystem::path base = dir && *dir ? std::filesystem::path(dir) : std::filesystem::current_path();
    return base / ("swap_" + std::to_string(BF_SWAP_PID()) + ".tsv");
}

void write_file() {
    std::lock_guard<std::mutex> guard(g_write_lock);
    std::error_code ec;
    std::filesystem::path path = counter_path();
    std::filesystem::create_directories(path.parent_path(), ec);
    std::filesystem::path temp = path;
    temp += ".tmp";
    FILE *f = std::fopen(temp.string().c_str(), "wb");
    if (!f) return;
    unsigned on = 0, off = 0;
    uint64_t generated_on = 0;
    for (int i = 0; i < bf_swap_count; i++) {
        (bf_swap_active[i] ? on : off)++;
        generated_on += __atomic_load_n(&bf_swap_generated_on[i], __ATOMIC_RELAXED);
    }
    long long seconds = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - g_start).count();
    std::fprintf(f, "# bf_swap 1\n# pid %u\n# mode %s\n# list %s\n# list_unknown %u\n# seconds %lld\n", BF_SWAP_PID(),
                 g_mode.c_str(), g_list.c_str(), g_list_unknown, seconds);
    std::fprintf(f, "# generated_run %u\n# no_source %u\n# source_not_swapped %u\n# swapped_on %u\n# swapped_off %u\n"
                    "# generated_while_ours_on %llu\n",
                 g_generated_run.load(), g_no_source.load(), g_source_not_swapped.load(), on, off,
                 static_cast<unsigned long long>(generated_on));
    std::fprintf(f, "# swapped\naddress\tstate\tours\tgenerated_on\tgenerated_off\n");
    for (int i = 0; i < bf_swap_count; i++) {
        std::fprintf(f, "0x%08X\t%s\t%llu\t%llu\t%llu\n", bf_swap_addresses[i], bf_swap_active[i] ? "on" : "off",
                     static_cast<unsigned long long>(__atomic_load_n(&bf_swap_ours[i], __ATOMIC_RELAXED)),
                     static_cast<unsigned long long>(__atomic_load_n(&bf_swap_generated_on[i], __ATOMIC_RELAXED)),
                     static_cast<unsigned long long>(__atomic_load_n(&bf_swap_generated_off[i], __ATOMIC_RELAXED)));
    }
    std::fprintf(f, "# generated_while_on_callers\naddress\tguest_lr\n");
    {
        std::lock_guard<std::mutex> bad(g_bad_lock);
        for (int i = 0; i < g_bad_count; i++) std::fprintf(f, "0x%08X\t0x%08X\n", g_bad_address[i], g_bad_lr[i]);
    }
    std::fprintf(f, "# work_left\n");
    {
        std::lock_guard<std::mutex> left(g_left_lock);
        for (uint32_t address : g_left) std::fprintf(f, "0x%08X\n", address);
    }
    std::fclose(f);
    std::filesystem::rename(temp, path, ec);
    if (ec) {
        std::filesystem::remove(path, ec);
        std::filesystem::rename(temp, path, ec);
    }
}

void flush_loop() {
    long seconds = 30;
    if (const char *s = std::getenv("BF_SWAP_FLUSH")) {
        long v = std::strtol(s, nullptr, 10);
        if (v > 0) seconds = v;
    }
    for (;;) {
        std::this_thread::sleep_for(std::chrono::seconds(seconds));
        write_file();
    }
}

void read_switches() {
    const char *mode = std::getenv("BF_SWAP");
    bool all_off = mode && std::strcmp(mode, "off") == 0;
    g_mode = all_off ? "off" : "on";
    const char *list = std::getenv("BF_SWAP_LIST");
    if (all_off) {
        std::memset(bf_swap_active, 0, size_t(bf_swap_count));
    } else if (list && *list) {
        g_list = list;
        std::memset(bf_swap_active, 0, size_t(bf_swap_count));
        FILE *f = std::fopen(list, "rb");
        if (f) {
            char line[256];
            while (std::fgets(line, sizeof line, f)) {
                if (char *hash = std::strchr(line, '#')) *hash = 0;
                char *p = line;
                while (*p == ' ' || *p == '\t') p++;
                bool on = true;
                if (*p == '-') {
                    on = false;
                    p++;
                }
                uint32_t address;
                if (!parse_address(p, address)) continue;
                int slot = find_sorted(bf_swap_addresses, bf_swap_count, address);
                if (slot < 0) {
                    g_list_unknown++;
                    continue;
                }
                bf_swap_active[slot] = on ? 1 : 0;
            }
            std::fclose(f);
        } else {
            g_list += " (not readable: every function off)";
        }
    } else {
        std::memset(bf_swap_active, 1, size_t(bf_swap_count));
    }
}

struct Start {
    Start() {
        read_switches();
        write_file();
        std::atexit(write_file);
        std::thread(flush_loop).detach();
    }
};
Start g_start_once;

}  // namespace

extern "C" void bf_swap_generated_run(volatile int *slot, const char *name, unsigned long long lr) {
    int s = *slot;
    // The prologue saw -2, but another thread may have finished the first run of the same function since then and
    // stored -1 (not swapped). Without this test, -1 indexed the arrays below: bf_swap_generated_off[-1] is the last
    // word of bf_swap_generated_on, so a race in an ABI helper such as __restvmx_118 showed as a generated run of the
    // last swapped function while ours was on (Linux runs of 22 Nov 2026, found with a watchpoint in gdb).
    if (s == -1) return;
    if (s == -2) {
        uint32_t address;
        if (!address_of(name, address) || address < kImageBase || address - kImageBase >= kImageSize) {
            *slot = -1;
            return;
        }
        s = find_sorted(bf_swap_addresses, bf_swap_count, address);
        uint32_t index = (address - kImageBase) / 4;
        uint64_t mask = uint64_t(1) << (index % 64);
        uint64_t old = g_seen[index / 64].fetch_or(mask, std::memory_order_relaxed);
        if (!(old & mask)) {
            g_generated_run.fetch_add(1, std::memory_order_relaxed);
            if (find_sorted(bf_swap_sources, bf_swap_source_count, address) < 0) {
                g_no_source.fetch_add(1, std::memory_order_relaxed);
                std::lock_guard<std::mutex> guard(g_left_lock);
                g_left.push_back(address);
            } else if (s < 0) {
                g_source_not_swapped.fetch_add(1, std::memory_order_relaxed);
            }
        }
        *slot = s;
        if (s < 0) return;
    }
    if (bf_swap_active[s]) {
        __atomic_fetch_add(&bf_swap_generated_on[s], 1, __ATOMIC_RELAXED);
        std::lock_guard<std::mutex> bad(g_bad_lock);
        if (g_bad_count < kBadRuns) {
            g_bad_address[g_bad_count] = bf_swap_addresses[s];
            g_bad_lr[g_bad_count] = uint32_t(lr);
            g_bad_count++;
        }
    } else
        __atomic_fetch_add(&bf_swap_generated_off[s], 1, __ATOMIC_RELAXED);
}
