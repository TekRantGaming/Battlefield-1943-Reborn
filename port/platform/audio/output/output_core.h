// Platform audio output (task T-0056): the XAudio render driver without ReXGlue.
//
// The game's own XAudio library mixes every voice in software and hands the system one frame at a time:
// 256 samples on each of 6 channels, big endian floats, one channel after the other. This file holds what
// answers it: the six imports with a caller, the client table, the frame queue of the output device, the
// device fill and the pacing of the render callback. It reproduces ReXGlue's xboxkrnl_audio.cpp,
// audio_system.cpp and sdl/sdl_audio_driver.cpp of the Reborn 0.4.8 SDK, Reborn's render wait included, brought up
// to SDK 0.12 of Reborn 0.4.8.12 (README.md). output_system.h has that SDK's whole output on top of it.
//
// Nothing here depends on ReXGlue or SDL. Guest memory, the heap, the clock, the guest callback and the
// device come in through the small interfaces below. The program gives the real ones (port/app/src/bind_audio.cpp), the host
// tests give fakes. README.md has the design and the choices made.
#pragma once

#include <atomic>
#include <bit>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

#include "downmix.h"

static_assert(std::endian::native == std::endian::little, "the audio output code assumes a little endian host");

namespace bf::platform::audio {

using u8 = std::uint8_t;
using u32 = std::uint32_t;
using i32 = std::int32_t;
using i64 = std::int64_t;

// Result codes, the values of ReXGlue's xtypes.h.
constexpr u32 kSuccess = 0x00000000;        // X_ERROR_SUCCESS and X_STATUS_SUCCESS
constexpr u32 kInvalidArg = 0x80070057;     // X_E_INVALIDARG
constexpr u32 kUnsuccessful = 0xC0000001;   // X_STATUS_UNSUCCESSFUL
// No free client: X_STATUS_NO_MEMORY, as SDK 0.12's APU::RegisterClient gives it (SDK 0.10 indexed its table with
// -1 there; this layer gave E_FAIL, 0x80004005, until Reborn 0.4.8.7 became the base).
constexpr u32 kNoFreeClient = 0xC0000017;

// What the entries answer (xboxkrnl_audio.cpp).
constexpr u32 kDriverIdBase = 0x41550000;   // "AU" and the client index in the low 16 bits
constexpr u32 kDriverIdMask = 0xFFFF0000;
constexpr u32 kSpeakerConfig = 0x00010001;          // SDK 0.10's answer, SDK 0.12's for a device of 6 channels
constexpr u32 kSpeakerAnalogSurround = 0x00000001;  // SDK 0.12's for any other device (no Dolby Digital bit)
constexpr u32 kCategoryVolumeBits = 0x3F800000;  // 1.0f

// The frame (sdl_audio_driver.h).
constexpr u32 kFrequency = 48000;
constexpr u32 kFrameChannels = 6;
constexpr u32 kChannelSamples = 256;
constexpr u32 kFrameSamples = kFrameChannels * kChannelSamples;
constexpr u32 kFrameBytes = kFrameSamples * 4;

// The client table (audio_system.h, audio_system.cpp).
constexpr u32 kMaxClients = 8;
constexpr u32 kMaxQueuedFrames = 64;
constexpr i32 kDefaultQueuedFrames = 8;    // cvar audio_maxqframes
constexpr i32 kDefaultRenderWaitMs = 12;   // Reborn 0.4.8's cvar audio_render_wait_ms; SDK 0.12's fixed kRenderWait

// One frame lasts 256 * 1000000 / 48000 microseconds, 5333 in integer microseconds as ReXGlue computes it. Two
// render callbacks of one client are at least three quarters of that apart: 3999 microseconds.
constexpr i64 kFramePeriodUs = i64(kChannelSamples) * 1000000 / kFrequency;
constexpr i64 kMinCallbackSpacingUs = kFramePeriodUs * 3 / 4;
static_assert(kFramePeriodUs == 5333 && kMinCallbackSpacingUs == 3999);

// The worker waits at most this long for a client before it looks again (audio_system.cpp).
constexpr i64 kWorkerWaitMs = 500;

// The number of frames a client may have queued: audio_maxqframes kept between 4 and 64. The setting is read
// as unsigned, as ReXGlue does, so a negative value gives 64.
u32 queued_frames_for(i32 setting);

inline u32 load_be32(const u8 *p)
{
    return u32(p[0]) << 24 | u32(p[1]) << 16 | u32(p[2]) << 8 | p[3];
}

inline void store_be32(u8 *p, u32 v)
{
    p[0] = u8(v >> 24);
    p[1] = u8(v >> 16);
    p[2] = u8(v >> 8);
    p[3] = u8(v);
}

// Guest memory and the system heap. translate gives the host address of a guest address, with the physical
// offset the recompiled code uses.
class GuestMemory {
public:
    virtual u8 *translate(u32 address) = 0;
    virtual u32 heap_alloc(u32 size) = 0;
    virtual void heap_free(u32 address) = 0;

protected:
    ~GuestMemory() = default;
};

// The clock of the worker. now_us only needs a fixed origin, any one.
class MixerTick;

class Clock {
public:
    virtual i64 now_us() = 0;
    virtual void sleep_us(i64 us) = 0;
    // Waits on `tick` (whose mutex `lock` holds) until it is notified or `us` microseconds have passed. The real
    // wait unless a test clock moves its own time instead.
    virtual void wait_tick(MixerTick &tick, std::unique_lock<std::mutex> &lock, i64 us);

protected:
    ~Clock() = default;
};

// EA's mixer finished a tick (SDK 0.12's rex::kernel::bf::NotifyGameMixerTick, which Reborn 0.4.8.7's
// ea_mixer_ready.cpp calls after each tick): wakes a render wait that waits for it.
class MixerTick {
public:
    // The lock orders the notice after a waiter's look at the check, so none is missed between the two.
    void notify()
    {
        { std::lock_guard<std::mutex> lock(mutex); }
        changed.notify_all();
    }

    std::mutex mutex;
    std::condition_variable changed;
};

// The process's one, which notify_game_mixer_tick wakes and the worker's render wait sleeps on.
MixerTick &game_mixer_tick();
void notify_game_mixer_tick();

// The counting semaphores of the clients and the shutdown signal of the worker, in one object so the worker
// can wait for any of them (rex::thread::WaitAny over the eight semaphores and the shutdown event in ReXGlue).
// Each count has the maximum queued_frames: a release that would pass it fails and changes nothing, as a
// Windows semaphore does.
class ClientSignals {
public:
    explicit ClientSignals(u32 maximum);

    bool release(u32 index, u32 count);
    // Takes one count of the client if it has one (a wait with no timeout).
    bool try_acquire(u32 index);
    // Waits until a client has a count or the shutdown is signalled. Returns the lowest such client index, or
    // kMaxClients for the shutdown (an auto reset signal), or -1 when the time ran out.
    int wait_any(i64 timeout_ms);
    void signal_shutdown();
    u32 count(u32 index);
    u32 maximum() const { return maximum_; }

private:
    std::mutex mutex_;
    std::condition_variable changed_;
    u32 counts_[kMaxClients] = {};
    bool shutdown_ = false;
    u32 maximum_;
};

// The frames one output device has not played yet, as the guest wrote them (big endian), and the spent
// buffers kept for the next frames (frames_queued_ and frames_unused_ of the SDL driver).
class FrameQueue {
public:
    // false when `limit` frames wait already: SDK 0.12's Submit refuses a frame past apu.max_queued_frames.
    bool push(const u8 *guest_frame, size_t limit = kMaxQueuedFrames);
    // The oldest frame, or null. The caller hands it back with recycle.
    std::vector<u8> *pop();
    void recycle(std::vector<u8> *frame);
    size_t depth();
    size_t waiting() const { return queued_.size(); }  // for the caller that holds the mutex
    void clear();
    ~FrameQueue() { clear(); }

    std::mutex mutex;  // held by the device fill across a whole callback, as in ReXGlue

    // What the mix keeps between periods (SDK 0.12's MixSlot and master_applied), used by fill_device alone.
    StreamGuard guard;
    MasterGain master;

private:
    std::deque<std::vector<u8> *> queued_;
    std::vector<std::vector<u8> *> unused_;
};

// Where the device fill puts its data (SDL_PutAudioStreamData).
class DeviceSink {
public:
    virtual bool put(const float *data, int bytes) = 0;

protected:
    ~DeviceSink() = default;
};

// One device callback (SDLAudioDriver::SDLCallback): while the device wants more, put one frame, or silence
// when none is queued. Each frame played releases one count of the client's semaphore, so the worker renders
// the next. device_channels is 2 (the fold) or 6 (the pass through). Returns the frames played. Each period of
// silence counts one underrun (output_underruns), as SDK 0.12's mix counts a period with nothing queued. The
// arithmetic is SDK 0.12's for one stream: the guard, the gain ramp, the mono fold and the folds (downmix.h).
int fill_device(FrameQueue &queue, ClientSignals &signals, u32 client, u32 device_channels, int additional_amount,
                const MixSettings &settings, DeviceSink &sink);

// The underruns of every device since the process started (SDK 0.12's AudioStats::underruns).
std::atomic<std::uint64_t> &output_underruns();

// Where the output notes what players' logs sum up (rex/apu/diagnostics.h, Reborn's Settings > Diagnostics > Audio).
// This group knows no ReXGlue name, so the program that has those counters gives the calls here. A null call is
// skipped. The struct must live as long as the output runs.
struct OutputDiagnostics {
    void (*frame_in)(size_t queued) = nullptr;                              // NoteFrameIn: a game frame queued
    void (*frame_out)(size_t queued_after, i64 period_us) = nullptr;        // NoteFrameOut: the mix took one
    void (*silent_period)() = nullptr;                                      // NoteSilentChunk: nothing was queued
    void (*mixer_wait)(bool ready, i64 waited_us) = nullptr;                // NoteMixerWait: the render wait's end
    void (*render_callback)(i64 nanoseconds) = nullptr;                     // NoteTime(kRenderCallback, ...)
    void (*device)(const char *name, int channels, int rate, int buffer_frames, u32 frame_samples) = nullptr;
};
void set_output_diagnostics(const OutputDiagnostics *hooks);
const OutputDiagnostics &output_diagnostics();

// The device's layout (SDK 0.12's SDL3AudioDriver::OpenDevice, Reborn 0.4.8.6's ally-0486, row K16 of
// docs/move-0487.md): the channels to open a device with, asked BEFORE it opens. A device whose own format has 1 or
// 2 channels gets 2, the game's own fold (stereo_fold), not the sound server's fold of a 6 channel stream; any other
// device, or one whose format is not known (`native_channels` 0 or less), gets `wanted`.
u32 device_open_channels(u32 wanted, int native_channels);

// The device choice and its watcher (SDK 0.12's SDL3AudioDriver::WantedDevice and IsDeviceLost, Reborn 0.4.8.7's
// setting audio_device, row K08). A device is chosen by its name; an empty name, or a name no device has now, is the
// system default. Four times a second the output looks whether the setting changed, the chosen device went or came
// back, or the device moved to the other layout (stereo against surround); then it opens again.
struct PlaybackDevice {
    u32 id = 0;
    std::string name;
};

constexpr u32 kDefaultPlaybackDevice = 0;     // the id that stands for the system default here
constexpr i64 kDeviceCheckUs = 250 * 1000;    // four times a second

// The device of that name among `devices` (the first with it), or kDefaultPlaybackDevice.
u32 wanted_device(const std::string &name, const std::vector<PlaybackDevice> &devices);

class DeviceWatch {
public:
    enum class Reason {
        none,
        setting_changed,   // "the setting changed"
        device_gone,       // "the chosen device is not there"
        device_back,       // "the chosen device is back"
        layout_changed,    // "the device's layout changed"
    };

    // What was opened: the name asked for, the device it gave, and whether it plays more than 2 channels.
    void opened(const std::string &name, u32 target, bool multichannel);
    // Whether a look is due (at most four times a second); takes the turn when it is.
    bool due(i64 now_us);
    // The look: the name the setting has now, the device that name gives now, and the channels the open device
    // reports now (0 or less: not known). Reason::none keeps the device.
    Reason check(const std::string &name, u32 target, int device_channels) const;
    // The log line of a reason, as the SDK writes it.
    static std::string line(Reason reason, int device_channels);

private:
    std::string opened_name_;
    u32 target_ = kDefaultPlaybackDevice;
    bool multichannel_ = false;
    i64 next_check_us_ = 0;
    bool checked_ = false;
};

// An output device of one client.
class Driver {
public:
    virtual ~Driver() = default;
    // The frame at the guest address, copied into the queue (SDLAudioDriver::SubmitFrame).
    virtual void submit(u32 samples_address) = 0;
};

class DriverFactory {
public:
    // Null when the device could not be opened.
    virtual Driver *create(u32 index) = 0;
    virtual void destroy(Driver *driver) = 0;

protected:
    ~DriverFactory() = default;
};

struct Client {
    Driver *driver = nullptr;
    u32 callback = 0;
    u32 callback_arg = 0;
    u32 wrapped_callback_arg = 0;  // guest address of a word that holds callback_arg (the callback's argument)
    bool in_use = false;
};

// The clients (AudioSystem::RegisterClient, UnregisterClient, SubmitFrame).
class ClientTable {
public:
    ClientTable(GuestMemory &memory, DriverFactory &drivers, ClientSignals &signals);

    u32 register_client(u32 callback, u32 callback_arg, u32 *out_index);
    void unregister_client(u32 index);
    void submit_frame(u32 index, u32 samples_address);
    // A copy of the client, taken under the lock (what the worker reads before a callback).
    Client client(u32 index);
    int find_free_client();

private:
    std::mutex mutex_;
    GuestMemory &memory_;
    DriverFactory &drivers_;
    ClientSignals &signals_;
    Client clients_[kMaxClients];
};

// The six entries. Each returns what the import returns in r3.
// SDK 0.10's answer, 0x00010001 (a device of 6 channels in SDK 0.12's terms).
u32 xaudio_get_speaker_config(GuestMemory &memory, u32 config_address);
// SDK 0.12's: 0x00010001 when the output plays 6 channels, else 0x00000001 (XAudioGetSpeakerConfig_entry).
u32 xaudio_get_speaker_config(GuestMemory &memory, u32 config_address, u32 output_channels);
u32 xaudio_get_voice_category_volume(GuestMemory &memory, u32 category, u32 volume_address);
u32 xaudio_get_voice_category_volume_change_mask(GuestMemory &memory, Clock &clock, u32 driver, u32 mask_address);
u32 xaudio_register_render_driver_client(GuestMemory &memory, ClientTable &table, u32 callback_address,
                                         u32 driver_address);
u32 xaudio_unregister_render_driver_client(ClientTable &table, u32 driver);
u32 xaudio_submit_render_driver_frame(ClientTable &table, u32 driver, u32 samples_address);

// The render wait (SDK 0.12's WaitForGameMixer, Reborn's since 0.4.8): while the game's check says its mixer has
// no packet ready, wait for it, up to wait_ms. After a wait that ran out, do not wait again until the check has said
// yes once. SDK 0.12 (row K04 of docs/move-0487.md) sleeps until the mixer's tick (MixerTick), looking again at
// least every millisecond; SDK 0.10 in 0.4.8 looked every 100 microseconds with a sleep of its own, which held a
// core while the mixer ran late (Reborn issue 74).
using RenderReadyCheck = bool (*)();

class RenderWait {
public:
    // Waits on `tick`, the game's mixer tick unless a test gives its own.
    void wait(i32 wait_ms, RenderReadyCheck ready, Clock &clock, MixerTick &tick = game_mixer_tick());
    bool armed() const { return armed_; }

    // For the worker's line every 30 s: the waits, the microseconds they took and those that ran out.
    u32 waits = 0;
    u32 waits_out = 0;
    i64 wait_us = 0;

private:
    bool armed_ = true;
};

// Two callbacks of one client at least kMinCallbackSpacingUs apart.
class CallbackPacer {
public:
    void before_callback(u32 index, Clock &clock);

private:
    i64 next_[kMaxClients] = {};
};

// Runs the guest's render callback with its one argument.
class GuestCaller {
public:
    virtual void call(u32 function, u32 argument) = 0;

protected:
    ~GuestCaller() = default;
};

// The worker (AudioSystem::WorkerThreadMain, SDK 0.12's APU::WorkerMain): wait for a client whose device has room,
// pace, wait for the game's mixer, run the client's callback. run returns when stop is called.
class Worker {
public:
    Worker(ClientTable &table, ClientSignals &signals, GuestCaller &caller, Clock &clock);

    // Called first on the worker's thread by run, with "the audio worker (the title's render callback)". SDK 0.12
    // raises it to the audio priority there (row K04); the binding gives raise_audio_thread_priority.
    void set_thread_start(void (*hook)(const char *what)) { thread_start_ = hook; }
    // Where the line every 30 s goes (SDK 0.12's "Audio: over 30 s, ..." with the underruns, row K04). None: no line.
    void set_log(void (*log)(const std::string &line)) { log_ = log; }
    // The line, as SDK 0.12 writes it.
    static std::string stats_line(u32 frames, u32 waits, i64 wait_us, u32 waits_out, std::uint64_t underruns);

    // One turn of the loop. Returns the client index whose callback ran, -1 when none ran.
    int step(i32 render_wait_ms, RenderReadyCheck ready);
    // Reads the render wait and the check again before every callback, as ReXGlue reads its cvar and atomic.
    void run(i32 (*render_wait_ms)(), RenderReadyCheck (*ready_check)());
    void stop();
    bool running() const { return running_.load(); }
    u32 callbacks() const { return callbacks_; }

private:
    ClientTable &table_;
    ClientSignals &signals_;
    GuestCaller &caller_;
    Clock &clock_;
    RenderWait render_wait_;
    CallbackPacer pacer_;
    std::atomic<bool> running_{true};
    u32 callbacks_ = 0;
    i32 (*wait_getter_)() = nullptr;
    RenderReadyCheck (*ready_getter_)() = nullptr;
    void (*thread_start_)(const char *what) = nullptr;
    void (*log_)(const std::string &line) = nullptr;
    // The line every 30 s (SDK 0.12's g_stat_*): frames since the last line, when it began, underruns said.
    void note_frame();
    u32 stat_frames_ = 0;
    i64 stat_since_us_ = 0;
    bool stat_started_ = false;
    std::uint64_t underruns_said_ = 0;
};

}  // namespace bf::platform::audio
