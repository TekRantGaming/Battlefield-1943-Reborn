// The game's whole sound output. See output_system.h.
#include "output_system.h"

#include <algorithm>

namespace bf::platform::audio {

// One open stream: the game's frames as host floats, with the time each came.
class OutputSystem::Stream final : public Driver {
public:
    struct Frame {
        std::array<float, kMixFrame> samples;
        SteadyClock::time_point submitted;
    };

    Stream(OutputSystem &system, u32 index, u32 slot, u32 generation)
        : index(index), slot(slot), generation(generation), system_(system)
    {
    }

    void submit(u32 samples_address) override
    {
        Frame frame;
        decode_frame(frame.samples.data(), system_.memory_.translate(samples_address));
        frame.submitted = SteadyClock::now();
        size_t waiting = 0;
        bool refused = false;
        {
            std::lock_guard<std::mutex> lock(system_.streams_mutex_);
            if (queue.size() >= system_.options_.queued_frames) {
                refused = !refused_said_;
                refused_said_ = true;
            } else {
                queue.push_back(frame);
                waiting = queue.size();
            }
        }
        if (refused)
            system_.log(AudioLogLevel::warning, "the audio system refused a frame for client " +
                                                    std::to_string(index) + ", audio stream queue is full");
        if (waiting) {
            if (auto *note = output_diagnostics().frame_in)
                note(waiting);  // outside the lock: it may write a line of the log
        }
    }

    const u32 index;  // the client, whose count goes up for each frame taken
    const u32 slot;
    const u32 generation;
    std::deque<Frame> queue;  // under streams_mutex_

private:
    OutputSystem &system_;
    bool refused_said_ = false;
};

OutputSystem::OutputSystem(OutputDevice *device, ClientSignals &signals, GuestMemory &memory, const Options &options)
    : device_(device), signals_(signals), memory_(memory), options_(options)
{
}

OutputSystem::~OutputSystem()
{
    stop();
}

void OutputSystem::log(AudioLogLevel level, const std::string &line) const
{
    if (options_.log)
        options_.log(level, line);
}

// ---------------------------------------------------------------------------------------------------------------
// The streams

Driver *OutputSystem::create(u32 index)
{
    std::lock_guard<std::mutex> lock(streams_mutex_);
    for (u32 slot = 0; slot < kMaxClients; slot++) {
        if (streams_[slot])
            continue;
        streams_[slot] = std::make_unique<Stream>(*this, index, slot, next_generation_++);
        return streams_[slot].get();
    }
    return nullptr;
}

void OutputSystem::destroy(Driver *driver)
{
    std::unique_ptr<Stream> closed;
    {
        std::lock_guard<std::mutex> lock(streams_mutex_);
        for (std::unique_ptr<Stream> &stream : streams_) {
            if (stream.get() == driver)
                closed = std::move(stream);
        }
    }
    // The mix copies frames under the lock and keeps no pointer, so nothing uses the stream now.
}

OutputSystem::Stats OutputSystem::stats() const
{
    std::lock_guard<std::mutex> lock(streams_mutex_);
    Stats stats;
    for (const std::unique_ptr<Stream> &stream : streams_) {
        if (!stream)
            continue;
        stats.open_streams++;
        stats.queued_frames += u32(stream->queue.size());
    }
    stats.underruns = underruns_;
    stats.latency_us = latency_us_;
    return stats;
}

// ---------------------------------------------------------------------------------------------------------------
// The mix

void OutputSystem::mix_period(u32 channels)
{
    {
        std::lock_guard<std::mutex> lock(streams_mutex_);
        const OutputDiagnostics &diagnostics = output_diagnostics();
        const SteadyClock::time_point now = SteadyClock::now();
        for (u32 slot = 0; slot < kMaxClients; slot++) {
            Stream *stream = streams_[slot].get();
            taken_[slot].generation = stream ? stream->generation : 0;
            taken_[slot].has_frame = false;
            if (!stream)
                continue;
            if (stream->queue.empty()) {
                underruns_++;
                output_underruns().fetch_add(1);
                if (diagnostics.silent_period)
                    diagnostics.silent_period();
                continue;
            }
            const Stream::Frame &frame = stream->queue.front();
            taken_[slot].has_frame = true;
            taken_[slot].samples = frame.samples;
            latency_sum_us_ +=
                std::uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(now - frame.submitted).count());
            latency_count_++;
            stream->queue.pop_front();
            if (diagnostics.frame_out)
                diagnostics.frame_out(stream->queue.size(), i64(kChannelSamples) * 1000000 / kFrequency);
            signals_.release(stream->index, 1);  // the worker renders the client's next frame
        }
        if (now - latency_since_ >= std::chrono::seconds(1)) {
            latency_us_ = latency_count_ ? u32(latency_sum_us_ / latency_count_) : 0;
            latency_sum_us_ = 0;
            latency_count_ = 0;
            latency_since_ = now;
        }
    }

    MixSettings settings = options_.settings ? options_.settings() : MixSettings{};
    settings.focused = focused_.load();
    planar_.fill(0.0f);
    for (u32 slot = 0; slot < kMaxClients; slot++) {
        Guarded &kept = guards_[slot];
        if (kept.generation != taken_[slot].generation)
            kept = Guarded{taken_[slot].generation, StreamGuard{}};
        if (!taken_[slot].has_frame)
            continue;
        kept.guard.apply(taken_[slot].samples.data(), settings.peak_limit);
        for (std::size_t n = 0; n < kMixFrame; n++)
            planar_[n] += taken_[slot].samples[n];
    }
    finish_period(period_.data(), planar_.data(), channels, settings, master_);
    period_channels_ = channels;
    period_samples_ = std::size_t(channels) * kMixSamples;
    period_used_ = 0;
}

void OutputSystem::pull(float *samples, std::size_t count, u32 channels)
{
    std::lock_guard<std::mutex> lock(mix_mutex_);
    std::size_t done = 0;
    while (done < count) {
        if (period_used_ >= period_samples_ || period_channels_ != channels)
            mix_period(channels);
        const std::size_t part = std::min(count - done, period_samples_ - period_used_);
        std::copy_n(period_.data() + period_used_, part, samples + done);
        done += part;
        period_used_ += part;
    }
}

// ---------------------------------------------------------------------------------------------------------------
// The device and the thread

void OutputSystem::open_first()
{
    if (!device_)
        return;
    std::string why;
    if (const u32 channels = device_->open(wanted_channels(), *this, &why)) {
        channels_.store(channels);
        device_open_ = true;
        opened_ = SteadyClock::now();
        return;
    }
    log(AudioLogLevel::warning, "the audio device did not open, " + why);
    open_failed_ = true;
}

void OutputSystem::try_reopen()
{
    if (reopen_wait_ > 0) {
        reopen_wait_--;
        return;
    }
    std::string why;
    if (const u32 channels = device_->open(wanted_channels(), *this, &why)) {
        channels_.store(channels);
        device_open_ = true;
        opened_ = SteadyClock::now();
        if (open_failed_)
            log(AudioLogLevel::info, "the audio device opened");
        open_failed_ = false;
        return;
    }
    if (open_failed_)
        log(AudioLogLevel::debug, "the audio device still did not reopen, " + why);
    else
        log(AudioLogLevel::warning, "the audio device did not reopen, " + why);
    open_failed_ = true;
    reopen_wait_ = kReopenPeriods;
}

void OutputSystem::start()
{
    if (thread_.joinable())
        return;
    stop_ = false;
    device_open_ = false;
    open_failed_ = false;
    reopen_wait_ = 0;
    channels_.store(2);
    {
        std::lock_guard<std::mutex> lock(mix_mutex_);
        period_samples_ = 0;
        period_used_ = 0;
        period_channels_ = 0;
    }
    open_first();
    thread_ = std::thread([this] { run(); });
}

void OutputSystem::run()
{
    SteadyClock::time_point next = SteadyClock::now() + kPeriod;
    for (;;) {
        const bool device_pulls = device_ && device_open_;
        {
            std::unique_lock<std::mutex> lock(wake_mutex_);
            const SteadyClock::time_point until =
                device_pulls ? SteadyClock::now() + kDeviceLook : next;
            if (wake_.wait_until(lock, until, [this] { return stop_; }))
                break;
        }
        if (device_pulls) {
            if (!device_->lost())
                continue;
            log(AudioLogLevel::warning, "the audio device was lost");
            device_->close();
            device_open_ = false;
            channels_.store(2);
            reopen_wait_ = SteadyClock::now() - opened_ >= kPlayedWell ? 0 : kReopenPeriods;
            next = SteadyClock::now() + kPeriod;
            continue;
        }
        // No device: the timer takes the place of its pulls.
        next += kPeriod;
        if (next + kMostBehind < SteadyClock::now())
            next = SteadyClock::now() + kPeriod;
        {
            std::lock_guard<std::mutex> lock(mix_mutex_);
            mix_period(channels_.load());
        }
        if (device_)
            try_reopen();
    }
    if (device_ && device_open_) {
        device_->close();
        device_open_ = false;
    }
}

void OutputSystem::stop()
{
    if (!thread_.joinable())
        return;
    {
        std::lock_guard<std::mutex> lock(wake_mutex_);
        stop_ = true;
    }
    wake_.notify_all();
    thread_.join();
    channels_.store(2);
}

}  // namespace bf::platform::audio
