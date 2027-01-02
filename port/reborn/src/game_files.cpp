#include <bf/reborn/cache_keeper.h>
#include <bf/reborn/game_files.h>
#include <bf/reborn/host.h>
#include <bf/reborn/large_reads.h>
#include <bf/reborn/log.h>
#include <bf/reborn/unpack.h>

#include "platform/core/thread_name.h"
#include "platform/split/link.h"

#include <algorithm>
#include <cstring>
#include <exception>
#include <iterator>
#include <memory>
#include <mutex>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

extern "C" unsigned long mz_crc32(unsigned long before, const unsigned char *data, std::size_t size); // checksum.cpp

namespace bf::reborn
{

namespace
{

namespace fs = std::filesystem;
using namespace std::chrono_literals;

constexpr auto kStands = 20s, kEvery = 2s, kAfterStart = 5s;
constexpr const char *kFell = "the run before this one had no end";

// A gzip member's last words are the checksum and the size of what it holds. Two of the archives' heads have zeros behind them.
bool whole(const std::uint8_t *data, std::size_t size, std::vector<std::uint8_t> &out)
{
    if (!unpack_gzip(data, size, out))
        return false;
    const std::uint32_t words[] = {static_cast<std::uint32_t>(mz_crc32(0, out.data(), out.size())),
                                   static_cast<std::uint32_t>(out.size())};
    std::uint8_t end[sizeof(words)];
    std::memcpy(end, words, sizeof(end));
    const std::uint8_t *const last = data + size, *const from = last - std::min<std::size_t>(size, 4096);
    return std::search(from, last, std::begin(end), std::end(end)) != last;
}

// Of the four archives that are not packed only the head has a checksum.
bool whole_archive(const fs::path &path)
{
    // Not by turns: this thread's reads wait for the game's on Windows, and the game would wait for its turn meanwhile.
    LargeReads file(path, false);
    if (file.size() < 8)
        return false;
    const std::unique_ptr<std::uint8_t[]> bytes(new std::uint8_t[file.size()]);
    const std::uint8_t *const data = bytes.get();
    if (!file.read(bytes.get(), file.size()) || std::memcmp(data, "FbRB", 4) != 0)
        return false;
    const std::size_t head = std::size_t(data[4]) << 24 | data[5] << 16 | data[6] << 8 | data[7];
    if (head > file.size() - 8)
        return false;
    std::vector<std::uint8_t> out;
    if (!whole(data + 8, head, out))
        return false;
    const std::uint8_t *const rest = data + 8 + head;
    const std::size_t size = file.size() - 8 - head;
    return size < 2 || rest[0] != 0x1F || rest[1] != 0x8B || whole(rest, size, out);
}

struct Tell
{
    std::mutex lock;
    std::function<void()> how;
};
Tell &tell()
{
    static Tell &one = *new Tell; // the watch's thread may outlive everything
    return one;
}
bool nobody_listens()
{
    const std::lock_guard hold(tell().lock);
    return !tell().how;
}

// True: a broken one was found, and the player hears of it.
bool look(const fs::path &game, const char *why, const std::function<bool()> &stop = nobody_listens)
{
    const auto began = std::chrono::steady_clock::now();
    const std::string broken = broken_game_file(game, stop);
    const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - began).count();
    if (broken.empty() && stop && stop())
        return false; // the program ended before all were looked at
    if (broken.empty())
    {
        REXLOG_INFO("game files: {}, so their checksums were looked at for {} ms: none is broken", why, took);
        return false;
    }
    REXLOG_ERROR("game files: {}, and {} is not as it was made, or cannot be read. The game must be set up again", why, broken);
    const std::lock_guard hold(tell().lock);
    if (tell().how)
        tell().how();
    return true;
}

} // namespace

bool whole_game_file(const fs::path &archive)
{
    if (whole_archive(archive))
        return true;
    std::error_code error;
    if (!fs::exists(archive, error))
        return false;
    std::this_thread::sleep_for(1s); // whoever looks for viruses may hold a file for a moment
    return whole_archive(archive);
}

std::string broken_game_file(const fs::path &game, const std::function<bool()> &stop)
{
    std::error_code error;
    std::vector<fs::path> archives;
    for (fs::recursive_directory_iterator at(game / "dist", error), end; !error && at != end; at.increment(error))
        if (at->path().extension() == ".fbrb" && at->is_regular_file(error))
            archives.push_back(at->path());
    std::ranges::sort(archives);
    for (const fs::path &one : archives)
    {
        if (stop && stop())
            return {};
        if (whole_game_file(one))
            continue;
        const std::u8string name = one.lexically_relative(game).generic_u8string();
        return {name.begin(), name.end()};
    }
    return {};
}

void on_broken_game(std::function<void()> how)
{
    const std::lock_guard hold(tell().lock);
    tell().how = std::move(how);
}

bool testing::GameStands::ask(std::chrono::milliseconds now, std::uint32_t pictures, std::uint32_t files, bool loads, std::uint32_t makings)
{
    if (std::exchange(pictures_, pictures) != pictures)
        picture_ = now;
    const bool made = std::exchange(makings_, makings) != makings;
    if (std::exchange(files_, files) != files || made)
        file_ = now;
    // Without a file of its own the game was not started: our menu stands before it, and may have a map made for as long.
    return files && now - file_ >= kStands && (loads || now - picture_ >= kStands);
}

namespace
{

void watch(const fs::path &game)
{
    std::this_thread::sleep_for(kAfterStart);
    // A second game (split screen, the main menu's beach) is ended by the first one and never writes its own end. The first one
    // looks at the same files.
    if (!bf::split::Link::is_second() && program_fell() && look(game, kFell))
        return;
    testing::GameStands stands;
    const auto began = std::chrono::steady_clock::now();
    while (!nobody_listens())
    {
        const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - began);
        if (stands.ask(now, g_game_signs.pictures, g_game_signs.files, level_loads(), g_game_signs.makings))
        {
            look(game, "the game stands since 20 s");
            return; // the archives do not change while the program runs
        }
        std::this_thread::sleep_for(kEvery);
    }
}

void caught(const std::function<void()> &work)
{
    try
    {
        work();
    }
    catch (const std::exception &error) // an archive is held in memory whole: a PC without room for it says nothing of the file
    {
        REXLOG_WARN("game files: they could not be looked at: {}", error.what());
    }
}

} // namespace

void watch_game_files(const fs::path &game)
{
    std::thread([game] {
        name_this_thread("BF Game files");
        behind_the_game(true);
        caught([&game] { watch(game); });
    }).detach();
}

void look_after_a_crash(const fs::path &game, const fs::path &reports)
{
    if (program_crashed(reports))
        caught([&game] { look(game, kFell, {}); });
}

} // namespace bf::reborn
