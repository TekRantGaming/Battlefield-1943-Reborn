// What the threads do, and when, for a test: the beginning and the end of it, and the file (bind_render_timeline.h).
//
// render-timeline.bin, all numbers with the lowest byte first: "BFTL", the version 1, the ticks of a millisecond as a double,
// how many threads and how many lines there are (u64 both). Each thread: its number (u32), the length of its name (u32) and the
// name. Each line as bf::sync::Moment. scripts/r2d/timeline.py reads it.
#include "bind_render_timeline.h"

#include "bind_render_profile.h"
#include "reborn_net.h"
#include "renderer/sync/src/thread_name.h"
#include "renderer/sync/src/timeline.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <bf/runtime/log.h>

#if defined(_WIN32)
#include <windows.h>
#endif

namespace bf::app::render
{
namespace
{

using Clock = std::chrono::steady_clock;

std::mutex g_names_lock;
std::vector<std::string> g_names; // by the thread's number

std::string name_of_this_thread()
{
#if defined(_WIN32)
    PWSTR text = nullptr;
    std::string out;
    if (SUCCEEDED(GetThreadDescription(GetCurrentThread(), &text)) && text)
        for (const wchar_t *at = text; *at; ++at)
            out += *at < 128 ? char(*at) : '?';
    if (text)
        LocalFree(text);
    return out;
#else
    return {};
#endif
}

std::uint32_t number_of_this_thread()
{
    thread_local const std::uint32_t number = []
    {
        std::lock_guard<std::mutex> hold(g_names_lock);
        g_names.push_back(name_of_this_thread());
        return std::uint32_t(g_names.size() - 1);
    }();
    return number;
}

template <class T> void put(std::FILE *file, const T &value) { std::fwrite(&value, sizeof(value), 1, file); }

void run(double start, double seconds)
{
    name_this_thread("BF Timeline");
    std::this_thread::sleep_for(std::chrono::duration<double>(start));
    // A frame has up to a thousand lines, and a second up to 300 frames. 12 MB for each second that is asked for, 96 at
    // least and 768 at most.
    static bf::sync::Timeline line;
    std::vector<bf::sync::Moment> moments(std::clamp(std::size_t(seconds), std::size_t(8), std::size_t(64)) << 19);
    line.moments = moments.data();
    line.most = moments.size();
    line.thread = &number_of_this_thread;
    const auto begun = Clock::now();
    const std::uint64_t ticks = bf::sync::timeline_now();
    bf::sync::g_timeline.store(&line, std::memory_order_release);
    std::this_thread::sleep_for(std::chrono::duration<double>(seconds));
    bf::sync::g_timeline.store(nullptr, std::memory_order_release);
    const double in_ms = double(bf::sync::timeline_now() - ticks) /
                         std::chrono::duration<double, std::milli>(Clock::now() - begun).count();
    std::this_thread::sleep_for(std::chrono::milliseconds(200)); // whoever read the word before is through by now
    const std::string path = beside_log("render-timeline.bin");
    std::FILE *const file = std::fopen(path.c_str(), "wb");
    if (!file)
        return;
    std::lock_guard<std::mutex> hold(g_names_lock);
    const std::uint64_t count = std::min(line.count.load(), line.most);
    std::fwrite("BFTL", 4, 1, file);
    put(file, std::uint32_t(1));
    put(file, in_ms);
    put(file, std::uint64_t(g_names.size()));
    put(file, count);
    for (std::uint32_t i = 0; i < g_names.size(); ++i)
    {
        put(file, i);
        put(file, std::uint32_t(g_names[i].size()));
        std::fwrite(g_names[i].data(), 1, g_names[i].size(), file);
    }
    std::fwrite(moments.data(), sizeof(moments[0]), std::size_t(count), file);
    std::fclose(file);
    const std::uint64_t lost = line.count.load() - count;
    bf::runtime::log_message(bf::runtime::LogLevel::info, "render: what the threads did is in {}, {} lines, {} more had no room",
                             {std::string_view(path), std::string_view(std::to_string(count)),
                              std::string_view(std::to_string(lost))});
}

} // namespace

void timeline_frame(unsigned long long number)
{
    static const char *const wanted = std::getenv("BF_RENDER_TIMELINE");
    if (!wanted)
        return;
    static MeasurementStart start;
    static bool started = false;
    if (start.counts(wanted))
    {
        started = true;
        std::thread(run, start.from, start.seconds).detach();
    }
    if (started)
        bf::sync::timeline_add(bf::sync::Moment::kFrame, bf::sync::timeline_now(), number);
}

} // namespace bf::app::render
