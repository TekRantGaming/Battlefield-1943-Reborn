// Platform net, XAM system group (task T-0052): our enumerators and their handles.
//
// The handles are 0xF3000000 to 0xF3FFFFFC, the block that port/platform/core/README.md ("The handle
// range") lists for this group. ReXGlue never gives a value below 0xF8000000. NtClose reaches close() through
// port/app/src/bind_threads.cpp. Each enumerator has the guest object ReXGlue's XEnumerator makes.
#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <vector>

#include "guest_memory.h"
#include "runtime.h"

namespace bf::net::xam_system {

constexpr uint32_t kHandleFirst = 0xF3000000;
constexpr uint32_t kHandleLast = 0xF3FFFFFC;

constexpr bool is_our_handle(uint32_t handle)
{
    return handle >= kHandleFirst && handle <= kHandleLast && (handle & 3) == 0;
}

namespace object_layout {
// X_OBJECT_HEADER sits before the object and points to an X_OBJECT_TYPE.
constexpr uint32_t header_size = 0x18;
constexpr uint32_t header_type = 0x10;
constexpr uint32_t type_size = 0x1C;
// X_KENUMERATOR.
constexpr uint32_t app_id = 0x0;
constexpr uint32_t open_message = 0x4;
constexpr uint32_t close_message = 0x8;
constexpr uint32_t user_index = 0xC;
constexpr uint32_t items_per_enumerate = 0x10;
constexpr uint32_t flags = 0x14;
constexpr uint32_t enumerator_size = 0x18;
}  // namespace object_layout

// The fields of X_KENUMERATOR.
struct EnumeratorInfo {
    uint32_t user_index;
    uint32_t app_id;
    uint32_t open_message;
    uint32_t close_message;
    uint32_t flags;
    uint32_t items_per_enumerate;
};

// ReXGlue's XStaticUntypedEnumerator: the items are fixed when it is made.
class StaticEnumerator final : public Enumerator {
public:
    StaticEnumerator(uint32_t items_per_enumerate, uint32_t item_size, std::vector<uint8_t> items);
    uint32_t write_items(uint32_t buffer_address, uint8_t *buffer, uint32_t *written) override;

private:
    std::mutex mutex_;
    std::vector<uint8_t> items_;
    uint32_t per_;
    uint32_t item_size_;
    size_t at_ = 0;
};

class EnumeratorTable {
public:
    explicit EnumeratorTable(Runtime &runtime) : rt_(runtime) {}

    // 0 and the handle, or no memory.
    uint32_t create(const Guest &g, const EnumeratorInfo &info, std::shared_ptr<Enumerator> list, uint32_t *handle);
    std::shared_ptr<Enumerator> find(uint32_t handle);
    // XEnumerator::RetainHandle and guest_object().
    bool retain(uint32_t handle, uint32_t *guest_object);
    // ObjectTable::ReleaseHandle: the last reference frees the guest object.
    uint32_t close(uint32_t handle);
    size_t count();

private:
    struct Entry {
        std::shared_ptr<Enumerator> list;
        uint32_t allocation;
        uint32_t type;
        uint32_t references;
    };

    Runtime &rt_;
    std::mutex mutex_;
    std::map<uint32_t, Entry> entries_;
    uint32_t next_ = kHandleFirst;
};

}  // namespace bf::net::xam_system
