// The mounts of Reborn's own folders, on the host's files.

#include <bf/reborn/file_system.h>
#include <bf/reborn/host.h>
#include <bf/reborn/log.h>

#include <algorithm>

namespace rex::filesystem
{
namespace
{

std::string lower(std::string_view text)
{
    std::string out(text);
    for (char &c : out)
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
    return out;
}

bool taken(const std::vector<std::string> &names, const std::string &name)
{
    return std::find(names.begin(), names.end(), name) != names.end();
}

} // namespace

Result<void> IFileSystem::Mount(const MountEntry &entry)
{
    if (entry.type != ProviderType::kHostDirectory)
        return MakeError("'" + entry.path + "': only a folder can be mounted");
    std::error_code error;
    if (!std::filesystem::is_directory(entry.source, error))
        return MakeError("'" + entry.path + "': no folder " + entry.source.string());
    std::lock_guard lock(mutex_);
    const std::string name = lower(entry.path);
    bf::reborn::Host *host = bf::reborn::host();
    if (taken(devices_, name) || !host ||
        !host->mount_folder(entry.path, entry.source, entry.flags == MountFlags::kWritable))
        return MakeError("'" + entry.path + "' is mounted");
    devices_.push_back(name);
    REXLOG_DEBUG("mounted '{}' at '{}'", entry.source.string(), entry.path);
    return {};
}

Result<void> IFileSystem::Link(std::string_view link, std::string_view target)
{
    std::lock_guard lock(mutex_);
    const std::string name = lower(link);
    bf::reborn::Host *host = bf::reborn::host();
    if (taken(links_, name) || !host || !host->link_device(std::string(link), std::string(target)))
        return MakeError("the link '" + std::string(link) + "' exists");
    links_.push_back(name);
    return {};
}

} // namespace rex::filesystem
