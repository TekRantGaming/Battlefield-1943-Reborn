// Platform audio output (task T-0056): the entries, the client table, the frame queue, the device fill and
// the worker. See output_core.h and README.md.
#include "output_core.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <iterator>

namespace bf::platform::audio {

namespace {

bool failed(u32 status)
{
    return (status & 0xC0000000) != 0;  // XFAILED
}

}  // namespace

u32 queued_frames_for(i32 setting)
{
    return std::min(kMaxQueuedFrames, std::max(u32(setting), u32(4)));
}

// ---------------------------------------------------------------------------------------------------------------
// The clock's wait for a tick, the mixer tick, the underruns

void Clock::wait_tick(MixerTick &tick, std::unique_lock<std::mutex> &lock, i64 us)
{
    tick.changed.wait_for(lock, std::chrono::microseconds(us));
}

MixerTick &game_mixer_tick()
{
    static MixerTick tick;
    return tick;
}

void notify_game_mixer_tick()
{
    game_mixer_tick().notify();
}

std::atomic<std::uint64_t> &output_underruns()
{
    static std::atomic<std::uint64_t> count{0};
    return count;
}

namespace {

const OutputDiagnostics g_no_diagnostics;
std::atomic<const OutputDiagnostics *> g_diagnostics{&g_no_diagnostics};

}  // namespace

void set_output_diagnostics(const OutputDiagnostics *hooks)
{
    g_diagnostics.store(hooks ? hooks : &g_no_diagnostics);
}

const OutputDiagnostics &output_diagnostics()
{
    return *g_diagnostics.load(std::memory_order_acquire);
}

// ---------------------------------------------------------------------------------------------------------------
// The device's layout, its choice and its watcher

u32 device_open_channels(u32 wanted, int native_channels)
{
    const bool stereo = wanted > 2 && native_channels > 0 && native_channels <= 2;
    return stereo ? 2 : wanted;
}

u32 wanted_device(const std::string &name, const std::vector<PlaybackDevice> &devices)
{
    if (name.empty())
        return kDefaultPlaybackDevice;
    for (const PlaybackDevice &d : devices)
        if (d.name == name)
            return d.id;
    return kDefaultPlaybackDevice;
}

void DeviceWatch::opened(const std::string &name, u32 target, bool multichannel)
{
    opened_name_ = name;
    target_ = target;
    multichannel_ = multichannel;
}

bool DeviceWatch::due(i64 now_us)
{
    if (checked_ && now_us < next_check_us_)
        return false;
    checked_ = true;
    next_check_us_ = now_us + kDeviceCheckUs;
    return true;
}

DeviceWatch::Reason DeviceWatch::check(const std::string &name, u32 target, int device_channels) const
{
    if (target != target_) {
        if (name != opened_name_)
            return Reason::setting_changed;
        return target == kDefaultPlaybackDevice ? Reason::device_gone : Reason::device_back;
    }
    if (device_channels > 0 && (device_channels > 2) != multichannel_)
        return Reason::layout_changed;
    return Reason::none;
}

std::string DeviceWatch::line(Reason reason, int device_channels)
{
    switch (reason) {
    case Reason::setting_changed: return "audio: the setting changed, moving the output";
    case Reason::device_gone: return "audio: the chosen device is not there, moving the output";
    case Reason::device_back: return "audio: the chosen device is back, moving the output";
    case Reason::layout_changed:
        return "audio: the device's layout changed (" + std::to_string(device_channels) + " ch), reopening";
    case Reason::none: break;
    }
    return std::string();
}

// ---------------------------------------------------------------------------------------------------------------
// ClientSignals

ClientSignals::ClientSignals(u32 maximum) : maximum_(maximum) {}

bool ClientSignals::release(u32 index, u32 count)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (index >= kMaxClients || counts_[index] + count > maximum_)
        return false;
    counts_[index] += count;
    changed_.notify_all();
    return true;
}

bool ClientSignals::try_acquire(u32 index)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (index >= kMaxClients || counts_[index] == 0)
        return false;
    counts_[index]--;
    return true;
}

int ClientSignals::wait_any(i64 timeout_ms)
{
    std::unique_lock<std::mutex> lock(mutex_);
    auto ready = [this] {
        if (shutdown_)
            return true;
        for (u32 i = 0; i < kMaxClients; i++)
            if (counts_[i])
                return true;
        return false;
    };
    if (!changed_.wait_for(lock, std::chrono::milliseconds(timeout_ms), ready))
        return -1;
    // WaitAny gives the lowest handle that is signalled; the shutdown event is the last handle.
    for (u32 i = 0; i < kMaxClients; i++) {
        if (counts_[i]) {
            counts_[i]--;
            return int(i);
        }
    }
    shutdown_ = false;
    return int(kMaxClients);
}

void ClientSignals::signal_shutdown()
{
    std::lock_guard<std::mutex> lock(mutex_);
    shutdown_ = true;
    changed_.notify_all();
}

u32 ClientSignals::count(u32 index)
{
    std::lock_guard<std::mutex> lock(mutex_);
    return index < kMaxClients ? counts_[index] : 0;
}

// ---------------------------------------------------------------------------------------------------------------
// FrameQueue

bool FrameQueue::push(const u8 *guest_frame, size_t limit)
{
    size_t queued;
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (queued_.size() >= limit)
            return false;
        std::vector<u8> *frame;
        if (unused_.empty()) {
            frame = new std::vector<u8>(kFrameBytes);
        } else {
            frame = unused_.back();
            unused_.pop_back();
        }
        std::memcpy(frame->data(), guest_frame, kFrameBytes);
        queued_.push_back(frame);
        queued = queued_.size();
    }
    if (auto *note = output_diagnostics().frame_in)
        note(queued);  // outside the lock: it may write a line of the log
    return true;
}

std::vector<u8> *FrameQueue::pop()
{
    if (queued_.empty())
        return nullptr;
    std::vector<u8> *frame = queued_.front();
    queued_.pop_front();
    return frame;
}

void FrameQueue::recycle(std::vector<u8> *frame)
{
    unused_.push_back(frame);
}

size_t FrameQueue::depth()
{
    std::lock_guard<std::mutex> lock(mutex);
    return queued_.size();
}

void FrameQueue::clear()
{
    std::lock_guard<std::mutex> lock(mutex);
    for (auto *f : queued_)
        delete f;
    for (auto *f : unused_)
        delete f;
    queued_.clear();
    unused_.clear();
}

// ---------------------------------------------------------------------------------------------------------------
// The device fill

int fill_device(FrameQueue &queue, ClientSignals &signals, u32 client, u32 device_channels, int additional_amount,
                const MixSettings &settings, DeviceSink &sink)
{
    static_assert(kMixSamples == kChannelSamples && kMixChannels == kFrameChannels);
    // The device is opened with 6 channels or 2 (device_open_channels).
    const u32 channels = device_channels == kFrameChannels ? kFrameChannels : 2;
    const int len = int(sizeof(float) * kChannelSamples * channels);
    float planar[kMixFrame];
    float data[kMixFrame];
    int played = 0;
    while (additional_amount > 0) {
        std::lock_guard<std::mutex> lock(queue.mutex);
        const OutputDiagnostics &diagnostics = output_diagnostics();
        std::vector<u8> *frame = queue.pop();
        if (frame) {
            decode_frame(planar, frame->data());
            queue.guard.apply(planar, settings.peak_limit);
            // The SDK adds each stream to a sum that starts at 0, which makes a sample of -0 a 0.
            for (float &sample : planar)
                sample = 0.0f + sample;
        } else {
            std::fill(std::begin(planar), std::end(planar), 0.0f);
        }
        // A period of silence takes a gain change too, as the SDK's mix runs whatever is queued.
        finish_period(data, planar, channels, settings, queue.master);
        const bool taken = sink.put(data, len);
        if (frame)
            queue.recycle(frame);
        if (!taken)
            break;
        additional_amount -= len;
        if (!frame) {
            output_underruns().fetch_add(1);
            if (diagnostics.silent_period)
                diagnostics.silent_period();
            continue;
        }
        if (diagnostics.frame_out)
            diagnostics.frame_out(queue.waiting(), i64(kChannelSamples) * 1000000 / kFrequency);
        signals.release(client, 1);
        played++;
    }
    return played;
}

// ---------------------------------------------------------------------------------------------------------------
// ClientTable

ClientTable::ClientTable(GuestMemory &memory, DriverFactory &drivers, ClientSignals &signals)
    : memory_(memory), drivers_(drivers), signals_(signals)
{
}

int ClientTable::find_free_client()
{
    for (u32 i = 0; i < kMaxClients; i++)
        if (!clients_[i].in_use)
            return int(i);
    return -1;
}

u32 ClientTable::register_client(u32 callback, u32 callback_arg, u32 *out_index)
{
    std::lock_guard<std::mutex> lock(mutex_);
    const int found = find_free_client();
    if (found < 0)
        return kNoFreeClient;
    const u32 index = u32(found);
    Driver *driver = drivers_.create(index);
    if (!driver)
        return kUnsuccessful;
    // The device may render queued_frames frames ahead. SDK 0.12 gives the count once the device (its stream) is
    // open; SDK 0.10 gave it before and kept it when the device did not open.
    signals_.release(index, signals_.maximum());
    // The callback gets the address of a word that holds its argument, not the argument itself.
    const u32 wrapped = memory_.heap_alloc(4);
    store_be32(memory_.translate(wrapped), callback_arg);
    clients_[index] = {driver, callback, callback_arg, wrapped, true};
    if (out_index)
        *out_index = index;
    return kSuccess;
}

void ClientTable::unregister_client(u32 index)
{
    std::lock_guard<std::mutex> lock(mutex_);
    // ReXGlue asserts these and then crashes on a free slot (a null driver); ours does nothing.
    if (index >= kMaxClients || !clients_[index].in_use)
        return;
    if (clients_[index].driver)
        drivers_.destroy(clients_[index].driver);
    memory_.heap_free(clients_[index].wrapped_callback_arg);
    clients_[index] = {};
    while (signals_.try_acquire(index)) {
    }
}

void ClientTable::submit_frame(u32 index, u32 samples_address)
{
    std::lock_guard<std::mutex> lock(mutex_);
    // ReXGlue asserts these and then crashes on a null driver; ours drops the frame.
    if (index >= kMaxClients || !clients_[index].driver)
        return;
    clients_[index].driver->submit(samples_address);
}

Client ClientTable::client(u32 index)
{
    std::lock_guard<std::mutex> lock(mutex_);
    return index < kMaxClients ? clients_[index] : Client{};
}

// ---------------------------------------------------------------------------------------------------------------
// The entries

u32 xaudio_get_speaker_config(GuestMemory &memory, u32 config_address)
{
    return xaudio_get_speaker_config(memory, config_address, kFrameChannels);
}

u32 xaudio_get_speaker_config(GuestMemory &memory, u32 config_address, u32 output_channels)
{
    store_be32(memory.translate(config_address),
               output_channels == kFrameChannels ? kSpeakerConfig : kSpeakerAnalogSurround);
    return kSuccess;
}

u32 xaudio_get_voice_category_volume(GuestMemory &memory, u32 category, u32 volume_address)
{
    (void)category;
    store_be32(memory.translate(volume_address), kCategoryVolumeBits);
    return kSuccess;
}

u32 xaudio_get_voice_category_volume_change_mask(GuestMemory &memory, Clock &clock, u32 driver, u32 mask_address)
{
    (void)driver;
    clock.sleep_us(1);
    store_be32(memory.translate(mask_address), 0);
    return kSuccess;
}

u32 xaudio_register_render_driver_client(GuestMemory &memory, ClientTable &table, u32 callback_address,
                                         u32 driver_address)
{
    // ReXGlue also tests the pointer for null, but its pointer is the translated one and never null, so that
    // test never fires. A null callback is the first refusal.
    const u8 *callback_ptr = memory.translate(callback_address);
    const u32 callback = load_be32(callback_ptr);
    if (!callback)
        return kInvalidArg;
    const u32 callback_arg = load_be32(callback_ptr + 4);
    u32 index = 0;
    const u32 result = table.register_client(callback, callback_arg, &index);
    if (failed(result))
        return result;
    store_be32(memory.translate(driver_address), kDriverIdBase | (index & 0x0000FFFF));
    return kSuccess;
}

u32 xaudio_unregister_render_driver_client(ClientTable &table, u32 driver)
{
    table.unregister_client(driver & 0x0000FFFF);
    return kSuccess;
}

u32 xaudio_submit_render_driver_frame(ClientTable &table, u32 driver, u32 samples_address)
{
    table.submit_frame(driver & 0x0000FFFF, samples_address);
    return kSuccess;
}

// ---------------------------------------------------------------------------------------------------------------
// The render wait, the pacing and the worker

void RenderWait::wait(i32 wait_ms, RenderReadyCheck ready, Clock &clock, MixerTick &tick)
{
    if (wait_ms <= 0 || !ready)
        return;
    if (ready()) {
        armed_ = true;
        return;
    }
    if (!armed_)
        return;
    const i64 start = clock.now_us();
    const i64 deadline = start + i64(wait_ms) * 1000;
    bool ok = false;
    {
        // Asleep until the mixer ticks, looking again at least every millisecond in case a tick's notice comes from
        // a mixer that does not report it. The lock is held while the check runs, so a tick is not missed.
        std::unique_lock<std::mutex> lock(tick.mutex);
        while (!(ok = ready())) {
            const i64 now = clock.now_us();
            if (now >= deadline)
                break;
            clock.wait_tick(tick, lock, std::min<i64>(deadline - now, 1000));
        }
    }
    const i64 waited = clock.now_us() - start;
    waits++;
    wait_us += waited;
    if (auto *note = output_diagnostics().mixer_wait)
        note(ok, waited);
    if (!ok) {
        waits_out++;
        armed_ = false;
    }
}

void CallbackPacer::before_callback(u32 index, Clock &clock)
{
    i64 now = clock.now_us();
    if (now < next_[index]) {
        clock.sleep_us(next_[index] - now);
        now = next_[index];
    }
    next_[index] = now + kMinCallbackSpacingUs;
}

Worker::Worker(ClientTable &table, ClientSignals &signals, GuestCaller &caller, Clock &clock)
    : table_(table), signals_(signals), caller_(caller), clock_(clock)
{
}

int Worker::step(i32 render_wait_ms, RenderReadyCheck ready)
{
    const int signalled = signals_.wait_any(kWorkerWaitMs);
    if (signalled == int(kMaxClients))
        return -1;  // the shutdown signal
    bool pumped = false;
    int ran = -1;
    if (signalled >= 0) {
        const u32 index = u32(signalled);
        const Client c = table_.client(index);
        if (c.callback) {
            pacer_.before_callback(index, clock_);
            if (wait_getter_)
                render_wait_ms = wait_getter_();
            if (ready_getter_)
                ready = ready_getter_();
            render_wait_.wait(render_wait_ms, ready, clock_);
            const i64 started = clock_.now_us();
            caller_.call(c.callback, c.wrapped_callback_arg);
            if (auto *note = output_diagnostics().render_callback)
                note((clock_.now_us() - started) * 1000);
            callbacks_++;
            note_frame();
            ran = signalled;
        }
        pumped = true;
    }
    if (!running_.load())
        return ran;
    // A wait that ran out is followed by a pause of the same length, as in ReXGlue.
    if (!pumped)
        clock_.sleep_us(kWorkerWaitMs * 1000);
    return ran;
}

std::string Worker::stats_line(u32 frames, u32 waits, i64 wait_us, u32 waits_out, std::uint64_t underruns)
{
    char text[256];
    std::snprintf(text, sizeof text,
                  "Audio: over 30 s, %u frames rendered; the game's mixer waited for %u times, %.1f ms in all, %u ran "
                  "out; %llu underruns (silence played)",
                  frames, waits, double(wait_us) / 1000.0, waits_out, static_cast<unsigned long long>(underruns));
    return text;
}

// SDK 0.12: the first frame starts the count; a frame 30 s or more after the start of the count writes the line with
// the underruns since the last line, and starts again.
void Worker::note_frame()
{
    stat_frames_++;
    const i64 now = clock_.now_us();
    if (!stat_started_) {
        stat_started_ = true;
        stat_since_us_ = now;
        return;
    }
    if (now - stat_since_us_ < 30 * 1000000LL)
        return;
    const std::uint64_t underruns = output_underruns().load();
    if (log_)
        log_(stats_line(stat_frames_, render_wait_.waits, render_wait_.wait_us, render_wait_.waits_out,
                        underruns - std::min(underruns, underruns_said_)));
    underruns_said_ = underruns;
    stat_frames_ = 0;
    render_wait_.waits = render_wait_.waits_out = 0;
    render_wait_.wait_us = 0;
    stat_since_us_ = now;
}

void Worker::run(i32 (*render_wait_ms)(), RenderReadyCheck (*ready_check)())
{
    if (thread_start_)
        thread_start_("the audio worker (the title's render callback)");
    wait_getter_ = render_wait_ms;
    ready_getter_ = ready_check;
    while (running_.load())
        step(0, nullptr);
}

void Worker::stop()
{
    running_.store(false);
    signals_.signal_shutdown();
}

}  // namespace bf::platform::audio
