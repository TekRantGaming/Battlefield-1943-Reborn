// One reader after the other, for the game's files on a disk that seeks.
//
// A hard disk reads 90 MB a second and more for one reader. For six at once its arm goes to another file after every
// small piece, and all of them together get a fifth of that. A first start is six at once: three threads look for the
// shaders in the game's archives, others take the menus' pictures, the music, the fonts and the pictures of the keys out
// of them (BF_DEV_SLOW_DISK=12,90: 15.3 s until the shaders were there, for 1.4 s of reading). SDK 0.12 and Reborn read
// that way.
//
// So whoever reads much there takes turns with the others, eight megabytes each. The turns are given in the order in
// which they were asked for, and meanwhile the others unpack what they have. On an SSD nobody waits.
//
// 25 December 2026, a first start straight into Guadalcanal on that played disk, with this and large_reads.h and
// without them (BF_DISK_TURNS=0): the shaders were read in 3.2 s and in 25.9 s, the level was loaded in 6.9 s and 14.9 s.
#include <bf/reborn/disk_turn.h>

#include "platform/core/files/disk_kind.h"

#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <mutex>

namespace bf::reborn
{

namespace
{

std::mutex g_mutex;
std::condition_variable g_next;
std::uint64_t g_asked = 0, g_through = 0;

} // namespace

bool reads_by_turns(const std::filesystem::path &folder)
{
    // BF_DISK_TURNS=0: all at once, as in the original. 1: by turns on every disk.
    if (const char *const wanted = std::getenv("BF_DISK_TURNS"))
        return *wanted == '1';
    return disk_seeks(folder).value_or(false);
}

DiskTurn::DiskTurn(bool by_turns) : held_(by_turns)
{
    if (!held_)
        return;
    std::unique_lock lock(g_mutex);
    const std::uint64_t mine = g_asked++;
    g_next.wait(lock, [&] { return g_through == mine; });
}

DiskTurn::~DiskTurn()
{
    if (!held_)
        return;
    {
        const std::lock_guard lock(g_mutex);
        ++g_through;
    }
    g_next.notify_all();
}

std::size_t disk_readers()
{
    const std::lock_guard lock(g_mutex);
    return std::size_t(g_asked - g_through);
}

} // namespace bf::reborn
