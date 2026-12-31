// Our output system (output_system.h) against the SDK's own AudioSystem of Reborn 0.4.8.12 (src/apu/audio_system.cpp
// and mix.cpp, compiled into this test from local/reborn-0814). Both get the same streams, the same frames, the same
// settings at the same time and a device of the test that pulls the same sizes from both; every sample is compared
// bit for bit. tests/run.py builds it on Windows when the copy and its built SDK are there. Nothing of the SDK is in
// the repository.
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

#include "apu/audio_system.h"

#include "output_system.h"

namespace audio = bf::platform::audio;

namespace {

struct Random {
    std::uint32_t state = 0x04080C12;
    std::uint32_t next()
    {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return state;
    }
    float uniform(float lo, float hi) { return lo + (hi - lo) * float(next() >> 8) / float(1 << 24); }
};

// The SDK's device interface, held by the test.
class SdkDevice final : public rex::apu::IAudioDriver {
public:
    explicit SdkDevice(rex::u32 plays) : plays_(plays) {}
    std::string_view GetName() const override { return "test"; }
    rex::Result<void> Initialize(rex::IDriverContext &) override { return rex::Ok(); }
    void Shutdown() override {}
    rex::Result<rex::u32> OpenDevice(rex::u32, rex::apu::AudioFill fill) override
    {
        fill_ = std::move(fill);
        return plays_;
    }
    void CloseDevice() override { fill_ = nullptr; }
    bool IsDeviceLost() const override { return false; }
    void pull(float *samples, size_t count) { fill_(std::span<float>(samples, count), plays_); }

private:
    rex::u32 plays_;
    rex::apu::AudioFill fill_;
};

class OurDevice final : public audio::OutputDevice {
public:
    explicit OurDevice(audio::u32 plays) : plays_(plays) {}
    audio::u32 open(audio::u32, audio::PullSource &source, std::string *) override
    {
        source_ = &source;
        return plays_;
    }
    void close() override { source_ = nullptr; }
    bool lost() override { return false; }
    void pull(float *samples, size_t count) { source_->pull(samples, count, plays_); }

private:
    audio::u32 plays_;
    audio::PullSource *source_ = nullptr;
};

class Memory final : public audio::GuestMemory {
public:
    std::vector<audio::u8> bytes = std::vector<audio::u8>(1 << 16);
    audio::u8 *translate(audio::u32 address) override { return bytes.data() + address; }
    audio::u32 heap_alloc(audio::u32) override { return 0; }
    void heap_free(audio::u32) override {}
};

audio::MixSettings g_settings;

// apu.mono came with Reborn 0.4.8.12. An older copy of the SDK still compiles, and then only "off" can be compared.
template <typename Settings> bool set_mono(Settings &settings, bool mono)
{
    if constexpr (requires { settings.mono; })
        return settings.mono.Set(mono).has_value();
    else
        return !mono;
}

}  // namespace

int main()
{
    std::uint64_t compared = 0, differ = 0, refused = 0;
    bool ok = true;
    for (const audio::u32 channels : {2u, 6u}) {
        rex::apu::AudioSystem sdk;
        SdkDevice sdk_device(channels);
        if (!sdk.Start(&sdk_device)) {
            std::printf("the SDK's audio system did not start\n");
            return 1;
        }
        Memory memory;
        audio::ClientSignals signals(64);
        OurDevice our_device(channels);
        audio::OutputSystem::Options options;
        options.settings = [] { return g_settings; };
        audio::OutputSystem ours(&our_device, signals, memory, options);
        ours.start();
        ok &= sdk.GetOutputChannels() == channels && ours.channels() == channels;

        // The streams come and go: two at first, a third in the middle, the first closed and opened again.
        int sdk_played[4] = {};
        rex::apu::AudioStreamID sdk_streams[4] = {};
        audio::Driver *our_streams[4] = {};
        bool open[4] = {};
        const auto open_stream = [&](int n) {
            sdk_streams[n] = *sdk.OpenStream([&sdk_played, n] { sdk_played[n]++; });
            our_streams[n] = ours.create(audio::u32(n));
            open[n] = true;
        };
        const auto close_stream = [&](int n) {
            sdk.CloseStream(sdk_streams[n]);
            ours.destroy(our_streams[n]);
            open[n] = false;
        };
        Random rng;
        std::array<float, 1536> frame;
        for (int n = 0; n < 3000; n++) {
            if (n % 10 == 0) {
                rex::apu::AudioSettings &s = sdk.GetSettings();
                g_settings = {};
                const float gains[] = {1.0f, 0.5f, 1.75f, 0.0f};
                g_settings.gain = gains[rng.next() % 4];
                g_settings.mono = rng.next() % 3 == 0;
                g_settings.mute = rng.next() % 7 == 0;
                g_settings.mute_unfocused = rng.next() % 4 == 0;
                g_settings.focused = rng.next() % 2 == 0;
                g_settings.peak_limit = rng.next() % 3 == 0 ? 1.0 : 0.0;
                g_settings.mix.center = rng.next() % 2 ? 1.0f : 0.6f;
                g_settings.mix.surround = rng.next() % 2 ? 1.0f : 0.25f;
                g_settings.mix.lfe = rng.next() % 2 ? 1.0f : 0.0f;
                bool set = true;
                set &= s.gain.Set(double(g_settings.gain)).has_value();
                set &= set_mono(s, g_settings.mono);
                set &= s.mute.Set(g_settings.mute).has_value();
                set &= s.mute_unfocused.Set(g_settings.mute_unfocused).has_value();
                set &= s.peak_limit.Set(g_settings.peak_limit).has_value();
                set &= s.center.Set(double(g_settings.mix.center)).has_value();
                set &= s.surround.Set(double(g_settings.mix.surround)).has_value();
                set &= s.lfe.Set(double(g_settings.mix.lfe)).has_value();
                ok &= set;
                sdk.SetFocused(g_settings.focused);
                ours.set_focused(g_settings.focused);
            }
            if (n == 0) {
                // The mix runs before the game opens its first stream, so the SDK's gain has come from 1 to the
                // setting by then. Ours takes the first period's gain as it is (MasterGain).
                std::vector<float> warm(channels * 256);
                sdk_device.pull(warm.data(), warm.size());
                our_device.pull(warm.data(), warm.size());
                open_stream(0);
                open_stream(1);
            }
            if (n == 700)
                open_stream(2);
            if (n == 1200)
                close_stream(0);
            if (n == 1300)
                open_stream(0);
            if (n == 2000)
                close_stream(1);
            for (int k = 0; k < 3; k++) {
                if (!open[k])
                    continue;
                // None, one or two frames for the period, so the queues run dry and fill up to their limit.
                const int frames = int(rng.next() % 40) == 0 ? 3 : int(rng.next() % 9 != 0);
                for (int f = 0; f < frames; f++) {
                    const float level = rng.next() % 5 ? 0.9f : 1.8f;
                    for (float &v : frame)
                        v = rng.uniform(-level, level);
                    if (rng.next() % 60 == 0)
                        frame[rng.next() % 1536] = std::numeric_limits<float>::quiet_NaN();
                    if (rng.next() % 50 == 0)
                        frame.fill(-0.0f);
                    for (size_t v = 0; v < frame.size(); v++) {
                        std::uint32_t bits;
                        std::memcpy(&bits, &frame[v], 4);
                        audio::store_be32(memory.translate(audio::u32(v * 4)), bits);
                    }
                    refused += !sdk.Submit(sdk_streams[k], frame);
                    our_streams[k]->submit(0);
                }
            }
            const size_t count = channels * (1 + rng.next() % 600);
            std::vector<float> a(count), b(count);
            sdk_device.pull(a.data(), count);
            our_device.pull(b.data(), count);
            for (size_t v = 0; v < count; v++) {
                compared++;
                if (std::memcmp(&a[v], &b[v], 4) != 0 && differ++ < 5)
                    std::printf("step %d sample %zu: the SDK %.9g, ours %.9g\n", n, v, double(a[v]), double(b[v]));
            }
            // The same frames were taken from each stream.
            for (int k = 0; k < 3; k++) {
                int back = 0;
                while (signals.try_acquire(audio::u32(k)))
                    back++;
                if (back != sdk_played[k]) {
                    std::printf("step %d stream %d: the SDK took %d frames, ours %d\n", n, k, sdk_played[k], back);
                    ok = false;
                }
                sdk_played[k] = 0;
            }
            const rex::apu::AudioStats theirs = sdk.GetStats();
            const audio::OutputSystem::Stats stats = ours.stats();
            if (theirs.open_streams != stats.open_streams || theirs.queued_frames != stats.queued_frames ||
                theirs.underruns != stats.underruns) {
                std::printf("step %d: the counters differ\n", n);
                ok = false;
            }
            if (!ok)
                break;
        }
        ours.stop();
        sdk.Stop();
    }
    std::printf("output system against the SDK's AudioSystem: %llu samples compared bit for bit, %llu differ; %llu "
                "frames refused by both; the counters and frames taken %s\n",
                static_cast<unsigned long long>(compared), static_cast<unsigned long long>(differ),
                static_cast<unsigned long long>(refused), ok ? "equal" : "NOT equal");
    return ok && !differ ? 0 : 1;
}
