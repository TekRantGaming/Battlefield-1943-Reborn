// Platform net, XAM system group (task T-0052): content packages on the host's disk. content_store.h.

#if defined(_WIN32) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS  // _wfopen
#endif

#include "content_store.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <system_error>

#include "codes.h"
#include "common/guest.h"

namespace bf::net::xam_system {

namespace fs = std::filesystem;
namespace cl = content_layout;

namespace {

constexpr const char *kThumbnail = "__thumbnail.png";
constexpr const char *kHeaders = "Headers";

std::string hex(uint64_t value, int digits)
{
    char text[24];
    std::snprintf(text, sizeof text, "%0*llX", digits, static_cast<unsigned long long>(value));
    return text;
}

std::string lower(std::string text)
{
    for (char &c : text) {
        if (c >= 'A' && c <= 'Z')
            c = char(c + 32);
    }
    return text;
}

// rex::to_path: the guest's bytes are UTF-8 for the package's folder.
fs::path folder_name(const std::string &name)
{
#if defined(_WIN32)
    std::u16string wide;
    for (size_t i = 0; i < name.size();) {
        const uint32_t lead = uint8_t(name[i]);
        size_t more;
        uint32_t code;
        if (lead < 0x80) {
            more = 0, code = lead;
        } else if (lead >> 5 == 6) {
            more = 1, code = lead & 0x1F;
        } else if (lead >> 4 == 14) {
            more = 2, code = lead & 0x0F;
        } else if (lead >> 3 == 30) {
            more = 3, code = lead & 0x07;
        } else {
            more = 0, code = 0xFFFD;
        }
        bool good = i + more < name.size();
        for (size_t k = 1; good && k <= more; ++k) {
            const uint32_t next = uint8_t(name[i + k]);
            good = (next & 0xC0) == 0x80;
            code = code << 6 | (next & 0x3F);
        }
        if (!good || code > 0x10FFFF) {
            // ReXGlue's conversion throws on such bytes. Ours keeps a replacement character.
            code = 0xFFFD;
            more = 0;
        }
        i += more + 1;
        if (code >= 0x10000) {
            wide.push_back(char16_t(0xD800 + ((code - 0x10000) >> 10)));
            wide.push_back(char16_t(0xDC00 + ((code - 0x10000) & 0x3FF)));
        } else {
            wide.push_back(char16_t(code));
        }
    }
    return fs::path(wide);
#else
    return fs::path(name);
#endif
}

// rex::path_to_utf8.
std::string utf8_of(const fs::path &path)
{
#if defined(_WIN32)
    const auto text = path.u8string();
    return std::string(reinterpret_cast<const char *>(text.data()), text.size());
#else
    return path.string();
#endif
}

FILE *open_file(const fs::path &path, bool write)
{
#if defined(_WIN32)
    return _wfopen(path.c_str(), write ? L"wb" : L"rb");
#else
    return std::fopen(path.c_str(), write ? "wb" : "rb");
#endif
}

bool there(const fs::path &path)
{
    std::error_code error;
    return fs::exists(path, error);
}

// Writes a whole file, or says that it could not.
bool write_file(const fs::path &path, const uint8_t *bytes, size_t size)
{
    FILE *file = open_file(path, true);
    if (!file)
        return false;
    const bool written = std::fwrite(bytes, 1, size, file) == size;
    return std::fclose(file) == 0 && written;
}

// The xuid a path uses: the record's own when it has one, else the caller's.
uint64_t used_xuid(uint64_t xuid, const Record &data)
{
    return data.xuid() != ~uint64_t(0) && data.xuid() != 0 ? data.xuid() : xuid;
}

}  // namespace

Record Record::from_guest(const uint8_t *data)
{
    Record r;
    std::memcpy(r.bytes.data() + cl::device_id, data + cl::device_id, cl::display_name);  // device and type
    for (uint32_t i = 0; i + 1 < cl::display_units; ++i) {
        const uint16_t c = load_be16(data, cl::display_name + 2 * i);
        if (!c)
            break;
        store_be16(r.bytes.data(), cl::display_name + 2 * i, c);
    }
    for (uint32_t i = 0; i < cl::file_name_size && data[cl::file_name + i]; ++i)
        r.bytes[cl::file_name + i] = data[cl::file_name + i];
    r.set_title_id(cl::running_title);
    return r;
}

uint32_t Record::device_id() const { return load_be32(bytes.data(), cl::device_id); }
uint32_t Record::content_type() const { return load_be32(bytes.data(), cl::content_type); }

uint64_t Record::xuid() const
{
    return uint64_t(load_be32(bytes.data(), cl::xuid)) << 32 | load_be32(bytes.data(), cl::xuid + 4);
}

uint32_t Record::title_id() const { return load_be32(bytes.data(), cl::title_id); }
void Record::set_title_id(uint32_t title) { store_be32(bytes.data(), cl::title_id, title); }

Record Record::from_folder(const fs::path &folder, uint32_t device, uint32_t type, uint32_t title, uint64_t xuid)
{
    Record r;
    store_be32(r.bytes.data(), cl::device_id, device);
    store_be32(r.bytes.data(), cl::content_type, type);
    const std::u16string shown = folder.u16string();
    for (size_t i = 0; i < shown.size() && i + 1 < cl::display_units; ++i)
        store_be16(r.bytes.data(), uint32_t(cl::display_name + 2 * i), uint16_t(shown[i]));
    const std::string name = utf8_of(folder);
    std::copy_n(name.begin(), std::min<size_t>(name.size(), cl::file_name_size), r.bytes.begin() + cl::file_name);
    store_be32(r.bytes.data(), cl::xuid, uint32_t(xuid >> 32));
    store_be32(r.bytes.data(), cl::xuid + 4, uint32_t(xuid));
    r.set_title_id(title);
    return r;
}

std::string Record::file_name() const
{
    const auto first = bytes.begin() + cl::file_name;
    return std::string(first, std::find(first, first + cl::file_name_size, uint8_t(0)));
}

uint32_t ContentStore::running(uint32_t title)
{
    return title == cl::running_title ? rt_.title_id() : title;
}

fs::path ContentStore::package_path(uint64_t xuid, const Record &data)
{
    const uint64_t used = data.content_type() == cl::type_marketplace ? 0 : used_xuid(xuid, data);
    return rt_.content_root() / hex(used, 16) / hex(running(data.title_id()), 8) / hex(data.content_type(), 8) /
           folder_name(data.file_name());
}

fs::path ContentStore::header_path(const std::string &name, uint64_t xuid, uint32_t title, uint32_t type)
{
    if (type == cl::type_marketplace)
        xuid = 0;
    // The name is appended as a narrow string, as ReXGlue does (the host's code page on Windows).
    return rt_.content_root() / hex(xuid, 16) / hex(running(title), 8) / kHeaders / hex(type, 8) /
           (name + ".header");
}

std::vector<Record> ContentStore::list(uint64_t xuid, uint32_t content_type)
{
    std::vector<Record> out;
    const uint32_t title = rt_.title_id();
    const fs::path folder = rt_.content_root() / hex(xuid, 16) / hex(title, 8) / hex(content_type, 8);
    std::error_code error;
    for (fs::directory_iterator it(folder, error), end; !error && it != end; it.increment(error)) {
        std::error_code status_error;
#if defined(_WIN32)
        const bool is_folder = it->is_directory(status_error);
#else
        const bool is_folder = fs::is_directory(it->symlink_status(status_error));  // readdir's DT_DIR
#endif
        if (!is_folder)
            continue;
        // A folder without a good header goes by its name.
        Record record = Record::from_folder(it->path().filename(), cl::hard_disk, content_type, title, xuid);
        const fs::path header = header_path(utf8_of(it->path().filename()), xuid, title, content_type);
        if (FILE *file = open_file(header, false)) {
            Record read;
            if (std::fread(read.bytes.data(), 1, read.bytes.size(), file) == read.bytes.size())
                record = read;
            std::fclose(file);
        }
        out.push_back(record);
    }
    return out;
}

bool ContentStore::exists(uint64_t xuid, const Record &data)
{
    return there(package_path(xuid, data));
}

uint32_t ContentStore::write_header(uint64_t xuid, Record data)
{
    if (data.title_id() == cl::running_title)
        data.set_title_id(rt_.title_id());
    const fs::path path =
        header_path(data.file_name(), used_xuid(xuid, data), data.title_id(), data.content_type());
    const fs::path folder = path.parent_path();
    std::error_code error;
    if (!there(folder) && !fs::create_directories(folder, error))
        return code::access_denied;
    return write_file(path, data.bytes.data(), data.bytes.size()) ? code::success : code::file_not_found;
}

// Takes a package into the open ones and mounts it. The caller holds the lock.
void ContentStore::add(const std::string &root, const Record &data, const fs::path &folder)
{
    Package package{root, "\\Device\\Content\\" + std::to_string(++last_device_) + "\\", data};
    rt_.mount(root, package.device, folder);
    open_.emplace(lower(root), std::move(package));
}

uint32_t ContentStore::create(const std::string &root, uint64_t xuid, const Record &data)
{
    std::lock_guard<std::mutex> hold(mutex_);
    if (open_.count(lower(root)))
        return code::already_exists;
    const fs::path folder = package_path(xuid, data);
    if (there(folder))
        return code::already_exists;
    std::error_code error;
    if (!fs::create_directories(folder, error))
        return code::access_denied;
    add(root, data, folder);
    return code::success;
}

uint32_t ContentStore::open(const std::string &root, uint64_t xuid, const Record &data, uint32_t *license)
{
    std::lock_guard<std::mutex> hold(mutex_);
    if (open_.count(lower(root)))
        return code::already_exists;
    const fs::path folder = package_path(xuid, data);
    if (!there(folder))
        return code::file_not_found;
    *license = 0;
    const fs::path header =
        header_path(data.file_name(), used_xuid(xuid, data), data.title_id(), data.content_type());
    if (FILE *file = open_file(header, false)) {
        // The mask follows the record, in the host's byte order.
        uint32_t mask = 0;
        if (std::fseek(file, long(cl::record_size), SEEK_SET) == 0 &&
            std::fread(&mask, 1, sizeof mask, file) == sizeof mask)
            *license = mask;
        std::fclose(file);
    }
    add(root, data, folder);
    return code::success;
}

uint32_t ContentStore::close(const std::string &root)
{
    std::lock_guard<std::mutex> hold(mutex_);
    const auto found = open_.find(lower(root));
    if (found == open_.end())
        return code::file_not_found;
    rt_.close_files(found->second.root);
    rt_.unmount(found->second.root, found->second.device);
    open_.erase(found);
    return code::success;
}

uint32_t ContentStore::remove(uint64_t xuid, const Record &data)
{
    std::lock_guard<std::mutex> hold(mutex_);
    for (const auto &entry : open_) {
        const Record &open = entry.second.data;
        if (open.device_id() == data.device_id() && open.title_id() == data.title_id() &&
            open.content_type() == data.content_type() && lower(open.file_name()) == lower(data.file_name()))
            return code::access_denied;
    }
    std::error_code error;
    const auto removed = fs::remove_all(package_path(xuid, data), error);
    if (error || there(package_path(xuid, data)))
        return code::access_denied;
    const fs::path header =
        header_path(data.file_name(), used_xuid(xuid, data), data.title_id(), data.content_type());
    const bool header_removed = fs::remove(header, error);
    return removed > 0 || header_removed ? code::success : code::file_not_found;
}

uint32_t ContentStore::set_thumbnail(uint64_t xuid, const Record &data, const uint8_t *bytes, uint32_t size)
{
    std::lock_guard<std::mutex> hold(mutex_);
    const fs::path folder = package_path(xuid, data);
    std::error_code error;
    fs::create_directories(folder, error);
    if (!there(folder))
        return code::file_not_found;
    return write_file(folder / kThumbnail, bytes, bytes ? size : 0) ? code::success : code::access_denied;
}

}  // namespace bf::net::xam_system
