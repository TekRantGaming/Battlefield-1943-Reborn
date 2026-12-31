// Host tests of the mix of SDK 0.12 (downmix.h, second half) and of the output system on it (output_system.h), with a
// device of the test's own. The arithmetic is compared with the SDK's own mix.cpp bit for bit when tests/run.py found
// the private copy of Reborn 0.4.8.12 (sdk12_reference.cpp).
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string>
#include <thread>
#include <vector>

#include "downmix.h"
#include "output_core.h"
#include "output_system.h"
#include "sdk12_reference.h"
#include "thread_priority.h"

namespace audio = bf::platform::audio;
using audio::u32;
using audio::u8;

namespace {

int g_checks = 0;
int g_failures = 0;

void check(bool ok, const char *what, int line)
{
    g_checks++;
    if (!ok) {
        g_failures++;
        std::printf("FAIL line %d: %s\n", line, what);
    }
}

#define CHECK(x) check((x), #x, __LINE__)

using Planar = std::vector<float>;  // audio::kMixFrame samples

struct Random {
    u32 state = 0x1943BF12;
    u32 next()
    {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return state;
    }
    float uniform(float lo, float hi) { return lo + (hi - lo) * float(next() >> 8) / float(1 << 24); }
};

Planar random_planar(Random &rng, float level)
{
    Planar p(audio::kMixFrame);
    for (float &v : p)
        v = rng.uniform(-level, level);
    return p;
}

std::vector<u8> to_guest(const Planar &planar)
{
    std::vector<u8> frame(audio::kFrameBytes);
    for (size_t n = 0; n < planar.size(); n++) {
        u32 bits;
        std::memcpy(&bits, &planar[n], 4);
        audio::store_be32(&frame[n * 4], bits);
    }
    return frame;
}

bool same_bits(const float *a, const float *b, size_t count)
{
    return std::memcmp(a, b, count * sizeof(float)) == 0;
}

// The SDK's order of a period (audio_system.cpp, mix_period), on its own functions.
struct SdkMix {
    sdk12::Guard guards[audio::kMaxClients];
    float master = 1.0f;

    void period(float *output, const std::vector<const Planar *> &frames, u32 channels, const audio::MixSettings &s)
    {
        Planar sum(audio::kMixFrame, 0.0f);
        for (size_t n = 0; n < frames.size(); n++) {
            if (!frames[n])
                continue;
            Planar frame = *frames[n];
            guards[n].apply(frame.data(), s.peak_limit);
            for (size_t k = 0; k < sum.size(); k++)
                sum[k] += frame[k];
        }
        const float target = s.muted() ? 0.0f : s.gain;
        float gain = target;
        if (master != target) {
            sdk12::ramp_gain(sum.data(), audio::kMixSamples, master, target);
            gain = 1.0f;
        }
        master = target;
        if (s.mono)
            sdk12::fold_mono(sum.data(), audio::kMixSamples);
        const float surround[3] = {s.mix.center, s.mix.surround, s.mix.lfe};
        if (channels == 6)
            sdk12::mix_surround(output, sum.data(), audio::kMixSamples, surround, gain);
        else
            sdk12::mix_stereo(output, sum.data(), audio::kMixSamples, nullptr, gain);
    }
};

// ---------------------------------------------------------------------------------------------------------------
// The parts

void test_parts_against_sdk()
{
    if (!sdk12::available()) {
        std::printf("note: no copy of Reborn 0.4.8.12 in local/, the mix is not compared with the SDK's mix.cpp\n");
        return;
    }
    Random rng;
    int differ = 0, compared = 0;
    const float gains[] = {1.0f, 0.0f, 0.37f, 1.7f, 4.0f};
    for (int round = 0; round < 400; round++) {
        const Planar in = random_planar(rng, round % 3 == 0 ? 0.2f : 1.6f);
        const float from = gains[rng.next() % 5], to = gains[rng.next() % 5];

        Planar a = in, b = in;
        audio::ramp_gain(a.data(), 256, from, to);
        sdk12::ramp_gain(b.data(), 256, from, to);
        differ += !same_bits(a.data(), b.data(), a.size());

        a = in, b = in;
        audio::fold_mono(a.data(), 256);
        sdk12::fold_mono(b.data(), 256);
        differ += !same_bits(a.data(), b.data(), a.size());

        float ours[1536], theirs[1536];
        const float w4[4] = {rng.uniform(0, 1), rng.uniform(0, 1), rng.uniform(0, 1), rng.uniform(0, 1)};
        audio::mix_to_stereo(ours, in.data(), 256, {w4[0], w4[1], w4[2], w4[3]}, to);
        sdk12::mix_stereo(theirs, in.data(), 256, w4, to);
        differ += !same_bits(ours, theirs, 512);
        audio::mix_to_surround(ours, in.data(), 256, {w4[0], w4[1], w4[2]}, to);
        sdk12::mix_surround(theirs, in.data(), 256, w4, to);
        differ += !same_bits(ours, theirs, 1536);
        compared += 4;
    }
    CHECK(differ == 0);
    std::printf("mix: %d frames of the ramp, the mono fold and the two folds compared with the SDK's mix.cpp bit for "
                "bit, %d differ\n",
                compared, differ);
}

void test_guard_against_sdk()
{
    if (!sdk12::available())
        return;
    Random rng;
    int differ = 0, frames = 0;
    for (const double limit : {0.0, 1.0, 0.5}) {
        audio::StreamGuard ours;
        sdk12::Guard theirs;
        for (int n = 0; n < 600; n++) {
            Planar in = random_planar(rng, (n / 7) % 3 == 0 ? 0.4f : 1.4f);
            if (n % 53 == 10)
                in[rng.next() % in.size()] = std::numeric_limits<float>::quiet_NaN();
            if (n % 97 == 20)
                in[rng.next() % in.size()] = INFINITY;
            Planar a = in, b = in;
            ours.apply(a.data(), limit);
            theirs.apply(b.data(), limit);
            differ += !same_bits(a.data(), b.data(), a.size());
            frames++;
        }
    }
    CHECK(differ == 0);
    std::printf("mix: %d frames through the stream guard compared with the SDK's bit for bit, %d differ\n", frames,
                differ);
}

// What the guard does, without the SDK.
void test_guard()
{
    audio::StreamGuard guard;
    Planar p(audio::kMixFrame, 0.5f);
    guard.apply(p.data(), 0.0);
    CHECK(p[0] == 0.5f && p[1535] == 0.5f);
    p[700] = std::numeric_limits<float>::quiet_NaN();
    guard.apply(p.data(), 0.0);
    CHECK(p == Planar(audio::kMixFrame, 0.0f));
    // The next good frame comes back over the period, from silence.
    p.assign(audio::kMixFrame, 0.5f);
    guard.apply(p.data(), 0.0);
    CHECK(p[0] == 0.0f && p[128] == 0.25f && p[255] < 0.5f && p[256] == 0.0f);
    p.assign(audio::kMixFrame, 0.5f);
    guard.apply(p.data(), 0.0);
    CHECK(p[0] == 0.5f);
    // Over the limit: heard for one period, silenced in the second, back when it is under again.
    audio::StreamGuard peak;
    p.assign(audio::kMixFrame, 2.0f);
    peak.apply(p.data(), 1.0);
    CHECK(p[0] == 2.0f && p[255] == 2.0f);
    p.assign(audio::kMixFrame, 2.0f);
    peak.apply(p.data(), 1.0);
    CHECK(p[0] == 2.0f && p[128] == 1.0f);
    p.assign(audio::kMixFrame, 2.0f);
    peak.apply(p.data(), 1.0);
    CHECK(p[0] == 0.0f && p[255] == 0.0f);
    p.assign(audio::kMixFrame, 0.5f);
    peak.apply(p.data(), 1.0);
    CHECK(p[0] == 0.0f && p[128] == 0.25f);
}

void test_mono()
{
    // A sound in the middle keeps its level on a stereo device, one at a side plays in both ears at half.
    Planar p(audio::kMixFrame, 0.0f);
    for (size_t n = 0; n < 256; n++) {
        p[n] = 0.5f;          // front left
        p[3 * 256 + n] = 0.125f;  // LFE
    }
    audio::fold_mono(p.data(), 256);
    CHECK(p[0] == 0.25f && p[256] == 0.25f);
    CHECK(p[512] == 0.0f && p[4 * 256] == 0.0f && p[5 * 256] == 0.0f);
    CHECK(p[3 * 256] == 0.125f);
    p.assign(audio::kMixFrame, 0.0f);
    for (size_t n = 0; n < 256; n++)
        p[2 * 256 + n] = 0.5f;  // centre
    float plain[512], mono[512];
    audio::mix_to_stereo(plain, p.data(), 256, {}, 1.0f);
    audio::fold_mono(p.data(), 256);
    audio::mix_to_stereo(mono, p.data(), 256, {}, 1.0f);
    CHECK(plain[0] == mono[0] && plain[1] == mono[1] && mono[0] == mono[1]);
}

// ---------------------------------------------------------------------------------------------------------------
// One client into its own device (fill_device), with every setting, against the SDK's order

class Sink final : public audio::DeviceSink {
public:
    std::vector<float> samples;
    bool put(const float *data, int bytes) override
    {
        samples.insert(samples.end(), data, data + bytes / 4);
        return true;
    }
};

audio::MixSettings settings_of(int n)
{
    audio::MixSettings s;
    switch (n % 9) {
    case 1: s.gain = 0.5f; break;
    case 2: s.mono = true; break;
    case 3: s.mute = true; break;
    case 4: s.gain = 1.5f, s.mono = true; break;
    case 5: s.mute_unfocused = true, s.focused = false; break;
    case 6: s.mute_unfocused = true; break;
    case 7: s.mix = {0.5f, 0.25f, 0.0f}; break;
    case 8: s.peak_limit = 1.0; break;
    default: break;
    }
    return s;
}

void test_fill_against_sdk()
{
    if (!sdk12::available())
        return;
    int differ = 0, periods = 0;
    for (const u32 channels : {2u, 6u}) {
        Random rng;
        audio::ClientSignals signals(64);
        audio::FrameQueue queue;
        SdkMix sdk;
        for (int n = 0; n < 900; n++) {
            const audio::MixSettings s = settings_of(n / 5);
            const bool silent = n % 11 == 3;
            Planar frame = random_planar(rng, 1.3f);
            if (n % 40 == 17)
                frame[5] = std::numeric_limits<float>::quiet_NaN();
            if (n % 13 == 1)
                std::fill(frame.begin(), frame.end(), -0.0f);
            if (!silent) {
                const std::vector<u8> guest = to_guest(frame);
                queue.push(guest.data());
            }
            Sink sink;
            const int played = audio::fill_device(queue, signals, 0, channels, 4, s, sink);
            CHECK(played == (silent ? 0 : 1));
            while (signals.try_acquire(0)) {
            }
            std::vector<float> expect(channels * 256);
            if (n == 0)
                sdk.master = s.muted() ? 0.0f : s.gain;  // the SDK's ramp from 1 is over long before
            sdk.period(expect.data(), {silent ? nullptr : &frame}, channels, s);
            differ += sink.samples.size() != expect.size() ||
                      !same_bits(sink.samples.data(), expect.data(), expect.size());
            periods++;
        }
    }
    CHECK(differ == 0);
    std::printf("mix: %d periods of one client compared with the SDK's order bit for bit, %d differ\n", periods,
                differ);
}

void test_queue_limit()
{
    audio::FrameQueue queue;
    const std::vector<u8> frame(audio::kFrameBytes);
    for (int n = 0; n < 8; n++)
        CHECK(queue.push(frame.data(), 8));
    CHECK(!queue.push(frame.data(), 8));
    CHECK(queue.depth() == 8);
}

// ---------------------------------------------------------------------------------------------------------------
// The output system

class Memory final : public audio::GuestMemory {
public:
    std::vector<u8> bytes = std::vector<u8>(1 << 18);
    u8 *translate(u32 address) override { return bytes.data() + address; }
    u32 heap_alloc(u32) override { return 0x1000; }
    void heap_free(u32) override {}
    void set(u32 address, const Planar &planar)
    {
        const std::vector<u8> guest = to_guest(planar);
        std::memcpy(translate(address), guest.data(), guest.size());
    }
};

// A device that opens with what the test says and pulls only when the test does.
class TestDevice final : public audio::OutputDevice {
public:
    std::atomic<u32> plays{6};
    std::atomic<bool> refuses{false};
    std::atomic<bool> is_lost{false};
    std::atomic<int> opens{0};
    std::atomic<int> closes{0};
    std::atomic<u32> asked{0};
    std::atomic<audio::PullSource *> source{nullptr};

    u32 open(u32 channels, audio::PullSource &from, std::string *error) override
    {
        opens++;
        asked = channels;
        if (refuses) {
            *error = "the test said no";
            return 0;
        }
        is_lost = false;
        source = &from;
        return std::min(channels, plays.load());
    }
    void close() override
    {
        closes++;
        source = nullptr;
    }
    bool lost() override { return is_lost; }
};

audio::MixSettings g_settings;
audio::MixSettings current_settings()
{
    return g_settings;
}

std::mutex g_lines_mutex;
std::vector<std::string> g_lines;
void note_line(audio::AudioLogLevel, const std::string &line)
{
    std::lock_guard<std::mutex> lock(g_lines_mutex);
    g_lines.push_back(line);
}
bool said(const std::string &text)
{
    std::lock_guard<std::mutex> lock(g_lines_mutex);
    for (const std::string &line : g_lines)
        if (line.find(text) != std::string::npos)
            return true;
    return false;
}

// Ten times as long as it takes at most: on a PC full of other tests a thread waits for its turn, and a good run ends at once.
template <typename F> bool within(int ms, F done)
{
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms) * 10;
    while (!done()) {
        if (std::chrono::steady_clock::now() > until)
            return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return true;
}

audio::OutputSystem::Options options()
{
    audio::OutputSystem::Options o;
    o.settings = &current_settings;
    o.log = &note_line;
    return o;
}

// Three streams, pulls of odd sizes, settings that change: the samples are the SDK's, in one line.
void test_system_against_sdk()
{
    for (const u32 channels : {2u, 6u}) {
        g_settings = {};
        Memory memory;
        audio::ClientSignals signals(64);
        TestDevice device;
        device.plays = channels;
        audio::OutputSystem system(&device, signals, memory, options());
        CHECK(system.channels() == 2);
        system.start();
        CHECK(device.asked == 6);
        CHECK(system.channels() == channels);

        audio::Driver *streams[3] = {system.create(0), system.create(1), system.create(2)};
        CHECK(streams[0] && streams[1] && streams[2]);
        CHECK(system.stats().open_streams == 3);

        Random rng;
        SdkMix sdk;
        std::vector<float> expect, got;
        for (int n = 0; n < 400; n++) {
            g_settings = settings_of(n / 6);
            system.set_focused(g_settings.focused);  // the system's own, not the settings'
            std::vector<Planar> frames;
            std::vector<const Planar *> given;
            for (int k = 0; k < 3; k++) {
                frames.push_back(random_planar(rng, 0.8f));
                if (n % 31 == 7 && k == 1)
                    frames.back()[9] = INFINITY;
            }
            for (int k = 0; k < 3; k++) {
                const bool silent = (n + k) % 7 == 2;
                given.push_back(silent ? nullptr : &frames[size_t(k)]);
                if (!silent) {
                    memory.set(0x2000, frames[size_t(k)]);
                    streams[k]->submit(0x2000);
                }
            }
            if (n == 0)
                sdk.master = g_settings.gain;
            std::vector<float> period(channels * 256);
            if (sdk12::available())
                sdk.period(period.data(), given, channels, g_settings);
            expect.insert(expect.end(), period.begin(), period.end());
            // One period in three pulls of odd sizes, whole samples each, as a device asks.
            const size_t want = channels * 256;
            const size_t first = channels * (1 + rng.next() % 200), second = channels * (rng.next() % 50);
            for (const size_t count : {first, second, want - first - second}) {
                std::vector<float> part(count);
                audio::PullSource *source = device.source;
                source->pull(part.data(), count, channels);
                got.insert(got.end(), part.begin(), part.end());
            }
            // A count back for each frame taken, to its own client.
            for (int k = 0; k < 3; k++)
                CHECK(signals.try_acquire(u32(k)) == (given[size_t(k)] != nullptr));
        }
        CHECK(got.size() == expect.size());
        if (sdk12::available()) {
            size_t bad = 0;
            for (size_t n = 0; n < got.size(); n++)
                bad += !same_bits(&got[n], &expect[n], 1);
            CHECK(bad == 0);
            std::printf("output system: %zu samples of three streams on %u channels compared with the SDK's order bit "
                        "for bit, %zu differ\n",
                        got.size(), channels, bad);
        }
        const audio::OutputSystem::Stats stats = system.stats();
        CHECK(stats.queued_frames == 0 && stats.underruns > 0);

        // The queue's limit: the ninth frame is refused, said once.
        g_lines.clear();
        for (int n = 0; n < 10; n++)
            streams[0]->submit(0x2000);
        CHECK(system.stats().queued_frames == 8);
        CHECK(said("the audio system refused a frame for client 0, audio stream queue is full"));
        CHECK(g_lines.size() == 1);
        system.destroy(streams[1]);
        CHECK(system.stats().open_streams == 2);
        system.stop();
        CHECK(device.closes == 1 && system.channels() == 2);
    }
    g_settings = {};
}

void test_streams()
{
    Memory memory;
    audio::ClientSignals signals(8);
    audio::OutputSystem system(nullptr, signals, memory, options());
    std::vector<audio::Driver *> all;
    for (u32 n = 0; n < 8; n++)
        all.push_back(system.create(n));
    CHECK(all[7] != nullptr);
    CHECK(system.create(0) == nullptr);  // all eight are open
    system.destroy(all[3]);
    CHECK(system.create(3) != nullptr);
}

// No device at all: the frames are taken in real time, so the game's mixer goes on.
double rate_without_device()
{
    Memory memory;
    memory.set(0x2000, Planar(audio::kMixFrame, 0.1f));
    audio::ClientSignals signals(8);
    audio::OutputSystem system(nullptr, signals, memory, options());
    system.start();
    CHECK(system.channels() == 2);
    audio::Driver *stream = system.create(0);
    int taken = 0;
    const auto began = std::chrono::steady_clock::now();
    for (int n = 0; n < 8; n++)
        stream->submit(0x2000);
    while (std::chrono::steady_clock::now() - began < std::chrono::milliseconds(600)) {
        while (signals.try_acquire(0)) {
            taken++;
            stream->submit(0x2000);
        }
        std::this_thread::sleep_for(std::chrono::microseconds(500));
    }
    system.stop();
    const double seconds =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
    const double rate = taken / seconds;
    std::printf("output system: with no device %d frames taken in %.2f s, %.1f a second (187.5 is real time)\n", taken,
                seconds, rate);
    return rate;
}

// 187.5 periods a second. A busy PC may lose some, never gain, and one that is full may lose a third, so it has five tries.
void test_no_device()
{
    double rate = rate_without_device();
    for (int more = 0; more < 4 && rate <= 150.0; more++)
        rate = rate_without_device();
    CHECK(rate > 150.0 && rate < 200.0);
}

// The device does not open, opens later, is lost and comes back with another layout.
void test_device_comes_and_goes()
{
    g_lines.clear();
    Memory memory;
    audio::ClientSignals signals(8);
    TestDevice device;
    device.refuses = true;
    audio::OutputSystem system(&device, signals, memory, options());
    system.start();
    CHECK(said("the audio device did not open, the test said no"));
    // The next try comes at the first period, and then after about a second.
    CHECK(within(300, [&] { return device.opens.load() >= 2; }));
    CHECK(device.opens.load() == 2);
    device.refuses = false;
    CHECK(within(3000, [&] { return device.source.load() != nullptr; }));
    CHECK(within(300, [&] { return system.channels() == 6; }));
    CHECK(said("the audio device opened"));

    device.plays = 2;
    device.is_lost = true;
    CHECK(within(500, [&] { return device.closes.load() == 1; }));
    CHECK(said("the audio device was lost"));
    CHECK(within(3000, [&] { return device.source.load() != nullptr; }));
    CHECK(system.channels() == 2);
    system.stop();
    CHECK(device.closes.load() == 2);

    // apu.force_stereo asks for two channels.
    TestDevice stereo;
    audio::OutputSystem::Options o = options();
    o.force_stereo = true;
    audio::OutputSystem forced(&stereo, signals, memory, o);
    forced.start();
    CHECK(stereo.asked == 2 && forced.channels() == 2);
    forced.stop();
}

// The window's focus and the setting that mutes without it.
void test_focus()
{
    g_settings = {};
    g_settings.mute_unfocused = true;
    Memory memory;
    memory.set(0x2000, Planar(audio::kMixFrame, 0.25f));
    audio::ClientSignals signals(8);
    TestDevice device;
    audio::OutputSystem system(&device, signals, memory, options());
    system.start();
    audio::Driver *stream = system.create(0);
    std::vector<float> out(1536);
    const auto next = [&] {
        stream->submit(0x2000);
        device.source.load()->pull(out.data(), out.size(), 6);
    };
    next();
    CHECK(out[0] == 0.25f && out[1535] == 0.25f);
    system.set_focused(false);
    next();  // over one period
    CHECK(out[0] > 0.24f && out[0] < 0.25f && out[1530] == 0.0f);
    next();
    CHECK(out[0] == 0.0f && out[1535] == 0.0f);
    system.set_focused(true);
    next();
    CHECK(out[0] > 0.0f && out[0] < 0.01f && out[1530] == 0.25f);
    system.stop();
    g_settings = {};
}

// ---------------------------------------------------------------------------------------------------------------
// The hooks of the diagnostics and the second way to a high priority

std::atomic<int> g_in{0}, g_out{0}, g_silent{0};
std::atomic<size_t> g_deepest{0};

void test_diagnostics()
{
    audio::OutputDiagnostics hooks;
    hooks.frame_in = [](size_t queued) {
        g_in++;
        if (queued > g_deepest)
            g_deepest = queued;
    };
    hooks.frame_out = [](size_t, audio::i64 period_us) {
        g_out++;
        CHECK(period_us == 5333);
    };
    hooks.silent_period = [] { g_silent++; };
    audio::set_output_diagnostics(&hooks);
    audio::ClientSignals signals(8);
    audio::FrameQueue queue;
    const std::vector<u8> frame(audio::kFrameBytes);
    queue.push(frame.data());
    queue.push(frame.data());
    Sink sink;
    audio::fill_device(queue, signals, 0, 2, 3 * 2048, {}, sink);
    CHECK(g_in == 2 && g_deepest == 2 && g_out == 2 && g_silent == 1);

    Memory memory;
    TestDevice device;
    audio::OutputSystem system(&device, signals, memory, options());
    system.start();
    audio::Driver *stream = system.create(0);
    stream->submit(0x2000);
    std::vector<float> out(2 * 1536);
    device.source.load()->pull(out.data(), out.size(), 6);
    CHECK(g_in == 3 && g_out == 3 && g_silent == 2);
    system.stop();
    audio::set_output_diagnostics(nullptr);
    queue.push(frame.data());
    CHECK(g_in == 3);
}

long long g_asked_thread = 0;
int g_asked_nice = 0;

void test_nice_fallback()
{
    CHECK(audio::audio_priority_line("the mixer", audio::PriorityResult::raised_by_fallback, false) ==
          "audio: the mixer at high priority (nice -10 through RealtimeKit)");
    audio::set_thread_nice_fallback([](long long thread, int nice) {
        g_asked_thread = thread;
        g_asked_nice = nice;
        return true;
    });
    audio::PriorityResult got = audio::PriorityResult::left;
    std::thread t([&] { got = audio::raise_audio_thread_priority("a test thread"); });
    t.join();
#if defined(_WIN32)
    CHECK(got == audio::PriorityResult::raised && g_asked_thread == 0);
#else
    // Root may lower the nice value itself, and then the second way is not asked.
    CHECK(got == audio::PriorityResult::raised ? g_asked_thread == 0
                                               : got == audio::PriorityResult::raised_by_fallback &&
                                                     g_asked_thread > 0 && g_asked_nice == -10);
#endif
    audio::set_thread_nice_fallback([](long long, int) { return false; });
    std::thread u([&] { got = audio::raise_audio_thread_priority("a test thread"); });
    u.join();
    CHECK(got == audio::PriorityResult::raised || got == audio::PriorityResult::refused);
    audio::set_thread_nice_fallback(nullptr);
}

}  // namespace

int main()
{
    test_guard();
    test_mono();
    test_parts_against_sdk();
    test_guard_against_sdk();
    test_fill_against_sdk();
    test_queue_limit();
    test_streams();
    test_system_against_sdk();
    test_no_device();
    test_device_comes_and_goes();
    test_focus();
    test_diagnostics();
    test_nice_fallback();
    std::printf("audio mix tests: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
