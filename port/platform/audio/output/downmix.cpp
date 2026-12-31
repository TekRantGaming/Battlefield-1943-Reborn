// Platform audio output (task T-0056): the fold, the pass through and their settings. See downmix.h.
#include "downmix.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>

// The reference multiplies and adds with separate SSE instructions. A fused multiply add would round once
// where it rounds twice, so contraction stays off in this file whatever the compiler's default.
#if defined(__clang__)
#pragma clang fp contract(off)
#elif defined(__GNUC__)
#pragma GCC optimize("fp-contract=off")
#endif

namespace bf::platform::audio {

namespace {

std::mutex g_mutex;
StereoFold g_fold = {};
SurroundMix g_mix = {};
float g_gain = 1.0f;

// One big endian float of the guest frame.
float load_sample(const std::uint8_t *input, std::size_t index)
{
    const std::uint8_t *p = input + index * 4;
    const std::uint32_t bits =
        std::uint32_t(p[0]) << 24 | std::uint32_t(p[1]) << 16 | std::uint32_t(p[2]) << 8 | p[3];
    float v;
    std::memcpy(&v, &bits, 4);
    return v;
}

// maxps and minps: the first operand when the compare holds, else the second, so a NaN gives the second.
float sse_max(float a, float b)
{
    return a > b ? a : b;
}

float sse_min(float a, float b)
{
    return a < b ? a : b;
}

float sse_clamp(float v)
{
    return sse_min(sse_max(v, -1.0f), 1.0f);
}

}  // namespace

void set_stereo_fold(const StereoFold &fold)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    g_fold = fold;
}

StereoFold stereo_fold()
{
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_fold;
}

void set_surround_mix(const SurroundMix &mix)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    g_mix = mix;
}

SurroundMix surround_mix()
{
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_mix;
}

void set_output_gain(float linear)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    g_gain = linear;
}

float output_gain()
{
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_gain;
}

void fold_to_stereo(float *output, const std::uint8_t *input, std::size_t samples, const StereoFold &fold, float gain)
{
    const float scale = fold.scale * gain;
    for (std::size_t s = 0; s < samples; s++) {
        const float fl = load_sample(input, 0 * samples + s);
        const float fr = load_sample(input, 1 * samples + s);
        const float fc = load_sample(input, 2 * samples + s);
        const float lf = load_sample(input, 3 * samples + s);
        const float bl = load_sample(input, 4 * samples + s);
        const float br = load_sample(input, 5 * samples + s);
        // Centre and LFE go to both sides.
        const float centre = fc * fold.center;
        const float low = lf * fold.lfe;
        const float mid = centre + low;
        const float back_left = bl * fold.surround;
        const float back_right = br * fold.surround;
        const float left = ((fl + mid) + back_left) * scale;
        const float right = ((fr + mid) + back_right) * scale;
        output[s * 2] = sse_clamp(left);
        output[s * 2 + 1] = sse_clamp(right);
    }
}

void pass_through_6(float *output, const std::uint8_t *input, std::size_t samples, const SurroundMix &mix, float gain)
{
    const float c = mix.center * gain;
    const float s = mix.surround * gain;
    const float l = mix.lfe * gain;
    const float weight[6] = {gain, gain, c, l, s, s};
    for (std::size_t sample = 0; sample < samples; sample++) {
        for (std::size_t channel = 0; channel < 6; channel++) {
            const float v = load_sample(input, channel * samples + sample) * weight[channel];
            output[sample * 6 + channel] = sse_clamp(v);
        }
    }
}

// ---------------------------------------------------------------------------------------------------------------
// The mix of SDK 0.12

namespace {

// The periods a stream may stay over the peak limit before it is silenced.
constexpr unsigned kPeakPeriods = 2;

}  // namespace

void StreamGuard::apply(float *planar, double peak_limit)
{
    float peak = 0.0f;
    for (std::size_t n = 0; n < kMixFrame; n++) {
        if (!std::isfinite(planar[n])) {
            // One bad sample costs the whole frame, and the stream comes back from silence.
            std::fill_n(planar, kMixFrame, 0.0f);
            over_periods_ = kPeakPeriods;
            silenced_ = true;
            applied_ = 0.0f;
            return;
        }
        peak = std::max(peak, std::fabs(planar[n]));
    }
    if (peak_limit > 0.0 && peak > static_cast<float>(peak_limit)) {
        if (++over_periods_ >= kPeakPeriods)
            silenced_ = true;
    } else {
        over_periods_ = 0;
        silenced_ = false;
    }
    const float target = silenced_ ? 0.0f : 1.0f;
    if (applied_ != 1.0f || target != 1.0f) {
        // This ramp multiplies first and steps after, so its first sample still has the old level.
        const float step = (target - applied_) / static_cast<float>(kMixSamples);
        for (std::size_t channel = 0; channel < kMixChannels; channel++) {
            float level = applied_;
            for (std::size_t n = 0; n < kMixSamples; n++) {
                planar[channel * kMixSamples + n] *= level;
                level += step;
            }
        }
    }
    applied_ = target;
}

void ramp_gain(float *planar, std::size_t samples, float from, float to)
{
    const float step = (to - from) / static_cast<float>(samples);
    for (std::size_t channel = 0; channel < kMixChannels; channel++) {
        float level = from;
        for (std::size_t n = 0; n < samples; n++) {
            level += step;
            planar[channel * samples + n] *= level;
        }
    }
}

void fold_mono(float *planar, std::size_t samples)
{
    const StereoFold weights;
    float *const fl = planar;
    float *const fr = planar + samples;
    float *const fc = planar + 2 * samples;
    float *const bl = planar + 4 * samples;
    float *const br = planar + 5 * samples;
    for (std::size_t n = 0; n < samples; n++) {
        const float front = 0.5f * (fl[n] + fr[n]);
        const float centre = weights.center * fc[n];
        const float back = 0.5f * weights.surround * (bl[n] + br[n]);
        const float mono = front + centre + back;
        fl[n] = mono;
        fr[n] = mono;
        fc[n] = 0.0f;
        bl[n] = 0.0f;
        br[n] = 0.0f;
    }
}

void mix_to_stereo(float *output, const float *planar, std::size_t samples, const StereoFold &fold, float gain)
{
    const float *const fl = planar;
    const float *const fr = planar + samples;
    const float *const fc = planar + 2 * samples;
    const float *const lf = planar + 3 * samples;
    const float *const bl = planar + 4 * samples;
    const float *const br = planar + 5 * samples;
    const float scale = fold.scale * gain;
    for (std::size_t n = 0; n < samples; n++) {
        const float centre = fc[n] * fold.center;
        const float low = lf[n] * fold.lfe;
        const float mid = centre + low;
        const float back_left = bl[n] * fold.surround;
        const float back_right = br[n] * fold.surround;
        output[n * 2] = std::clamp(((fl[n] + mid) + back_left) * scale, -1.0f, 1.0f);
        output[n * 2 + 1] = std::clamp(((fr[n] + mid) + back_right) * scale, -1.0f, 1.0f);
    }
}

void mix_to_surround(float *output, const float *planar, std::size_t samples, const SurroundMix &mix, float gain)
{
    const float level[kMixChannels] = {gain,           gain,           mix.center * gain, mix.lfe * gain,
                                       mix.surround * gain, mix.surround * gain};
    for (std::size_t channel = 0; channel < kMixChannels; channel++) {
        const float *const in = planar + channel * samples;
        const float weight = level[channel];
        for (std::size_t n = 0; n < samples; n++)
            output[n * kMixChannels + channel] = std::clamp(in[n] * weight, -1.0f, 1.0f);
    }
}

void decode_frame(float *planar, const std::uint8_t *guest_frame)
{
    for (std::size_t n = 0; n < kMixFrame; n++)
        planar[n] = load_sample(guest_frame, n);
}

void finish_period(float *output, float *planar, std::uint32_t device_channels, const MixSettings &settings,
                   MasterGain &master)
{
    const float target = settings.muted() ? 0.0f : settings.gain;
    float gain = target;
    if (!master.started) {
        master.started = true;
        master.applied = target;
    }
    if (master.applied != target) {
        ramp_gain(planar, kMixSamples, master.applied, target);
        gain = 1.0f;
    }
    master.applied = target;
    if (settings.mono)
        fold_mono(planar, kMixSamples);
    if (device_channels == kMixChannels)
        mix_to_surround(output, planar, kMixSamples, settings.mix, gain);
    else
        mix_to_stereo(output, planar, kMixSamples, settings.fold, gain);
}

}  // namespace bf::platform::audio
