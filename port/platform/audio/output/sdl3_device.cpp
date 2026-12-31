// SDL3's playback device. See sdl3_device.h. Without BF_HAVE_SDL3 this file is empty: SDL3's headers are not in the
// repository, so its compile check sees nothing here.
#include "sdl3_device.h"

#if defined(BF_HAVE_SDL3)

#include <SDL3/SDL.h>

#if defined(_WIN32)
#include <process.h>
#else
#include <unistd.h>
#endif

#include <algorithm>
#include <chrono>

namespace bf::platform::audio {

namespace {

long process_id()
{
#if defined(_WIN32)
    return long(_getpid());
#else
    return long(getpid());
#endif
}

// kDefaultPlaybackDevice stands for the system's default in the groups that know no SDL.
SDL_AudioDeviceID device_id(u32 target)
{
    return target == kDefaultPlaybackDevice ? SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK : SDL_AudioDeviceID(target);
}

u32 find_device(const std::string &name)
{
    if (name.empty())
        return kDefaultPlaybackDevice;
    std::vector<PlaybackDevice> found;
    int count = 0;
    SDL_AudioDeviceID *devices = SDL_GetAudioPlaybackDevices(&count);
    for (int n = 0; devices && n < count; n++) {
        if (const char *device = SDL_GetAudioDeviceName(devices[n]))
            found.push_back({devices[n], device});
    }
    SDL_free(devices);
    return wanted_device(name, found);
}

int native_channels(SDL_AudioDeviceID device)
{
    SDL_AudioSpec native = {};
    return SDL_GetAudioDeviceFormat(device, &native, nullptr) ? native.channels : 0;
}

// A headset without a cable needs a second or two until it opens; another program can hold a device for hours.
constexpr i64 kFirstAskUs = 1000 * 1000;
constexpr i64 kLastAskUs = 5 * kFirstAskUs;  // Reborn's own streams ask as often (its audio_devices.cpp)

i64 now_us()
{
    return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

// A test aid with the name Reborn's SDK gave it: REX_APU_DEVICE_OUT=<file> writes what goes to the device, after the
// mix, as raw 32 bit floats at 48 kHz in the device's channels to <file>.<process id>.f32. The file is open while a
// device is, and grows with each device of the process. One stream plays at a time, so it needs no lock.
class DeviceOut {
public:
    DeviceOut()
    {
        const char *prefix = SDL_getenv("REX_APU_DEVICE_OUT");
        if (prefix && *prefix)
            path_ = std::string(prefix) + "." + std::to_string(process_id()) + ".f32";
    }

    // Gives the line to log, or "" when there is nothing new to say.
    std::string write(const float *samples, u32 count, u32 channels)
    {
        if (path_.empty())
            return "";
        std::string line;
        if (!file_) {
            file_ = SDL_IOFromFile(path_.c_str(), began_ ? "ab" : "wb");
            if (!file_)
                return "";
            line = "audio device out: " + path_ + ", " + std::to_string(channels) + " ch from here";
            began_ = true;
        }
        SDL_WriteIO(file_, samples, count * sizeof(float));
        SDL_FlushIO(file_);
        return line;
    }

    void close()
    {
        if (file_)
            SDL_CloseIO(file_);
        file_ = nullptr;
    }

private:
    std::string path_;  // empty: off
    SDL_IOStream *file_ = nullptr;
    bool began_ = false;
};

DeviceOut &device_out()
{
    static DeviceOut out;
    return out;
}

}  // namespace

void Sdl3Device::log(AudioLogLevel level, const std::string &line) const
{
    if (options_.log)
        options_.log(level, line);
}

bool Sdl3Device::initialize(std::string *error)
{
    if (initialized_)
        return true;
    SDL_SetHint(SDL_HINT_AUDIO_CATEGORY, "playback");
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        if (error)
            *error = std::string("SDL_InitSubSystem(SDL_INIT_AUDIO) failed: ") + SDL_GetError();
        return false;
    }
    initialized_ = true;
    return true;
}

void Sdl3Device::shutdown()
{
    close();
    if (initialized_)
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
    initialized_ = false;
}

bool Sdl3Device::open_stream(u32 target, u32 channels)
{
    SDL_AudioSpec spec = {};
    spec.freq = int(kFrequency);
    spec.format = SDL_AUDIO_F32;
    spec.channels = int(channels);
    channels_ = channels;
    stream_ = SDL_OpenAudioDeviceStream(device_id(target), &spec, &Sdl3Device::on_pull, this);
    return stream_ != nullptr;
}

u32 Sdl3Device::open(u32 channels, PullSource &source, std::string *error)
{
    close();
    if (!initialize(error))
        return 0;
    source_ = &source;
    const std::string name = wanted_name();
    u32 target = find_device(name);
    refused_ = kDefaultPlaybackDevice;
    // The layout before the open: SDL3 opens a device with at least the channels asked for, so on PipeWire and
    // PulseAudio the open device always reads back 6.
    if (!open_stream(target, device_open_channels(channels, native_channels(device_id(target)))) &&
        target != kDefaultPlaybackDevice) {
        log(AudioLogLevel::warning, "the audio device '" + name + "' did not open (" + SDL_GetError() +
                                        "), the system default plays");
        refused_ = target;
        ask_wait_us_ = kFirstAskUs;
        ask_us_ = now_us() + ask_wait_us_;
        target = kDefaultPlaybackDevice;
        open_stream(target, device_open_channels(channels, native_channels(device_id(target))));
    }
    // WASAPI keeps the endpoint's own format, so a stereo device whose format was not known before shows here.
    if (stream_ && channels_ > 2) {
        const int native = native_channels(SDL_GetAudioStreamDevice(stream_));
        if (native > 0 && native <= 2) {
            SDL_DestroyAudioStream(stream_);
            open_stream(target, 2);
        }
    }
    if (!stream_) {
        if (error)
            *error = std::string("SDL_OpenAudioDeviceStream() failed: ") + SDL_GetError();
        channels_ = 0;
        source_ = nullptr;
        return 0;
    }
    const SDL_AudioDeviceID device = SDL_GetAudioStreamDevice(stream_);
    // The device's own layout, not the stream's: they differ when a player forces stereo on a surround device, and that
    // is no change of the layout.
    const int layout = native_channels(device);
    watch_.opened(name, target, layout > 0 ? layout > 2 : channels_ > 2);
    const char *endpoint = SDL_GetAudioDeviceName(device);
    endpoint_ = endpoint ? endpoint : "?";
    log(AudioLogLevel::info, "audio endpoint '" + endpoint_ + "'" +
                                 (target == kDefaultPlaybackDevice ? " (system default)" : "") + ": " +
                                 std::to_string(channels_) + " ch");
    if (auto *note = output_diagnostics().device) {
        SDL_AudioSpec format = {};
        int buffer_frames = 0;
        SDL_GetAudioDeviceFormat(device, &format, &buffer_frames);
        note(endpoint_.c_str(), int(channels_), format.freq, buffer_frames, kChannelSamples);
    }
    if (!SDL_ResumeAudioStreamDevice(stream_)) {
        if (error)
            *error = std::string("SDL_ResumeAudioStreamDevice() failed: ") + SDL_GetError();
        close();
        return 0;
    }
    return channels_;
}

void Sdl3Device::close()
{
    // SDL runs no callback of a stream once it is destroyed.
    if (stream_) {
        SDL_DestroyAudioStream(stream_);
        device_out().close();
    }
    stream_ = nullptr;
    source_ = nullptr;
    channels_ = 0;
}

// Asks the chosen device beside the stream that plays, so that nobody hears the question.
bool Sdl3Device::opens_again()
{
    if (now_us() < ask_us_)
        return false;
    ask_wait_us_ = std::min(2 * ask_wait_us_, kLastAskUs);
    ask_us_ = now_us() + ask_wait_us_;
    const SDL_AudioDeviceID device = SDL_OpenAudioDevice(refused_, nullptr);
    if (!device)
        return false;
    SDL_CloseAudioDevice(device);
    refused_ = kDefaultPlaybackDevice;
    return true;
}

bool Sdl3Device::lost()
{
    if (!stream_)
        return false;
    const SDL_AudioDeviceID device = SDL_GetAudioStreamDevice(stream_);
    if (!device)
        return true;
    if (!watch_.due(now_us()))
        return false;
    const std::string name = wanted_name();
    const int layout = native_channels(device);
    u32 target = find_device(name);
    if (target != kDefaultPlaybackDevice && target == refused_ && !opens_again())
        target = kDefaultPlaybackDevice;
    const DeviceWatch::Reason reason = watch_.check(name, target, layout);
    if (reason == DeviceWatch::Reason::none)
        return false;
    log(AudioLogLevel::info, DeviceWatch::line(reason, layout));
    return true;
}

void Sdl3Device::on_pull(void *self, SDL_AudioStream *stream, int additional_bytes, int)
{
    static_cast<Sdl3Device *>(self)->pull(stream, additional_bytes);
}

void Sdl3Device::pull(SDL_AudioStream *stream, int additional_bytes)
{
    const u32 samples = additional_bytes > 0 ? u32(additional_bytes) / u32(sizeof(float)) : 0;
    const u32 count = channels_ ? samples - samples % channels_ : 0;
    if (!count || !source_)
        return;
    scratch_.resize(count);
    source_->pull(scratch_.data(), count, channels_);

    if (const std::string line = device_out().write(scratch_.data(), count, channels_); !line.empty())
        log(AudioLogLevel::info, line);
    SDL_PutAudioStreamData(stream, scratch_.data(), int(count * sizeof(float)));
}

}  // namespace bf::platform::audio

#endif  // BF_HAVE_SDL3
