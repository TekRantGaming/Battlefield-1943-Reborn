// SDL3's playback device for the output system (output_system.h): our version of SDK 0.12's
// src/apu/sdl3/sdl3_audio_driver.cpp, with Reborn 0.4.8.12's changes to it.
//
// - The device is the one the setting names (apu.device, Reborn's Settings > Audio), or the system's default while
//   no device has that name.
// - Its layout is asked before it opens: a stereo device gets the game's own stereo fold, not the sound server's fold
//   of a 6 channel stream (device_open_channels).
// - Four times a second lost() looks whether the setting changed, the chosen device went or came back, or the device
//   moved to another layout (DeviceWatch).
// - A chosen device that is there and does not open, because another program holds it for itself, leaves the sound on
//   the system's default. It is asked again beside that, every 5 seconds in the end. (The SDK takes it at each look for
//   one that came back, closes the default and opens it a second later: 0.2 s of sound in 6 s.)
//
// Compiled only where SDL3 is, with BF_HAVE_SDL3 defined.
#pragma once

#include <string>
#include <vector>

#include "output_system.h"

struct SDL_AudioStream;

namespace bf::platform::audio {

class Sdl3Device final : public OutputDevice {
public:
    struct Options {
        std::string (*device_name)() = nullptr;  // the setting; null or "": the system's default
        void (*log)(AudioLogLevel level, const std::string &line) = nullptr;
    };

    explicit Sdl3Device(const Options &options) : options_(options) {}
    ~Sdl3Device() override { shutdown(); }

    // Starts SDL's audio. The program that has an SDL window calls it on that window's thread.
    bool initialize(std::string *error);
    void shutdown();

    u32 open(u32 channels, PullSource &source, std::string *error) override;
    void close() override;
    bool lost() override;

    const std::string &endpoint() const { return endpoint_; }  // the open device's name

private:
    static void on_pull(void *self, SDL_AudioStream *stream, int additional_bytes, int total_bytes);
    void pull(SDL_AudioStream *stream, int additional_bytes);
    void log(AudioLogLevel level, const std::string &line) const;
    std::string wanted_name() const { return options_.device_name ? options_.device_name() : std::string(); }
    bool open_stream(u32 target, u32 channels);
    bool opens_again();

    Options options_;
    bool initialized_ = false;
    SDL_AudioStream *stream_ = nullptr;
    PullSource *source_ = nullptr;
    u32 channels_ = 0;
    std::string endpoint_;
    DeviceWatch watch_;
    u32 refused_ = kDefaultPlaybackDevice;  // the chosen device while it does not open
    i64 ask_us_ = 0;                        // when it is asked again,
    i64 ask_wait_us_ = 0;                   // and how long after the time before
    std::vector<float> scratch_;
};

}  // namespace bf::platform::audio
