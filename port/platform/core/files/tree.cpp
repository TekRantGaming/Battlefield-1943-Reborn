// The devices, links, folders and files the guest sees (task T-0038). See tree.h.
//
// What each call answers follows SDK 0.12's src/filesystem: file_system.cpp (paths, opens, moves), node.cpp (the tree),
// host_provider.cpp (host folders) and null_provider.cpp. tests/sdk_diff.cpp drives both with the same calls.
#include "tree.h"

#include <algorithm>
#include <cstring>

#include "file_status.h"
#include "guest_path.h"

namespace bf::platform::files {

// A file or folder of a device.
struct Node {
    Device *device = nullptr;
    Node *folder = nullptr;  // null for a device's root and for a node that left the tree while it was open
    EntryInfo info;
    std::filesystem::path host;                // empty on the null device
    Tree::Bytes bytes;                         // of a file in memory
    std::vector<std::unique_ptr<Node>> below;  // in the order the system lists them, later ones at the end
    uint32_t open = 0;                         // open files on it and on everything below it
    bool delete_on_close = false;

    bool is_folder() const { return (info.attributes & attribute::directory) != 0; }
};

struct Device : std::enable_shared_from_this<Device> {
    std::string mount_path;
    bool read_only = true;
    bool null = false;  // no host folder is behind it
    std::unique_ptr<Node> root;
    std::vector<std::unique_ptr<Node>> left;  // nodes that left the tree while they were open
};

namespace {

constexpr uint64_t kSector = 0x200;
constexpr int kMaxLinks = 64;

using Lock = std::lock_guard<std::mutex>;

uint64_t in_sectors(uint64_t size)
{
    return size ? (size + kSector - 1) / kSector * kSector : kSector;
}

void take_size(EntryInfo &info, uint64_t size)
{
    info.size = size;
    info.allocation = in_sectors(size);
}

// Whether a link or a device's path covers a path: it starts it, and a part of the path ends with it.
bool covers(const std::string &start, const std::string &path)
{
    if (!starts_with_case(path, start))
        return false;
    return path.size() == start.size() || start.ends_with('\\') || path[start.size()] == '\\';
}

// A name both hosts could give a file.
bool is_host_name(std::string_view name)
{
    if (name.empty() || name == "." || name == "..")
        return false;
    return std::none_of(name.begin(), name.end(), [](char c) {
        return static_cast<unsigned char>(c) < 0x20 || std::string_view(":<>\"|?*\\/").find(c) != std::string_view::npos;
    });
}

// Nothing changes it.
class MemoryFile : public HostFile {
public:
    explicit MemoryFile(Tree::Bytes bytes) : bytes_(std::move(bytes)) {}
    uint32_t read(uint64_t offset, void *buffer, size_t length, size_t *done) override
    {
        const size_t size = bytes_->size();
        *done = offset < size ? std::min<size_t>(length, size - size_t(offset)) : 0;
        if (*done)
            std::memcpy(buffer, bytes_->data() + size_t(offset), *done);
        return status::success;
    }
    uint32_t write(uint64_t, const void *, size_t, size_t *) override { return status::unsuccessful; }
    uint32_t set_length(uint64_t) override { return status::unsuccessful; }
    uint32_t flush() override { return status::success; }

private:
    const Tree::Bytes bytes_;
};

}  // namespace

Tree::Tree() = default;
Tree::~Tree() = default;

bool Tree::add_folder(const std::string &mount_path, const std::filesystem::path &folder, bool read_only)
{
    auto device = std::make_shared<Device>();
    device->mount_path = mount_path;
    device->read_only = read_only;
    device->root = std::make_unique<Node>();
    device->root->device = device.get();
    device->root->host = folder;
    device->root->info.attributes = attribute::directory;

    Lock hold(lock_);
    for (const auto &one : devices_)
        if (equal_case(one->mount_path, mount_path))
            return false;
    if (!host_exists(folder)) {
        if (read_only)
            return false;
        std::error_code ignored;
        std::filesystem::create_directories(folder, ignored);
    }
    // The folders on the way down, so that a link to one of them does not go round for ever.
    std::vector<std::pair<uint64_t, uint64_t>> above;
    HostInfo info;
    if (host_info(folder, &info))
        above.emplace_back(info.volume, info.number);
    fill(*device->root, &above);
    devices_.push_back(std::move(device));
    return true;
}

bool Tree::add_null(const std::string &mount_path, const std::vector<std::string> &names)
{
    auto device = std::make_shared<Device>();
    device->mount_path = mount_path;
    device->read_only = false;
    device->null = true;
    device->root = std::make_unique<Node>();
    device->root->device = device.get();
    device->root->info.attributes = attribute::directory;
    for (const std::string &name : names) {
        auto node = std::make_unique<Node>();
        node->device = device.get();
        node->folder = device->root.get();
        node->info.path = name;
        node->info.name = find_name(name);
        node->info.attributes = attribute::normal;
        device->root->below.push_back(std::move(node));
    }

    Lock hold(lock_);
    for (const auto &one : devices_)
        if (equal_case(one->mount_path, mount_path))
            return false;
    devices_.push_back(std::move(device));
    return true;
}

bool Tree::add_memory(const std::string &mount_path, const std::vector<std::pair<std::string, Bytes>> &files)
{
    if (!add_null(mount_path, {}))
        return false;
    Lock hold(lock_);
    const auto device = std::find_if(devices_.begin(), devices_.end(),
                                     [&](const auto &one) { return equal_case(one->mount_path, mount_path); });
    if (device == devices_.end())
        return false;
    (*device)->read_only = true;
    Node &root = *(*device)->root;
    // An entry of such a device answers for its whole path, so the folders are entries beside their files.
    const auto add = [&](const std::string &path) -> Node & {
        for (const auto &one : root.below)
            if (equal_case(one->info.path, path))
                return *one;
        auto node = std::make_unique<Node>();
        node->device = device->get();
        node->folder = &root;
        node->info.path = path;
        node->info.name = find_name(path);
        root.below.push_back(std::move(node));
        return *root.below.back();
    };
    for (const auto &[path, bytes] : files) {
        for (std::string folder = find_base_path(path); !folder.empty(); folder = find_base_path(folder))
            add(folder).info.attributes = attribute::directory;
        Node &file = add(path);
        file.bytes = bytes;
        file.info.attributes = attribute::normal | attribute::read_only;
        take_size(file.info, bytes->size());
    }
    return true;
}

bool Tree::remove_device(const std::string &mount_path)
{
    Lock hold(lock_);
    const auto it = std::find_if(devices_.begin(), devices_.end(),
                                 [&](const auto &one) { return equal_case(one->mount_path, mount_path); });
    if (it == devices_.end())
        return false;
    devices_.erase(it);
    return true;
}

bool Tree::has_devices() const
{
    Lock hold(lock_);
    return !devices_.empty();
}

bool Tree::add_link(const std::string &name, const std::string &target)
{
    Lock hold(lock_);
    for (const auto &link : links_)
        if (equal_case(link.first, name))
            return false;
    links_.emplace_back(name, target);
    return true;
}

bool Tree::remove_link(const std::string &name)
{
    Lock hold(lock_);
    const auto it =
        std::find_if(links_.begin(), links_.end(), [&](const auto &link) { return equal_case(link.first, name); });
    if (it == links_.end())
        return false;
    links_.erase(it);
    return true;
}

bool Tree::find_link(const std::string &path, std::string *target) const
{
    Lock hold(lock_);
    for (const auto &[name, to] : links_) {
        if (covers(name, path)) {
            *target = to;
            return true;
        }
    }
    return false;
}

// The device that holds a path: the links are followed until none starts it, then the first device that covers it.
uint32_t Tree::device_of(const std::string &path, std::shared_ptr<Device> *device, std::string *relative) const
{
    std::string at = canonicalize_path(path);
    for (int followed = 0;; ++followed) {
        const auto link =
            std::find_if(links_.begin(), links_.end(), [&](const auto &one) { return covers(one.first, at); });
        if (link == links_.end())
            break;
        if (followed == kMaxLinks)
            return status::object_name_invalid;
        at = link->second + at.substr(link->first.size());
    }
    for (const auto &one : devices_) {
        if (covers(one->mount_path, at)) {
            *device = one;
            *relative = at.substr(one->mount_path.size());
            return status::success;
        }
    }
    return status::object_path_not_found;
}

Node *Tree::child_of(Node &folder, std::string_view name) const
{
    for (const auto &one : folder.below)
        if (equal_case(one->info.name, name))
            return one.get();
    return nullptr;
}

// A name the tree does not have but the disk does: something else made the file meanwhile.
Node *Tree::child_on_disk(Node &folder, std::string_view name)
{
    if (!is_host_name(name))
        return nullptr;
    HostInfo info;
    if (host_info(folder.host / host_path(std::string(name)), &info))
        return &add_child(folder, info);
    // A host that tells the cases apart may have it in another one.
    for (const HostInfo &one : list_folder(folder.host))
        if (equal_case(one.name, name))
            return &add_child(folder, one);
    return nullptr;
}

Node *Tree::resolve(Device &device, const std::string &relative)
{
    if (device.null) {
        if (relative.empty())
            return device.root.get();
        // An entry answers for exactly the path it was made with, so there is nothing below one.
        for (const auto &one : device.root->below)
            if (equal_case(one->info.path, relative))
                return one.get();
        return nullptr;
    }
    Node *at = device.root.get();
    for (const std::string_view part : split_path(relative)) {
        Node *next = child_of(*at, part);
        if (!next)
            next = child_on_disk(*at, part);
        if (!next)
            return nullptr;
        at = next;
    }
    return at;
}

uint32_t Tree::find(const std::string &path, Node **out)
{
    std::shared_ptr<Device> device;
    std::string relative;
    if (const uint32_t result = device_of(path, &device, &relative))
        return result;
    *out = resolve(*device, relative);
    if (*out)
        return status::success;
    const std::string above = find_base_path(relative);
    const Node *folder = above.empty() ? device->root.get() : resolve(*device, above);
    return folder && folder->is_folder() ? status::object_name_not_found : status::object_path_not_found;
}

Node &Tree::add_child(Node &folder, const HostInfo &info)
{
    auto node = std::make_unique<Node>();
    node->device = folder.device;
    node->folder = &folder;
    node->host = folder.host / host_path(info.name);
    EntryInfo &entry = node->info;
    entry.path = join_path(folder.info.path, info.name);
    entry.name = find_name(entry.path);
    entry.create_time = info.create_time;
    entry.access_time = info.access_time;
    entry.write_time = info.write_time;
    if (info.is_directory) {
        entry.attributes = attribute::directory;
    } else {
        entry.attributes = attribute::normal | (folder.device->read_only ? attribute::read_only : 0);
        take_size(entry, info.size);
    }
    folder.below.push_back(std::move(node));
    return *folder.below.back();
}

void Tree::fill(Node &folder, std::vector<std::pair<uint64_t, uint64_t>> *above)
{
    for (const HostInfo &info : list_folder(folder.host)) {
        Node &node = add_child(folder, info);
        if (!info.is_directory)
            continue;
        const auto here = std::make_pair(info.volume, info.number);
        if (info.number && std::find(above->begin(), above->end(), here) != above->end())
            continue;
        above->push_back(here);
        fill(node, above);
        above->pop_back();
    }
}

uint32_t Tree::open(const OpenEntry *root, const std::string &path, const Request &request,
                    std::unique_ptr<OpenEntry> *out, uint32_t *action)
{
    Lock hold(lock_);
    return open_locked(root, path, request, false, out, action);
}

uint32_t Tree::open_locked(const OpenEntry *root, const std::string &asked, const Request &request, bool again,
                           std::unique_ptr<OpenEntry> *out, uint32_t *action)
{
    const std::string path = canonicalize_path(asked);
    const std::string base = find_base_path(path);
    uint32_t wanted = request.access;
    if (wanted & access::generic_read)
        wanted |= access::read_data;
    if (wanted & access::generic_write)
        wanted |= access::write_data;
    if (wanted & access::generic_all)
        wanted |= access::read_data | access::write_data;

    Node *folder = nullptr, *node = nullptr;
    if (root) {
        Device &device = *root->device_;
        const std::string &from = root->node_.info.path;
        folder = base.empty() ? &root->node_ : resolve(device, join_path(from, base));
        if (!folder || !folder->is_folder())
            return status::object_path_not_found;
        node = resolve(device, join_path(from, path));
    } else {
        if (!base.empty()) {
            if (const uint32_t result = find(base, &folder))
                return result == status::object_name_not_found ? status::object_path_not_found : result;
            if (!folder->is_folder())
                return status::object_path_not_found;
        }
        if (find(path, &node) != status::success)
            node = nullptr;
    }

    if (node) {
        if (node->is_folder() && request.no_folder)
            return status::file_is_a_directory;
        if (folder && !folder->device->null && !host_exists(folder->host / host_path(node->info.name))) {
            // Something else deleted it.
            if (node->folder == folder)
                take_out(*node);
            node = nullptr;
        }
    }
    if (!node && (request.disposition == disposition::open || request.disposition == disposition::overwrite))
        return status::object_name_not_found;
    if (node && request.disposition == disposition::create)
        return status::object_name_collision;

    // Who asks to write on a read only device gets to read.
    if ((wanted & (access::write_data | access::append_data)) &&
        ((folder && folder->device->read_only) || (node && node->device->read_only)))
        wanted = access::generic_read | access::read_data;

    uint32_t done = action::created;
    if (node) {
        done = action::opened;
        if (request.disposition != disposition::open && request.disposition != disposition::open_if) {
            done = request.disposition == disposition::supersede ? action::superseded : action::overwritten;
            // Cut to nothing, which others that have it open see too. A folder is deleted and made anew.
            if (!truncate(*node)) {
                if (!delete_node(*node))
                    return status::access_denied;
                node = nullptr;
            }
        }
    }
    if (!node) {
        if (const uint32_t result = create_path(root, path, request.folder, &node)) {
            if (result != status::object_name_collision)
                return status::access_denied;
            // It came on the disk since the tree was asked: this time the tree finds it.
            if (request.disposition != disposition::create && !again)
                return open_locked(root, asked, request, true, out, action);
            return result;
        }
    }

    std::unique_ptr<HostFile> file;
    if (node->device->read_only && (wanted & (access::write_data | access::append_data)))
        return status::access_denied;
    if (node->bytes)
        file = std::make_unique<MemoryFile>(node->bytes);
    else if (!node->device->null)
        if (const uint32_t result = HostFile::open_existing(node->host, wanted, &file))
            return result;
    out->reset(new OpenEntry(*this, node->device->shared_from_this(), *node, wanted, std::move(file)));
    for (Node *at = node; at; at = at->folder)
        ++at->open;
    *action = done;
    return status::success;
}

uint32_t Tree::create_path(const OpenEntry *root, const std::string &path, bool folder, Node **out)
{
    std::shared_ptr<Device> device;
    std::string relative = path;
    if (!root)
        if (const uint32_t result = device_of(path, &device, &relative))
            return result;
    const std::vector<std::string_view> parts = split_path(relative);
    if (parts.empty())
        return status::object_name_invalid;  // a device itself
    Node *at = root ? &root->node_ : device->root.get();
    std::string down;
    for (size_t i = 0; i + 1 < parts.size(); ++i) {
        down = join_path(down, parts[i]);
        Node *next = root ? child_of(*at, parts[i]) : resolve(*device, down);
        if (!next)
            if (const uint32_t result = create_child(*at, std::string(parts[i]), true, &next))
                return result;
        at = next;
    }
    return create_child(*at, std::string(parts.back()), folder, out);
}

uint32_t Tree::create_child(Node &folder, const std::string &name, bool as_folder, Node **out)
{
    if (folder.device->read_only)
        return status::access_denied;
    if (child_of(folder, name))
        return status::object_name_collision;
    if (folder.device->null)
        return status::not_supported;
    if (!is_host_name(name))
        return status::object_name_invalid;
    const std::filesystem::path host = folder.host / host_path(name);
    if (const uint32_t result = as_folder ? host_create_folder(host) : host_create_new(host))
        return result;
    HostInfo info;
    if (!host_info(host, &info))
        return status::access_denied;
    *out = &add_child(folder, info);
    return status::success;
}

bool Tree::truncate(Node &node)
{
    if (node.device->null || node.device->read_only || node.is_folder() || !host_truncate(node.host))
        return false;
    node.info.size = 0;
    node.info.allocation = 0;
    return true;
}

bool Tree::delete_node(Node &node)
{
    if (!node.folder || node.device->read_only || node.open || node.device->null ||
        !host_remove(node.host, node.is_folder()))
        return false;
    take_out(node);
    return true;
}

// Takes a node out of its folder. One that is open lives on beside the tree until it is closed.
void Tree::take_out(Node &node)
{
    Node *const folder = node.folder;
    const auto it = std::find_if(folder->below.begin(), folder->below.end(),
                                 [&](const std::unique_ptr<Node> &one) { return one.get() == &node; });
    std::unique_ptr<Node> owned = std::move(*it);
    folder->below.erase(it);
    if (!owned->open)
        return;
    for (Node *at = folder; at; at = at->folder)
        at->open -= owned->open;
    owned->folder = nullptr;
    folder->device->left.push_back(std::move(owned));
}

uint32_t Tree::look_up(const std::string &path, EntryInfo *out)
{
    Lock hold(lock_);
    Node *node = nullptr;
    if (const uint32_t result = find(path, &node))
        return result;
    *out = node->info;
    return status::success;
}

uint32_t Tree::rename(OpenEntry &entry, const std::string &asked, bool replace, const OpenEntry *root)
{
    Lock hold(lock_);
    Node &node = entry.node_;
    const std::string target = canonicalize_path(asked);
    const std::string base = find_base_path(target);
    const std::string name = find_name(target);
    Node *folder = nullptr;
    if (root) {
        folder = base.empty() ? &root->node_ : resolve(*root->device_, join_path(root->node_.info.path, base));
        if (root->device_ != entry.device_)
            return status::not_same_device;
    } else if (base.empty()) {
        folder = node.folder;  // a bare name: beside the old one
    } else {
        std::shared_ptr<Device> device;
        std::string relative;
        if (const uint32_t result = device_of(base, &device, &relative))
            return result;
        if (device != entry.device_)
            return status::not_same_device;
        folder = resolve(*device, relative);
    }
    if (!folder || !folder->is_folder())
        return status::object_name_not_found;
    if (name.empty())
        return status::object_name_invalid;
    return move(node, *folder, name, replace);
}

uint32_t Tree::move(Node &node, Node &folder, const std::string &name, bool replace)
{
    Device &device = *node.device;
    if (device.read_only || !node.folder)
        return status::access_denied;
    for (const Node *at = &folder; at; at = at->folder)
        if (at == &node)
            return status::object_name_invalid;  // below itself
    for (const auto &one : node.below)
        if (one->open)
            return status::access_denied;
    Node *there = resolve(device, join_path(folder.info.path, name));
    if (there == &node)
        there = nullptr;  // only the case of the name changes
    if (there) {
        if (!replace)
            return status::object_name_collision;
        if (there->is_folder() || there->open)
            return status::access_denied;
    }
    if (device.null)
        return status::not_supported;
    if (!is_host_name(name))
        return status::object_name_invalid;
    if (const uint32_t result = host_move(node.host, folder.host / host_path(name), there != nullptr))
        return result;
    if (there && there->folder == &folder)
        take_out(*there);

    // The node and what is open on it goes to the new folder.
    Node *const old = node.folder;
    const auto it = std::find_if(old->below.begin(), old->below.end(),
                                 [&](const std::unique_ptr<Node> &one) { return one.get() == &node; });
    std::unique_ptr<Node> owned = std::move(*it);
    old->below.erase(it);
    for (Node *at = old; at; at = at->folder)
        at->open -= node.open;
    node.folder = &folder;
    for (Node *at = &folder; at; at = at->folder)
        at->open += node.open;
    folder.below.push_back(std::move(owned));
    node.info.name = name;
    // Everything below it has another path now.
    std::vector<Node *> moved{&node};
    while (!moved.empty()) {
        Node *const at = moved.back();
        moved.pop_back();
        at->info.path = join_path(at->folder->info.path, at->info.name);
        at->host = at->folder->host / host_path(at->info.name);
        for (const auto &one : at->below)
            moved.push_back(one.get());
    }
    return status::success;
}

// An open file went. The last one takes a file that is to be deleted with it.
void Tree::give_back(Node &node, Device &device)
{
    Lock hold(lock_);
    for (Node *at = &node; at; at = at->folder)
        --at->open;
    if (!node.open && node.delete_on_close && node.folder)
        delete_node(node);
    std::erase_if(device.left, [](const std::unique_ptr<Node> &one) { return !one->open; });
}

OpenEntry::OpenEntry(Tree &tree, std::shared_ptr<Device> device, Node &node, uint32_t access,
                     std::unique_ptr<HostFile> file)
    : tree_(tree), device_(std::move(device)), node_(node), access_(access), file_(std::move(file))
{
}

OpenEntry::~OpenEntry()
{
    file_.reset();
    tree_.give_back(node_, *device_);
}

uint32_t OpenEntry::read(uint64_t offset, void *buffer, size_t length, size_t *done)
{
    *done = 0;
    if (!file_)
        return access_ & access::read_data ? status::success : status::access_denied;
    if (!(access_ & (access::generic_read | access::read_data)))
        return status::access_denied;
    const uint32_t result = file_->read(offset, buffer, length, done);
    return result == status::success && !*done && length ? status::end_of_file : result;
}

uint32_t OpenEntry::write(uint64_t offset, const void *buffer, size_t length, size_t *done)
{
    *done = 0;
    if (!file_)
        return access_ & (access::write_data | access::append_data) ? status::success : status::access_denied;
    if (!(access_ & (access::generic_write | access::write_data | access::append_data)))
        return status::access_denied;
    const uint32_t result = file_->write(offset, buffer, length, done);
    if (result == status::success && *done) {
        Lock hold(tree_.lock_);
        if (offset + *done > node_.info.size)
            take_size(node_.info, offset + *done);
    }
    return result;
}

uint32_t OpenEntry::set_length(uint64_t length)
{
    if (!file_)
        return access_ & access::write_data ? status::success : status::access_denied;
    if (!(access_ & (access::generic_write | access::write_data)))
        return status::access_denied;
    const uint32_t result = file_->set_length(length);
    if (result == status::success) {
        Lock hold(tree_.lock_);
        take_size(node_.info, length);
    }
    return result;
}

uint32_t OpenEntry::flush()
{
    return file_ ? file_->flush() : status::success;
}

EntryInfo OpenEntry::info() const
{
    Lock hold(tree_.lock_);
    return node_.info;
}

std::string OpenEntry::full_path() const
{
    Lock hold(tree_.lock_);
    return join_path(device_->mount_path, node_.info.path);
}

bool OpenEntry::on_null_device() const
{
    return device_->null && !node_.bytes;
}

void OpenEntry::refresh()
{
    Lock hold(tree_.lock_);
    HostInfo info;
    if (!device_->null && host_info(node_.host, &info) && !info.is_directory)
        take_size(node_.info, info.size);
}

bool OpenEntry::set_attributes(uint16_t attributes)
{
    if (device_->null || device_->read_only)
        return false;
    Lock hold(tree_.lock_);
    node_.info.attributes = attributes;
    return true;
}

bool OpenEntry::set_times(uint64_t create, uint64_t access, uint64_t write)
{
    if (device_->null || device_->read_only)
        return false;
    Lock hold(tree_.lock_);
    if (create)
        node_.info.create_time = create;
    if (access)
        node_.info.access_time = access;
    if (write)
        node_.info.write_time = write;
    return true;
}

void OpenEntry::set_delete_on_close(bool on)
{
    Lock hold(tree_.lock_);
    node_.delete_on_close = on;
}

bool OpenEntry::is_folder() const
{
    Lock hold(tree_.lock_);
    return node_.is_folder();
}

bool OpenEntry::next(const Wildcard &pattern, size_t *index, EntryInfo *out) const
{
    Lock hold(tree_.lock_);
    while (*index < node_.below.size()) {
        const EntryInfo &info = node_.below[(*index)++]->info;
        if (pattern.match(info.name)) {
            *out = info;
            return true;
        }
    }
    return false;
}

}  // namespace bf::platform::files
