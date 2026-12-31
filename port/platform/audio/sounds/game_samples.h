// A frame's samples as the game's mixer takes them: floats in its byte order, of the 16 bit steps the console's sound
// chip gave.
//
// The game turned the chip's 16 bit samples into floats itself (821B0778: divided by 32768). The steps come from
// x * 32767, rounded to the nearest and cut to 16 bits, as Reborn 0.4.8.12 has them, so every sample is the same as there.
#pragma once

#include <cmath>
#include <cstdint>
#include <cstring>

#if defined(__x86_64__) || defined(_M_X64)
#include <emmintrin.h>
#endif

#include "frame_decoder.h"

namespace bf::audio::sounds {

#if defined(__x86_64__) || defined(_M_X64)

inline void to_game_samples(const float *from, std::uint32_t *to)
{
    const __m128 up = _mm_set1_ps(32767.0f), down = _mm_set1_ps(1.0f / 32768.0f);
    const auto store = [down](__m128i steps, std::uint32_t *at) {
        __m128i v = _mm_castps_si128(_mm_mul_ps(_mm_cvtepi32_ps(steps), down));
        v = _mm_or_si128(_mm_slli_epi16(v, 8), _mm_srli_epi16(v, 8));  // the bytes of each half, then the halves
        v = _mm_shufflehi_epi16(_mm_shufflelo_epi16(v, _MM_SHUFFLE(2, 3, 0, 1)), _MM_SHUFFLE(2, 3, 0, 1));
        _mm_storeu_si128(reinterpret_cast<__m128i *>(at), v);
    };
    for (std::uint32_t i = 0; i < kFrameSamples; i += 8) {
        const __m128i a = _mm_cvtps_epi32(_mm_mul_ps(_mm_loadu_ps(from + i), up));
        const __m128i b = _mm_cvtps_epi32(_mm_mul_ps(_mm_loadu_ps(from + i + 4), up));
        const __m128i steps = _mm_packs_epi32(a, b);
        store(_mm_srai_epi32(_mm_unpacklo_epi16(steps, steps), 16), to + i);
        store(_mm_srai_epi32(_mm_unpackhi_epi16(steps, steps), 16), to + i + 4);
    }
}

#else

inline void to_game_samples(const float *from, std::uint32_t *to)
{
    for (std::uint32_t i = 0; i < kFrameSamples; ++i) {
        const float x = from[i] * 32767.0f;
        float step = -32768.0f;  // also for what is no number, as the instruction above has it
        if (x >= -32768.0f)
            step = x > 32767.0f ? (x < 2147483648.0f ? 32767.0f : -32768.0f) : std::nearbyint(x);
        const float sample = step / 32768.0f;
        std::uint32_t v;
        std::memcpy(&v, &sample, sizeof v);
        to[i] = v >> 24 | (v >> 8 & 0xFF00) | (v << 8 & 0xFF0000) | v << 24;
    }
}

#endif

}  // namespace bf::audio::sounds
