// See socket_table.h.

#include "socket_table.h"

#include <utility>

namespace bf::net::sockets {

void SocketRecord::end_calls()
{
#if defined(_WIN32)
    if (open.exchange(false))
        native_close(native);
#else
    ::shutdown(native, SHUT_RDWR);
#endif
}

uint32_t SocketTable::insert(std::shared_ptr<SocketRecord> record)
{
    std::lock_guard lock(mutex_);
    if (records_.size() >= capacity)
        return 0;
    for (;;) {
        const uint32_t handle = next_;
        next_ = next_ == last_handle ? first_handle : next_ + 4;
        if (records_.emplace(handle, record).second)
            return handle;
    }
}

std::shared_ptr<SocketRecord> SocketTable::find(uint32_t handle)
{
    if (!in_block(handle))
        return nullptr;
    std::lock_guard lock(mutex_);
    const auto it = records_.find(handle);
    return it == records_.end() ? nullptr : it->second;
}

std::shared_ptr<SocketRecord> SocketTable::remove(uint32_t handle)
{
    if (!in_block(handle))
        return nullptr;
    std::lock_guard lock(mutex_);
    const auto it = records_.find(handle);
    if (it == records_.end())
        return nullptr;
    std::shared_ptr<SocketRecord> record = std::move(it->second);
    records_.erase(it);
    return record;
}

size_t SocketTable::size()
{
    std::lock_guard lock(mutex_);
    return records_.size();
}

void SocketTable::set_next_for_test(uint32_t handle)
{
    std::lock_guard lock(mutex_);
    next_ = handle;
}

}  // namespace bf::net::sockets
