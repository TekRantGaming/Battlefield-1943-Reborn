// Which part of a start took the time, and what the PC did meanwhile.
//
// One first start of 23 December 2026 stood for 13 s in place of half a second. The log had a hole of 13 s in it, and nothing
// said whether the disk, another program or we ourselves were the reason. It never came again here, so it cannot be looked
// for: a player's log has to say it. SDK 0.12 and Reborn tell nothing of the kind.
//
// The window's thread names its parts. A thread of its own sleeps until the patience with one is over, so a quick start wakes
// nobody. Then it writes down what tells the reasons apart: a processor's time (we compute), the disk's (it is busy, with
// our bytes or with somebody else's), the large read that is under way, the free memory.
#include <bf/reborn/start_parts.h>

#include "platform/core/files/disk_load.h"
#include "platform/core/thread_name.h"

#include <bf/reborn/log.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <format>
#include <memory>
#include <mutex>
#include <optional>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#if !defined(_WIN32)
#include <pthread.h>
#include <unistd.h>
#endif

namespace bf::reborn
{

namespace
{

using Clock = std::chrono::steady_clock;

double seconds(Clock::duration time)
{
    return std::chrono::duration<double>(time).count();
}

// What the program has used and read so far.
struct Used
{
    double processor = 0, read_mb = 0;
    std::uint64_t reads = 0;
};

#if defined(_WIN32)

double of(const FILETIME &kernel, const FILETIME &user)
{
    const auto ticks = [](const FILETIME &t) { return double(std::uint64_t(t.dwHighDateTime) << 32 | t.dwLowDateTime); };
    return (ticks(kernel) + ticks(user)) / 1e7;
}

Used used_now()
{
    Used out;
    FILETIME made, ended, kernel, user;
    if (GetProcessTimes(GetCurrentProcess(), &made, &ended, &kernel, &user))
        out.processor = of(kernel, user);
    IO_COUNTERS io{};
    if (GetProcessIoCounters(GetCurrentProcess(), &io))
        out.read_mb = double(io.ReadTransferCount) / 1e6, out.reads = io.ReadOperationCount;
    return out;
}

double free_memory_gb()
{
    MEMORYSTATUSEX state{};
    state.dwLength = sizeof(state);
    return GlobalMemoryStatusEx(&state) ? double(state.ullAvailPhys) / 1e9 : 0;
}

// From the moment the system made the program to now.
double seconds_of_life()
{
    FILETIME made, ended, kernel, user, now;
    if (!GetProcessTimes(GetCurrentProcess(), &made, &ended, &kernel, &user))
        return 0;
    GetSystemTimeAsFileTime(&now);
    return of(now, {}) - of(made, {});
}

#else

Used used_now()
{
    Used out;
    timespec at{};
    if (!clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &at))
        out.processor = double(at.tv_sec) + double(at.tv_nsec) / 1e9;
    if (std::FILE *const file = std::fopen("/proc/self/io", "r"))
    {
        unsigned long long bytes = 0, written = 0, calls = 0;
        if (std::fscanf(file, "rchar: %llu wchar: %llu syscr: %llu", &bytes, &written, &calls) == 3)
            out.read_mb = double(bytes) / 1e6, out.reads = calls;
        std::fclose(file);
    }
    return out;
}

double free_memory_gb()
{
    unsigned long long kb = 0;
    if (std::FILE *const file = std::fopen("/proc/meminfo", "r"))
    {
        char line[128];
        while (std::fgets(line, sizeof line, file) && std::sscanf(line, "MemAvailable: %llu", &kb) != 1)
        {
        }
        std::fclose(file);
    }
    return double(kb) * 1024 / 1e9;
}

double seconds_of_life()
{
    return 0; // the system counts it in hundredths since the PC began: not worth the reading
}

#endif

struct Disk
{
    const char *whose;
    std::unique_ptr<bf::DiskLoad> load;
    std::optional<bf::DiskCounts> before;
};

struct Read
{
    std::filesystem::path file;
    std::size_t bytes = 0;
    Clock::time_point began;
    bool under_way = false;
};

struct Start
{
    std::mutex lock;
    std::condition_variable changed;
    std::atomic<bool> watched{false};
    bool through = false, threaded = false;
    double before_ours = 0; // from the system's making of the program to the first part
    const char *name = nullptr;
    Clock::time_point began;
    Clock::duration patience{}, next_word{};
    Used before;
    std::vector<Disk> disks;
    std::array<Read, 16> reads;
    Read longest; // of the part, and `took` how long
    double took = 0;
    std::vector<std::pair<const char *, double>> parts;
    StartTold words;

    std::string meanwhile(Clock::time_point now);
    std::string tell(Clock::time_point now, bool over);
    void end_part(Clock::time_point now);
    void watch();
};

// Never freed: its thread may still sleep when the program ends.
Start &start()
{
    static Start *const one = new Start;
    return *one;
}

std::string shown(const Read &read)
{
    const std::u8string name = read.file.filename().u8string();
    return std::format("{:.1f} MB of {}", double(read.bytes) / 1e6, std::string(name.begin(), name.end()));
}

std::string Start::meanwhile(Clock::time_point now)
{
    const Used used = used_now();
    std::string out = std::format("the program used {:.1f} s of a processor and read {:.0f} MB in {} calls",
                                  used.processor - before.processor, used.read_mb - before.read_mb, used.reads - before.reads);
    const double time = std::max(seconds(now - began), 0.001);
    for (const Disk &disk : disks)
        if (const auto counts = disk.load->now(); counts && disk.before)
            out += std::format("; the disk of {} was busy for {:.0f}% of it, read {:.0f} and wrote {:.0f} MB for all "
                               "programs, {} requests wait",
                               disk.whose, std::min(100.0, (counts->busy_seconds - disk.before->busy_seconds) / time * 100),
                               double(counts->read_bytes - disk.before->read_bytes) / 1e6,
                               double(counts->written_bytes - disk.before->written_bytes) / 1e6, counts->waiting);
    const Read *oldest = nullptr;
    for (const Read &read : reads)
        if (read.under_way && (!oldest || read.began < oldest->began))
            oldest = &read;
    if (oldest)
        out += std::format("; under way for {:.1f} s: {}", seconds(now - oldest->began), shown(*oldest));
    if (took >= 0.5)
        out += std::format("; the longest read took {:.1f} s: {}", took, shown(longest));
    return out + std::format("; {:.1f} GB of memory are free", free_memory_gb());
}

std::string Start::tell(Clock::time_point now, bool over)
{
    words.last = std::format("BF start: SLOW: {} {} {:.1f} s{}: {}", name, over ? "took" : "takes",
                             seconds(now - began), over ? "" : " so far", meanwhile(now));
    ++words.slow;
    return words.last;
}

void Start::end_part(Clock::time_point now)
{
    if (!name)
        return;
    if (patience.count() && now - began >= patience)
        REXLOG_WARN("{}", tell(now, true));
    parts.emplace_back(name, seconds(now - began));
    name = nullptr;
}

void Start::watch()
{
    bf::name_this_thread("BF Start watch");
    std::unique_lock hold(lock);
    while (!through)
    {
        if (!name || !patience.count())
        {
            changed.wait(hold);
            continue;
        }
        if (changed.wait_until(hold, began + next_word) != std::cv_status::timeout)
            continue;
        const auto now = Clock::now();
        if (through || !name || !patience.count() || now - began < next_word)
            continue;
        next_word *= 3; // after 2, 6, 18 s and so on: whoever ends the program meanwhile has the reason in the log too
        const std::string line = tell(now, false);
        hold.unlock(); // the disk that stands may be the log's as well, and the window's thread does not wait for it
        REXLOG_WARN("{}", line);
        hold.lock();
    }
}

} // namespace

void start_part(const char *name, std::chrono::milliseconds patience)
{
    Start &s = start();
    const auto now = Clock::now();
    {
        const std::lock_guard hold(s.lock);
        if (s.through)
            return;
        if (!s.watched.exchange(true))
            s.before_ours = seconds_of_life();
        s.end_part(now);
        s.name = name, s.began = now, s.patience = s.next_word = patience;
        s.before = used_now();
        s.took = 0;
        for (Disk &disk : s.disks)
            disk.before = disk.load->now();
        if (!s.threaded && patience.count())
        {
            try
            {
                std::thread([&s] { s.watch(); }).detach();
            }
            catch (const std::system_error &) // no thread left: the parts are told when they are over
            {
            }
            s.threaded = true;
        }
    }
    s.changed.notify_one();
}

void start_disks(const std::filesystem::path &game, const std::filesystem::path &player)
{
    Start &s = start();
    const std::lock_guard hold(s.lock);
    if (s.through)
        return;
    s.disks.clear();
    for (const auto &[whose, folder] : {std::pair{"the game's files", &game}, std::pair{"the player's files", &player}})
    {
        Disk disk{whose, std::make_unique<bf::DiskLoad>(*folder), {}};
        disk.before = disk.load->now();
        if (disk.before)
            s.disks.push_back(std::move(disk));
    }
    if (s.disks.size() == 2 && s.disks[0].load->name() == s.disks[1].load->name()) // as on most PCs
        s.disks[0].whose = "the game's and the player's files", s.disks.pop_back();
}

void start_through()
{
    Start &s = start();
    if (!s.watched.load(std::memory_order_relaxed)) // asked at every picture of the game
        return;
    {
        const std::lock_guard hold(s.lock);
        if (s.through)
            return;
        s.end_part(Clock::now());
        s.through = true;
        s.watched.store(false);
        double all = s.before_ours;
        std::string line;
        for (const auto &[name, time] : s.parts)
        {
            all += time;
            if (time >= 0.1)
                line += std::format(", {} {:.1f}", name, time);
        }
        REXLOG_INFO("BF start: {:.1f} s in parts: before our first line {:.1f}{}", all, s.before_ours, line);
        s.disks.clear();
    }
    s.changed.notify_one();
}

ReadUnderWay::ReadUnderWay(const std::filesystem::path &file, std::size_t bytes)
{
    Start &s = start();
    if (!s.watched.load(std::memory_order_relaxed))
        return;
    const std::lock_guard hold(s.lock);
    const auto free = std::ranges::find(s.reads, false, &Read::under_way);
    if (free == s.reads.end())
        return;
    *free = {file, bytes, Clock::now(), true};
    place_ = int(free - s.reads.begin());
}

ReadUnderWay::~ReadUnderWay()
{
    if (place_ < 0)
        return;
    Start &s = start();
    const std::lock_guard hold(s.lock);
    Read &read = s.reads[std::size_t(place_)];
    read.under_way = false;
    if (const double time = seconds(Clock::now() - read.began); time > s.took)
        s.took = time, s.longest = read;
}

StartTold start_told()
{
    Start &s = start();
    const std::lock_guard hold(s.lock);
    return s.words;
}

} // namespace bf::reborn
