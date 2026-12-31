// The title's file system as Reborn's code mounts a folder of its own on it (level_variants.cpp): SDK 0.12's names. The
// files are the files group's (T-0038), reached through the host.
#pragma once

#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "result.h"

namespace rex::filesystem
{

enum class ProviderType : std::uint8_t
{
    kHostDirectory,
    kSTFS,
    kDiscImage,
    kNull,
};

enum class MountFlags : std::uint8_t
{
    kNone = 0, // read only
    kWritable = 1,
};

struct MountEntry
{
    std::string path; // the guest's name of the device, such as \Device\Cdrom0
    ProviderType type = ProviderType::kHostDirectory;
    std::filesystem::path source; // the host's folder
    MountFlags flags = MountFlags::kNone;
    std::vector<std::string> null_paths;
};

// A device or link stays for the run, so its name is refused the second time, without regard to case.
class IFileSystem
{
public:
    // Only a folder of the host that is there: nothing of Reborn's mounts a package or a disc.
    Result<void> Mount(const MountEntry &entry);
    Result<void> Link(std::string_view link, std::string_view target);

private:
    std::mutex mutex_;
    std::vector<std::string> devices_; // the names taken here, in lower case
    std::vector<std::string> links_;
};

} // namespace rex::filesystem
