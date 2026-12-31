// See overlapped.h.

#include "overlapped.h"

#include <algorithm>
#include <cstring>

#include "guest.h"
#include "layout.h"

namespace bf::net {

std::vector<GuestBuffer> read_wsabufs(const uint8_t *base, uint32_t buffers, uint32_t count)
{
    std::vector<GuestBuffer> out;
    for (uint32_t i = 0; i < count && i < max_wsabufs; ++i) {
        const uint32_t entry = buffers + i * layout::wsabuf::size;
        out.push_back({load_be32(base, entry + layout::wsabuf::pointer), load_be32(base, entry + layout::wsabuf::length)});
    }
    return out;
}

size_t total_length(const std::vector<GuestBuffer> &buffers)
{
    size_t total = 0;
    for (const GuestBuffer &b : buffers)
        total += b.length;
    return total;
}

void scatter(uint8_t *base, const std::vector<GuestBuffer> &buffers, const uint8_t *data, size_t length)
{
    size_t at = 0;
    for (const GuestBuffer &b : buffers) {
        const size_t part = std::min<size_t>(b.length, length - at);
        if (part)
            std::memcpy(base + b.pointer, data + at, part);
        at += part;
    }
}

uint32_t recvfrom_overlapped(const uint8_t *base, uint32_t r1)
{
    return load_be32(base, r1 + layout::stack_args::ninth);
}

uint32_t overlapped_event(const uint8_t *base, uint32_t overlapped)
{
    return overlapped ? load_be32(base, overlapped + layout::overlapped::event) : 0;
}

void complete_overlapped(uint8_t *base, uint32_t overlapped, uint32_t bytes)
{
    // The status last, as SDK 0.12 has it: a thread that polls it finds the count there.
    store_be32(base, overlapped + layout::overlapped::internal_high, bytes);
    publish_be32(base, overlapped + layout::overlapped::internal, 0);
}

void recvfrom_done_now(uint8_t *base, uint32_t bytes_ptr, uint32_t flags_ptr, uint32_t overlapped, uint32_t bytes)
{
    if (bytes_ptr)
        store_be32(base, bytes_ptr, bytes);
    if (flags_ptr)
        store_be32(base, flags_ptr, 0);
    if (overlapped)
        complete_overlapped(base, overlapped, bytes);
}

void overlapped_result_from_guest(uint8_t *base, uint32_t overlapped, uint32_t bytes_ptr, uint32_t flags_ptr)
{
    if (bytes_ptr)
        store_be32(base, bytes_ptr, load_be32(base, overlapped + layout::overlapped::internal_high));
    if (flags_ptr)
        store_be32(base, flags_ptr, 0);
}

void overlapped_result_done(uint8_t *base, uint32_t bytes_ptr, uint32_t flags_ptr, uint32_t bytes)
{
    if (bytes_ptr)
        store_be32(base, bytes_ptr, bytes);
    if (flags_ptr)
        store_be32(base, flags_ptr, 0);
}

}  // namespace bf::net
