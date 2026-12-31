// The memory of the stream and of its lists (bind_stream.h).
#include "bind_stream.h"

#if defined(__SSE2__)
#include <emmintrin.h>
#endif

#include <mutex>

namespace bf::app::render::stream
{
namespace
{

// Kept for the next writer. A frame of a match writes a few of them, its lists some more.
constexpr std::size_t kKeptChunks = 256;

struct Pool
{
    std::mutex mutex;
    std::vector<Chunk *> chunks;
    std::vector<std::pair<u32, u32>> vertices;
};

Pool &pool()
{
    static Pool *const made = new Pool(); // threads may still write as the program ends
    return *made;
}

bool same_line(const u8 *a, const u8 *b)
{
#if defined(__SSE2__)
    const auto differ = [&](u32 at) {
        return _mm_xor_si128(_mm_loadu_si128(reinterpret_cast<const __m128i *>(a + at)),
                             _mm_loadu_si128(reinterpret_cast<const __m128i *>(b + at)));
    };
    const __m128i any = _mm_or_si128(_mm_or_si128(differ(0), differ(16)), _mm_or_si128(differ(32), differ(48)));
    return _mm_movemask_epi8(_mm_cmpeq_epi8(any, _mm_setzero_si128())) == 0xFFFF;
#else
    return std::memcmp(a, b, kLineBytes) == 0;
#endif
}

} // namespace

// Every draw asks for this, and most change a line or two.
u32 take_changed_lines(Carried &carried, const Fields &now)
{
    const u8 *const from = reinterpret_cast<const u8 *>(&now);
    u8 *const to = reinterpret_cast<u8 *>(&carried.fields);
    if (carried.all)
    {
        std::memcpy(to, from, sizeof(Fields));
        return kLines == 32 ? ~0u : (1u << kLines) - 1;
    }
    constexpr u32 kLast = kLines - 1; // it may be shorter
    u32 lines = 0;
    for (u32 line = 0; line < kLast; ++line)
        lines |= same_line(from + line * kLineBytes, to + line * kLineBytes) ? 0u : 1u << line;
    for (u32 left = lines; left; left &= left - 1)
    {
        const u32 at = u32(__builtin_ctz(left)) * kLineBytes;
        std::memcpy(to + at, from + at, kLineBytes);
    }
    if (std::memcmp(from + kLast * kLineBytes, to + kLast * kLineBytes, line_bytes(kLast)) != 0)
    {
        lines |= 1u << kLast;
        std::memcpy(to + kLast * kLineBytes, from + kLast * kLineBytes, line_bytes(kLast));
    }
    return lines;
}

Chunk *take_chunk()
{
    {
        Pool &p = pool();
        std::lock_guard<std::mutex> hold(p.mutex);
        if (!p.chunks.empty())
        {
            Chunk *chunk = p.chunks.back();
            p.chunks.pop_back();
            chunk->next = nullptr;
            return chunk;
        }
    }
    return new Chunk;
}

void give_chunk(Chunk *chunk)
{
    {
        Pool &p = pool();
        std::lock_guard<std::mutex> hold(p.mutex);
        if (p.chunks.size() < kKeptChunks)
        {
            p.chunks.push_back(chunk);
            return;
        }
    }
    delete chunk;
}

void Writer::turn()
{
    Chunk *const next = take_chunk();
    if (chunk_)
    {
        Next command;
        command.bytes = sizeof(Next);
        command.op = Op::kNext;
        command.flags = 0;
        command.chunk = next;
        std::memcpy(at_, &command, sizeof(command));
        written_ += sizeof(Next);
        chunk_->next = next;
    }
    else
    {
        first_ = next;
    }
    chunk_ = next;
    at_ = next->data;
    end_ = next->data + kChunkBytes;
}

void leave_list(List *list)
{
    if (list->holders.fetch_sub(1, std::memory_order_acq_rel) != 1)
        return;
    for (Chunk *chunk = list->writer.first(); chunk;)
    {
        Chunk *const next = chunk->next;
        give_chunk(chunk);
        chunk = next;
    }
    for (const auto &block : list->vertices)
        give_vertices(block);
    for (List *inner : list->inner)
        leave_list(inner);
    delete list;
}

bool take_vertices(u32 bytes, std::pair<u32, u32> &out)
{
    Pool &p = pool();
    std::lock_guard<std::mutex> hold(p.mutex);
    for (std::size_t i = p.vertices.size(); i-- > 0;)
    {
        if (p.vertices[i].second < bytes)
            continue;
        out = p.vertices[i];
        p.vertices[i] = p.vertices.back();
        p.vertices.pop_back();
        return true;
    }
    return false;
}

void give_vertices(const std::pair<u32, u32> &block)
{
    Pool &p = pool();
    std::lock_guard<std::mutex> hold(p.mutex);
    p.vertices.push_back(block);
}

} // namespace bf::app::render::stream
