/*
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
// Changed from FFmpeg's libavcodec/vorbisdsp.c for 1943 Reborn (14 Dec 2026): only the C version is set up.
// The Vorbis decoder's DSP set-up (D512), in place of FFmpeg's libavcodec/vorbisdsp.c: the C inverse coupling on every
// CPU. FFmpeg's own picks SIMD versions per architecture whose assembly the SDK's FFmpeg does not build; the weather's
// clips are decoded once each, off the game's threads, so the plain C is enough.
#include "config.h"
#include "libavutil/attributes.h"
#include "libavcodec/vorbisdsp.h"
#include "libavcodec/vorbis.h"

av_cold void ff_vorbisdsp_init(VorbisDSPContext *dsp)
{
    dsp->vorbis_inverse_coupling = ff_vorbis_inverse_coupling;
}
