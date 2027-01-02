// The devices, links, folders and files the guest sees (task T-0038, on SDK 0.12's rules: src/filesystem/).
//
// A device is a host folder (the game's, the update's, one of a content package), the null device of the raw
// partitions, or a few files that lie in the program's memory. A folder is listed whole when it is mounted and kept as a tree. From then on the tree is what the guest
// sees: a name is looked up in it without regard to case, and the disk is asked only for a name the tree does not
// have, whether a file is still there when it is opened, and for its size when a call asks for that. Times and
// attributes stay what they were when the entry came into the tree, or what the guest set.
//
// Every answer is an NT status (file_status.h). All calls may come from any thread: one lock guards the devices, the
// links and the trees. Reading and writing an open file takes no part in it, but for the size after a write.
#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "host_fs.h"
#include "wildcard.h"

namespace bf::platform::files {

namespace attribute {
constexpr uint16_t read_only = 0x0001;
constexpr uint16_t directory = 0x0010;
constexpr uint16_t normal = 0x0080;
}  // namespace attribute

// What an open does when the file is there or not, and what it did (FILE_OPEN and its neighbours).
namespace disposition {
constexpr uint32_t supersede = 0;
constexpr uint32_t open = 1;
constexpr uint32_t create = 2;
constexpr uint32_t open_if = 3;
constexpr uint32_t overwrite = 4;
constexpr uint32_t overwrite_if = 5;
}  // namespace disposition

namespace action {
constexpr uint32_t superseded = 0;
constexpr uint32_t opened = 1;
constexpr uint32_t created = 2;
constexpr uint32_t overwritten = 3;
constexpr uint32_t exists = 4;
constexpr uint32_t does_not_exist = 5;
}  // namespace action

struct EntryInfo {
    std::string name;  // the last part, as on the disk
    std::string path;  // below the device
    uint16_t attributes = 0;
    uint64_t size = 0;
    uint64_t allocation = 0;  // the size in whole sectors, at least one
    uint64_t create_time = 0;
    uint64_t access_time = 0;
    uint64_t write_time = 0;
};

class Tree;
struct Device;
struct Node;

// An open file or folder. It keeps its entry and its device, also when the device is taken away.
class OpenEntry {
public:
    // Closes the host file, then gives the entry back. The last one deletes an entry that is to go.
    ~OpenEntry();
    OpenEntry(const OpenEntry &) = delete;
    OpenEntry &operator=(const OpenEntry &) = delete;

    // The rights are checked here: access_denied without them. A read that gets nothing answers end_of_file.
    uint32_t read(uint64_t offset, void *buffer, size_t length, size_t *done);
    uint32_t write(uint64_t offset, const void *buffer, size_t length, size_t *done);
    uint32_t set_length(uint64_t length);
    uint32_t flush();

    EntryInfo info() const;
    std::string full_path() const;  // with the device's path in front
    bool on_null_device() const;
    // Asks the disk for the size.
    void refresh();
    // Both answer false on a read only device and on the null device. A time of 0 is left alone.
    bool set_attributes(uint16_t attributes);
    bool set_times(uint64_t create, uint64_t access, uint64_t write);
    void set_delete_on_close(bool on);

    bool is_folder() const;
    // The next entry of a folder that matches, from *index on; false when there is none. *index goes behind it.
    bool next(const Wildcard &pattern, size_t *index, EntryInfo *out) const;

private:
    friend class Tree;
    OpenEntry(Tree &tree, std::shared_ptr<Device> device, Node &node, uint32_t access, std::unique_ptr<HostFile> file);

    Tree &tree_;
    const std::shared_ptr<Device> device_;
    Node &node_;
    const uint32_t access_;
    std::unique_ptr<HostFile> file_;  // null on the null device, but for a file in memory
};

class Tree {
public:
    Tree();
    ~Tree();

    // Devices answer in the order they came. False when one with this path is there (without regard to case), or when
    // the folder of a read only device is missing. The missing folder of a writable one is made.
    bool add_folder(const std::string &mount_path, const std::filesystem::path &folder, bool read_only);
    // The null device: one empty file for each name, kept in the spelling given ("\Partition0").
    bool add_null(const std::string &mount_path, const std::vector<std::string> &names);
    // A read only device whose files are these bytes, by their paths ("\wake_island_rush\terrain-00.fbrb"), the folders with
    // them. Whoever has one open keeps it.
    using Bytes = std::shared_ptr<const std::vector<uint8_t>>;
    bool add_memory(const std::string &mount_path, const std::vector<std::pair<std::string, Bytes>> &files);
    // What is open on it stays open.
    bool remove_device(const std::string &mount_path);
    bool has_devices() const;

    // A name that is there, without regard to case, keeps its target.
    bool add_link(const std::string &name, const std::string &target);
    bool remove_link(const std::string &name);
    // The target of the first link that starts the path. It follows no second one.
    bool find_link(const std::string &path, std::string *target) const;

    struct Request {
        uint32_t disposition = disposition::open;
        uint32_t access = 0;
        bool folder = false;     // what is made new is a folder
        bool no_folder = false;  // a folder that is there is refused
    };
    // Opens a path, below root when one is given. action says what was done, only for success.
    uint32_t open(const OpenEntry *root, const std::string &path, const Request &request,
                  std::unique_ptr<OpenEntry> *out, uint32_t *action);
    uint32_t look_up(const std::string &path, EntryInfo *out);
    // Moves an open file or folder to another name of the same device, with all that is below it.
    uint32_t rename(OpenEntry &entry, const std::string &target, bool replace, const OpenEntry *root);

private:
    friend class OpenEntry;

    // Each of these is called with the lock held.
    uint32_t device_of(const std::string &path, std::shared_ptr<Device> *device, std::string *relative) const;
    uint32_t find(const std::string &path, Node **out);
    Node *resolve(Device &device, const std::string &relative);
    Node *child_of(Node &folder, std::string_view name) const;
    Node *child_on_disk(Node &folder, std::string_view name);
    Node &add_child(Node &folder, const HostInfo &info);
    void fill(Node &folder, std::vector<std::pair<uint64_t, uint64_t>> *above);
    uint32_t open_locked(const OpenEntry *root, const std::string &path, const Request &request, bool again,
                         std::unique_ptr<OpenEntry> *out, uint32_t *action);
    uint32_t create_path(const OpenEntry *root, const std::string &path, bool folder, Node **out);
    uint32_t create_child(Node &folder, const std::string &name, bool as_folder, Node **out);
    bool truncate(Node &node);
    bool delete_node(Node &node);
    void take_out(Node &node);
    uint32_t move(Node &node, Node &folder, const std::string &name, bool replace);
    void give_back(Node &node, Device &device);

    mutable std::mutex lock_;
    std::vector<std::shared_ptr<Device>> devices_;
    std::vector<std::pair<std::string, std::string>> links_;
};

}  // namespace bf::platform::files
