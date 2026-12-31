// Host tests of the platform audio output (task T-0056), without the game, ReXGlue or SDL.
//
// Guest memory is a buffer, the heap a counter, the clock a fake that only moves when the code sleeps, the
// device a sink that keeps what it gets. The downmix is compared with ReXGlue's own conversion.h, bit for bit,
// when tests/run.py found the private SDK copy (rexglue_reference.cpp).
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
#include "thread_priority.h"

bool rexglue_reference_available();
void rexglue_fold(float *output, const unsigned char *input, std::size_t samples, const float weights[4], float gain);
void rexglue_pass(float *output, const unsigned char *input, std::size_t samples, const float weights[3], float gain);
void rexglue_defaults(float fold[4], float mix[3]);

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

// Guest memory of 1 MB at guest address 0; the heap hands out 0x20 aligned blocks from 0x80000.
class FakeMemory final : public audio::GuestMemory {
public:
    std::vector<u8> bytes = std::vector<u8>(1 << 20);
    u32 next = 0x80000;
    std::vector<u32> freed;

    u8 *translate(u32 address) override { return bytes.data() + address; }
    u32 heap_alloc(u32 size) override
    {
        const u32 at = next;
        next += (size + 0x1F) & ~u32(0x1F);
        return at;
    }
    void heap_free(u32 address) override { freed.push_back(address); }
    u32 word(u32 address) { return audio::load_be32(translate(address)); }
    void set_word(u32 address, u32 v) { audio::store_be32(translate(address), v); }
};

class FakeClock final : public audio::Clock {
public:
    audio::i64 now = 1000000;
    std::vector<audio::i64> sleeps;
    std::vector<audio::i64> tick_waits;  // the waits for the mixer's tick, each as long as asked

    audio::i64 now_us() override { return now; }
    void sleep_us(audio::i64 us) override
    {
        sleeps.push_back(us);
        now += us;
    }
    void wait_tick(audio::MixerTick &, std::unique_lock<std::mutex> &, audio::i64 us) override
    {
        tick_waits.push_back(us);
        now += us;
    }
};

class FakeDriver final : public audio::Driver {
public:
    FakeDriver(FakeMemory &memory, u32 index) : memory_(memory), index(index) {}
    void submit(u32 samples_address) override { queue.push(memory_.translate(samples_address)); }

    FakeMemory &memory_;
    u32 index;
    audio::FrameQueue queue;
};

class FakeDrivers final : public audio::DriverFactory {
public:
    explicit FakeDrivers(FakeMemory &memory) : memory_(memory) {}
    audio::Driver *create(u32 index) override
    {
        if (fail_next) {
            fail_next = false;
            return nullptr;
        }
        auto *d = new FakeDriver(memory_, index);
        live.push_back(d);
        return d;
    }
    void destroy(audio::Driver *driver) override
    {
        destroyed++;
        delete driver;
    }

    FakeMemory &memory_;
    bool fail_next = false;
    int destroyed = 0;
    std::vector<FakeDriver *> live;
};

class Sink final : public audio::DeviceSink {
public:
    std::vector<std::vector<float>> chunks;
    int fail_at = -1;  // the put of this index fails

    bool put(const float *data, int bytes) override
    {
        if (int(chunks.size()) == fail_at) {
            fail_at = -1;
            return false;
        }
        chunks.emplace_back(data, data + bytes / 4);
        return true;
    }
};

class Caller final : public audio::GuestCaller {
public:
    std::vector<std::pair<u32, u32>> calls;
    void call(u32 function, u32 argument) override { calls.push_back({function, argument}); }
};

u32 bits(float f)
{
    u32 b;
    std::memcpy(&b, &f, 4);
    return b;
}

float from_bits(u32 b)
{
    float f;
    std::memcpy(&f, &b, 4);
    return f;
}

// A guest frame: sample s of channel c is value(c, s), stored big endian.
template <typename F> std::vector<u8> make_frame(F value)
{
    std::vector<u8> frame(audio::kFrameBytes);
    for (u32 c = 0; c < 6; c++)
        for (u32 s = 0; s < 256; s++)
            audio::store_be32(&frame[(c * 256 + s) * 4], bits(value(c, s)));
    return frame;
}

// xorshift, fixed seed, so every run sees the same frames.
struct Random {
    u32 state = 0x1943BF01;
    u32 next()
    {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return state;
    }
    float uniform(float lo, float hi) { return lo + (hi - lo) * float(next() >> 8) / float(1 << 24); }
};

// ---------------------------------------------------------------------------------------------------------------

void test_constants()
{
    CHECK(audio::queued_frames_for(8) == 8);
    CHECK(audio::queued_frames_for(0) == 4);
    CHECK(audio::queued_frames_for(3) == 4);
    CHECK(audio::queued_frames_for(4) == 4);
    CHECK(audio::queued_frames_for(64) == 64);
    CHECK(audio::queued_frames_for(65) == 64);
    CHECK(audio::queued_frames_for(-1) == 64);
    CHECK(audio::kFramePeriodUs == 5333);
    CHECK(audio::kMinCallbackSpacingUs == 3999);
    CHECK(audio::kFrameBytes == 6144);
}

void test_simple_entries()
{
    FakeMemory m;
    FakeClock clock;
    m.set_word(0x1000, 0xDEADBEEF);
    CHECK(audio::xaudio_get_speaker_config(m, 0x1000) == 0);
    CHECK(m.word(0x1000) == 0x00010001);
    CHECK(m.bytes[0x1000] == 0x00 && m.bytes[0x1001] == 0x01 && m.bytes[0x1002] == 0x00 && m.bytes[0x1003] == 0x01);
    // SDK 0.12: the Dolby Digital bit only when the output plays 6 channels.
    m.set_word(0x1000, 0xDEADBEEF);
    CHECK(audio::xaudio_get_speaker_config(m, 0x1000, 6) == 0);
    CHECK(m.word(0x1000) == 0x00010001);
    CHECK(audio::xaudio_get_speaker_config(m, 0x1000, 2) == 0);
    CHECK(m.word(0x1000) == 0x00000001);

    m.set_word(0x1010, 0);
    CHECK(audio::xaudio_get_voice_category_volume(m, 3, 0x1010) == 0);
    CHECK(m.word(0x1010) == 0x3F800000);
    CHECK(from_bits(m.word(0x1010)) == 1.0f);

    m.set_word(0x1020, 0xFFFFFFFF);
    CHECK(audio::xaudio_get_voice_category_volume_change_mask(m, clock, 0x41550000, 0x1020) == 0);
    CHECK(m.word(0x1020) == 0);
    CHECK(clock.sleeps.size() == 1 && clock.sleeps[0] == 1);
}

void test_clients()
{
    FakeMemory m;
    FakeDrivers drivers(m);
    audio::ClientSignals signals(audio::queued_frames_for(audio::kDefaultQueuedFrames));
    audio::ClientTable table(m, drivers, signals);

    // Callback pointer at 0x2000: { callback, argument }.
    const u32 cb = 0x2000, out = 0x2100;
    m.set_word(cb, 0);
    m.set_word(cb + 4, 0x12345678);
    m.set_word(out, 0xAAAAAAAA);
    CHECK(audio::xaudio_register_render_driver_client(m, table, cb, out) == audio::kInvalidArg);
    CHECK(m.word(out) == 0xAAAAAAAA);
    CHECK(table.find_free_client() == 0);
    CHECK(signals.count(0) == 0);

    m.set_word(cb, 0x82101234);
    CHECK(audio::xaudio_register_render_driver_client(m, table, cb, out) == 0);
    CHECK(m.word(out) == 0x41550000);
    const audio::Client c0 = table.client(0);
    CHECK(c0.in_use && c0.callback == 0x82101234 && c0.callback_arg == 0x12345678);
    CHECK(c0.wrapped_callback_arg == 0x80000);
    CHECK(m.word(c0.wrapped_callback_arg) == 0x12345678);
    CHECK(signals.count(0) == 8);

    for (u32 i = 1; i < audio::kMaxClients; i++) {
        m.set_word(cb + 4, 0x100 + i);
        CHECK(audio::xaudio_register_render_driver_client(m, table, cb, out + i * 4) == 0);
        CHECK(m.word(out + i * 4) == (0x41550000 | i));
    }
    m.set_word(0x2200, 0x55555555);
    CHECK(audio::kNoFreeClient == 0xC0000017);  // X_STATUS_NO_MEMORY, SDK 0.12's
    CHECK(audio::xaudio_register_render_driver_client(m, table, cb, 0x2200) == audio::kNoFreeClient);
    CHECK(m.word(0x2200) == 0x55555555);

    // Unregister client 3: its device closes, its word is freed, its count drained, its slot reused.
    const u32 wrapped3 = table.client(3).wrapped_callback_arg;
    CHECK(signals.count(3) == 8);
    CHECK(audio::xaudio_unregister_render_driver_client(table, 0x41550003) == 0);
    CHECK(!table.client(3).in_use);
    CHECK(drivers.destroyed == 1);
    CHECK(m.freed.size() == 1 && m.freed[0] == wrapped3);
    CHECK(signals.count(3) == 0);
    CHECK(table.find_free_client() == 3);
    // A free slot again: nothing happens (ReXGlue would crash).
    CHECK(audio::xaudio_unregister_render_driver_client(table, 0x41550003) == 0);
    CHECK(drivers.destroyed == 1);
    // An index past the table: nothing happens.
    CHECK(audio::xaudio_unregister_render_driver_client(table, 0x41550009) == 0);

    // A device that does not open: the error comes back, no count is given (SDK 0.12 gives it once the stream is
    // open; SDK 0.10 gave it first and kept it), the slot stays free.
    drivers.fail_next = true;
    m.set_word(0x2300, 0x77777777);
    CHECK(audio::xaudio_register_render_driver_client(m, table, cb, 0x2300) == audio::kUnsuccessful);
    CHECK(m.word(0x2300) == 0x77777777);
    CHECK(!table.client(3).in_use);
    CHECK(signals.count(3) == 0);
    // The next one takes the same slot and gets its 8.
    CHECK(audio::xaudio_register_render_driver_client(m, table, cb, 0x2300) == 0);
    CHECK(m.word(0x2300) == 0x41550003);
    CHECK(signals.count(3) == 8);

    // Frames reach the client's queue in order, copied.
    FakeDriver *d0 = drivers.live[0];
    for (u32 f = 0; f < 5; f++) {
        auto frame = make_frame([f](u32 c, u32 s) { return float(f * 10000 + c * 1000 + s); });
        std::memcpy(m.translate(0x10000 + f * audio::kFrameBytes), frame.data(), frame.size());
        CHECK(audio::xaudio_submit_render_driver_frame(table, 0x41550000, 0x10000 + f * audio::kFrameBytes) == 0);
    }
    // The guest may reuse its buffer at once: the queue holds copies.
    std::memset(m.translate(0x10000), 0, 5 * audio::kFrameBytes);
    CHECK(d0->queue.depth() == 5);
    {
        std::lock_guard<std::mutex> lock(d0->queue.mutex);
        for (u32 f = 0; f < 5; f++) {
            auto *frame = d0->queue.pop();
            CHECK(frame != nullptr);
            if (!frame)
                break;
            CHECK(from_bits(audio::load_be32(frame->data())) == float(f * 10000));
            CHECK(from_bits(audio::load_be32(frame->data() + (5 * 256 + 255) * 4)) == float(f * 10000 + 5255));
            d0->queue.recycle(frame);
        }
        CHECK(d0->queue.pop() == nullptr);
    }
    // A frame to a free slot is dropped.
    CHECK(audio::xaudio_submit_render_driver_frame(table, 0x41550009, 0x10000) == 0);
}

void test_signals()
{
    audio::ClientSignals s(8);
    CHECK(s.release(2, 8));
    CHECK(!s.release(2, 1));
    CHECK(s.count(2) == 8);
    CHECK(s.release(5, 1));
    CHECK(s.wait_any(0) == 2);  // the lowest index first
    CHECK(s.count(2) == 7);
    while (s.try_acquire(2)) {
    }
    CHECK(s.wait_any(0) == 5);
    CHECK(s.wait_any(10) == -1);
    s.signal_shutdown();
    CHECK(s.release(1, 1));
    CHECK(s.wait_any(0) == 1);  // clients before the shutdown
    CHECK(s.wait_any(0) == int(audio::kMaxClients));
    CHECK(s.wait_any(0) == -1);  // auto reset
}

void test_fill()
{
    audio::ClientSignals signals(8);
    audio::FrameQueue queue;
    audio::MixSettings settings;
    std::vector<std::vector<u8>> frames;
    for (u32 f = 0; f < 3; f++)
        frames.push_back(make_frame([f](u32 c, u32 s) { return float(int(f + 1) * (int(c) - 2)) * 0.01f + s * 1e-4f; }));
    for (auto &f : frames)
        queue.push(f.data());

    // Stereo: two frames asked, two played, two counts back, one left.
    Sink sink;
    CHECK(audio::fill_device(queue, signals, 0, 2, 2 * 2048, settings, sink) == 2);
    CHECK(sink.chunks.size() == 2);
    CHECK(signals.count(0) == 2);
    CHECK(queue.depth() == 1);
    std::vector<float> expect(512);
    audio::fold_to_stereo(expect.data(), frames[0].data(), 256, settings.fold, settings.gain);
    CHECK(sink.chunks[0] == expect);
    audio::fold_to_stereo(expect.data(), frames[1].data(), 256, settings.fold, settings.gain);
    CHECK(sink.chunks[1] == expect);

    // Three asked, one left: the frame, then silence; silence gives no count back.
    sink.chunks.clear();
    CHECK(audio::fill_device(queue, signals, 0, 2, 3 * 2048, settings, sink) == 1);
    CHECK(sink.chunks.size() == 3);
    CHECK(signals.count(0) == 3);
    CHECK(sink.chunks[2] == std::vector<float>(512, 0.0f));

    // A part of a frame asked still gives a whole one.
    sink.chunks.clear();
    CHECK(audio::fill_device(queue, signals, 0, 2, 100, settings, sink) == 0);
    CHECK(sink.chunks.size() == 1 && sink.chunks[0].size() == 512);

    // Six channels: the pass through; mute: zeros after the period that goes down to them (SDK 0.12's ramp; SDK 0.10
    // went to zeros at once), but the count still comes back. The way up takes a period too, here one of silence.
    queue.push(frames[0].data());
    queue.push(frames[0].data());
    sink.chunks.clear();
    settings.mute = true;
    CHECK(audio::fill_device(queue, signals, 0, 6, 2 * 6144, settings, sink) == 2);
    CHECK(sink.chunks.size() == 2 && sink.chunks[1] == std::vector<float>(1536, 0.0f));
    CHECK(sink.chunks[0] != std::vector<float>(1536, 0.0f) && sink.chunks[0][255 * 6] == 0.0f);
    CHECK(signals.count(0) == 5);
    CHECK(signals.try_acquire(0));
    settings.mute = false;
    CHECK(audio::fill_device(queue, signals, 0, 6, 6144, settings, sink) == 0);
    queue.push(frames[1].data());
    sink.chunks.clear();
    CHECK(audio::fill_device(queue, signals, 0, 6, 6144, settings, sink) == 1);
    std::vector<float> expect6(1536);
    audio::pass_through_6(expect6.data(), frames[1].data(), 256, settings.mix, settings.gain);
    CHECK(sink.chunks.size() == 1 && sink.chunks[0] == expect6);
    CHECK(signals.count(0) == 5);

    // The device refuses a frame: the frame is spent, no count back, the fill stops.
    queue.push(frames[2].data());
    queue.push(frames[0].data());
    sink.chunks.clear();
    sink.fail_at = 0;
    CHECK(audio::fill_device(queue, signals, 0, 2, 2 * 2048, settings, sink) == 0);
    CHECK(sink.chunks.empty());
    CHECK(signals.count(0) == 5);
    CHECK(queue.depth() == 1);
}

void test_downmix_fixed()
{
    // Defaults, as ReXGlue's header gives them.
    const audio::StereoFold fold;
    const audio::SurroundMix mix;
    CHECK(fold.center == 0.70710678f && fold.surround == 0.70710678f && fold.lfe == 0.0f && fold.scale == 0.58578644f);
    CHECK(mix.center == 1.0f && mix.surround == 1.0f && mix.lfe == 1.0f);
    CHECK(audio::output_gain() == 1.0f);

    // Front left alone: left is fl * scale, right 0.
    auto frame = make_frame([](u32 c, u32) { return c == 0 ? 0.5f : 0.0f; });
    float out[512];
    audio::fold_to_stereo(out, frame.data(), 256, fold, 1.0f);
    CHECK(out[0] == 0.5f * 0.58578644f && out[1] == 0.0f);
    // Centre goes to both sides at 0.707, then the scale.
    frame = make_frame([](u32 c, u32) { return c == 2 ? 1.0f : 0.0f; });
    audio::fold_to_stereo(out, frame.data(), 256, fold, 1.0f);
    const float centre = float(1.0f * 0.70710678f) * 0.58578644f;
    CHECK(out[0] == centre && out[1] == centre);
    // Loud input is kept at 1, a NaN comes out as -1 (maxps), infinity as 1.
    frame = make_frame([](u32 c, u32 s) {
        if (c != 0)
            return 0.0f;
        return s == 0 ? 10.0f : s == 1 ? std::numeric_limits<float>::quiet_NaN() : s == 2 ? -INFINITY : INFINITY;
    });
    audio::fold_to_stereo(out, frame.data(), 256, fold, 1.0f);
    CHECK(out[0] == 1.0f && out[2] == -1.0f && out[4] == -1.0f && out[6] == 1.0f);
    float out6[1536];
    audio::pass_through_6(out6, frame.data(), 256, mix, 0.5f);
    CHECK(out6[0] == 1.0f && out6[6] == -1.0f && out6[12] == -1.0f && out6[18] == 1.0f);
    // Gain on every channel, interleaved.
    frame = make_frame([](u32 c, u32 s) { return float(c + 1) * 0.1f + float(s) * 0.0f; });
    audio::pass_through_6(out6, frame.data(), 256, mix, 0.5f);
    for (u32 c = 0; c < 6; c++)
        CHECK(out6[6 + c] == float(c + 1) * 0.1f * 0.5f);
}

int compare_with_rexglue()
{
    if (!rexglue_reference_available()) {
        std::printf("note: no ReXGlue SDK copy in local/, the comparison with conversion.h was not run\n");
        return 0;
    }
    float ref_fold[4], ref_mix[3];
    rexglue_defaults(ref_fold, ref_mix);
    const audio::StereoFold df;
    const audio::SurroundMix dm;
    CHECK(bits(ref_fold[0]) == bits(df.center) && bits(ref_fold[1]) == bits(df.surround) &&
          bits(ref_fold[2]) == bits(df.lfe) && bits(ref_fold[3]) == bits(df.scale));
    CHECK(bits(ref_mix[0]) == bits(dm.center) && bits(ref_mix[1]) == bits(dm.surround) &&
          bits(ref_mix[2]) == bits(dm.lfe));

    std::vector<std::vector<u8>> frames;
    const float specials[] = {0.0f, -0.0f, 1.0f, -1.0f, 0.999999f, -1.000001f, 2.0f, -3.5f,
                              std::numeric_limits<float>::quiet_NaN(), -std::numeric_limits<float>::quiet_NaN(),
                              INFINITY, -INFINITY, std::numeric_limits<float>::denorm_min(), -1e-40f,
                              std::numeric_limits<float>::max(), -std::numeric_limits<float>::max(),
                              std::numeric_limits<float>::min(), 1e-30f, 0.5f, 0.70710678f};
    const u32 n_specials = sizeof(specials) / sizeof(specials[0]);
    frames.push_back(make_frame([&](u32 c, u32 s) { return specials[(c * 7 + s) % n_specials]; }));
    frames.push_back(make_frame([&](u32 c, u32 s) { return specials[(s / 6 + c * 3) % n_specials]; }));
    Random rng;
    for (int i = 0; i < 150; i++)
        frames.push_back(make_frame([&](u32, u32) { return rng.uniform(-1.2f, 1.2f); }));
    for (int i = 0; i < 50; i++)
        frames.push_back(make_frame([&](u32, u32) { return from_bits(rng.next()); }));

    struct Setting {
        float fold[4];
        float mix[3];
        float gain;
    };
    const Setting settings[] = {
        {{df.center, df.surround, df.lfe, df.scale}, {dm.center, dm.surround, dm.lfe}, 1.0f},
        {{0.5f, 0.3f, 0.25f, 0.8f}, {0.9f, 0.6f, 0.0f}, 0.37f},
        {{df.center, df.surround, 0.31622776f, df.scale}, {1.0f, 1.0f, 0.31622776f}, 1.5f},
        {{1.0f, 1.0f, 1.0f, 1.0f}, {2.0f, 0.5f, 3.0f}, 0.0f},
    };
    int frames_compared = 0, differences = 0;
    for (const Setting &st : settings) {
        const audio::StereoFold fold{st.fold[0], st.fold[1], st.fold[2], st.fold[3]};
        const audio::SurroundMix mix{st.mix[0], st.mix[1], st.mix[2]};
        for (const auto &frame : frames) {
            float ours[1536], theirs[1536];
            std::memset(ours, 0x5A, sizeof ours);
            std::memset(theirs, 0x5A, sizeof theirs);
            audio::fold_to_stereo(ours, frame.data(), 256, fold, st.gain);
            rexglue_fold(theirs, frame.data(), 256, st.fold, st.gain);
            if (std::memcmp(ours, theirs, 512 * 4) != 0)
                differences++;
            audio::pass_through_6(ours, frame.data(), 256, mix, st.gain);
            rexglue_pass(theirs, frame.data(), 256, st.mix, st.gain);
            if (std::memcmp(ours, theirs, 1536 * 4) != 0)
                differences++;
            frames_compared += 2;
        }
    }
    CHECK(differences == 0);
    std::printf("downmix: %d frames compared with ReXGlue's conversion.h bit for bit, %d differ\n", frames_compared,
                differences);
    return frames_compared;
}

void test_render_wait()
{
    static int polls = 0;
    static int true_after = 0;
    auto ready = +[]() { return ++polls > true_after; };
    auto never = +[]() {
        polls++;
        return false;
    };
    FakeClock clock;
    audio::RenderWait w;

    polls = 0, true_after = 0;
    w.wait(12, ready, clock);
    CHECK(polls == 1 && clock.tick_waits.empty() && w.armed() && w.waits == 0);

    // Not ready for 12 ms (SDK 0.12): a look, then a look after each wait for the tick of at most 1 ms (no tick
    // comes here, so each wait is the whole millisecond), 12 of them, a last look at the deadline, then disarmed.
    polls = 0;
    w.wait(12, never, clock);
    CHECK(polls == 1 + 1 + 12);
    CHECK(clock.tick_waits.size() == 12 && clock.tick_waits[0] == 1000 && clock.tick_waits[11] == 1000);
    CHECK(clock.sleeps.empty());
    CHECK(!w.armed());
    CHECK(w.waits == 1 && w.waits_out == 1 && w.wait_us == 12000);
    // Disarmed: one look, no wait.
    clock.tick_waits.clear(), polls = 0;
    w.wait(12, never, clock);
    CHECK(polls == 1 && clock.tick_waits.empty() && w.waits == 1);
    // Ready once: armed again. Then ready on the 6th look: the first look and 4 more after 4 waits say no.
    polls = 0, true_after = 0;
    w.wait(12, ready, clock);
    CHECK(w.armed());
    polls = 0, true_after = 5;
    w.wait(12, ready, clock);
    CHECK(polls == 6 && clock.tick_waits.size() == 4 && w.armed());
    CHECK(w.waits == 2 && w.waits_out == 1 && w.wait_us == 16000);
    // A deadline that is not a whole millisecond away: the last wait is the rest.
    clock.tick_waits.clear(), polls = 0;
    w.wait(1, never, clock);
    CHECK(clock.tick_waits.size() == 1 && clock.tick_waits[0] == 1000);
    // 0 ms or no check: nothing asked.
    clock.tick_waits.clear(), polls = 0;
    w.wait(0, ready, clock);
    w.wait(-1, ready, clock);
    w.wait(12, nullptr, clock);
    CHECK(polls == 0 && clock.tick_waits.empty());
}

// The real wait on the mixer's tick: a notice ends it before the millisecond is over, and the waiter looks again.
std::atomic<int> g_tick_polls{0};
std::atomic<bool> g_tick_ready{false};
bool tick_ready()
{
    g_tick_polls++;
    return g_tick_ready.load();
}

class RealClock final : public audio::Clock {
public:
    audio::i64 now_us() override
    {
        return std::chrono::duration_cast<std::chrono::microseconds>(
                   std::chrono::steady_clock::now().time_since_epoch())
            .count();
    }
    void sleep_us(audio::i64 us) override { std::this_thread::sleep_for(std::chrono::microseconds(us)); }
};

void test_mixer_tick()
{
    RealClock clock;
    audio::MixerTick tick;
    audio::RenderWait w;
    g_tick_ready = false;
    g_tick_polls = 0;
    // Disarm first, as a wait that ran out does; then the next ready() arms it.
    std::thread mixer([&] {
        // Ready after about 3 ms, with a notice.
        std::this_thread::sleep_for(std::chrono::milliseconds(3));
        g_tick_ready = true;
        tick.notify();
    });
    const audio::i64 start = clock.now_us();
    w.wait(200, tick_ready, clock, tick);
    const audio::i64 took = clock.now_us() - start;
    mixer.join();
    CHECK(w.armed() && w.waits == 1 && w.waits_out == 0);
    // It ended on the notice: well before the 200 ms, and with a look at least every millisecond on the way (so not
    // more looks than the milliseconds it took, plus the two first ones).
    CHECK(took < 150 * 1000);
    CHECK(g_tick_polls.load() >= 3);
    CHECK(g_tick_polls.load() <= int(took / 1000) + 3);
    // notify_game_mixer_tick reaches the process's tick (no waiter: it only must not block).
    audio::notify_game_mixer_tick();
}

void test_device_choice()
{
    // The layout asked before the device opens (row K16).
    CHECK(audio::device_open_channels(6, 2) == 2);
    CHECK(audio::device_open_channels(6, 1) == 2);
    CHECK(audio::device_open_channels(6, 6) == 6);
    CHECK(audio::device_open_channels(6, 8) == 6);
    CHECK(audio::device_open_channels(6, 0) == 6);   // not known: as asked
    CHECK(audio::device_open_channels(6, -1) == 6);
    CHECK(audio::device_open_channels(2, 2) == 2);

    // The device by its name (row K08).
    const std::vector<audio::PlaybackDevice> devices = {{11, "Speakers"}, {12, "Headset"}, {13, "Headset"}};
    CHECK(audio::wanted_device("", devices) == audio::kDefaultPlaybackDevice);
    CHECK(audio::wanted_device("Headset", devices) == 12);
    CHECK(audio::wanted_device("Speakers", devices) == 11);
    CHECK(audio::wanted_device("Gone", devices) == audio::kDefaultPlaybackDevice);

    // The watcher: at most four times a second.
    audio::DeviceWatch watch;
    watch.opened("Headset", 12, true);
    CHECK(watch.due(1000000));
    CHECK(!watch.due(1000000 + 249999));
    CHECK(watch.due(1000000 + 250000));
    using R = audio::DeviceWatch::Reason;
    CHECK(watch.check("Headset", 12, 6) == R::none);
    CHECK(watch.check("Headset", 12, 0) == R::none);   // the device's format not known: kept
    CHECK(watch.check("Headset", 12, 2) == R::layout_changed);
    CHECK(watch.check("Headset", audio::kDefaultPlaybackDevice, 6) == R::device_gone);
    CHECK(watch.check("Speakers", 11, 6) == R::setting_changed);
    CHECK(watch.check("", audio::kDefaultPlaybackDevice, 6) == R::setting_changed);
    // Opened on the default while the chosen one was away: it comes back.
    watch.opened("Headset", audio::kDefaultPlaybackDevice, false);
    CHECK(watch.check("Headset", 12, 2) == R::device_back);
    CHECK(watch.check("Headset", audio::kDefaultPlaybackDevice, 2) == R::none);
    CHECK(watch.check("Headset", audio::kDefaultPlaybackDevice, 6) == R::layout_changed);
    CHECK(audio::DeviceWatch::line(R::device_gone, 0) == "audio: the chosen device is not there, moving the output");
    CHECK(audio::DeviceWatch::line(R::layout_changed, 2) == "audio: the device's layout changed (2 ch), reopening");
    CHECK(audio::DeviceWatch::line(R::none, 0).empty());
}

void test_priority()
{
    CHECK(audio::audio_priority_line("the mixer", audio::PriorityResult::raised, false) ==
          "audio: the mixer at high priority");
    CHECK(audio::audio_priority_line("the mixer", audio::PriorityResult::refused, false) ==
          "audio: the mixer at high priority: refused by the system, left at normal");
    CHECK(audio::audio_priority_line("the mixer", audio::PriorityResult::left, true) ==
          "audio: the mixer left at normal priority (BF_AB_AUDIO_PRIORITY=0)");
    // On a thread of its own, so this test's thread keeps its priority. Windows always raises; Linux may refuse.
    audio::PriorityResult got = audio::PriorityResult::left;
    std::thread t([&] { got = audio::raise_audio_thread_priority("a test thread"); });
    t.join();
#if defined(_WIN32)
    CHECK(got == audio::PriorityResult::raised);
#else
    CHECK(got == audio::PriorityResult::raised || got == audio::PriorityResult::refused);
#endif
}

void test_pacer()
{
    FakeClock clock;
    audio::CallbackPacer p;
    p.before_callback(0, clock);
    CHECK(clock.sleeps.empty());
    clock.now += 1000;
    p.before_callback(0, clock);
    CHECK(clock.sleeps.size() == 1 && clock.sleeps[0] == 2999);
    // The next is due 3999 after the time slept to, not after the call.
    CHECK(clock.now == 1000000 + 3999);
    p.before_callback(0, clock);
    CHECK(clock.sleeps.size() == 2 && clock.sleeps[1] == 3999);
    // Another client has its own time.
    p.before_callback(1, clock);
    CHECK(clock.sleeps.size() == 2);
    clock.now += 10000;
    p.before_callback(0, clock);
    CHECK(clock.sleeps.size() == 2);
}

bool g_ready_answer = true;
bool ready_check()
{
    return g_ready_answer;
}
audio::RenderReadyCheck current_check()
{
    return &ready_check;
}
audio::i32 current_wait()
{
    return audio::kDefaultRenderWaitMs;
}

std::string g_thread_start;
void note_thread_start(const char *what)
{
    g_thread_start = what;
}

std::vector<std::string> g_lines;
void note_log(const std::string &line)
{
    g_lines.push_back(line);
}

void test_worker()
{
    FakeMemory m;
    FakeDrivers drivers(m);
    audio::ClientSignals signals(8);
    audio::ClientTable table(m, drivers, signals);
    FakeClock clock;
    Caller caller;
    audio::Worker worker(table, signals, caller, clock);

    m.set_word(0x2000, 0x82200000);
    m.set_word(0x2004, 0xCAFE0001);
    CHECK(audio::xaudio_register_render_driver_client(m, table, 0x2000, 0x2100) == 0);
    const u32 wrapped = table.client(0).wrapped_callback_arg;

    // Eight frames ahead: eight callbacks, each with the address of the argument's word.
    for (int i = 0; i < 8; i++)
        CHECK(worker.step(12, &ready_check) == 0);
    CHECK(caller.calls.size() == 8);
    CHECK(caller.calls[0].first == 0x82200000 && caller.calls[0].second == wrapped);
    CHECK(m.word(caller.calls[0].second) == 0xCAFE0001);
    CHECK(signals.count(0) == 0);
    // The pacing between them: the first did not wait, the next seven waited 3999 each (the fake clock only
    // moves when the code sleeps).
    CHECK(clock.sleeps.size() == 7 && clock.sleeps[0] == 3999);

    // Nothing to do: the wait runs out (500 ms of real time), then the pause of 500 ms.
    clock.sleeps.clear();
    CHECK(worker.step(12, &ready_check) == -1);
    CHECK(clock.sleeps.size() == 1 && clock.sleeps[0] == 500000);

    // The device plays one frame: one more callback.
    audio::FrameQueue q;
    auto frame = make_frame([](u32, u32) { return 0.25f; });
    q.push(frame.data());
    Sink sink;
    audio::MixSettings st;
    CHECK(audio::fill_device(q, signals, 0, 2, 2048, st, sink) == 1);
    CHECK(worker.step(12, &ready_check) == 0);
    CHECK(caller.calls.size() == 9);

    // Two clients ready: the lower index first.
    m.set_word(0x2000, 0x82300000);
    CHECK(audio::xaudio_register_render_driver_client(m, table, 0x2000, 0x2104) == 0);
    signals.release(0, 1);
    CHECK(worker.step(12, &ready_check) == 0);
    CHECK(worker.step(12, &ready_check) == 1);
    CHECK(caller.calls.back().first == 0x82300000);

    // The shutdown signal: no callback, no pause.
    while (signals.try_acquire(1)) {
    }
    clock.sleeps.clear();
    signals.signal_shutdown();
    CHECK(worker.step(12, &ready_check) == -1);
    CHECK(clock.sleeps.empty());

    // The worker on a thread stops when asked, and calls the start hook first on its thread.
    worker.set_thread_start(&note_thread_start);
    std::thread t([&] { worker.run(&current_wait, &current_check); });
    worker.stop();
    t.join();
    CHECK(!worker.running());
    CHECK(g_thread_start == "the audio worker (the title's render callback)");
}

// The line every 30 s (row K04): frames, the waits for the mixer and the underruns since the last line.
void test_stats_line()
{
    CHECK(audio::Worker::stats_line(5625, 3, 4250, 1, 2) ==
          "Audio: over 30 s, 5625 frames rendered; the game's mixer waited for 3 times, 4.2 ms in all, 1 ran out; 2 "
          "underruns (silence played)");

    FakeMemory m;
    FakeDrivers drivers(m);
    audio::ClientSignals signals(64);
    audio::ClientTable table(m, drivers, signals);
    FakeClock clock;
    Caller caller;
    audio::Worker worker(table, signals, caller, clock);
    worker.set_log(&note_log);
    g_lines.clear();
    m.set_word(0x2000, 0x82200000);
    CHECK(audio::xaudio_register_render_driver_client(m, table, 0x2000, 0x2100) == 0);
    // Underruns: a device with nothing queued plays silence, one count for each period.
    const std::uint64_t before = audio::output_underruns().load();
    {
        audio::FrameQueue q;
        Sink sink;
        audio::MixSettings st;
        CHECK(audio::fill_device(q, signals, 7, 2, 3 * 256 * 2 * 4, st, sink) == 0);
    }
    CHECK(audio::output_underruns().load() == before + 3);
    // The first frame starts the count; frames are 3999 us apart (the pacing), so frame 7503 is the first one 30 s
    // or more after it, and writes the line.
    for (int i = 0; i < 7502; i++) {
        if (signals.count(0) == 0)
            signals.release(0, 64);
        worker.step(12, &ready_check);
    }
    CHECK(g_lines.empty());
    if (signals.count(0) == 0)
        signals.release(0, 1);
    worker.step(12, &ready_check);
    CHECK(g_lines.size() == 1);
    if (!g_lines.empty())
        CHECK(g_lines[0] == audio::Worker::stats_line(7503, 0, 0, 0, audio::output_underruns().load()));
    // The next line counts only the underruns that came after this one.
    const std::uint64_t said = audio::output_underruns().load();
    {
        audio::FrameQueue q;
        Sink sink;
        audio::MixSettings st;
        audio::fill_device(q, signals, 7, 2, 256 * 2 * 4, st, sink);
    }
    for (int i = 0; i < 7503 && g_lines.size() < 2; i++) {
        if (signals.count(0) == 0)
            signals.release(0, 64);
        worker.step(12, &ready_check);
    }
    CHECK(g_lines.size() == 2);
    if (g_lines.size() == 2)
        CHECK(g_lines[1] == audio::Worker::stats_line(7502, 0, 0, 0, audio::output_underruns().load() - said));
}

}  // namespace

int main()
{
    test_constants();
    test_simple_entries();
    test_clients();
    test_signals();
    test_fill();
    test_downmix_fixed();
    const int compared = compare_with_rexglue();
    test_render_wait();
    test_mixer_tick();
    test_device_choice();
    test_priority();
    test_pacer();
    test_worker();
    test_stats_line();
    std::printf("%d checks, %d failed; %d frames compared with ReXGlue\n", g_checks, g_failures, compared);
    return g_failures == 0 ? 0 : 1;
}
