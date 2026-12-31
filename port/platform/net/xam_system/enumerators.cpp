// Platform net, XAM system group (task T-0052): our enumerators. enumerators.h.

#include "enumerators.h"

#include <algorithm>

#include "codes.h"

namespace bf::net::xam_system {

namespace ol = object_layout;

namespace {

constexpr uint32_t handle_after(uint32_t handle)
{
    return handle == kHandleLast ? kHandleFirst : handle + 4;
}

}  // namespace

StaticEnumerator::StaticEnumerator(uint32_t items_per_enumerate, uint32_t item_size, std::vector<uint8_t> items)
    : items_(std::move(items)), per_(items_per_enumerate), item_size_(item_size)
{
}

uint32_t StaticEnumerator::write_items(uint32_t, uint8_t *buffer, uint32_t *written)
{
    std::lock_guard<std::mutex> hold(mutex_);
    const size_t count = std::min<size_t>(items_.size() / item_size_ - at_, per_);
    if (!count)
        return code::no_more_files;
    std::memcpy(buffer, items_.data() + at_ * item_size_, count * item_size_);
    at_ += count;
    if (written)
        *written = uint32_t(count);
    return code::success;
}

uint32_t EnumeratorTable::create(const Guest &g, const EnumeratorInfo &info, std::shared_ptr<Enumerator> list,
                                 uint32_t *handle)
{
    const uint32_t allocation = rt_.alloc(ol::header_size + ol::enumerator_size);
    if (!allocation)
        return code::status_no_memory;
    g.fill(allocation, 0, ol::header_size + ol::enumerator_size);
    const uint32_t type = rt_.alloc(ol::type_size);
    if (type)
        g.store32(allocation + ol::header_type, type);
    const uint32_t object = allocation + ol::header_size;
    g.store32(object + ol::app_id, info.app_id);
    g.store32(object + ol::open_message, info.open_message);
    g.store32(object + ol::close_message, info.close_message);
    g.store32(object + ol::user_index, info.user_index);
    g.store32(object + ol::items_per_enumerate, info.items_per_enumerate);
    g.store32(object + ol::flags, info.flags);

    std::lock_guard<std::mutex> hold(mutex_);
    // Round the block, so a closed handle is not given again at once.
    while (entries_.count(next_))
        next_ = handle_after(next_);
    *handle = next_;
    entries_.emplace(next_, Entry{std::move(list), allocation, type, 1});
    next_ = handle_after(next_);
    return code::success;
}

std::shared_ptr<Enumerator> EnumeratorTable::find(uint32_t handle)
{
    std::lock_guard<std::mutex> hold(mutex_);
    const auto found = entries_.find(handle);
    return found == entries_.end() ? nullptr : found->second.list;
}

bool EnumeratorTable::retain(uint32_t handle, uint32_t *guest_object)
{
    std::lock_guard<std::mutex> hold(mutex_);
    const auto found = entries_.find(handle);
    if (found == entries_.end())
        return false;
    ++found->second.references;
    *guest_object = found->second.allocation + ol::header_size;
    return true;
}

uint32_t EnumeratorTable::close(uint32_t handle)
{
    uint32_t allocation, type;
    {
        std::lock_guard<std::mutex> hold(mutex_);
        const auto found = entries_.find(handle);
        if (found == entries_.end())
            return code::status_invalid_handle;
        if (--found->second.references)
            return code::success;
        allocation = found->second.allocation;
        type = found->second.type;
        entries_.erase(found);
    }
    if (type)
        rt_.free(type);
    rt_.free(allocation);
    return code::success;
}

size_t EnumeratorTable::count()
{
    std::lock_guard<std::mutex> hold(mutex_);
    return entries_.size();
}

}  // namespace bf::net::xam_system
