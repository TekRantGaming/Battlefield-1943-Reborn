// The reference of the mix tests: SDK 0.12's own src/apu/mix.cpp, read from the private copy of Reborn 0.4.8.12 in
// local/ when it is there. Nothing of the SDK is in the repository; tests/run.py defines BF_HAVE_SDK12 and adds the
// include paths only when the copy exists. The functions below only call it.
#include "sdk12_reference.h"

#if defined(BF_HAVE_SDK12)

#include "apu/mix.cpp"

namespace sdk12 {

bool available()
{
    return true;
}

Guard::Guard() : impl_(new rex::apu::StreamGuard) {}
Guard::~Guard()
{
    delete static_cast<rex::apu::StreamGuard *>(impl_);
}
void Guard::apply(float *frame, double peak_limit)
{
    static_cast<rex::apu::StreamGuard *>(impl_)->Apply(std::span<float, 1536>(frame, 1536), peak_limit);
}

void ramp_gain(float *planar, std::size_t count, float from, float to)
{
    rex::apu::RampGain(planar, count, from, to);
}
void fold_mono(float *planar, std::size_t count)
{
    rex::apu::FoldMono(planar, count);
}
void mix_stereo(float *output, const float *planar, std::size_t count, const float weights[4], float gain)
{
    rex::apu::StereoWeights w;
    if (weights)
        w = {weights[0], weights[1], weights[2], weights[3]};
    rex::apu::MixStereo(output, planar, count, w, gain);
}
void mix_surround(float *output, const float *planar, std::size_t count, const float weights[3], float gain)
{
    rex::apu::SurroundWeights w;
    if (weights)
        w = {weights[0], weights[1], weights[2]};
    rex::apu::MixSurround(output, planar, count, w, gain);
}

}  // namespace sdk12

#else

namespace sdk12 {

bool available()
{
    return false;
}
Guard::Guard() : impl_(nullptr) {}
Guard::~Guard() {}
void Guard::apply(float *, double) {}
void ramp_gain(float *, std::size_t, float, float) {}
void fold_mono(float *, std::size_t) {}
void mix_stereo(float *, const float *, std::size_t, const float *, float) {}
void mix_surround(float *, const float *, std::size_t, const float *, float) {}

}  // namespace sdk12

#endif
