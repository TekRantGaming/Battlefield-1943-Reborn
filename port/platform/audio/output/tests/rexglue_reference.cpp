// The reference of the downmix tests (task T-0056): ReXGlue's own conversion.h, read from the private copy of
// the Reborn SDK in local/ when it is there. Nothing of ReXGlue is in the repository; tests/run.py defines
// BF_HAVE_REXGLUE_SDK and adds the include path only when the copy exists. Without it this file gives no
// reference and the tests say so.
#include <cstddef>

#if defined(BF_HAVE_REXGLUE_SDK)
#include <rex/audio/conversion.h>
#endif

bool rexglue_reference_available()
{
#if defined(BF_HAVE_REXGLUE_SDK)
    return true;
#else
    return false;
#endif
}

void rexglue_fold(float *output, const unsigned char *input, std::size_t samples, const float weights[4], float gain)
{
#if defined(BF_HAVE_REXGLUE_SDK)
    rex::audio::StereoFold fold;
    fold.center = weights[0];
    fold.surround = weights[1];
    fold.lfe = weights[2];
    fold.scale = weights[3];
    rex::audio::conversion::sequential_6_BE_to_interleaved_2_LE(output, reinterpret_cast<const float *>(input),
                                                                samples, fold, gain);
#else
    (void)output, (void)input, (void)samples, (void)weights, (void)gain;
#endif
}

void rexglue_pass(float *output, const unsigned char *input, std::size_t samples, const float weights[3], float gain)
{
#if defined(BF_HAVE_REXGLUE_SDK)
    rex::audio::SurroundMix mix;
    mix.center = weights[0];
    mix.surround = weights[1];
    mix.lfe = weights[2];
    rex::audio::conversion::sequential_6_BE_to_interleaved_6_LE(output, reinterpret_cast<const float *>(input),
                                                                samples, mix, gain);
#else
    (void)output, (void)input, (void)samples, (void)weights, (void)gain;
#endif
}

// ReXGlue's defaults, read from its header, so the test can check ours are the same.
void rexglue_defaults(float fold[4], float mix[3])
{
#if defined(BF_HAVE_REXGLUE_SDK)
    const rex::audio::StereoFold f;
    const rex::audio::SurroundMix m;
    fold[0] = f.center, fold[1] = f.surround, fold[2] = f.lfe, fold[3] = f.scale;
    mix[0] = m.center, mix[1] = m.surround, mix[2] = m.lfe;
#else
    (void)fold, (void)mix;
#endif
}
