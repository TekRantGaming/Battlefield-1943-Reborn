// Platform audio output (task T-0056): the output stage of a frame, ReXGlue's downmix.h, downmix.cpp and
// conversion.h of the Reborn 0.4.8 SDK.
//
// A frame is the guest's: 256 samples of each of 6 channels one after the other, big endian floats, in the
// XAudio order front left, front right, centre, LFE, back left, back right. A stereo device gets the fold, a
// device of 6 channels gets the pass through, both interleaved little endian floats, scaled by the master gain
// and kept between -1 and 1.
//
// ReXGlue builds its SSE form on x64 (Windows and Linux alike), so that form is the reference: the products and
// sums in its order, never fused, and the clamp as maxps then minps. A NaN sample comes out as -1 there, where a
// std::clamp would keep the NaN. This file writes the same arithmetic one sample at a time.
//
// The second half is the mix of SDK 0.12 (src/apu/mix.cpp and the mix period of audio_system.cpp, Reborn 0.4.8.12):
// the stream guard, the sum of the streams, the gain ramp, the mono fold and the folds of host floats. This is what
// the output plays since Reborn 0.4.8.12 became the base. tests/ compares it with the SDK's own mix.cpp bit for bit.
#pragma once

#include <cstddef>
#include <cstdint>

namespace bf::platform::audio {

// Weights of the fold to stereo. The front channels have the weight 1. The defaults are ReXGlue's: centre and
// surround at -3 dB, LFE dropped, scale 1 / (1 + 0.707).
struct StereoFold {
    float center = 0.70710678f;
    float surround = 0.70710678f;
    float lfe = 0.0f;
    float scale = 0.58578644f;
};

// Weights of the pass through to a device of 6 channels. The defaults are 1.
struct SurroundMix {
    float center = 1.0f;
    float surround = 1.0f;
    float lfe = 1.0f;
};

// The process wide settings, safe from any thread. Nothing in Reborn 0.4.8 sets them, so the defaults hold.
void set_stereo_fold(const StereoFold &fold);
StereoFold stereo_fold();
void set_surround_mix(const SurroundMix &mix);
SurroundMix surround_mix();
void set_output_gain(float linear);
float output_gain();

// sequential_6_BE_to_interleaved_2_LE: input is one guest frame (6 * samples big endian floats), output
// 2 * samples floats. samples must be a multiple of 4, as ReXGlue asserts.
void fold_to_stereo(float *output, const std::uint8_t *input, std::size_t samples, const StereoFold &fold, float gain);

// sequential_6_BE_to_interleaved_6_LE: output 6 * samples floats. samples must be even, as ReXGlue asserts.
void pass_through_6(float *output, const std::uint8_t *input, std::size_t samples, const SurroundMix &mix,
                    float gain);

// ---------------------------------------------------------------------------------------------------------------
// The mix of SDK 0.12. "planar" is six channels of kMixSamples host floats, one channel after the other.

constexpr std::size_t kMixSamples = 256;
constexpr std::size_t kMixChannels = 6;
constexpr std::size_t kMixFrame = kMixSamples * kMixChannels;

// What the player's settings ask of the mix (rex::apu::AudioSettings and the window's focus).
struct MixSettings {
    StereoFold fold;
    SurroundMix mix;
    float gain = 1.0f;            // apu.gain
    bool mute = false;            // apu.mute
    bool mute_unfocused = false;  // apu.mute_unfocused, with `focused`
    bool focused = true;          // the game's window has the focus
    bool mono = false;            // apu.mono, Reborn's Settings > Accessibility > Mono audio (its decision D1241)
    double peak_limit = 0.0;      // apu.peak_limit, 0 is off

    bool muted() const { return mute || (mute_unfocused && !focused); }
};

// Silences a stream whose samples are no finite numbers, or whose peak stays over the limit for two periods. It comes
// back over one period once a frame is under the limit again.
class StreamGuard {
public:
    void apply(float *planar, double peak_limit);

private:
    float applied_ = 1.0f;
    unsigned over_periods_ = 0;
    bool silenced_ = false;
};

// Multiplies every channel by a gain that moves in equal steps from one level to the next, reached on the last sample.
void ramp_gain(float *planar, std::size_t samples, float from, float to);

// Left and right averaged into the front pair, with the centre and the surround channels at the weights of
// StereoFold's defaults; those are silent then and the LFE stays.
void fold_mono(float *planar, std::size_t samples);

// The folds of host floats, kept between -1 and 1 by std::clamp.
void mix_to_stereo(float *output, const float *planar, std::size_t samples, const StereoFold &fold, float gain);
void mix_to_surround(float *output, const float *planar, std::size_t samples, const SurroundMix &mix, float gain);

// The guest's frame (big endian) as host floats.
void decode_frame(float *planar, const std::uint8_t *guest_frame);

// The gain the last period ended with. The first period takes its gain as it is: the SDK's mix runs long before the
// game opens its stream, so its ramp from 1 is over by then.
struct MasterGain {
    float applied = 1.0f;
    bool started = false;
};

// The end of a period, for a device of 6 channels or of 2: the master gain (over one period when it changed), the
// mono fold and the fold to the device. `planar` holds the sum of the streams and is changed. output gets
// device_channels * kMixSamples floats.
void finish_period(float *output, float *planar, std::uint32_t device_channels, const MixSettings &settings,
                   MasterGain &master);

}  // namespace bf::platform::audio
