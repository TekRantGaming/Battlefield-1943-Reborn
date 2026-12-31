// A sampling profile of the program's busy threads with whole call stacks, off in play (docs/app-render.md, "Where the
// time goes"). Windows only. The names come from bf1943.map beside the program, or else from its .pdb (link --pdb).
//
//   BF_RENDER_PROFILE        <seconds after the first frame>,<seconds>: samples each busy thread every millisecond. With an m
//                            before it, m<seconds>,<seconds>, they count from the first frame of the first match.
//   BF_RENDER_PROFILE_OUT    the file written (default render-profile.txt in the folder of the program's log).
//   BF_RENDER_PROFILE_STEP   <milliseconds>: also what each thread did in each such step, for a start or a level that loads.
//   BF_RENDER_PROFILE_ALL    1: every thread that works, also one that begins while the samples are taken. Without it only
//                            the threads that were busy in the second before.
//   BF_RENDER_PROFILE_PLACES 1: also <file>.places, the instructions at which the threads stood (scripts/r2d/places.py).
//   BF_SERVER_PROFILE        the same as the first for a dedicated server, which draws nothing: the seconds count from its
//                            first tick, "a frame" is a tick, and the file is server-profile.txt beside the server's log.
//
// The file has for each thread, the drawing one first: the time by area and by kind (area_of, kind_of), by owner (the
// innermost function of the program itself, so a copy or an allocation counts for who asked for it), by function, and
// the call tree, all in milliseconds a frame. A thread is stopped while its stack is read, and nothing is allocated
// meanwhile.
//
// On a busy PC a thread also stands still because others have the processors, wherever it is just then. So the tables by
// area and by owner share out the thread's processor time (its cycles), and only the waits are wall time. The functions
// and the call tree are wall time.
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <numeric>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include <bf/runtime/log.h>

#include "bind_render_profile.h"
#include "reborn_net.h"
#include "renderer/sync/src/thread_name.h"

#if defined(_WIN32)
#include <windows.h>

#include <dbghelp.h>
#include <intrin.h>
#include <timeapi.h>

#include "bind_render_stack.h"
#include "platform/core/own_threads.h"
#endif

namespace bf::app::render
{

bool MeasurementStart::counts(const char *wanted)
{
    if (over_)
        return false;
    const bool match = *wanted == 'm';
    if (first_ == std::thread::id())
    {
        first_ = std::this_thread::get_id();
        over_ = std::sscanf(wanted + (match ? 1 : 0), "%lf,%lf", &from, &seconds) != 2 || seconds <= 0.0;
    }
    if (over_ || (match && std::this_thread::get_id() == first_))
        return false;
    over_ = true;
    return true;
}

#if defined(_WIN32)

namespace
{

using Clock = std::chrono::steady_clock;
constexpr int kDepth = 64;
constexpr double kBusy = 0.05; // of a processor
constexpr std::size_t kMost = 8; // threads, those that worked most since the start

std::atomic<std::uint64_t> g_frames{0};
std::atomic<DWORD> g_drawing_thread{0};

struct Stack
{
    std::uint32_t begin = 0, count = 0; // in Sampled::addresses, innermost first
    float at = 0.0f;                    // milliseconds since the first sample
};

struct Sampled
{
    DWORD id = 0;
    HANDLE handle = nullptr;
    const NT_TIB *block = nullptr;
    std::string name;
    double busy = 0.0;
    std::uint64_t cpu = 0;
    ULONG64 cycles = 0; // over the samples
    ULONG64 seen = 0;   // at the last sample
    double cpu_ms = 0.0; // the same a frame
    std::vector<DWORD64> addresses;
    std::vector<Stack> stacks;
};

std::uint64_t cpu_time(HANDLE thread)
{
    FILETIME created{}, ended{}, kernel{}, user{};
    if (!GetThreadTimes(thread, &created, &ended, &kernel, &user))
        return 0;
    return (std::uint64_t(kernel.dwHighDateTime) << 32 | kernel.dwLowDateTime) +
           (std::uint64_t(user.dwHighDateTime) << 32 | user.dwLowDateTime);
}

std::string name_of(HANDLE thread)
{
    PWSTR text = nullptr;
    if (FAILED(GetThreadDescription(thread, &text)) || !text)
        return {};
    std::string out;
    for (const wchar_t *at = text; *at; ++at)
        out += *at < 128 ? char(*at) : '?';
    LocalFree(text);
    return out;
}

int walk(const Sampled &thread, DWORD64 (&out)[kDepth])
{
    CONTEXT context{};
    context.ContextFlags = CONTEXT_FULL;
    return GetThreadContext(thread.handle, &context) ? walk_stack(context, stack_limits(thread.block), out, kDepth) : 0;
}

bool has(const std::string &name, const char *part) { return name.find(part) != std::string::npos; }

// The program's own names come from bf1943.map, which the link writes beside it. The symbol file has no function without
// external linkage, so one of those got the name of the function before it.
class Names
{
public:
    Names()
    {
        SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
        SymInitialize(GetCurrentProcess(), nullptr, TRUE);
        read_map();
    }
    const std::string &of(DWORD64 address)
    {
        auto [at, added] = names_.try_emplace(address);
        if (added)
            at->second = find(address);
        return at->second;
    }
    // Whether this is a function of the game's program. One that a hook may replace has its own code behind another name,
    // "__imp__sub_X", and "sub_X" is the hook or the way to that code. All others have "sub_X" alone.
    bool of_the_game(const std::string &name) const
    {
        const std::size_t at = name.find("sub_8");
        return at != std::string::npos &&
               (has(name, "__imp__sub_") || (at == 0 && !replaceable_.contains(name.substr(0, 12))));
    }

private:
    // The lines of code are " 0001:<offset>  <name> <address>  <object>", the external functions first, then the others.
    void read_map()
    {
        wchar_t path[1024] = {};
        if (!GetModuleFileNameW(nullptr, path, DWORD(std::size(path) - 1)))
            return;
        std::ifstream file(std::filesystem::path(path).replace_extension(L".map"));
        const auto *image = reinterpret_cast<const unsigned char *>(GetModuleHandleW(nullptr));
        const auto *head = reinterpret_cast<const IMAGE_NT_HEADERS *>(
            image + reinterpret_cast<const IMAGE_DOS_HEADER *>(image)->e_lfanew);
        unsigned long stamp = 0;
        unsigned long long base = 0;
        for (std::string line; std::getline(file, line);)
        {
            if (!base)
            {
                (void)std::sscanf(line.c_str(), " Timestamp is %lx", &stamp);
                if (std::sscanf(line.c_str(), " Preferred load address is %llx", &base) == 1 &&
                    stamp != head->FileHeader.TimeDateStamp)
                    return; // the map of another link
                continue;
            }
            const std::size_t from = line.rfind(" 0001:", 0) == 0 ? line.find_first_not_of(' ', 14) : std::string::npos;
            const std::size_t to = line.find(' ', from);
            const unsigned long long at =
                to < line.size() ? std::strtoull(line.c_str() + to, nullptr, 16) : 0; // 0 in the table of sections
            if (at > base)
                code_.push_back({std::uint32_t(at - base), line.substr(from, to - from)});
            if (at > base && line.compare(from, 12, "__imp__sub_8") == 0)
                replaceable_.insert(line.substr(from + 7, 12));
        }
        std::stable_sort(code_.begin(), code_.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
    }
    std::string in_map(std::uint32_t at) const
    {
        auto entry = std::upper_bound(code_.begin(), code_.end(), at,
                                      [](std::uint32_t wanted, const auto &one) { return wanted < one.first; });
        if (entry == code_.begin())
            return {};
        --entry;
        while (entry != code_.begin() && std::prev(entry)->first == entry->first)
            --entry;
        char name[1024];
        return UnDecorateSymbolName(entry->second.c_str(), name, sizeof(name), UNDNAME_NAME_ONLY | UNDNAME_NO_MS_KEYWORDS)
                   ? name
                   : entry->second;
    }
    std::string find(DWORD64 address) const
    {
        alignas(SYMBOL_INFO) char buffer[sizeof(SYMBOL_INFO) + 1024] = {};
        auto *symbol = reinterpret_cast<SYMBOL_INFO *>(buffer);
        symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
        symbol->MaxNameLen = 1023;
        DWORD64 inside = 0;
        std::string name;
        HMODULE module = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(address), &module);
        const bool ours = module == GetModuleHandleW(nullptr);
        if (ours)
            name = in_map(std::uint32_t(address - reinterpret_cast<DWORD64>(module)));
        if (name.empty() && SymFromAddr(GetCurrentProcess(), address, &inside, symbol))
            name = symbol->Name;
        if (module && !ours)
        {
            // Another module's exported names say little: its own name says whose time it is.
            char path[MAX_PATH] = {};
            GetModuleFileNameA(module, path, MAX_PATH);
            const char *file = std::strrchr(path, '\\');
            name = std::string(file ? file + 1 : path) + (name.empty() ? "" : "!" + name);
        }
        return name.empty() ? "?" : name;
    }
    std::unordered_map<DWORD64, std::string> names_;
    std::vector<std::pair<std::uint32_t, std::string>> code_; // where each function begins in the program
    std::set<std::string> replaceable_;
};

// A function of the game by its address, 0 when the name is none.
std::uint32_t guest_function(const std::string &name)
{
    const std::size_t at = name.find("sub_8");
    if (at == std::string::npos || name.size() < at + 12)
        return 0;
    return std::uint32_t(std::strtoul(name.substr(at + 4, 8).c_str(), nullptr, 16));
}

// The part of the program a function's time belongs to, null when the function that called it decides.
const char *area_of(const std::string &name, const Names &names)
{
    struct Rule
    {
        const char *part, *area;
    };
    static constexpr Rule kRules[] = {
        {"HostTextures::update", "draws: texture loads"},
        {"write_vertex_resolve", "resolves: vertex resolves read back"},
        {"HostDraws::record", "draws: recorded"},
        {"features_draw", "draws: features told"},
        {"HostSession::resolve", "resolves: recorded"},
        {"HostSession::clear", "clears"},
        {"HostSession::draw", "draws: recorded"},
        {"HostSession::flush", "submits"},
        {"present_frame", "present"},
        {"play_draw", "stream: played"},
        {"play_run", "stream: played"},
        {"play_to", "stream: played"},
        {"write_draw", "stream: written"},
        {"app::render::record_", "stream: written"},
        {"app::render::publish", "stream: written"},
        {"entry_call", "state calls: ours"},
        {"drawing_", "state calls: ours"},
        {"library_call", "state calls: ours"},
        {"nt_wait_for", "waits for another thread"},
        {"SwitchToThread", "waits for another thread"},
    };
    if (has(name, "bf::") || has(name, "SwitchToThread"))
        for (const Rule &rule : kRules)
            if (has(name, rule.part))
                return rule.area;
    const std::uint32_t guest = names.of_the_game(name) ? guest_function(name) : 0;
    if (guest >= 0x82160000 && guest < 0x82181000)
        return "the Direct3D library's own code";
    return guest ? "the game's code" : nullptr;
}

enum Kind
{
    kCode,
    kCopy,
    kHeap,
    kDriver,
    kWait,
    kKinds
};
constexpr const char *kKindNames[kKinds] = {"code", "copies", "heap", "driver", "waits"};

// `chain`: the functions from the outermost to the innermost.
Kind kind_of(const std::vector<const std::string *> &chain)
{
    const std::string &inner = *chain.back();
    for (const char *wait : {"ZwWaitFor", "NtWaitFor", "ZwDelayExecution", "NtDelayExecution", "WaitForSynchronizationObject"})
        if (has(inner, wait))
            return kWait;
    for (std::size_t i = chain.size(), seen = 0; i-- > 0 && seen < 12; ++seen)
    {
        const std::string &name = *chain[i];
        if (has(name, "nvoglv64") || has(name, "vulkan-1.dll"))
            return kDriver;
        if (has(name, "RtlAllocateHeap") || has(name, "RtlFreeHeap") || has(name, "malloc_base") || has(name, "free_base") ||
            has(name, "operator new"))
            return kHeap;
        if (!has(name, ".dll"))
            break;
    }
    return has(inner, "VCRUNTIME") || has(inner, "memset") || has(inner, "memcpy") ? kCopy : kCode;
}

// The innermost function that is the program's own, no container and no allocation.
const std::string *owner_of(const std::vector<const std::string *> &chain)
{
    for (std::size_t i = chain.size(); i-- > 0;)
    {
        const std::string &name = *chain[i];
        if (!has(name, ".dll") && !has(name, ".DLL") && name.rfind("std::", 0) != 0 && !has(name, "operator new") &&
            !has(name, "operator delete") && name != "?")
            return chain[i];
    }
    return chain.back();
}

struct Node
{
    std::uint32_t total = 0;
    std::map<std::string, std::unique_ptr<Node>> below;
};

void print_tree(std::FILE *file, const Node &node, double ms, std::uint32_t least, int depth)
{
    std::vector<std::pair<std::uint32_t, const std::string *>> order;
    for (const auto &[name, below] : node.below)
        if (below->total >= least)
            order.push_back({below->total, &name});
    std::sort(order.begin(), order.end(), [](const auto &a, const auto &b) { return a.first > b.first; });
    for (const auto &[total, name] : order)
    {
        std::fprintf(file, "%8.3f %*s%s\n", total * ms, depth * 2, "", name->c_str());
        print_tree(file, *node.below.at(*name), ms, least, depth + 1);
    }
}

// `cpu`: the processor time of a sample outside a wait, `wall`: the wall time of a sample.
void print_kinds(std::FILE *file, const char *title, const std::map<std::string, std::array<std::uint32_t, kKinds>> &rows,
                 double cpu, double wall, std::size_t most)
{
    std::vector<std::pair<double, const std::string *>> order;
    for (const auto &[name, kinds] : rows)
        order.push_back({(std::accumulate(kinds.begin(), kinds.end(), 0u) - kinds[kWait]) * cpu, &name});
    std::sort(order.begin(), order.end(), [](const auto &a, const auto &b) { return a.first > b.first; });
    std::fprintf(file, "\n-- %s (ms a frame: processor time in all", title);
    for (const char *name : kKindNames)
        std::fprintf(file, ", %s", name);
    std::fprintf(file, " as wall time)\n");
    for (std::size_t i = 0; i < order.size() && i < most; ++i)
    {
        std::fprintf(file, "%8.3f ", order[i].first);
        const auto &kinds = rows.at(*order[i].second);
        for (int kind = 0; kind < kKinds; ++kind)
            std::fprintf(file, " %7.3f", kinds[std::size_t(kind)] * (kind == kWait ? wall : cpu));
        std::fprintf(file, "  %s\n", order[i].second->c_str());
    }
}

void print_thread(std::FILE *file, Names &names, const Sampled &thread, double frame_ms, bool drawing)
{
    const std::size_t samples = thread.stacks.size();
    if (!samples)
        return;
    const double ms = frame_ms / double(samples);
    std::fprintf(file, "\n==== thread %lu '%s'%s: %.3f ms of processor time a frame of %.3f ms, %zu samples\n",
                 static_cast<unsigned long>(thread.id), thread.name.c_str(),
                 drawing ? " (the one that draws, or a server's ticks)" : "", thread.cpu_ms, frame_ms, samples);
    std::map<std::string, std::pair<std::uint32_t, std::uint32_t>> functions; // inside and below, inside
    std::map<std::string, std::array<std::uint32_t, kKinds>> areas, owners;
    Node root;
    std::vector<const std::string *> chain;
    for (const Stack &stack : thread.stacks)
    {
        chain.clear();
        for (std::uint32_t i = stack.count; i-- > 0;)
            chain.push_back(&names.of(thread.addresses[stack.begin + i]));
        std::set<std::string> seen;
        for (const std::string *name : chain)
            if (seen.insert(*name).second)
                ++functions[*name].first;
        ++functions[*chain.back()].second;
        const char *area = nullptr;
        for (std::size_t i = chain.size(); i-- > 0 && !area;)
            area = area_of(*chain[i], names);
        const Kind kind = kind_of(chain);
        ++areas[area ? area : "everything else"][kind];
        ++owners[*owner_of(chain)][kind];
        Node *at = &root;
        for (const std::string *name : chain)
        {
            std::unique_ptr<Node> &next = at->below[*name];
            if (!next)
                next = std::make_unique<Node>();
            at = next.get();
            ++at->total;
        }
    }
    std::uint32_t running = 0;
    for (const auto &[name, kinds] : areas)
        running += std::accumulate(kinds.begin(), kinds.end(), 0u) - kinds[kWait];
    const double cpu = running ? thread.cpu_ms / running : 0.0;
    print_kinds(file, "by area", areas, cpu, ms, 40);
    print_kinds(file, "by owner", owners, cpu, ms, 90);
    std::vector<std::pair<std::string, std::pair<std::uint32_t, std::uint32_t>>> order(functions.begin(), functions.end());
    std::sort(order.begin(), order.end(), [](const auto &a, const auto &b) { return a.second.second > b.second.second; });
    std::fprintf(file, "\n-- by the time inside the function itself (ms a frame: itself, with what it calls)\n");
    for (std::size_t i = 0; i < order.size() && i < 90; ++i)
        std::fprintf(file, "%8.3f %8.3f  %s\n", order[i].second.second * ms, order[i].second.first * ms,
                     order[i].first.c_str());
    std::sort(order.begin(), order.end(), [](const auto &a, const auto &b) { return a.second.first > b.second.first; });
    std::fprintf(file, "\n-- by the time with what it calls (ms a frame: with what it calls, itself)\n");
    for (std::size_t i = 0; i < order.size() && i < 160; ++i)
        std::fprintf(file, "%8.3f %8.3f  %s\n", order[i].second.first * ms, order[i].second.second * ms,
                     order[i].first.c_str());
    std::fprintf(file, "\n-- the call tree (ms a frame, from 0.4%% up)\n");
    print_tree(file, root, ms, std::max<std::uint32_t>(2, std::uint32_t(samples / 250)), 0);
}

// What the thread did in each `step` milliseconds: how much of it was no wait, and the calls that at least half of its
// samples share, the innermost last.
void print_steps(std::FILE *file, Names &names, const Sampled &thread, double step)
{
    constexpr std::size_t kShown = 7;
    std::fprintf(file, "\n-- in each %.0f ms (from second, share that is no wait, the calls most samples share)\n", step);
    const auto window_of = [&](std::size_t i) { return std::floor(thread.stacks[i].at / step); };
    std::string last;
    for (std::size_t from = 0, to = 0; from < thread.stacks.size(); from = to)
    {
        while (to < thread.stacks.size() && window_of(to) == window_of(from))
            ++to;
        std::vector<const Stack *> same;
        std::size_t waits = 0;
        std::vector<const std::string *> chain;
        for (std::size_t i = from; i < to; ++i)
        {
            const Stack &stack = thread.stacks[i];
            same.push_back(&stack);
            chain.clear();
            for (std::uint32_t k = stack.count; k-- > 0;)
                chain.push_back(&names.of(thread.addresses[stack.begin + k]));
            waits += kind_of(chain) == kWait;
        }
        std::vector<std::string> path;
        for (std::uint32_t depth = 0;; ++depth)
        {
            const auto name_at = [&](const Stack &stack) {
                return depth < stack.count ? names.of(thread.addresses[stack.begin + stack.count - 1 - depth])
                                           : std::string();
            };
            std::map<std::string, std::size_t> next;
            for (const Stack *stack : same)
                ++next[name_at(*stack)];
            next.erase(std::string());
            const auto best = std::max_element(next.begin(), next.end(),
                                               [](const auto &a, const auto &b) { return a.second < b.second; });
            if (best == next.end() || best->second * 2 < to - from)
                break;
            path.push_back(best->first);
            std::erase_if(same, [&](const Stack *stack) { return name_at(*stack) != best->first; });
        }
        std::string text;
        for (std::size_t i = path.size() > kShown ? path.size() - kShown : 0; i < path.size(); ++i)
            text += (text.empty() ? "" : " > ") + path[i];
        std::fprintf(file, "%7.2f %4.0f%%  %s\n", window_of(from) * step / 1000.0,
                     100.0 * double(to - from - waits) / double(to - from), text == last ? "(the same)" : text.c_str());
        last = text;
    }
}

// The threads of the program that are not in the list yet, all but this one.
void add_threads(std::vector<Sampled> &threads)
{
    each_own_thread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT, [&](HANDLE handle, DWORD id) {
        // An id is not given again while a handle of its thread is open.
        if (id == GetCurrentThreadId() ||
            std::any_of(threads.begin(), threads.end(), [&](const Sampled &known) { return known.id == id; }))
        {
            CloseHandle(handle);
            return;
        }
        Sampled sampled;
        sampled.id = id;
        sampled.handle = handle;
        sampled.block = thread_block(handle);
        sampled.cpu = cpu_time(handle);
        QueryThreadCycleTime(handle, &sampled.cycles);
        threads.push_back(std::move(sampled));
    });
}

// The threads that work: those that were busy in one second, and those that worked most since the start.
void keep_busy(std::vector<Sampled> &threads)
{
    std::this_thread::sleep_for(std::chrono::seconds(1));
    const DWORD drawing = g_drawing_thread.load();
    // In that second the game may have stood still, a map that loads: our own drawing thread was missing in a profile.
    std::sort(threads.begin(), threads.end(), [](const Sampled &a, const Sampled &b) { return a.cpu > b.cpu; });
    for (std::size_t i = threads.size(); i-- > 0;)
    {
        threads[i].busy = double(cpu_time(threads[i].handle) - threads[i].cpu) / 1e7;
        if (threads[i].busy >= kBusy || threads[i].id == drawing || (i < kMost && threads[i].cpu > 10'000'000))
            continue;
        CloseHandle(threads[i].handle);
        threads.erase(threads.begin() + std::ptrdiff_t(i));
    }
    for (Sampled &thread : threads)
        QueryThreadCycleTime(thread.handle, &thread.cycles);
}

// Where a thread that waits stands: in the call of Windows itself.
bool in_system_call(DWORD64 address)
{
    struct Range
    {
        DWORD64 from = 0, to = 0;
        explicit Range(const wchar_t *name)
        {
            const HMODULE module = GetModuleHandleW(name);
            if (!module)
                return;
            const auto *base = reinterpret_cast<const std::uint8_t *>(module);
            const auto *headers = reinterpret_cast<const IMAGE_NT_HEADERS *>(
                base + reinterpret_cast<const IMAGE_DOS_HEADER *>(base)->e_lfanew);
            from = reinterpret_cast<DWORD64>(base);
            to = from + headers->OptionalHeader.SizeOfImage;
        }
        bool holds(DWORD64 at) const { return at >= from && at < to; }
    };
    static const Range kModules[] = {Range(L"ntdll.dll"), Range(L"win32u.dll")};
    return kModules[0].holds(address) || kModules[1].holds(address);
}

// Which instructions of the program take the time: how often a thread stood at each of its places, and what that is a
// frame. Threads that wait stand in Windows and do not count. scripts/r2d/places.py shows them in the machine code.
void write_places(const std::string &out, const std::vector<Sampled> &threads)
{
    const auto *const base = reinterpret_cast<const std::uint8_t *>(GetModuleHandleW(nullptr));
    const auto *const headers =
        reinterpret_cast<const IMAGE_NT_HEADERS *>(base + reinterpret_cast<const IMAGE_DOS_HEADER *>(base)->e_lfanew);
    const DWORD64 from = reinterpret_cast<DWORD64>(base), size = headers->OptionalHeader.SizeOfImage;
    std::map<DWORD64, std::pair<std::uint32_t, double>> places;
    for (const Sampled &thread : threads)
    {
        std::size_t running = 0;
        for (const Stack &stack : thread.stacks)
            running += !in_system_call(thread.addresses[stack.begin]);
        for (const Stack &stack : thread.stacks)
        {
            const DWORD64 at = thread.addresses[stack.begin] - from;
            if (at >= size)
                continue;
            auto &[times, ms] = places[at];
            ++times;
            ms += thread.cpu_ms / double(running);
        }
    }
    std::FILE *file = std::fopen((out + ".places").c_str(), "w");
    if (!file)
        return;
    for (const auto &[at, held] : places)
        std::fprintf(file, "%llx %u %.6f\n", static_cast<unsigned long long>(at), held.first, held.second);
    std::fclose(file);
}

void run(double start, double seconds, std::string out)
{
    name_this_thread("BF Profile");
    std::this_thread::sleep_for(std::chrono::duration<double>(start));
    const char *const wanted_all = std::getenv("BF_RENDER_PROFILE_ALL");
    const bool all = wanted_all && *wanted_all && *wanted_all != '0';
    std::vector<Sampled> threads;
    add_threads(threads);
    if (!all)
    {
        keep_busy(threads);
        const std::size_t expected = std::size_t(seconds * 1000.0) + 16;
        for (Sampled &thread : threads)
        {
            thread.addresses.reserve(expected * 24);
            thread.stacks.reserve(expected);
        }
    }
    in_system_call(0);
    timeBeginPeriod(1);
    // A thread stands still while this one walks its stack. On a full PC this one could lose its processor meanwhile,
    // and frames took up to three seconds.
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    const std::uint64_t ticks = __rdtsc();
    const std::uint64_t first = g_frames.load();
    const auto begun = Clock::now();
    const auto end = begun + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(seconds));
    auto look = begun + std::chrono::milliseconds(250);
    while (Clock::now() < end)
    {
        for (Sampled &thread : threads)
        {
            const float at = std::chrono::duration<float, std::milli>(Clock::now() - begun).count();
            ULONG64 cycles = 0;
            if (all && QueryThreadCycleTime(thread.handle, &cycles))
            {
                // It did not run since the last sample, so it stands where it stood.
                const Stack *last = thread.stacks.empty() ? nullptr : &thread.stacks.back();
                if (last && cycles == thread.seen && in_system_call(thread.addresses[last->begin]))
                {
                    thread.stacks.push_back({last->begin, last->count, at});
                    continue;
                }
                thread.seen = cycles;
            }
            DWORD64 stack[kDepth];
            if (SuspendThread(thread.handle) == DWORD(-1))
                continue;
            const int count = walk(thread, stack);
            ResumeThread(thread.handle);
            if (!count)
                continue;
            thread.stacks.push_back({std::uint32_t(thread.addresses.size()), std::uint32_t(count), at});
            thread.addresses.insert(thread.addresses.end(), stack, stack + count);
        }
        if (all && Clock::now() > look)
        {
            add_threads(threads);
            look = Clock::now() + std::chrono::milliseconds(250);
        }
        Sleep(1);
    }
    const double wall = std::chrono::duration<double, std::milli>(Clock::now() - begun).count();
    const std::uint64_t frames = std::max<std::uint64_t>(1, g_frames.load() - first);
    const double ticks_ms = double(__rdtsc() - ticks) / wall; // a thread's cycles are counted at this rate
    double sum = 0.0;
    for (Sampled &thread : threads)
    {
        ULONG64 now = 0;
        if (QueryThreadCycleTime(thread.handle, &now))
            thread.cpu_ms = double(now - thread.cycles) / ticks_ms / double(frames);
        thread.name = name_of(thread.handle);
        sum += thread.cpu_ms;
    }
    timeEndPeriod(1);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    const DWORD drawing = g_drawing_thread.load();
    std::sort(threads.begin(), threads.end(), [&](const Sampled &a, const Sampled &b) {
        return a.id == drawing || (b.id != drawing && a.cpu_ms > b.cpu_ms);
    });
    std::FILE *file = std::fopen(out.c_str(), "w");
    if (!file)
        return;
    std::fprintf(file, "%llu frames in %.0f ms: %.3f ms a frame\n", static_cast<unsigned long long>(frames), wall,
                 wall / double(frames));
    std::fprintf(file, "%zu threads, %.3f ms of processor time a frame, %.0f ms in all\n", threads.size(), sum,
                 sum * double(frames));
    for (const Sampled &thread : threads)
        if (thread.cpu_ms >= sum * 0.002)
            std::fprintf(file, "%8.3f %5.1f%%  %s (%lu)\n", thread.cpu_ms, 100.0 * thread.cpu_ms / sum,
                         thread.name.empty() ? "no name" : thread.name.c_str(), static_cast<unsigned long>(thread.id));
    const char *const wanted_places = std::getenv("BF_RENDER_PROFILE_PLACES");
    if (wanted_places && *wanted_places && *wanted_places != '0')
        write_places(out, threads);
    Names names;
    const char *const wanted_step = std::getenv("BF_RENDER_PROFILE_STEP");
    const double step = wanted_step ? std::atof(wanted_step) : 0.0;
    for (Sampled &thread : threads)
    {
        if (!all || thread.id == drawing || thread.cpu_ms >= sum * 0.01)
        {
            print_thread(file, names, thread, wall / double(frames), thread.id == drawing);
            if (step > 0.0)
                print_steps(file, names, thread, step);
        }
        CloseHandle(thread.handle);
    }
    std::fclose(file);
    bf::runtime::log_message(bf::runtime::LogLevel::info, "render: the profile is in {}", {std::string_view(out)});
}

// A frame or a tick of the thread that calls. The first one starts the profile.
void note_frame(const char *wanted, const std::string &out)
{
    g_frames.fetch_add(1, std::memory_order_relaxed);
    // The loading screens come from the game's main thread, the frames after them from its render thread.
    g_drawing_thread.store(GetCurrentThreadId(), std::memory_order_relaxed);
    static MeasurementStart start;
    if (start.counts(wanted))
        std::thread(run, start.from, start.seconds, out).detach();
}

} // namespace

void profile_frame()
{
    static const char *const wanted = std::getenv("BF_RENDER_PROFILE");
    if (!wanted)
        return;
    const char *const out = std::getenv("BF_RENDER_PROFILE_OUT");
    note_frame(wanted, out && *out ? out : "render-profile.txt");
}

void profile_tick()
{
    static const char *const wanted = std::getenv("BF_SERVER_PROFILE");
    if (wanted)
        note_frame(wanted, beside_log("server-profile.txt"));
}

#else

void profile_frame() {}
void profile_tick() {}

#endif

} // namespace bf::app::render
