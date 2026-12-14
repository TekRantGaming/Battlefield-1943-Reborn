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
