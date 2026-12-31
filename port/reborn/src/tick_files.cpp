// The small files between a server's tick and its host (bf/reborn/tick_files.h).
#include "bf/reborn/tick_files.h"

#include "platform/core/thread_name.h"

#include <algorithm>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include <rex/cvar.h>
#include <rex/logging.h>

REXCVAR_DEFINE_BOOL(bf_tick_files_thread, true, "BF1943",
                    "Dedicated server: the small files between the server and its host are written and read by a thread of "
                    "their own, so a disk that does not answer stops no tick (off: in the tick)");

namespace bf::reborn::tick_files
{
namespace
{

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
using std::chrono::milliseconds;

constexpr milliseconds kLook{1000};  // between two looks at a file that is read
constexpr milliseconds kAgain{1000}; // before a write that failed is tried again
constexpr double kLongMs = 100.0;    // a file that takes longer is told, since a tick would have stood still
constexpr int kTold = 50;            // of them in one run. From a second on each is told, as a warning
constexpr double kVeryLongMs = 1000.0;
constexpr std::size_t kMostLines = std::size_t{4} << 20; // of the lines that wait for a file that does not open

enum class Kind
{
    text,  // the whole file, its lines ended as the system does
    bytes, // the whole file as it is
    lines, // at the file's end
    anew,  // the file begins with them
};
struct Text
{
    Kind kind = Kind::text;
    std::string text;
    std::uint64_t since = 0; // the number of the oldest hand over that the file still waits for
    Clock::time_point from;  // not before
};
struct Seen
{
    std::string text;
    Clock::time_point next;
};
struct Work
{
    void (*work)() = nullptr;
    milliseconds every{};
    Clock::time_point next;
};

// BF_DEV_SLOW_FILES=<ms> (tests, patches/0025 has it too): every use of a file takes so long.
void as_a_slow_disk()
{
    static const int slow = [] {
        const char *value = std::getenv("BF_DEV_SLOW_FILES");
        return value ? std::atoi(value) : 0;
    }();
    if (slow > 0)
        std::this_thread::sleep_for(milliseconds(slow));
}

// False: nothing was written, and the text may be tried again.
bool write(const fs::path &file, const Text &text)
{
    as_a_slow_disk();
    std::error_code error;
    const bool whole = text.kind == Kind::text || text.kind == Kind::bytes;
    fs::path to = file;
    if (whole)
        to += ".new";
    const auto mode = std::ios::out | (text.kind == Kind::lines ? std::ios::app : std::ios::trunc) |
                      (text.kind == Kind::bytes ? std::ios::binary : std::ios::openmode{});
    std::ofstream out(to, mode);
    if (!out)
    {
        fs::create_directories(file.parent_path(), error);
        out.clear();
        out.open(to, mode);
    }
    if (!out)
        return false;
    out.write(text.text.data(), std::streamsize(text.text.size()));
    out.close();
    if (!whole)
        return true; // half a line on a full disk is not written twice
    if (!out)
        return false;
    fs::rename(to, file, error);
    return !error;
}

std::string read_whole(const fs::path &file)
{
    as_a_slow_disk();
    std::ifstream in(file);
    std::ostringstream out;
    if (in)
        out << in.rdbuf();
    return out.str();
}

class Files
{
public:
    static Files &get()
    {
        static Files *const one = new Files; // never freed: its thread runs until the process ends
        return *one;
    }

    void hand_over(const fs::path &file, Kind kind, std::string text)
    {
        std::lock_guard lock(mutex_);
        ++handed_over_;
        const auto [at, first] = texts_.try_emplace(file);
        Text &waiting = at->second;
        if (first)
            waiting.since = handed_over_;
        if (!first && kind == Kind::lines)
            join(waiting, text); // behind what waits already, whatever that is
        else
            waiting.kind = kind, waiting.text = std::move(text), waiting.from = {};
        begin();
    }
    std::string read(const fs::path &file)
    {
        {
            std::lock_guard lock(mutex_);
            if (const auto at = seen_.find(file); at != seen_.end())
                return at->second.text;
        }
        std::string text = read_whole(file);
        std::lock_guard lock(mutex_);
        seen_[file] = {text, Clock::now() + kLook};
        begin();
        return text;
    }
    void repeat(void (*work)(), milliseconds every)
    {
        std::lock_guard lock(mutex_);
        for (const Work &one : works_)
            if (one.work == work)
                return;
        works_.push_back({work, every, Clock::now()});
        begin();
    }
    void finish(const fs::path &file, milliseconds most)
    {
        std::unique_lock lock(mutex_);
        done_.wait_for(lock, most, [&] { return !texts_.count(file) && writing_ != file; });
    }
    bool finish_all(milliseconds most)
    {
        std::string left;
        {
            std::unique_lock lock(mutex_);
            const std::uint64_t last = handed_over_; // the tick may go on and hand over more
            const auto waits = [&] {
                left.clear();
                if (!writing_.empty() && writing_since_ <= last)
                    left += ' ' + writing_.filename().string();
                for (const auto &[file, text] : texts_)
                    if (text.since <= last)
                        left += ' ' + file.filename().string();
                return !left.empty();
            };
            ++ending_; // nothing is read any more, and a write that failed is tried again at once
            wake_.notify_one();
            const bool good = done_.wait_for(lock, most, [&] { return !waits(); });
            --ending_;
            if (good)
                return true;
        }
        REXLOG_WARN("BF tick files: not written before the end:{}", left);
        return false;
    }

private:
    void begin() // with the lock
    {
        if (!std::exchange(running_, true))
            std::thread([this] { run(); }).detach();
        wake_.notify_one();
    }

    // One of each kind in turn, so that none waits for good behind another.
    void run()
    {
        bf::name_this_thread("BF Tick files");
        std::unique_lock lock(mutex_);
        for (;;)
        {
            const auto now = Clock::now();
            auto next = now + std::chrono::hours(1);
            const bool wrote = write_one(lock, now, next), looked = !ending_ && look_at_one(lock, now, next),
                       worked = !ending_ && work_one(lock, now, next);
            if (!wrote && !looked && !worked)
                wake_.wait_until(lock, next);
        }
    }

    static void join(Text &waiting, const std::string &lines)
    {
        if (waiting.text.size() + lines.size() <= kMostLines)
            waiting.text += lines;
    }

    bool write_one(std::unique_lock<std::mutex> &lock, Clock::time_point now, Clock::time_point &next)
    {
        // The files in their turn: the first that is due after the one written last.
        auto due = texts_.end();
        for (auto at = texts_.begin(); at != texts_.end(); ++at)
        {
            if (at->second.from > now && !ending_)
                next = std::min(next, at->second.from);
            else if (due == texts_.end() || (due->first <= written_ && at->first > written_))
                due = at;
        }
        if (due == texts_.end())
            return false;
        writing_ = written_ = due->first;
        Text text = std::move(due->second);
        writing_since_ = text.since;
        texts_.erase(due);
        bool good = false;
        outside(lock, written_, [&] { good = write(written_, text); });
        if (!good)
        {
            text.from = Clock::now() + kAgain;
            const auto newer = texts_.find(written_);
            if (newer != texts_.end() && newer->second.kind != Kind::lines)
                newer->second.since = text.since; // it takes the place of this one
            else
            {
                if (newer != texts_.end())
                    join(text, newer->second.text);
                texts_[written_] = std::move(text);
            }
            if (ending_)
                wake_.wait_for(lock, milliseconds(20)); // the finish_all that waits has the lock meanwhile
        }
        writing_.clear();
        done_.notify_all();
        return true;
    }

    bool look_at_one(std::unique_lock<std::mutex> &lock, Clock::time_point now, Clock::time_point &next)
    {
        for (auto &[file, seen] : seen_) // nothing is ever taken out, so both stay where they are
        {
            if (seen.next > now)
            {
                next = std::min(next, seen.next);
                continue;
            }
            std::string text;
            outside(lock, file, [&] { text = read_whole(file); });
            seen = {std::move(text), Clock::now() + kLook};
            return true;
        }
        return false;
    }

    bool work_one(std::unique_lock<std::mutex> &lock, Clock::time_point now, Clock::time_point &next)
    {
        for (std::size_t i = 0; i < works_.size(); ++i)
        {
            if (works_[i].next > now)
            {
                next = std::min(next, works_[i].next);
                continue;
            }
            const auto work = works_[i].work;
            outside(lock, "a folder of the host", [&] { as_a_slow_disk(), work(); });
            works_[i].next = Clock::now() + works_[i].every;
            return true;
        }
        return false;
    }

    template <class Use> void outside(std::unique_lock<std::mutex> &lock, const fs::path &what, const Use &use)
    {
        lock.unlock();
        const auto begun = Clock::now();
        use();
        const double ms = std::chrono::duration<double, std::milli>(Clock::now() - begun).count();
        if (ms >= kVeryLongMs)
            REXLOG_WARN("BF tick files: {} took {:.1f} s: this disk does not keep up. No tick waited for it",
                        what.filename().string(), ms / 1000.0);
        else if (ms >= kLongMs && told_++ < kTold)
            REXLOG_INFO("BF tick files: {} took {:.0f} ms, and no tick waited for it", what.filename().string(), ms);
        lock.lock();
    }

    std::mutex mutex_;
    std::condition_variable wake_, done_;
    bool running_ = false;
    int ending_ = 0; // who waits in finish_all
    std::uint64_t handed_over_ = 0;
    std::map<fs::path, Text> texts_; // what waits, one for each file
    std::map<fs::path, Seen> seen_;
    std::vector<Work> works_;
    fs::path writing_; // none: empty
    std::uint64_t writing_since_ = 0;
    // The thread's alone.
    fs::path written_;
    int told_ = 0;
};

bool on()
{
    return REXCVAR_GET(bf_tick_files_thread);
}

bool hand_over(const fs::path &file, Kind kind, std::string text)
{
    if (!on())
        return write(file, {.kind = kind, .text = std::move(text)});
    Files::get().hand_over(file, kind, std::move(text));
    return true;
}
} // namespace

bool write_text(const fs::path &file, std::string text)
{
    return hand_over(file, Kind::text, std::move(text));
}

bool write_bytes(const fs::path &file, std::string bytes)
{
    return hand_over(file, Kind::bytes, std::move(bytes));
}

bool append_text(const fs::path &file, std::string lines, bool anew)
{
    return hand_over(file, anew ? Kind::anew : Kind::lines, std::move(lines));
}

std::string read(const fs::path &file)
{
    return on() ? Files::get().read(file) : read_whole(file);
}

void repeat(void (*work)(), milliseconds every)
{
    if (on())
        return Files::get().repeat(work, every);
    static std::map<void (*)(), Clock::time_point> next; // the server's thread alone
    if (const auto now = Clock::now(); now >= next[work])
    {
        next[work] = now + every;
        as_a_slow_disk();
        work();
    }
}

void finish(const fs::path &file, milliseconds most)
{
    if (on())
        Files::get().finish(file, most);
}

bool finish_all(milliseconds most)
{
    return !on() || Files::get().finish_all(most);
}

} // namespace bf::reborn::tick_files
