// The sound output's device, FFmpeg for the sound decoder and Reborn's audio settings for the host (task T-0166).
// app_build.py links this file only with Reborn's code, compiled with Reborn's flags for each variant.
//
// The device is the output group's on SDL3 (port/platform/audio/output/sdl3_device.h). The settings are the layer's
// (shared_settings.cpp), and the counts for Reborn's Settings > Diagnostics > Audio go to the layer's
// audio_diagnostics.cpp.
//
// The repository's compile check sees this file without BF_REBORN_LAYER, as an empty unit (SDL3's headers are
// not in the repository).
#if defined(BF_REBORN_LAYER)

#include <cstddef>
#include <cstdint>
#include <string>

#include <bf/reborn/audio.h>
#include <bf/reborn/log.h>
#include <bf/reborn/ui_system.h>
#include <rex/apu/diagnostics.h>
#include <rex/cvar.h>

#include "../src/reborn_audio.h"
#include "platform/audio/output/sdl3_device.h"
#include "platform/audio/sounds/ffmpeg/ffmpeg_decoder.h"

REXCVAR_DECLARE(std::int32_t, audio_render_wait_ms); // shared_settings.cpp, all of them
REXCVAR_DECLARE(std::int32_t, audio_maxqframes);
REXCVAR_DECLARE(bool, audio_mute);
REXCVAR_DECLARE(bool, audio_mute_unfocused);
REXCVAR_DECLARE(bool, audio_mono);
REXCVAR_DECLARE(bool, audio_force_stereo);
REXCVAR_DECLARE(double, audio_gain);
REXCVAR_DECLARE(double, audio_center);
REXCVAR_DECLARE(double, audio_surround);
REXCVAR_DECLARE(double, audio_lfe);
REXCVAR_DECLARE(double, audio_peak_limit);

namespace
{

namespace out = bf::platform::audio;
namespace diag = rex::apu::diag;

void write_line(out::AudioLogLevel level, const std::string &line)
{
    const bf::reborn::LogLevel ours = level == out::AudioLogLevel::warning ? bf::reborn::LogLevel::warn
                                      : level == out::AudioLogLevel::info  ? bf::reborn::LogLevel::info
                                                                           : bf::reborn::LogLevel::debug;
    if (bf::reborn::log_wants(ours))
        bf::reborn::log_line(ours, "apu", line);
}

out::OutputDevice *device()
{
    out::Sdl3Device::Options options;
    // Read with the settings' lock: the output's thread asks while the menu may write the text.
    options.device_name = [] { return rex::cvar::GetFlagByName("audio_device"); };
    options.log = write_line;
    return new out::Sdl3Device(options); // asked once, and never destroyed
}

out::MixSettings mix_settings()
{
    out::MixSettings settings;
    settings.gain = static_cast<float>(REXCVAR_GET(audio_gain));
    // The output's own flag for the focus stays at its default: the window is asked here.
    settings.mute = REXCVAR_GET(audio_mute) || (REXCVAR_GET(audio_mute_unfocused) && !bf::reborn::window_focused());
    settings.mono = REXCVAR_GET(audio_mono);
    settings.peak_limit = REXCVAR_GET(audio_peak_limit);
    settings.mix.center = static_cast<float>(REXCVAR_GET(audio_center));
    settings.mix.surround = static_cast<float>(REXCVAR_GET(audio_surround));
    settings.mix.lfe = static_cast<float>(REXCVAR_GET(audio_lfe));
    return settings;
}

bool force_stereo()
{
    return REXCVAR_GET(audio_force_stereo);
}

std::int32_t render_wait_ms()
{
    return REXCVAR_GET(audio_render_wait_ms);
}

std::int32_t max_queued_frames()
{
    return REXCVAR_GET(audio_maxqframes);
}

out::RenderReadyCheck ready_check()
{
    return bf::reborn::render_ready_check();
}

out::OutputDiagnostics diagnostics()
{
    out::OutputDiagnostics calls;
    calls.frame_in = [](std::size_t queued) { diag::NoteFrameIn(queued); };
    calls.frame_out = [](std::size_t queued, out::i64 us) { diag::NoteFrameOut(queued, us); };
    calls.silent_period = diag::NoteSilentChunk;
    calls.mixer_wait = [](bool ready, out::i64 us) { diag::NoteMixerWait(ready, us); };
    calls.render_callback = [](out::i64 ns) { diag::NoteTime(diag::Timed::kRenderCallback, ns); };
    calls.device = [](const char *name, int channels, int rate, int buffer_frames, out::u32 frame_samples) {
        diag::NoteDevice(name, channels, rate, buffer_frames, frame_samples);
    };
    return calls;
}

bf::audio::sounds::FrameDecoders &sound_frames()
{
    static const bool logged = [] {
        bf::audio::sounds::set_ffmpeg_log([](bool error, const char *line) {
            const bf::reborn::LogLevel level = error ? bf::reborn::LogLevel::error : bf::reborn::LogLevel::warn;
            if (bf::reborn::log_wants(level))
                bf::reborn::log_line(level, "apu", std::string("ffmpeg: ") + line);
        });
        return true;
    }();
    (void)logged;
    return bf::audio::sounds::ffmpeg_frame_decoders();
}

struct Install
{
    Install()
    {
        bf::app::RebornAudio &audio = bf::app::reborn_audio();
        audio.device = device;
        audio.mix_settings = mix_settings;
        audio.force_stereo = force_stereo;
        audio.log = write_line;
        audio.render_wait_ms = render_wait_ms;
        audio.max_queued_frames = max_queued_frames;
        audio.ready_check = ready_check;
        audio.sound_frames = sound_frames;
        audio.sound_work = [](std::int64_t ns) { diag::NoteTime(diag::Timed::kXmaWork, ns); };
        audio.sound_gap = diag::NoteSoundGap;
        audio.sound_bad_frame = diag::NoteBadFrame;
        // EA's mixer finished a tick: a render callback that waits for it goes on.
        bf::reborn::set_mixer_tick(out::notify_game_mixer_tick);
        static const out::OutputDiagnostics calls = diagnostics();
        out::set_output_diagnostics(&calls);
    }
};
const Install g_install;

} // namespace

#endif // BF_REBORN_LAYER
