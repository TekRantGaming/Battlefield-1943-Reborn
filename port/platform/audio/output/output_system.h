// The game's whole sound output, as SDK 0.12 of Reborn 0.4.8.12 runs it (src/apu/audio_system.cpp, read; our own
// code): up to eight streams, one mix, one device for the process.
//
// What this adds over fill_device (output_core.h), which mixes one client straight into its own device:
// - The device belongs to the process, not to a client of the game. It opens before the game asks for its layout.
// - A PC with no sound device, or whose device went, still plays the game: the mix runs on a timer, so each stream
//   gets its frames taken and the game's mixer goes on. The device is asked for again about once a second.
// - A device that is lost, or that the player changed in the settings, is closed and opened again (DeviceWatch).
// - The mix makes exactly the samples the device asks for and keeps the rest of its period for the next call.
//
// No SDL here: the device is behind OutputDevice (sdl3_device.h has SDL3's). ClientTable uses the system as its
// DriverFactory, so the six entries stay as they are.
#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "output_core.h"

namespace bf::platform::audio {

// Fills the samples a device is about to play: interleaved floats at 48 kHz, all of them written.
class PullSource {
public:
    virtual void pull(float *samples, std::size_t count, u32 channels) = 0;

protected:
    ~PullSource() = default;
};

// One playback device (SDK 0.12's IAudioDriver).
class OutputDevice {
public:
    virtual ~OutputDevice() = default;
    // Opens the device with `channels` channels (6 or 2), or with 2 when it is a stereo device, and starts it. Gives
    // the channels it plays, or 0 with a reason. The device calls source.pull on a thread of its own until close
    // returns.
    virtual u32 open(u32 channels, PullSource &source, std::string *error) = 0;
    virtual void close() = 0;
    // Whether it has to be opened again: gone, changed by the player, or moved to another layout.
    virtual bool lost() = 0;
};

enum class AudioLogLevel { info, warning, debug };

class OutputSystem final : public DriverFactory, public PullSource {
public:
    struct Options {
        u32 queued_frames = u32(kDefaultQueuedFrames);  // apu.max_queued_frames: the frames a stream may hold
        bool force_stereo = false;                      // apu.force_stereo
        MixSettings (*settings)() = nullptr;            // asked once for each period; null: the defaults
        void (*log)(AudioLogLevel level, const std::string &line) = nullptr;
    };

    // The periods between two tries to open a device that did not open: 188, about a second.
    static constexpr u32 kReopenPeriods = 188;
    // A device that played for so long and is lost gives its place to the next one at once: a headset was pulled out, or
    // the player chose another device. One that is lost sooner waits as after a failure. (The SDK always waits.)
    static constexpr auto kPlayedWell = std::chrono::seconds(2);
    static constexpr auto kPeriod = std::chrono::nanoseconds(1000000000LL * kChannelSamples / kFrequency);
    // How often the thread looks at an open device.
    static constexpr auto kDeviceLook = std::chrono::milliseconds(20);
    // Without a device the periods follow the clock, and late ones are made up while no more than this is missing.
    // (The SDK drops them: with a timer of 15.6 ms its game would hear a third of its time.)
    static constexpr auto kMostBehind = std::chrono::milliseconds(100);

    // device may be null: silence, on the timer. signals gets one count of a client for each of its frames the mix
    // takes; memory is where the game's frames are.
    OutputSystem(OutputDevice *device, ClientSignals &signals, GuestMemory &memory, const Options &options);
    ~OutputSystem();
    OutputSystem(const OutputSystem &) = delete;
    OutputSystem &operator=(const OutputSystem &) = delete;

    // Opens the device and starts the thread. The device's channels are known when this returns.
    void start();
    void stop();

    // 6 or 2: what XAudioGetSpeakerConfig answers with. 2 with no device.
    u32 channels() const { return channels_.load(); }
    void set_focused(bool focused) { focused_.store(focused); }

    struct Stats {
        u32 open_streams = 0;
        u32 queued_frames = 0;
        std::uint64_t underruns = 0;  // periods where an open stream had nothing queued
        u32 latency_us = 0;           // from the game's submit to the mix, over the last second
    };
    Stats stats() const;

    // DriverFactory: a client's stream. Null when all eight are open; a missing device is no reason.
    Driver *create(u32 index) override;
    void destroy(Driver *driver) override;

    // PullSource: the device's call. Public so that a test can be the device.
    void pull(float *samples, std::size_t count, u32 channels) override;

private:
    using SteadyClock = std::chrono::steady_clock;
    class Stream;

    void mix_period(u32 channels);
    void run();
    void open_first();
    void try_reopen();
    void log(AudioLogLevel level, const std::string &line) const;
    u32 wanted_channels() const { return options_.force_stereo ? 2 : kFrameChannels; }

    OutputDevice *device_;
    ClientSignals &signals_;
    GuestMemory &memory_;
    Options options_;
    std::atomic<bool> focused_{true};
    std::atomic<u32> channels_{2};

    // The streams and their queues. Held for short copies only, never while the device or the guest runs.
    mutable std::mutex streams_mutex_;
    std::array<std::unique_ptr<Stream>, kMaxClients> streams_;
    u32 next_generation_ = 1;
    std::uint64_t underruns_ = 0;
    std::uint64_t latency_sum_us_ = 0;
    std::uint64_t latency_count_ = 0;
    u32 latency_us_ = 0;
    SteadyClock::time_point latency_since_ = SteadyClock::now();

    // The mix: one caller at a time, the device's thread or the timer.
    std::mutex mix_mutex_;
    struct Guarded {
        u32 generation = 0;
        StreamGuard guard;
    };
    std::array<Guarded, kMaxClients> guards_;
    struct Taken {
        u32 generation = 0;  // 0: no stream in the slot
        bool has_frame = false;
        std::array<float, kMixFrame> samples;
    };
    std::array<Taken, kMaxClients> taken_;
    MasterGain master_;
    std::array<float, kMixFrame> planar_{};
    std::array<float, kMixFrame> period_{};
    std::size_t period_samples_ = 0;
    std::size_t period_used_ = 0;
    u32 period_channels_ = 0;

    // The thread that watches the device, or runs the mix without one.
    std::thread thread_;
    std::mutex wake_mutex_;
    std::condition_variable wake_;
    bool stop_ = false;
    bool device_open_ = false;
    bool open_failed_ = false;
    u32 reopen_wait_ = 0;
    SteadyClock::time_point opened_{};
};

}  // namespace bf::platform::audio
