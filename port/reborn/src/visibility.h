// What the search for what is in view (visibility.cpp) and the picture of what stands before it (occluders.cpp) share.
#pragma once

#include <atomic>
#include <bit>
#include <cstring>

#include <smmintrin.h>

#include <bf/runtime/context.h>

namespace bf::visibility
{

// How many times as far a thing that stands still is drawn (view_distance.cpp). The game's own functions do not know it, so
// BF_VISIBILITY=game and BF_DEV_VISIBILITY=check want a 1 here.
extern std::atomic<float> g_farther;

inline u32 load32(const u8 *at)
{
    u32 value;
    std::memcpy(&value, at, sizeof(value));
    return __builtin_bswap32(value);
}

inline float load_float(const u8 *at) { return std::bit_cast<float>(load32(at)); }

inline void store32(u8 *at, u32 value)
{
    value = __builtin_bswap32(value);
    std::memcpy(at, &value, sizeof(value));
}

inline __m128i turned_words(__m128i words)
{
    return _mm_shuffle_epi8(words, _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12));
}

// Four words of the game, the first one in the lowest lane.
inline __m128 load_words(const u8 *at)
{
    return _mm_castsi128_ps(turned_words(_mm_loadu_si128(reinterpret_cast<const __m128i *>(at))));
}

inline void store_words(u8 *at, __m128 words)
{
    _mm_storeu_si128(reinterpret_cast<__m128i *>(at), turned_words(_mm_castps_si128(words)));
}

template <int Lane>
__m128 all_of(__m128 v)
{
    return _mm_shuffle_ps(v, v, _MM_SHUFFLE(Lane, Lane, Lane, Lane));
}

// The game's add to a number that all jobs share, as its lwarx and stwcx. do it.
template <typename Word>
Word add_shared(u8 *at, Word more)
{
    const std::atomic_ref<Word> shared(*reinterpret_cast<Word *>(at));
    const auto turned = [](Word value)
    { return sizeof(Word) == 8 ? Word(__builtin_bswap64(value)) : Word(__builtin_bswap32(u32(value))); };
    Word old = shared.load(std::memory_order_relaxed);
    while (!shared.compare_exchange_weak(old, turned(Word(turned(old) + more))))
    {
    }
    return turned(old);
}

// For the developer: how much there is, and whether the game's own code says the same.
struct Counts
{
    std::atomic<u64> walks, walk_ticks, jobs, job_ticks, instances, seen, asked, wrong_walks, wrong_instances;
    std::atomic<u64> pictures, picture_ticks, triangles, wrong_places;
};
extern Counts g_counts;

enum class Watch
{
    nothing,
    count,
    check
};
Watch watched();   // BF_DEV_VISIBILITY
bool games_own();  // BF_VISIBILITY=game
void say_counts(); // into the log, every ten seconds

} // namespace bf::visibility
