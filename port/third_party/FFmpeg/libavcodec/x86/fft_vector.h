/*
 * The float FFT's passes and the inverse MDCT four numbers at a time (SSE).
 *
 * Written for Battlefield 1943 Reborn on 27 December 2026. FFmpeg's own vector code is for an assembler that this build
 * does without. Each number here comes from the same operations in the same order as in fft_template.c and
 * mdct_template.c, so the results are the same to the bit.
 *
 * This file is part of FFmpeg.
 *
 * FFmpeg is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * FFmpeg is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with FFmpeg; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA
 */

#ifndef AVCODEC_X86_FFT_VECTOR_H
#define AVCODEC_X86_FFT_VECTOR_H

#include <emmintrin.h>

#include "libavutil/attributes.h"

/* Four complex numbers as four real and four imaginary parts, and back. */
#define V_LOAD(re, im, p) do {                                               \
        const __m128 l_ = _mm_loadu_ps((const float *)(p));                  \
        const __m128 h_ = _mm_loadu_ps((const float *)(p) + 4);              \
        re = _mm_shuffle_ps(l_, h_, _MM_SHUFFLE(2, 0, 2, 0));                \
        im = _mm_shuffle_ps(l_, h_, _MM_SHUFFLE(3, 1, 3, 1));                \
    } while (0)
#define V_STORE(p, re, im) do {                                              \
        const __m128 r_ = (re), i_ = (im);                                   \
        _mm_storeu_ps((float *)(p),     _mm_unpacklo_ps(r_, i_));            \
        _mm_storeu_ps((float *)(p) + 4, _mm_unpackhi_ps(r_, i_));            \
    } while (0)
#define V_REVERSE(v) _mm_shuffle_ps(v, v, _MM_SHUFFLE(0, 1, 2, 3))

/* TRANSFORM for z[0..3], z[o1..], z[o2..], z[o3..]. Where `whole` is set the factor is 1, as in TRANSFORM_ZERO. */
static av_always_inline void v_transform(FFTComplex *z, unsigned o1, __m128 wre, __m128 wim, __m128 whole)
{
    __m128 r0, i0, r1, i1, r2, i2, r3, i3, t1, t2, t3, t4, t5, t6;

    V_LOAD(r0, i0, z);
    V_LOAD(r1, i1, z + o1);
    V_LOAD(r2, i2, z + 2 * o1);
    V_LOAD(r3, i3, z + 3 * o1);
    t1 = _mm_add_ps(_mm_mul_ps(r2, wre), _mm_mul_ps(i2, wim));
    t2 = _mm_sub_ps(_mm_mul_ps(i2, wre), _mm_mul_ps(r2, wim));
    t5 = _mm_sub_ps(_mm_mul_ps(r3, wre), _mm_mul_ps(i3, wim));
    t6 = _mm_add_ps(_mm_mul_ps(r3, wim), _mm_mul_ps(i3, wre));
#define V_WHOLE(t, v) t = _mm_or_ps(_mm_andnot_ps(whole, t), _mm_and_ps(whole, v))
    V_WHOLE(t1, r2);
    V_WHOLE(t2, i2);
    V_WHOLE(t5, r3);
    V_WHOLE(t6, i3);
#undef V_WHOLE
    t3 = _mm_sub_ps(t5, t1);
    t5 = _mm_add_ps(t5, t1);
    t4 = _mm_sub_ps(t2, t6);
    t6 = _mm_add_ps(t2, t6);
    V_STORE(z,          _mm_add_ps(r0, t5), _mm_add_ps(i0, t6));
    V_STORE(z + o1,     _mm_add_ps(r1, t4), _mm_add_ps(i1, t3));
    V_STORE(z + 2 * o1, _mm_sub_ps(r0, t5), _mm_sub_ps(i0, t6));
    V_STORE(z + 3 * o1, _mm_sub_ps(r1, t4), _mm_sub_ps(i1, t3));
}

/* z[0...8n-1], w[1...2n-1], n a multiple of 2 */
static void v_pass(FFTComplex *z, const FFTSample *wre, unsigned int n)
{
    const unsigned o1 = 2 * n;
    const __m128 none = _mm_setzero_ps();
    __m128 whole = _mm_castsi128_ps(_mm_setr_epi32(-1, 0, 0, 0));
    unsigned k;

    for (k = 0; k < o1; k += 4) {
        const __m128 w = _mm_loadu_ps(wre + o1 - k - 3);
        v_transform(z + k, o1, _mm_loadu_ps(wre + k), V_REVERSE(w), whole);
        whole = none;
    }
}

/* ff_imdct_half_c where the number of samples is 32 and more */
static void v_imdct_half(FFTContext *s, FFTSample *output, const FFTSample *input)
{
    const int n = 1 << s->mdct_bits, n2 = n >> 1, n4 = n >> 2, n8 = n >> 3;
    const uint16_t *revtab = s->revtab;
    const FFTSample *tcos = s->tcos, *tsin = s->tsin;
    FFTComplex *z = (FFTComplex *)output;
    int k;

    for (k = 0; k < n4; k += 4) {
        const __m128 a = _mm_loadu_ps(input + 2 * k), b = _mm_loadu_ps(input + 2 * k + 4);
        const __m128 c = _mm_loadu_ps(input + n2 - 4 - 2 * k), d = _mm_loadu_ps(input + n2 - 8 - 2 * k);
        const __m128 in1 = _mm_shuffle_ps(a, b, _MM_SHUFFLE(2, 0, 2, 0));
        const __m128 in2 = _mm_shuffle_ps(c, d, _MM_SHUFFLE(1, 3, 1, 3));
        const __m128 co = _mm_loadu_ps(tcos + k), si = _mm_loadu_ps(tsin + k);
        const __m128 re = _mm_sub_ps(_mm_mul_ps(in2, co), _mm_mul_ps(in1, si));
        const __m128 im = _mm_add_ps(_mm_mul_ps(in2, si), _mm_mul_ps(in1, co));
        const __m128 lo = _mm_unpacklo_ps(re, im), hi = _mm_unpackhi_ps(re, im);
        _mm_storel_pi((__m64 *)&z[revtab[k]],     lo);
        _mm_storeh_pi((__m64 *)&z[revtab[k + 1]], lo);
        _mm_storel_pi((__m64 *)&z[revtab[k + 2]], hi);
        _mm_storeh_pi((__m64 *)&z[revtab[k + 3]], hi);
    }
    s->fft_calc(s, z);

    for (k = 0; k < n8; k += 4) {
        const int a = n8 - k - 4, b = n8 + k;
        const __m128 ca = _mm_loadu_ps(tcos + a), sa = _mm_loadu_ps(tsin + a);
        const __m128 cb = _mm_loadu_ps(tcos + b), sb = _mm_loadu_ps(tsin + b);
        __m128 ra, ia, rb, ib, r0, i0, r1, i1;
        V_LOAD(ra, ia, z + a);
        V_LOAD(rb, ib, z + b);
        r0 = _mm_sub_ps(_mm_mul_ps(ia, sa), _mm_mul_ps(ra, ca));
        i1 = _mm_add_ps(_mm_mul_ps(ia, ca), _mm_mul_ps(ra, sa));
        r1 = _mm_sub_ps(_mm_mul_ps(ib, sb), _mm_mul_ps(rb, cb));
        i0 = _mm_add_ps(_mm_mul_ps(ib, cb), _mm_mul_ps(rb, sb));
        V_STORE(z + a, r0, V_REVERSE(i0));
        V_STORE(z + b, r1, V_REVERSE(i1));
    }
}

#endif /* AVCODEC_X86_FFT_VECTOR_H */
