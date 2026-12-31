// A filter of the game's mixer, on the host: 0x82180C58. It runs over each channel of a block of 256 samples, for every
// voice that has one, so at the end of a round it was the largest single part of the sound's thread (a fifth of it on
// the ROG Ally, and the calls of fma beside it).
//
// Each sample is made of the five last ones that came in and the four last ones that went out:
//
//     out = (((c1 x1 + c0 x0) + c2 x2) + c3 x3) + c4 x4) - (((c7 y2 + c6 y1) + c8 y3) + c9 y4) + a tiny number
//
// The game does one channel after the other, and each sum waits for the one before it. The channels do not know of each
// other, so here two share a register and three such pairs go side by side. The part that only needs what came in is done
// first. Every sum is rounded to a single as the console rounds it, in the same order, so the same bits come out: the
// product of two singles is exact in a double, hence a product and a sum are what fmadds does in one step.
// port/app/tests/host_test.cpp holds it against the game's.
//
// BF_SOUND_FILTER=game brings the game's own back.
#include <algorithm>
#include <cstdlib>
#include <cstring>

#include <smmintrin.h>

#include <bf/runtime/context.h>
#include <bf/runtime/function.h>
#include <bf/runtime/hook.h>

REX_EXTERN(__imp__sub_82180C58); // (filter, the mixer's block): the game's own

namespace
{

constexpr u32 kSamples = 256, kMostChannels = 8;

// The filter: its ten factors, how many channels it has, and where in it the last samples of each channel lie.
constexpr u32 kFactors = 0, kChannels = 40, kCameIn = 44, kWentOut = 46, kStateSize = 20;
// The mixer's block: the samples that come in, and where they go. Afterwards the two are exchanged.
constexpr u32 kSource = 0x3000C, kTarget = 0x30010;
// A buffer: where its samples are, and how many lie between two channels.
constexpr u32 kSamplesAt = 4, kApart = 14;
// The tiny number that keeps the sums off the slowest numbers there are.
constexpr u32 kTiny = 0x8210D5B0 + 504;

using bf::runtime::guest_pointer;

u32 load32(const u8 *at)
{
    u32 word;
    std::memcpy(&word, at, 4);
    return __builtin_bswap32(word);
}
void store32(u8 *at, u32 value)
{
    value = __builtin_bswap32(value);
    std::memcpy(at, &value, 4);
}
u32 load16(const u8 *at) { return u32(at[0]) << 8 | at[1]; }
float load_single(const u8 *at) { return __builtin_bit_cast(float, load32(at)); }
void store_single(u8 *at, float value) { store32(at, __builtin_bit_cast(u32, value)); }

// Rounded to a single, as each sum of the console's is.
__m128d single(__m128d v) { return _mm_cvtps_pd(_mm_cvtpd_ps(v)); }
__m128d both(const u8 *at) { return _mm_set1_pd(double(load_single(at))); }
__m128i turned(__m128i v)
{
    return _mm_shuffle_epi8(v, _mm_set_epi8(12, 13, 14, 15, 8, 9, 10, 11, 4, 5, 6, 7, 0, 1, 2, 3));
}

// What the samples that came in give to each sample of one channel. `in` begins four samples early.
void from_what_came(const u8 *filter, const float *in, double *sums)
{
    __m128d c[5];
    for (u32 i = 0; i < 5; ++i)
        c[i] = both(filter + kFactors + 4 * i);
    const auto at = [&](u32 i, u32 back) { return _mm_cvtps_pd(_mm_castpd_ps(_mm_load_sd(reinterpret_cast<const double *>(in + 4 + i - back)))); };
    for (u32 i = 0; i < kSamples; i += 2)
    {
        __m128d sum = single(_mm_mul_pd(c[1], at(i, 1)));
        sum = single(_mm_add_pd(_mm_mul_pd(c[0], at(i, 0)), sum));
        sum = single(_mm_add_pd(_mm_mul_pd(c[2], at(i, 2)), sum));
        sum = single(_mm_add_pd(_mm_mul_pd(c[3], at(i, 3)), sum));
        _mm_store_pd(sums + i, single(_mm_add_pd(_mm_mul_pd(c[4], at(i, 4)), sum)));
    }
}

// Two channels: their last four samples that went out, the newest first.
struct Pair
{
    __m128d y1, y2, y3, y4;
};

// The rest, for kPairs pairs of channels at once.
template <u32 kPairs>
void from_what_went(const u8 *filter, __m128d tiny, const double (*sums)[kSamples], float (*out)[kSamples], Pair *states)
{
    const __m128d c6 = both(filter + 24), c7 = both(filter + 28), c8 = both(filter + 32), c9 = both(filter + 36);
    Pair p[kPairs];
    for (u32 i = 0; i < kPairs; ++i)
        p[i] = states[i];
    for (u32 n = 0; n < kSamples; ++n)
        for (u32 i = 0; i < kPairs; ++i)
        {
            Pair &s = p[i];
            __m128d back = single(_mm_mul_pd(c7, s.y2));
            back = single(_mm_add_pd(_mm_mul_pd(c6, s.y1), back));
            back = single(_mm_add_pd(_mm_mul_pd(c8, s.y3), back));
            back = single(_mm_add_pd(_mm_mul_pd(c9, s.y4), back));
            const __m128d came = _mm_loadh_pd(_mm_load_sd(&sums[2 * i][n]), &sums[2 * i + 1][n]);
            const __m128 made = _mm_cvtpd_ps(_mm_add_pd(single(_mm_sub_pd(came, back)), tiny));
            s = {_mm_cvtps_pd(made), s.y1, s.y2, s.y3};
            _mm_store_ss(&out[2 * i][n], made);
            _mm_store_ss(&out[2 * i + 1][n], _mm_movehdup_ps(made));
        }
    for (u32 i = 0; i < kPairs; ++i)
        states[i] = p[i];
}

// One channel alone: both parts sample by sample, so that the first is done while the second waits for its last sum.
void one_channel(const u8 *filter, double tiny, const float *in, float *out, const u8 *last)
{
    double c[10], y1 = load_single(last + 4), y2 = load_single(last + 8), y3 = load_single(last + 12), y4 = load_single(last + 16);
    for (u32 i = 0; i < 10; ++i)
        c[i] = load_single(filter + kFactors + 4 * i);
    const auto one = [](double v) { return double(float(v)); };
    double x1 = in[3], x2 = in[2], x3 = in[1], x4 = in[0];
    for (u32 n = 0; n < kSamples; ++n)
    {
        const double x0 = in[4 + n];
        double came = one(c[1] * x1);
        came = one(c[0] * x0 + came);
        came = one(c[2] * x2 + came);
        came = one(c[3] * x3 + came);
        came = one(c[4] * x4 + came);
        double back = one(c[7] * y2);
        back = one(c[6] * y1 + back);
        back = one(c[8] * y3 + back);
        back = one(c[9] * y4 + back);
        y4 = y3, y3 = y2, y2 = y1;
        y1 = one(one(came - back) + tiny);
        x4 = x3, x3 = x2, x2 = x1, x1 = x0;
        out[n] = float(y1);
    }
}

void filter_all(u8 *base, u8 *filter, u32 channels, const u8 *const *source, u8 *const *target)
{
    alignas(16) double sums[kMostChannels][kSamples];
    alignas(16) float out[kMostChannels][kSamples];
    Pair states[kMostChannels / 2];
    u8 *const came = filter + load16(filter + kCameIn), *const went = filter + load16(filter + kWentOut);
    for (u32 c = 0; c < channels; ++c)
    {
        alignas(16) float in[kSamples + 4];
        u8 *const last = came + kStateSize * c;
        for (u32 i = 0; i < 4; ++i)
            in[3 - i] = load_single(last + 4 * i);
        for (u32 i = 0; i < kSamples; i += 4)
            _mm_store_si128(reinterpret_cast<__m128i *>(in + 4 + i),
                            turned(_mm_loadu_si128(reinterpret_cast<const __m128i *>(source[c] + 4 * i))));
        if (channels == 1)
            one_channel(filter, load_single(guest_pointer(base, kTiny)), in, out[0], went);
        else
            from_what_came(filter, in, sums[c]);
        for (u32 i = 0; i < 5; ++i)
            store_single(last + 4 * i, in[kSamples + 3 - i]);
    }
    if (channels > 1 && channels % 2 != 0) // the last one alone: its pair has a twin that nobody reads
        std::memcpy(sums[channels], sums[channels - 1], sizeof(sums[0]));
    const u32 pairs = channels > 1 ? (channels + 1) / 2 : 0;
    for (u32 i = 0; i < pairs; ++i)
    {
        const u8 *const first = went + kStateSize * 2 * i, *const second = 2 * i + 1 < channels ? first + kStateSize : first;
        const auto y = [&](u32 back) { return _mm_set_pd(double(load_single(second + 4 * back)), double(load_single(first + 4 * back))); };
        states[i] = {y(1), y(2), y(3), y(4)};
    }
    const __m128d tiny = both(guest_pointer(base, kTiny));
    for (u32 i = 0; i < pairs;)
    {
        const u32 now = std::min(pairs - i, 3u);
        (now == 3 ? from_what_went<3> : now == 2 ? from_what_went<2> : from_what_went<1>)(filter, tiny, sums + 2 * i, out + 2 * i, states + i);
        i += now;
    }
    for (u32 c = 0; c < channels; ++c)
    {
        for (u32 i = 0; i < kSamples; i += 4)
            _mm_storeu_si128(reinterpret_cast<__m128i *>(target[c] + 4 * i),
                             turned(_mm_load_si128(reinterpret_cast<const __m128i *>(out[c] + i))));
        for (u32 i = 0; i < 4; ++i)
            store_single(went + kStateSize * c + 4 * (i + 1), out[c][kSamples - 1 - i]);
    }
}

bool games_own()
{
    static const bool wanted = []
    {
        const char *const value = std::getenv("BF_SOUND_FILTER");
        return value && std::strcmp(value, "game") == 0;
    }();
    return wanted;
}

} // namespace

// (filter, the mixer's block): the block's samples through the filter, and its two buffers exchanged.
REX_HOOK_RAW(sub_82180C58)
{
    u8 *const filter = guest_pointer(base, ctx.r3.u32), *const block_source = guest_pointer(base, ctx.r4.u32 + kSource),
              *const block_target = guest_pointer(base, ctx.r4.u32 + kTarget);
    const u32 channels = load32(filter + kChannels), source = load32(block_source), target = load32(block_target);
    const u32 source_apart = load16(guest_pointer(base, source + kApart)), target_apart = load16(guest_pointer(base, target + kApart));
    const u32 from = load32(guest_pointer(base, source + kSamplesAt)), to = load32(guest_pointer(base, target + kSamplesAt));
    const u32 from_size = 4 * source_apart * channels, to_size = 4 * target_apart * channels;
    // Channels that lie over each other would have to be done one after the other. The game has none.
    const bool apart = source_apart >= kSamples && target_apart >= kSamples && (from + from_size <= to || to + to_size <= from);
    if (games_own() || channels == 0 || channels > kMostChannels || !apart)
    {
        __imp__sub_82180C58(ctx, base);
        return;
    }
    ctx.fpscr.DisableFlushMode(); // as the game's code sets it
    const u8 *sources[kMostChannels];
    u8 *targets[kMostChannels];
    for (u32 c = 0; c < channels; ++c)
    {
        sources[c] = guest_pointer(base, from + 4 * source_apart * c);
        targets[c] = guest_pointer(base, to + 4 * target_apart * c);
    }
    filter_all(base, filter, channels, sources, targets);
    store32(block_target, source);
    store32(block_source, target);
}
