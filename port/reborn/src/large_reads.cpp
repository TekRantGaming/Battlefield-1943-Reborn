#include <bf/reborn/disk_turn.h>
#include <bf/reborn/large_reads.h>
#include <bf/reborn/level_making.h>
#include <bf/reborn/start_parts.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>

#include <sys/stat.h>

namespace bf::reborn
{

LargeReads::LargeReads(const std::filesystem::path &file, bool turns) : name_(file)
{
    if ((kept_ = level_making::kept(file)))
    {
        size_ = kept_->size();
        return;
    }
#if defined(_WIN32)
    // As with a stream, others may read and write the file meanwhile. It is not marked as read from front to back only
    // (S): Windows gives the pages of such a file away first, and the game asks for the same archives again in a match.
    file_.reset(_wfopen(file.c_str(), L"rb"));
    struct _stat64 facts{};
    const bool known = file_ && _fstat64(_fileno(file_.get()), &facts) == 0;
#else
    file_.reset(std::fopen(file.c_str(), "rb"));
    struct stat facts{};
    const bool known = file_ && fstat(fileno(file_.get()), &facts) == 0 && S_ISREG(facts.st_mode);
#endif
    if (!known || facts.st_size <= 0 || std::uint64_t(facts.st_size) > SIZE_MAX)
        return;
    size_ = std::size_t(facts.st_size);
    by_turns_ = turns && reads_by_turns(file.parent_path());
    const char *const way = std::getenv("BF_DISK_TURNS");
    small_calls_ = way && *way == '0'; // the original's way in this too
}

std::size_t LargeReads::piece() const
{
    return by_turns_ ? kDiskTurn : std::size_t(1) << 20;
}

bool LargeReads::read(void *to, std::size_t bytes)
{
    if (!size_)
        return !bytes;
    if (kept_)
    {
        if (bytes > size_ - at_)
            return false;
        std::memcpy(to, kept_->data() + at_, bytes);
        at_ += bytes;
        return true;
    }
    for (auto *at = static_cast<std::uint8_t *>(to); bytes;)
    {
        const std::size_t most = by_turns_ ? kDiskTurn : small_calls_ ? 4096 : bytes, now = std::min(bytes, most);
        const DiskTurn turn(by_turns_);
        const ReadUnderWay under_way(name_, now); // behind the wait for the turn: the disk's time alone
        // A call for more than its own buffer holds goes from the C library to the system as it is.
        if (std::fread(at, 1, now, file_.get()) != now)
            return false;
        at += now;
        bytes -= now;
    }
    return true;
}

} // namespace bf::reborn
