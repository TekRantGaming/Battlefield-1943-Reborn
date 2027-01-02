// The files group of the platform core (task T-0038). See files.h, tree.h and README.md.
//
// Each entry follows SDK 0.12's entry of the same name (src/kernel/xboxkrnl/xboxkrnl_io.cpp, xboxkrnl_io_info.cpp) and
// the file object behind it (src/kernel/object/file_object.cpp). Where the SDK behaves oddly the comment says so; the
// oddity is kept, since the game was proven against it in Reborn 0.4.8.12.
#include "files.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <functional>

#include "guest_path.h"

namespace bf::platform::files {

namespace {

// The Xbox byte order: big endian.
u16 load16(const u8 *p)
{
    return u16(u16(p[0]) << 8 | p[1]);
}

u32 load32(const u8 *p)
{
    return u32(p[0]) << 24 | u32(p[1]) << 16 | u32(p[2]) << 8 | p[3];
}

u64 load64(const u8 *p)
{
    return u64(load32(p)) << 32 | load32(p + 4);
}

void store32(u8 *p, u32 v)
{
    p[0] = u8(v >> 24);
    p[1] = u8(v >> 16);
    p[2] = u8(v >> 8);
    p[3] = u8(v);
}

void store64(u8 *p, u64 v)
{
    store32(p, u32(v >> 32));
    store32(p + 4, u32(v));
}

// The bits of create_options the SDK reads.
constexpr u32 kDirectoryFile = 0x00000001;
constexpr u32 kNoIntermediateBuffering = 0x00000008;
constexpr u32 kSynchronousIoAlert = 0x00000010;
constexpr u32 kSynchronousIoNonalert = 0x00000020;
constexpr u32 kNonDirectoryFile = 0x00000040;

constexpr u32 kObDosDevices = 0xFFFFFFFD;
constexpr u32 kInvalidHandleValue = 0xFFFFFFFF;
constexpr u64 kAtPosition = ~0ull;

// What a device says of itself: a host folder names itself STFS with 128 K units of one sector, the null device has
// 0x10 units of 0x80 sectors. All units are free.
struct Volume {
    const char *name;
    u32 name_max;
    u32 units;
    u32 sectors_per_unit;
};
constexpr u32 kBytesPerSector = 0x200;
constexpr Volume kFolderVolume{"STFS", 255, 128 * 1024, 1};
constexpr Volume kNullVolume{"NullDevice", 40, 0x10, 0x80};

// X_FILE_INFORMATION_CLASS.
namespace info_class {
constexpr u32 basic = 4;
constexpr u32 internal = 6;
constexpr u32 name = 9;
constexpr u32 rename = 10;
constexpr u32 link = 11;
constexpr u32 disposition = 13;
constexpr u32 position = 14;
constexpr u32 mode = 16;
constexpr u32 alignment = 17;
constexpr u32 allocation = 19;
constexpr u32 end_of_file = 20;
constexpr u32 mount_partition = 23;
constexpr u32 mount_partitions = 24;
constexpr u32 sector = 26;
constexpr u32 xctd_compression = 27;
constexpr u32 completion = 30;
constexpr u32 io_priority = 32;
constexpr u32 network_open = 34;
}  // namespace info_class

// X_FILE_FS_INFORMATION_CLASS.
namespace volume_class {
constexpr u32 volume = 1;
constexpr u32 size = 3;
constexpr u32 device = 4;
constexpr u32 attribute = 5;
}  // namespace volume_class

constexpr u32 kFileDeviceUnknown = 0x22;

bool failed(u32 status)
{
    return (status & 0x80000000) != 0;
}

// The counted string at a guest X_ANSI_STRING (u16 length, u16 maximum, u32 buffer), trimmed. A null string or a zero
// length gives an empty path.
std::string ansi_path(Runtime &rt, u32 ansi_string)
{
    if (!ansi_string)
        return std::string();
    const u8 *s = rt.translate(ansi_string);
    const u16 length = load16(s);
    if (!length)
        return std::string();
    const char *text = reinterpret_cast<const char *>(rt.translate(load32(s + 4)));
    return trim_path(std::string_view(text, length));
}

// The path of an open: a "\??\" in front of it goes.
std::string open_path(Runtime &rt, u32 ansi_string)
{
    std::string path = ansi_path(rt, ansi_string);
    if (path.starts_with("\\??\\"))
        path.erase(0, 4);
    return path;
}

void write_status_block(Runtime &rt, u32 io_status_block, u32 status, u32 information)
{
    if (!io_status_block)
        return;
    u8 *p = rt.translate(io_status_block);
    store32(p, status);
    store32(p + 4, information);
}

// X_FILE_NETWORK_OPEN_INFORMATION. The change time is the write time. The last 4 bytes (padding) are not written.
void write_open_info(u8 *out, const EntryInfo &info)
{
    store64(out + 0x00, info.create_time);
    store64(out + 0x08, info.access_time);
    store64(out + 0x10, info.write_time);
    store64(out + 0x18, info.write_time);
    store64(out + 0x20, info.allocation);
    store64(out + 0x28, info.size);
    store32(out + 0x30, info.attributes);
}

// The number of a file is a hash of its path (the SDK's rex::hash_combine). It depends on the standard library.
size_t path_hash(size_t seed, const std::string &path)
{
    return seed ^ (std::hash<std::string>{}(path) + 0x9E3779B9 + (seed << 6) + (seed >> 2));
}

// Whether a rename target has a last part, as the host's own paths see it.
bool has_file_name(const std::string &path)
{
    if (path.empty())
        return false;
#if defined(_WIN32)
    const auto slash = [](char c) { return c == '\\' || c == '/'; };
    if (path.size() == 2 && path[1] == ':' && ((path[0] | 0x20) >= 'a' && (path[0] | 0x20) <= 'z'))
        return false;  // a drive
    // \\server alone is a root.
    if (path.size() > 2 && slash(path[0]) && slash(path[1]) && !slash(path[2]) &&
        std::none_of(path.begin() + 2, path.end(), slash))
        return false;
    return !slash(path.back());
#else
    return path.back() != '/';
#endif
}

bool is_file_root(u32 handle)
{
    return handle != 0 && handle != kObDosDevices;
}

}  // namespace

// An open file or folder. Its handles share it.
struct FileSystem::Object {
    std::unique_ptr<OpenEntry> entry;
    bool synchronous = false;
    bool unbuffered = false;
    std::vector<u32> handles;  // the oldest first, guarded by the file system's handles_lock_

    std::mutex lock;  // one transfer at a time; it guards what follows
    u64 position = 0;
    bool listing = false;  // the folder is being listed by this pattern
    Wildcard pattern;
    size_t next_index = 0;

    std::mutex signal_lock;  // the file's own event, an auto reset event
    std::condition_variable signal_changed;
    bool signalled = false;

    void signal()
    {
        {
            std::lock_guard<std::mutex> hold(signal_lock);
            signalled = true;
        }
        signal_changed.notify_all();
    }

    // Reads to a guest buffer. The caller holds lock.
    u32 read_to(Runtime &rt, u32 buffer, u32 length, u64 offset, size_t *done)
    {
        *done = 0;
        if (offset == kAtPosition)
            offset = position;
        if (!length)
            return status::success;
        u8 *host = nullptr;
        u32 result = rt.read_buffer(buffer, length, &host);
        if (result == status::success)
            result = entry->read(offset, host, length, done);
        if (result != status::success)
            return result;
        rt.read_done(buffer, length);
        // The position is set only for an offset that is not 0. A read at offset 0 moves it on from where it was.
        if (offset)
            position = offset;
        position += *done;
        return status::success;
    }

    // Starts a listing. False when this is no folder.
    bool start_listing(const std::string &names)
    {
        listing = entry->is_folder();
        pattern.set(names);
        next_index = 0;
        return listing;
    }
};

FileSystem::FileSystem() = default;
FileSystem::~FileSystem() = default;

FileSystem &file_system()
{
    static FileSystem instance;
    return instance;
}

bool FileSystem::add_mount(const Mount &mount)
{
    return tree_.add_folder(mount.mount_path, mount.host_root, mount.read_only);
}

void FileSystem::add_null_device(const std::string &mount_path, const std::vector<std::string> &names)
{
    tree_.add_null(mount_path, names);
}

bool FileSystem::add_memory_device(const std::string &mount_path, const std::vector<std::pair<std::string, Tree::Bytes>> &files)
{
    return tree_.add_memory(mount_path, files);
}

void FileSystem::add_reborn_null_device()
{
    add_null_device("\\Device\\Harddisk0", {"\\Partition0", "\\Cache0", "\\Cache1"});
}

void FileSystem::add_link(const std::string &name, const std::string &target)
{
    tree_.add_link(name, target);
}

bool FileSystem::remove_mount(const std::string &mount_path)
{
    return tree_.remove_device(mount_path);
}

bool FileSystem::remove_link(const std::string &name)
{
    return tree_.remove_link(name);
}

void FileSystem::mount_reborn(const std::filesystem::path &game_root, bool read_only,
                              const std::filesystem::path &update_root)
{
    std::error_code error;
    add_mount(Mount{"\\Device\\Harddisk0\\Partition1", std::filesystem::absolute(game_root, error), read_only});
    add_link("game:", "\\Device\\Harddisk0\\Partition1");
    add_link("d:", "\\Device\\Harddisk0\\Partition1");
    if (update_root.empty())
        return;
    if (add_mount(Mount{"\\Device\\Harddisk0\\PartitionUpdate", std::filesystem::absolute(update_root, error), true}))
        add_link("update:", "\\Device\\Harddisk0\\PartitionUpdate");
}

void FileSystem::mount_package(const std::string &root, const std::string &device,
                               const std::filesystem::path &folder)
{
    std::error_code error;
    const std::filesystem::path host = std::filesystem::absolute(folder, error);
    add_mount(Mount{device, error ? folder : host, false});
    add_link(root + ":", device);
}

void FileSystem::unmount_package(const std::string &root, const std::string &device)
{
    remove_link(root + ":");
    remove_mount(device);
}

bool FileSystem::mounted() const
{
    return tree_.has_devices();
}

size_t FileSystem::close_below(const std::string &link_name)
{
    std::string target;
    if (!tree_.find_link(link_name, &target) || target.empty())
        return 0;
    // Each open file once, by its first handle. A duplicate the game made keeps the file open, as in the SDK.
    std::vector<std::pair<u32, std::shared_ptr<Object>>> files;
    {
        std::lock_guard<std::mutex> hold(handles_lock_);
        for (const auto &[handle, object] : handles_)
            if (object->handles.front() == handle)
                files.emplace_back(handle, object);
    }
    const auto slash = [](char c) { return c == '\\' || c == '/'; };
    size_t closed = 0;
    for (const auto &[handle, object] : files) {
        const std::string path = object->entry->full_path();
        if (!starts_with_case(path, target))
            continue;
        if (path.size() == target.size() || slash(path[target.size()]) || slash(target.back()))
            closed += close(handle) == status::success;
    }
    return closed;
}

size_t FileSystem::open_handles() const
{
    std::lock_guard<std::mutex> hold(handles_lock_);
    return handles_.size();
}

std::shared_ptr<FileSystem::Object> FileSystem::lookup(u32 handle) const
{
    std::lock_guard<std::mutex> hold(handles_lock_);
    const auto it = handles_.find(handle);
    return it == handles_.end() ? nullptr : it->second;
}

u32 FileSystem::add_handle(const std::shared_ptr<Object> &object)
{
    std::lock_guard<std::mutex> hold(handles_lock_);
    // Handles go up in steps of 4 and wrap inside our range, skipping any still open.
    for (;;) {
        const u32 handle = next_handle_;
        next_handle_ = next_handle_ == kHandleLast ? kHandleFirst : next_handle_ + 4;
        if (handles_.try_emplace(handle, object).second) {
            object->handles.push_back(handle);
            return handle;
        }
    }
}

Answer FileSystem::create_file(Runtime &rt, u32 handle_out, u32 desired_access, u32 object_attributes,
                               u32 io_status_block, u32, u32, u32, u32 creation_disposition, u32 create_options)
{
    // Up to the open itself a refused call writes nothing.
    if (!object_attributes || creation_disposition > disposition::overwrite_if)
        return {false, status::invalid_parameter};
    const u8 *attributes = rt.translate(object_attributes);
    const u32 root_directory = load32(attributes);
    const std::string path = open_path(rt, load32(attributes + 4));
    if (!is_valid_path(path, false))
        return {false, status::object_name_invalid};
    std::shared_ptr<Object> root;
    if (is_file_root(root_directory)) {
        root = lookup(root_directory);
        if (!root)
            return {false, status::invalid_handle};
    }

    Tree::Request request;
    request.disposition = creation_disposition;
    request.access = desired_access;
    request.folder = (create_options & kDirectoryFile) != 0;
    request.no_folder = (create_options & kNonDirectoryFile) != 0;
    auto object = std::make_shared<Object>();
    u32 done = action::does_not_exist;  // what the status block says of a failure, whatever failed
    const u32 result = tree_.open(root ? root->entry.get() : nullptr, path, request, &object->entry, &done);
    if (result == status::object_name_collision)
        done = action::exists;
    u32 handle = kInvalidHandleValue;
    if (result == status::success) {
        object->synchronous = (create_options & (kSynchronousIoAlert | kSynchronousIoNonalert)) != 0;
        object->unbuffered = (create_options & kNoIntermediateBuffering) != 0;
        handle = add_handle(object);
    }
    write_status_block(rt, io_status_block, result, done);
    if (handle_out)
        store32(rt.translate(handle_out), handle);
    return {false, result};
}

Answer FileSystem::open_file(Runtime &rt, u32 handle_out, u32 desired_access, u32 object_attributes,
                             u32 io_status_block, u32 open_options)
{
    return create_file(rt, handle_out, desired_access, object_attributes, io_status_block, 0, 0, 0,
                       disposition::open, open_options);
}

u32 FileSystem::transfer_objects(Runtime &rt, u32 file_handle, u32 event_handle, std::shared_ptr<Object> *file) const
{
    if (event_handle && !rt.is_event(event_handle))
        return status::invalid_handle;
    *file = lookup(file_handle);
    return *file ? status::success : status::invalid_handle;
}

// The end of a read or a write. One that failed tells nobody but its caller: no status block, no event, no APC.
Answer FileSystem::transfer_done(Runtime &rt, const Object &file, u32 result, size_t bytes, u32 event_handle,
                                 u32 apc_routine, u32 apc_context, u32 io_status_block)
{
    if (result != status::success)
        return {false, result};
    write_status_block(rt, io_status_block, result, u32(bytes));
    // The two low bits of the routine are not part of it.
    if (apc_routine & ~3u)
        rt.queue_apc(apc_routine & ~3u, apc_context, io_status_block, 0);
    if (event_handle)
        rt.set_event(event_handle);
    // The transfer is done, but a file opened without buffering and without waiting answers pending.
    return {false, file.unbuffered && !file.synchronous ? status::pending : status::success};
}

Answer FileSystem::read_file(Runtime &rt, u32 file_handle, u32 event_handle, u32 apc_routine, u32 apc_context,
                             u32 io_status_block, u32 buffer, u32 length, u32 byte_offset_ptr)
{
    if (!is_our_handle(file_handle))
        return {true, 0};
    std::shared_ptr<Object> file;
    if (const u32 result = transfer_objects(rt, file_handle, event_handle, &file))
        return {false, result};
    const u64 offset = byte_offset_ptr ? load64(rt.translate(byte_offset_ptr)) : kAtPosition;
    u32 result;
    size_t done = 0;
    {
        std::lock_guard<std::mutex> hold(file->lock);
        result = file->read_to(rt, buffer, length, offset, &done);
        if (result != status::success) {
            std::lock_guard<std::mutex> note(failed_read_lock_);
            failed_read_ = {file->entry->info().path, offset == kAtPosition ? file->position : offset, length, result};
        }
        file->signal();
    }
    return transfer_done(rt, *file, result, done, event_handle, apc_routine, apc_context, io_status_block);
}

FileSystem::FailedRead FileSystem::last_failed_read() const
{
    std::lock_guard<std::mutex> hold(failed_read_lock_);
    return failed_read_;
}

Answer FileSystem::read_file_scatter(Runtime &rt, u32 file_handle, u32 event_handle, u32 apc_routine,
                                     u32 apc_context, u32 io_status_block, u32 segment_array, u32 length,
                                     u32 byte_offset_ptr)
{
    if (!is_our_handle(file_handle))
        return {true, 0};
    std::shared_ptr<Object> file;
    if (const u32 result = transfer_objects(rt, file_handle, event_handle, &file))
        return {false, result};
    const u64 offset = byte_offset_ptr ? load64(rt.translate(byte_offset_ptr)) : kAtPosition;
    // One page a segment. The SDK goes to the next segment only while more than a page is left, and an offset of 0
    // means the position.
    u32 result = status::success;
    size_t total = 0;
    {
        std::lock_guard<std::mutex> hold(file->lock);
        u32 segment = segment_array;
        for (u32 left = length; left && result == status::success;) {
            const u32 buffer = load32(rt.translate(segment));
            const u32 part = std::min(left, 4096u);
            if (left > part)
                segment += 4;
            u64 at = kAtPosition;
            if (offset)
                at = offset < kAtPosition - 1 ? offset + total : offset;
            size_t done = 0;
            result = file->read_to(rt, buffer, part, at, &done);
            total += done;
            left -= part;
        }
        file->signal();
    }
    return transfer_done(rt, *file, result, total, event_handle, apc_routine, apc_context, io_status_block);
}

Answer FileSystem::write_file(Runtime &rt, u32 file_handle, u32 event_handle, u32 apc_routine, u32 apc_context,
                              u32 io_status_block, u32 buffer, u32 length, u32 byte_offset_ptr)
{
    if (!is_our_handle(file_handle))
        return {true, 0};
    std::shared_ptr<Object> file;
    if (const u32 result = transfer_objects(rt, file_handle, event_handle, &file))
        return {false, result};
    const u64 offset = byte_offset_ptr ? load64(rt.translate(byte_offset_ptr)) : kAtPosition;
    u32 result;
    size_t done = 0;
    {
        // No check of the guest buffer, and the position only moves on by what was written, also for a write at an
        // offset.
        std::lock_guard<std::mutex> hold(file->lock);
        result = file->entry->write(offset == kAtPosition ? file->position : offset, rt.translate(buffer), length,
                                    &done);
        file->position += done;
        file->signal();
    }
    return transfer_done(rt, *file, result, done, event_handle, apc_routine, apc_context, io_status_block);
}

Answer FileSystem::query_information_file(Runtime &rt, u32 file_handle, u32 io_status_block, u32 info,
                                          u32 length, u32 klass)
{
    if (!is_our_handle(file_handle))
        return {true, 0};
    u32 minimum = 0;
    switch (klass) {
    case info_class::internal:
    case info_class::position:
    case info_class::name:
    case info_class::allocation:
        minimum = 8;
        break;
    case info_class::xctd_compression:
    case info_class::mode:
    case info_class::alignment:
    case info_class::sector:
    case info_class::io_priority:
        minimum = 4;
        break;
    case info_class::network_open:
        minimum = 56;
        break;
    case info_class::basic:
        minimum = 40;
        break;
    default:
        return {false, status::invalid_info_class};
    }
    if (length < minimum)
        return {false, status::info_length_mismatch};
    const std::shared_ptr<Object> file = lookup(file_handle);
    if (!file)
        return {false, status::invalid_handle};

    u8 *out = rt.translate(info);
    std::memset(out, 0, length);
    u32 result = status::success;
    u32 out_length = minimum;
    switch (klass) {
    case info_class::internal:
        store64(out, u64(path_hash(0, file->entry->info().path)));
        break;
    case info_class::position: {
        std::lock_guard<std::mutex> hold(file->lock);
        store64(out, file->position);
        break;
    }
    case info_class::sector: {
        const u64 hash = path_hash(82589933, file->entry->info().path);
        // Stored in the host's byte order, as the SDK does (its pointer is a plain u32).
        const u32 value = u32(hash ^ (hash >> 32));
        for (int i = 0; i < 4; ++i)
            out[i] = u8(value >> (8 * i));
        break;
    }
    case info_class::network_open:
        file->entry->refresh();
        write_open_info(out, file->entry->info());
        break;
    case info_class::alignment:
        break;
    default:
        // Compression, mode, name, allocation, basic and priority: refused after the buffer was cleared.
        result = status::invalid_parameter;
        out_length = 0;
        break;
    }
    write_status_block(rt, io_status_block, result, out_length);
    return {false, result};
}

Answer FileSystem::set_information_file(Runtime &rt, u32 file_handle, u32 io_status_block, u32 info, u32 length,
                                        u32 klass)
{
    if (!is_our_handle(file_handle))
        return {true, 0};
    u32 minimum = 0;
    switch (klass) {
    case info_class::rename:
    case info_class::link:
        minimum = 16;
        break;
    case info_class::disposition:
        minimum = 1;
        break;
    case info_class::position:
    case info_class::completion:
    case info_class::allocation:
    case info_class::end_of_file:
    case info_class::mount_partition:
        minimum = 8;
        break;
    case info_class::mode:
    case info_class::io_priority:
        minimum = 4;
        break;
    case info_class::basic:
        minimum = 40;
        break;
    case info_class::mount_partitions:
        minimum = 152;
        break;
    default:
        return {false, status::invalid_info_class};
    }
    if (length < minimum)
        return {false, status::info_length_mismatch};
    const std::shared_ptr<Object> file = lookup(file_handle);
    if (!file)
        return {false, status::invalid_handle};

    const u8 *in = rt.translate(info);
    OpenEntry &entry = *file->entry;
    u32 result = status::success;
    u32 out_length = minimum;
    switch (klass) {
    case info_class::basic:
        // A time of 0 is left alone, the attributes are always set (16 bits of the 64). All of it stays in the tree.
        if (!entry.set_times(load64(in), load64(in + 8), load64(in + 16)) || !entry.set_attributes(u16(load64(in + 32))))
            result = status::unsuccessful;
        break;
    case info_class::disposition:
        entry.set_delete_on_close(in[0] != 0);
        out_length = 0;
        break;
    case info_class::position: {
        std::lock_guard<std::mutex> hold(file->lock);
        file->position = load64(in);
        break;
    }
    case info_class::rename: {
        // {replace what is there, the handle of a folder, the new path}
        const std::string target = ansi_path(rt, info + 8);
        if (!is_valid_path(target, false, true))
            return {false, status::object_name_invalid};
        if (!has_file_name(target))
            return {false, status::invalid_parameter};
        std::shared_ptr<Object> root;
        if (const u32 root_directory = load32(in + 4)) {
            root = lookup(root_directory);
            if (!root)
                return {false, status::invalid_handle};
        }
        std::lock_guard<std::mutex> hold(file->lock);
        result = tree_.rename(entry, target, load32(in) != 0, root ? root->entry.get() : nullptr);
        break;
    }
    case info_class::allocation: {
        // Room for more than the file has is no change; less cuts it.
        std::lock_guard<std::mutex> hold(file->lock);
        entry.refresh();
        if (load64(in) < entry.info().size)
            result = entry.set_length(load64(in));
        break;
    }
    case info_class::end_of_file: {
        std::lock_guard<std::mutex> hold(file->lock);
        result = entry.set_length(load64(in));
        break;
    }
    case info_class::completion:
        // The port is looked up first, and none can exist: the game imports no NtCreateIoCompletion.
        result = status::invalid_handle;
        break;
    default:
        // Mode, priority, link and the partition classes: nothing is done and the answer is success.
        out_length = 0;
        break;
    }
    if (klass == info_class::allocation || klass == info_class::end_of_file)
        entry.refresh();
    write_status_block(rt, io_status_block, result, out_length);
    return {false, result};
}

Answer FileSystem::query_volume_information_file(Runtime &rt, u32 file_handle, u32 io_status_block, u32 info,
                                                 u32 length, u32 klass)
{
    if (!is_our_handle(file_handle))
        return {true, 0};
    u32 minimum = 0;
    switch (klass) {
    case volume_class::volume:
    case volume_class::size:
        minimum = 24;
        break;
    case volume_class::device:
        minimum = 8;
        break;
    case volume_class::attribute:
        minimum = 16;
        break;
    default:
        return {false, status::invalid_info_class};
    }
    if (length < minimum)
        return {false, status::info_length_mismatch};
    const std::shared_ptr<Object> file = lookup(file_handle);
    if (!file)
        return {false, status::invalid_handle};
    const Volume &volume = file->entry->on_null_device() ? kNullVolume : kFolderVolume;

    u8 *out = rt.translate(info);
    std::memset(out, 0, length);
    u32 result = status::success;
    u32 out_length = 0;
    switch (klass) {
    case volume_class::volume:
        // Creation time, serial number, label length and "supports objects" are all 0. The length is the offset of
        // the label.
        out_length = 17;
        break;
    case volume_class::size:
        store64(out + 0x00, volume.units);
        store64(out + 0x08, volume.units);
        store32(out + 0x10, volume.sectors_per_unit);
        store32(out + 0x14, kBytesPerSector);
        out_length = 24;
        break;
    case volume_class::attribute: {
        const u32 name_length = u32(std::strlen(volume.name));
        store32(out + 0x00, 0);
        store32(out + 0x04, volume.name_max);
        store32(out + 0x08, name_length);
        if (length >= 12 + name_length) {
            std::memcpy(out + 12, volume.name, name_length);
            out_length = 12 + name_length;
        } else {
            result = status::buffer_overflow;
            out_length = 12;
        }
        break;
    }
    case volume_class::device:
        store32(out + 0, kFileDeviceUnknown);
        store32(out + 4, 0);
        out_length = 8;
        break;
    default:
        break;
    }
    write_status_block(rt, io_status_block, result, out_length);
    return {false, result};
}

Answer FileSystem::query_full_attributes_file(Runtime &rt, u32 object_attributes, u32 info)
{
    if (!object_attributes)
        return {false, status::invalid_parameter};  // the SDK reads through it
    const u8 *attributes = rt.translate(object_attributes);
    const u32 root_directory = load32(attributes);
    std::shared_ptr<Object> root;
    if (is_file_root(root_directory)) {
        root = lookup(root_directory);
        if (!root)
            return {false, status::invalid_handle};
    }
    const std::string path = open_path(rt, load32(attributes + 4));
    if (!is_valid_path(path, false))
        return {false, status::object_name_invalid};
    EntryInfo entry;
    if (root) {
        // Below a folder the SDK opens the file for reading to look at it.
        Tree::Request request;
        request.access = access::generic_read;
        std::unique_ptr<OpenEntry> opened;
        u32 done = 0;
        if (const u32 result = tree_.open(root->entry.get(), path, request, &opened, &done))
            return {false, result};
        entry = opened->info();
    } else if (const u32 result = tree_.look_up(path, &entry)) {
        return {false, result};
    }
    write_open_info(rt.translate(info), entry);
    return {false, status::success};
}

Answer FileSystem::query_directory_file(Runtime &rt, u32 file_handle, u32 event_handle, u32 apc_routine,
                                        u32 apc_context, u32 io_status_block, u32 info, u32 length, u32 file_name,
                                        u32 restart_scan)
{
    if (length < 72)
        return {false, status::info_length_mismatch};
    const std::string names = ansi_path(rt, file_name);
    if (!is_valid_path(names, true))
        return {false, status::invalid_parameter};

    u32 result = status::invalid_handle;
    if (const std::shared_ptr<Object> file = lookup(file_handle)) {
        std::lock_guard<std::mutex> hold(file->lock);
        // A pattern starts a new listing. Without one the first call lists all; a restart goes back to its start.
        const bool first = !names.empty() || !file->listing;
        if (first)
            file->start_listing(names);
        else if (restart_scan)
            file->next_index = 0;
        EntryInfo found;
        if (!file->listing || !file->entry->next(file->pattern, &file->next_index, &found)) {
            result = first ? status::no_such_file : status::no_more_files;
        } else if (0x40 + u64(found.name.size()) > length) {
            result = status::buffer_overflow;
        } else {
            u8 *out = rt.translate(info);
            store32(out + 0x00, 0);
            store32(out + 0x04, u32(file->next_index));
            store64(out + 0x08, found.create_time);
            store64(out + 0x10, found.access_time);
            store64(out + 0x18, found.write_time);
            store64(out + 0x20, found.write_time);
            store64(out + 0x28, found.size);
            store64(out + 0x30, found.allocation);
            store32(out + 0x38, found.attributes);
            store32(out + 0x3C, u32(found.name.size()));
            std::memcpy(out + 0x40, found.name.data(), found.name.size());
            result = status::success;
        }
    }
    write_status_block(rt, io_status_block, result, failed(result) ? 0 : length);
    if (result == status::success) {
        if (event_handle && rt.is_event(event_handle))
            rt.set_event(event_handle);
        if (apc_routine & ~3u)
            rt.queue_apc(apc_routine & ~3u, apc_context, io_status_block, 0);
    }
    return {false, result};
}

Answer FileSystem::flush_buffers_file(Runtime &rt, u32 file_handle, u32 io_status_block)
{
    const std::shared_ptr<Object> file = lookup(file_handle);
    const u32 result = file ? file->entry->flush() : status::invalid_handle;
    write_status_block(rt, io_status_block, result, 0);
    return {false, result};
}

u32 FileSystem::close(u32 handle)
{
    std::shared_ptr<Object> object;
    {
        std::lock_guard<std::mutex> hold(handles_lock_);
        const auto it = handles_.find(handle);
        if (it == handles_.end())
            return status::invalid_handle;
        object = std::move(it->second);
        handles_.erase(it);
        std::erase(object->handles, handle);
    }
    // The file closes here when this was its last handle and no call works on it.
    return status::success;
}

u32 FileSystem::duplicate(u32 handle, u32 *new_handle, u32 options)
{
    u32 result = status::invalid_handle;
    *new_handle = kInvalidHandleValue;
    if (const std::shared_ptr<Object> object = lookup(handle)) {
        *new_handle = add_handle(object);
        result = status::success;
    }
    if (options == 1)
        close(handle);  // DUPLICATE_CLOSE_SOURCE
    return result;
}

u32 FileSystem::wait(u32 handle, const int64_t *timeout_100ns)
{
    const std::shared_ptr<Object> object = lookup(handle);
    if (!object)
        return status::invalid_handle;
    std::unique_lock<std::mutex> hold(object->signal_lock);
    if (!timeout_100ns) {
        object->signal_changed.wait(hold, [&] { return object->signalled; });
    } else {
        int64_t ticks = *timeout_100ns;
        if (ticks > 0) {
            // An absolute time in 100 ns since 1601: wait until then.
            const auto now = std::chrono::system_clock::now().time_since_epoch();
            const int64_t now_ticks =
                std::chrono::duration_cast<std::chrono::nanoseconds>(now).count() / 100 + 116444736000000000ll;
            ticks = now_ticks - ticks;  // negative while the time is ahead
            if (ticks > 0)
                ticks = 0;
        }
        const auto span = std::chrono::nanoseconds(-ticks * 100);
        if (!object->signal_changed.wait_for(hold, span, [&] { return object->signalled; }))
            return status::timeout;
    }
    object->signalled = false;
    return status::success;
}

}  // namespace bf::platform::files
