// The files group of the platform core (task T-0038): our answers to the game's file imports, as Reborn 0.4.8.12's
// SDK gives them (SDK 0.12: src/kernel/xboxkrnl/xboxkrnl_io.cpp and xboxkrnl_io_info.cpp, src/kernel/object/
// file_object.cpp). The devices, links, folders and files are in tree.h: the game folder as
// \Device\Harddisk0\Partition1 with the links GAME: and D:, the update folder as \Device\Harddisk0\PartitionUpdate
// with UPDATE:, the null device of the raw partitions, and the content packages the XAM system group mounts and takes
// away while the game runs.
//
// Rules (docs/platform-core.md): every value the game sees is in guest memory in the Xbox byte order, and our file
// handles come from a range of their own (kHandleFirst to kHandleLast). A call on any other handle is answered with
// forward = true. Return codes, I/O status blocks, positions and the order of the writes are those of the SDK, oddities
// included; each is noted where it is made. tests/sdk_diff.cpp drives both with the same calls.
#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "file_status.h"
#include "tree.h"

namespace bf::platform::files {

using u8 = uint8_t;
using u16 = uint16_t;
using u32 = uint32_t;
using u64 = uint64_t;

// The handles of our file objects: the block of the files group in the table of task T-0034
// (port/platform/core/README.md, "The handle range").
constexpr u32 kHandleFirst = 0xF6000000;
constexpr u32 kHandleLast = 0xF6FFFFFC;

constexpr bool is_our_handle(u32 handle)
{
    return handle >= kHandleFirst && handle <= kHandleLast && (handle & 3) == 0;
}

// What the entries need from the rest of the runtime. The program answers it with its guest space and its sync group
// (port/app/src/bind_files.cpp), the host tests with a plain buffer.
class Runtime {
public:
    virtual ~Runtime() = default;
    // Host address of a guest address.
    virtual u8 *translate(u32 address) = 0;
    // The host buffer for a read of length bytes to a guest buffer, with the checks of the SDK's FileObject::
    // ReadInternal: the range must not wrap, both its ends must lie in heaps of one kind, and a range of a physical
    // heap must stay in it and be readable and writable as a whole. Returns success or access_violation.
    virtual u32 read_buffer(u32 address, u32 length, u8 **host) = 0;
    // Called after a read wrote length bytes at address.
    virtual void read_done(u32 address, u32 length) = 0;
    // The event objects stay with the sync group: whether a handle is an event, and setting one.
    virtual bool is_event(u32 handle) = 0;
    virtual void set_event(u32 handle) = 0;
    // Queues a kernel APC on the calling thread.
    virtual void queue_apc(u32 routine, u32 context, u32 argument1, u32 argument2) = 0;
};

// forward: the handle is not ours, nothing was written. Otherwise status is the value for r3.
struct Answer {
    bool forward;
    u32 status;
};

// A host folder mounted as a guest device.
struct Mount {
    std::string mount_path;  // "\\Device\\Harddisk0\\Partition1"
    std::filesystem::path host_root;
    bool read_only = true;
};

class FileSystem {
public:
    FileSystem();
    ~FileSystem();

    // The devices and links of the SDK's ConfigureStandardMounts: the game folder as Partition1 with GAME: and D:,
    // and, when update_root is not empty and exists, the update folder as PartitionUpdate with UPDATE:. read_only is
    // false only when the game may write in its own folder.
    void mount_reborn(const std::filesystem::path &game_root, bool read_only,
                      const std::filesystem::path &update_root = {});
    // False when a device with this path is there, or when the folder of a read only one is missing.
    bool add_mount(const Mount &mount);
    // A device with no host folder: an open of an entry succeeds, a read ends at once, a write takes nothing, a length
    // change succeeds. Devices resolve in the order they came, so one before a device whose path it covers hides it.
    void add_null_device(const std::string &mount_path, const std::vector<std::string> &names);
    // A read only device whose files are bytes of this program's memory, by their paths ("\wake_island_rush\terrain-00.fbrb").
    // False when a device with this path is there.
    bool add_memory_device(const std::string &mount_path, const std::vector<std::pair<std::string, Tree::Bytes>> &files);
    // The null device of the standard mounts: \Device\Harddisk0 with \Partition0, \Cache0 and \Cache1. It comes after
    // the game's partitions, so call it after mount_reborn.
    void add_reborn_null_device();
    // A name that is there, without regard to case, keeps the target it has.
    void add_link(const std::string &name, const std::string &target);
    // An object open on the device keeps it alive.
    bool remove_mount(const std::string &mount_path);
    bool remove_link(const std::string &name);
    // What the SDK does when a content package goes (CloseOpenedFilesFromContent): of every open file below the target
    // of the first link that covers link_name, its first handle closes. With no such link nothing does. Returns how
    // many closed.
    size_t close_below(const std::string &link_name);

    // A content package of the XAM system group: a writable device and the link "<root>:".
    void mount_package(const std::string &root, const std::string &device, const std::filesystem::path &folder);
    // Closes no file (close_below(root + ":") does).
    void unmount_package(const std::string &root, const std::string &device);
    bool mounted() const;

    // The imports. The arguments are the guest registers r3 to r10 of each and the stack argument create_options of
    // NtCreateFile.
    Answer create_file(Runtime &rt, u32 handle_out, u32 desired_access, u32 object_attributes,
                       u32 io_status_block, u32 allocation_size, u32 file_attributes, u32 share_access,
                       u32 creation_disposition, u32 create_options);
    Answer open_file(Runtime &rt, u32 handle_out, u32 desired_access, u32 object_attributes, u32 io_status_block,
                     u32 open_options);
    Answer read_file(Runtime &rt, u32 file_handle, u32 event_handle, u32 apc_routine, u32 apc_context,
                     u32 io_status_block, u32 buffer, u32 length, u32 byte_offset_ptr);
    Answer read_file_scatter(Runtime &rt, u32 file_handle, u32 event_handle, u32 apc_routine, u32 apc_context,
                             u32 io_status_block, u32 segment_array, u32 length, u32 byte_offset_ptr);
    Answer write_file(Runtime &rt, u32 file_handle, u32 event_handle, u32 apc_routine, u32 apc_context,
                      u32 io_status_block, u32 buffer, u32 length, u32 byte_offset_ptr);
    Answer query_information_file(Runtime &rt, u32 file_handle, u32 io_status_block, u32 info, u32 length,
                                  u32 info_class);
    Answer set_information_file(Runtime &rt, u32 file_handle, u32 io_status_block, u32 info, u32 length,
                                u32 info_class);
    Answer query_volume_information_file(Runtime &rt, u32 file_handle, u32 io_status_block, u32 info, u32 length,
                                         u32 info_class);
    Answer query_full_attributes_file(Runtime &rt, u32 object_attributes, u32 info);
    Answer query_directory_file(Runtime &rt, u32 file_handle, u32 event_handle, u32 apc_routine,
                                u32 apc_context, u32 io_status_block, u32 info, u32 length, u32 file_name,
                                u32 restart_scan);
    Answer flush_buffers_file(Runtime &rt, u32 file_handle, u32 io_status_block);

    // For the calls of the other groups that take any handle (NtClose, NtDuplicateObject, the waits). Each is
    // meant for our handles only (is_our_handle); an unknown handle of our range gives invalid_handle.
    u32 close(u32 handle);
    // A new handle to the same file, the source closed when options is 1.
    u32 duplicate(u32 handle, u32 *new_handle, u32 options);
    // A wait on a file waits on its event, which every read and write sets and a wait resets.
    // timeout_100ns < 0: relative, 0: poll, none: forever.
    u32 wait(u32 handle, const int64_t *timeout_100ns);

    // The last read that failed, for the log when the game gives up. An empty path: none did.
    struct FailedRead {
        std::string path;
        u64 offset = 0;
        u32 length = 0;
        u32 status = 0;
    };
    FailedRead last_failed_read() const;

    // Open handles, for the tests.
    size_t open_handles() const;

private:
    struct Object;
    std::shared_ptr<Object> lookup(u32 handle) const;
    u32 add_handle(const std::shared_ptr<Object> &object);
    // The object of a call's file handle and the event of its event handle: success, or invalid_handle.
    u32 transfer_objects(Runtime &rt, u32 file_handle, u32 event_handle, std::shared_ptr<Object> *file) const;
    static Answer transfer_done(Runtime &rt, const Object &file, u32 result, size_t bytes, u32 event_handle,
                                u32 apc_routine, u32 apc_context, u32 io_status_block);

    // The tree has its own lock. It goes last: what is open gives its entry back.
    Tree tree_;
    mutable std::mutex handles_lock_;
    std::map<u32, std::shared_ptr<Object>> handles_;
    u32 next_handle_ = kHandleFirst;
    mutable std::mutex failed_read_lock_;
    FailedRead failed_read_;
};

// The file system the program's entries answer from.
FileSystem &file_system();

}  // namespace bf::platform::files
