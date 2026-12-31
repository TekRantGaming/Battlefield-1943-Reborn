// Platform net, XAM system group (task T-0052): content packages on the host's disk.
//
// The same folders, header files and results as ReXGlue's content manager (src/system/xam/content_manager.cpp of
// the SDK copy), so saves written with the switch off are found with it on, and the other way round:
//   <root>/<xuid %016X>/<title %08X>/<type %08X>/<file name>/             the package
//   <root>/<xuid>/<title>/Headers/<type>/<file name>.header               the record, then maybe the license mask
// README.md lists the oddities kept.
#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "runtime.h"

namespace bf::net::xam_system {

namespace content_layout {
// XCONTENT_DATA, the guest's structure.
constexpr uint32_t device_id = 0x0;
constexpr uint32_t content_type = 0x4;
constexpr uint32_t display_name = 0x8;  // 128 UTF-16 units
constexpr uint32_t display_units = 128;
constexpr uint32_t file_name = 0x108;  // 42 bytes
constexpr uint32_t file_name_size = 42;
constexpr uint32_t data_size = 0x134;
// XCONTENT_AGGREGATE_DATA, what a header file holds.
constexpr uint32_t xuid = 0x138;
constexpr uint32_t title_id = 0x140;
constexpr uint32_t record_size = 0x148;

constexpr uint32_t hard_disk = 1;  // the device that every package is on
constexpr uint32_t type_saved_game = 1;
constexpr uint32_t type_marketplace = 2;
constexpr uint32_t running_title = 0xFFFFFFFF;
}  // namespace content_layout

// One XCONTENT_AGGREGATE_DATA in the Xbox byte order.
struct Record {
    std::array<uint8_t, content_layout::record_size> bytes{};

    // ReXGlue's conversion of a guest XCONTENT_DATA: the names cut at their first zero and the rest cleared.
    static Record from_guest(const uint8_t *data);
    // The record of a package whose folder has no header: both names are the folder's.
    static Record from_folder(const std::filesystem::path &folder, uint32_t device, uint32_t type, uint32_t title,
                              uint64_t xuid);

    uint32_t device_id() const;
    uint32_t content_type() const;
    uint64_t xuid() const;
    uint32_t title_id() const;
    std::string file_name() const;
    void set_title_id(uint32_t title);
};

class ContentStore {
public:
    explicit ContentStore(Runtime &runtime) : rt_(runtime) {}

    std::vector<Record> list(uint64_t xuid, uint32_t content_type);
    bool exists(uint64_t xuid, const Record &data);
    uint32_t create(const std::string &root, uint64_t xuid, const Record &data);
    uint32_t open(const std::string &root, uint64_t xuid, const Record &data, uint32_t *license);
    uint32_t close(const std::string &root);
    uint32_t remove(uint64_t xuid, const Record &data);
    uint32_t set_thumbnail(uint64_t xuid, const Record &data, const uint8_t *bytes, uint32_t size);
    uint32_t write_header(uint64_t xuid, Record data);

private:
    struct Package {
        std::string root;  // as the opener spelled it
        std::string device;
        Record data;
    };

    uint32_t running(uint32_t title);
    std::filesystem::path package_path(uint64_t xuid, const Record &data);
    std::filesystem::path header_path(const std::string &name, uint64_t xuid, uint32_t title, uint32_t type);
    void add(const std::string &root, const Record &data, const std::filesystem::path &folder);

    Runtime &rt_;
    std::mutex mutex_;
    std::map<std::string, Package> open_;  // by the root name without regard to case
    uint32_t last_device_ = 0;
};

}  // namespace bf::net::xam_system
