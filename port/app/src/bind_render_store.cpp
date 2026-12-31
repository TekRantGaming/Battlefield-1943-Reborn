// A folder of our own for the shaders that NVIDIA's driver compiled (docs/r2d/platform.md, "Speed").
//
// The driver keeps two things of each pipeline: our program's file of results (<cache>/renderer/5841097E.vkcache), which
// it gives us through Vulkan, and a store of its own, by default in the user's folder with those of all other games. Our
// file is packed with a dictionary that lies in that store alone. With the store gone, because the driver made room for
// other games, someone cleaned it, or another copy of the program held the first one, the file was of no use: a start
// compiled all the game's pipelines again, 230 to 290 s of processor time, half a minute with sixteen processors and
// minutes with four. In our cache folder the two stay together, and nobody else's games count against its room.
//
// The driver reads the place from the process's environment when it is loaded, which Vulkan does for the first instance
// of the process. That one is not our renderer's: Reborn makes it to list the graphics cards. No other driver and no
// layer reads the name.
//
// The store of the default place is not taken over: what NativeXRenderer had the driver compile there does not fit our
// shaders (measured 24 December 2026).
#include "bind_render_store.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include <bf/reborn/disk_turn.h>
#include <bf/runtime/log.h>

#include "platform/core/files/disk_kind.h"
#include "platform/core/thread_name.h"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace bf::app::render
{

namespace
{

// Whoever started us may have given a place already: a test, or the player.
bool given(const char *name)
{
#if defined(_WIN32)
    return GetEnvironmentVariableA(name, nullptr, 0) || GetLastError() != ERROR_ENVVAR_NOT_FOUND;
#else
    return std::getenv(name) != nullptr;
#endif
}

void set(const char *name, const std::filesystem::path &value)
{
#if defined(_WIN32)
    SetEnvironmentVariableW(std::filesystem::path(name).c_str(), value.c_str());
#else
    setenv(name, value.c_str(), 1);
#endif
}

// A driver that is sent to a folder it cannot write to keeps nothing at all, and every start compiles again (measured).
bool can_write(const std::filesystem::path &folder)
{
    const std::filesystem::path file = folder / "test";
    const bool written = static_cast<bool>(std::ofstream(file) << "test" << std::flush);
    std::error_code ignored;
    std::filesystem::remove(file, ignored);
    return written;
}

// ---- a hard disk ----
//
// One pipeline from the store is six reads here and there (measured). After a start of the PC, when none of the file is in
// Windows' memory yet, that is 0.4 ms on an SSD and 50 ms and more on a hard disk: seconds for the menu's, and half a
// minute for a map's while the player waits for the match. So the store's files are read from their beginning to their
// end beside the start, 230 MB at most when every map has been made. The menu's pipelines were made first and lie at the
// beginning. The driver opens and uses its files as before while we read them.
#if defined(_WIN32)

void read_ahead(const std::filesystem::path &store)
{
    using Clock = std::chrono::steady_clock;
    constexpr std::uint64_t kSoon = 16u << 20;  // the menu's part
    constexpr std::uint64_t kMost = 512u << 20; // several versions of the driver: the newest files count
    name_this_thread("BF Store ahead");
    const Clock::time_point begun = Clock::now();
    std::vector<std::pair<std::filesystem::file_time_type, std::filesystem::path>> files;
    std::error_code error;
    for (std::filesystem::recursive_directory_iterator at(store, error), end; !error && at != end; at.increment(error))
    {
        std::error_code unknown;
        if (const auto written = at->last_write_time(unknown); !unknown && at->is_regular_file(unknown))
            files.emplace_back(written, at->path());
    }
    std::ranges::sort(files, std::greater());
    const bool by_turns = reborn::reads_by_turns(store);
    std::vector<char> buffer(reborn::kDiskTurn);
    std::uint64_t all = 0;
    bool behind = false;
    for (const auto &[written, path] : files)
    {
        const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                        nullptr, OPEN_EXISTING, 0, nullptr);
        if (file == INVALID_HANDLE_VALUE)
            continue;
        for (DWORD got = 0; all < kMost;)
        {
            while (behind && reborn::disk_readers()) // the game's files first
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            {
                const reborn::DiskTurn turn(by_turns && !behind);
                if (!ReadFile(file, buffer.data(), DWORD(behind ? buffer.size() / 8 : buffer.size()), &got, nullptr) || !got)
                    break;
            }
            all += got;
            if (!behind && all >= kSoon) // the disk serves everybody else first from here on
                behind = SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN);
        }
        CloseHandle(file);
    }
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - begun).count();
    if (all)
        runtime::write_log(runtime::LogLevel::info, "render: the driver's compiled shaders: {} MB read ahead in {} ms",
                           all >> 20, ms);
}

#endif

} // namespace

void own_driver_store(const std::filesystem::path &cache_root)
{
    // BF_RENDER_OWN_STORE=0: the driver's own place, as every other program has it.
    const char *const wanted = std::getenv("BF_RENDER_OWN_STORE");
    if (cache_root.empty() || (wanted && std::string_view(wanted) == "0") || given("__GL_SHADER_DISK_CACHE_PATH"))
        return;
    std::error_code error;
    const std::filesystem::path folder = std::filesystem::absolute(cache_root / "driver", error);
    if (!error)
        std::filesystem::create_directories(folder, error); // the driver does not make it
    if (error || !can_write(folder))
    {
        runtime::write_log(runtime::LogLevel::warn,
                           "render: the cache takes no files, so the driver keeps its compiled shaders in its own place");
        return;
    }
    set("__GL_SHADER_DISK_CACHE_PATH", folder);
    // Room for the shaders of several versions of the driver. It makes room itself then.
    if (!given("__GL_SHADER_DISK_CACHE_SIZE"))
        set("__GL_SHADER_DISK_CACHE_SIZE", "1073741824");
#if defined(_WIN32)
    // BF_RENDER_STORE_AHEAD=1: on any disk, 0: on none.
    const char *const ahead = std::getenv("BF_RENDER_STORE_AHEAD");
    if (ahead ? *ahead != '0' : disk_seeks(folder).value_or(true))
        std::thread(read_ahead, folder).detach();
#endif
}

} // namespace bf::app::render
