// What the sound output and the sound decoder take from Reborn's code and its libraries (task T-0166).
//
// The output device is SDL3's, which Reborn's build links. port/app/reborn_side/audio_reborn.cpp, linked only with
// Reborn's code, gives it here with the layer's settings and the check of EA's mixer. The host test has no
// Reborn code: there is no device then, so the output's timer takes the game's frames, and the settings keep the
// layer's defaults.
#pragma once

#include <cstdint>
#include <string>

#include "platform/audio/output/output_system.h"

namespace bf::audio::sounds
{
class FrameDecoders;
}

namespace bf::app
{

struct RebornAudio
{
    // The one playback device, asked once.
    bf::platform::audio::OutputDevice *(*device)() = nullptr;
    // The player's settings of the mix, asked for each period (5.3 ms) on the thread that mixes.
    bf::platform::audio::MixSettings (*mix_settings)() = nullptr;
    bool (*force_stereo)() = nullptr;              // audio_force_stereo, asked once
    void (*log)(bf::platform::audio::AudioLogLevel level, const std::string &line) = nullptr;
    std::int32_t (*render_wait_ms)() = nullptr;    // audio_render_wait_ms, 12 by default
    std::int32_t (*max_queued_frames)() = nullptr; // audio_maxqframes, 8 by default
    bf::platform::audio::RenderReadyCheck (*ready_check)() = nullptr; // bf::reborn::render_ready_check
    // The decoders of single frames for the game's sounds (FFmpeg's, port/platform/audio/sounds/ffmpeg).
    bf::audio::sounds::FrameDecoders &(*sound_frames)() = nullptr;
    // For the audio diagnostics: the time one decoder took to give the mixer its samples, a sound that went on after a
    // gap (its length), and a frame that cannot be read.
    void (*sound_work)(std::int64_t ns) = nullptr;
    void (*sound_gap)(std::int64_t ms) = nullptr;
    void (*sound_bad_frame)() = nullptr;
};

RebornAudio &reborn_audio();

} // namespace bf::app
