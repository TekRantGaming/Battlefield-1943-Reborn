// Our sound output on devices that this test plays (played_sound.h): SDL's own code runs, with a driver of ours in the
// place of Windows' one. The game's side is a tone of 1000 Hz; a device "plays" when that tone arrives there.
//
//   played_sound_tests [seconds for each wait, 20]
#include <SDL3/SDL.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "output_system.h"
#include "played_sound.h"
#include "sdl3_device.h"

namespace audio = bf::platform::audio;
using audio::u32;

namespace {

int g_checks = 0;
int g_failures = 0;
int g_wait_ms = 20000;
std::string g_case;

void check(bool ok, const char *what, int line)
{
    g_checks++;
    if (ok)
        return;
    g_failures++;
    std::printf("FAIL %s, line %d: %s (SDL: %s)\n", g_case.c_str(), line, what, SDL_GetError());
}
#define CHECK(x) check((x), #x, __LINE__)

std::mutex g_mutex;
std::vector<std::string> g_lines;
std::string g_name;

void note_line(audio::AudioLogLevel, const std::string &line)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    g_lines.push_back(line);
}
int said(const std::string &text)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    int n = 0;
    for (const std::string &line : g_lines)
        n += line.find(text) != std::string::npos;
    return n;
}
std::string device_name()
{
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_name;
}
void choose(const std::string &name)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    g_name = name;
}

class Memory final : public audio::GuestMemory {
public:
    std::vector<audio::u8> bytes = std::vector<audio::u8>(1 << 16);
    audio::u8 *translate(u32 address) override { return bytes.data() + address; }
    u32 heap_alloc(u32) override { return 0; }
    void heap_free(u32) override {}
};

// Waits as the program's window thread does: it pumps SDL's events, where SDL finishes a device that went.
template <typename F> bool within(int ms, F done)
{
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (!done()) {
        if (std::chrono::steady_clock::now() > until)
            return false;
        SDL_PumpEvents();
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return true;
}

void device(int n, const char *name, int freq, int channels, bool there)
{
    PlayedDevice &d = played_devices[n];
    SDL_zero(d);
    SDL_strlcpy(d.name, name, sizeof d.name);
    d.freq = freq;
    d.channels = channels;
    d.frames = freq / 100;  // WASAPI's 10 ms
    SDL_SetAtomicInt(&d.there, there);
}

// The program: our output with its device, and a game that hands in a frame whenever it may.
class Game {
public:
    explicit Game(const std::string &chosen, bool force_stereo = false)
    {
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            g_lines.clear();
            g_name = chosen;
        }
        SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "played");
        device_options_.device_name = &device_name;
        device_options_.log = &note_line;
        device_ = std::make_unique<audio::Sdl3Device>(device_options_);
        options_.log = &note_line;
        options_.force_stereo = force_stereo;
        system_ = std::make_unique<audio::OutputSystem>(device_.get(), signals_, memory_, options_);
        system_->start();
        stream_ = system_->create(0);
        signals_.release(0, 8);
        thread_ = std::thread([this] { feed(); });
    }
    ~Game()
    {
        stop_ = true;
        thread_.join();
        system_->destroy(stream_);
        system_->stop();
        device_->shutdown();
        SDL_QuitSubSystem(SDL_INIT_AUDIO | SDL_INIT_EVENTS);
    }
    int frames() const { return frames_; }
    u32 channels() const { return system_->channels(); }

private:
    void feed()
    {
        while (!stop_) {
            if (!signals_.try_acquire(0)) {
                std::this_thread::sleep_for(std::chrono::microseconds(500));
                continue;
            }
            for (u32 n = 0; n < 256; n++, at_++) {
                const float v = 0.25f * float(std::sin(double(at_ % 48) * 2.0 * 3.14159265358979 / 48.0));  // 1000 Hz
                std::uint32_t bits;
                std::memcpy(&bits, &v, 4);
                for (u32 c = 0; c < 6; c++)
                    audio::store_be32(memory_.translate((c * 256 + n) * 4), c < 2 ? bits : 0);
            }
            stream_->submit(0);
            frames_++;
        }
    }

    Memory memory_;
    audio::ClientSignals signals_{8};
    audio::Sdl3Device::Options device_options_;
    audio::OutputSystem::Options options_;
    std::unique_ptr<audio::Sdl3Device> device_;
    std::unique_ptr<audio::OutputSystem> system_;
    audio::Driver *stream_ = nullptr;
    std::thread thread_;
    std::atomic<bool> stop_{false};
    std::atomic<int> frames_{0};
    std::uint64_t at_ = 0;
};

// The tone arrives at the device, as long as `buffers` buffers and with its 1000 Hz.
bool plays(int n, int buffers = 30)
{
    PlayedDevice &d = played_devices[n];
    SDL_SetAtomicInt(&d.sounding, 0);
    SDL_SetAtomicInt(&d.turns, 0);
    SDL_SetAtomicInt(&d.played, 0);
    if (!within(g_wait_ms, [&] { return SDL_GetAtomicInt(&d.sounding) >= buffers; }))
        return false;
    const double seconds = double(SDL_GetAtomicInt(&d.played)) / d.freq;
    const double hz = SDL_GetAtomicInt(&d.turns) / seconds;
    if (hz > 900.0 && hz < 1100.0)
        return true;
    // Silence between the game's late frames makes turns of its own on a busy PC: once more, longer.
    SDL_SetAtomicInt(&d.turns, 0);
    SDL_SetAtomicInt(&d.played, 0);
    SDL_SetAtomicInt(&d.sounding, 0);
    within(g_wait_ms, [&] { return SDL_GetAtomicInt(&d.sounding) >= 100; });
    const double again = SDL_GetAtomicInt(&d.turns) / (double(SDL_GetAtomicInt(&d.played)) / d.freq);
    if (again > 900.0 && again < 1100.0)
        return true;
    std::printf("  %s: the tone has %.0f Hz\n", d.name, again);
    return false;
}

void begin(const char *name)
{
    g_case = name;
    played_default = -1;
    for (int n = 0; n < PLAYED_MOST; n++)
        device(n, "-", 48000, 2, false);
}

// Every rate and layout a player's device can have: the stream opens, the game is told the right layout, the tone
// arrives with its pitch.
void test_formats()
{
    static const struct { int freq, channels; u32 told; } kFormats[] = {
        {48000, 2, 2}, {44100, 2, 2}, {96000, 2, 2}, {192000, 2, 2}, {384000, 2, 2}, {16000, 1, 2}, {8000, 1, 2},
        {48000, 6, 6}, {48000, 8, 6}, {96000, 8, 6}, {44100, 4, 6}, {48000, 1, 2},
    };
    for (const auto &f : kFormats) {
        begin("a device's format");
        device(0, "Speakers", f.freq, f.channels, true);
        played_default = 0;
        Game game("");
        const bool good = game.channels() == f.told && plays(0);
        std::printf("format %6d Hz %d ch: the game hears of %u channels, %s\n", f.freq, f.channels, game.channels(),
                    good ? "plays" : "DOES NOT PLAY");
        CHECK(good);
    }
}

// No device at all: the game's frames are taken all the same, at the right speed; one plugged in later plays.
void test_none()
{
    begin("no device");
    Game game("");
    CHECK(said("the audio device did not open"));
    const int before = game.frames();
    const auto from = std::chrono::steady_clock::now();
    CHECK(within(g_wait_ms, [&] { return game.frames() - before >= 375; }));  // two seconds of sound
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - from).count();
    std::printf("no device: 2.00 s of the game's sound taken in %.2f s\n", seconds);
    CHECK(seconds > 1.8);
    device(0, "Headset", 48000, 2, false);
    played_plug(0, 0);
    CHECK(plays(0));
    CHECK(said("the audio device opened") == 1);
}

// The default device goes while the game plays on it: Windows names another one, or none until one comes back.
void test_default_goes()
{
    begin("the default goes, another takes its place");
    device(0, "Headset", 48000, 2, true);
    device(1, "Speakers", 44100, 2, true);
    played_default = 0;
    {
        Game game("");
        CHECK(plays(0));
        played_unplug(0, 1);
        CHECK(plays(1));
        played_plug(0, 0);
        CHECK(plays(0));
    }
    begin("the default goes, another with more channels takes its place");
    device(0, "Headset", 48000, 2, true);
    device(1, "Receiver", 48000, 6, true);
    played_default = 0;
    {
        Game game("");
        CHECK(game.channels() == 2);
        played_set_default(1);
        CHECK(plays(1));
        CHECK(within(g_wait_ms, [&] { return game.channels() == 6; }));
        CHECK(plays(1));
        played_set_default(0);
        CHECK(within(g_wait_ms, [&] { return game.channels() == 2; }));
        CHECK(plays(0));
    }
    begin("the only device goes and comes back");
    device(0, "Headset", 48000, 2, true);
    played_default = 0;
    {
        Game game("");
        CHECK(plays(0));
        played_unplug(0, -1);
        const int before = game.frames();
        CHECK(within(g_wait_ms, [&] { return game.frames() - before >= 375; }));  // the game goes on
        played_plug(0, 0);
        CHECK(plays(0));
    }
}

// The device chosen in the menu: absent at the start, gone in the middle, back again.
void test_chosen()
{
    begin("the chosen device goes and comes back");
    device(0, "Speakers", 48000, 2, true);
    device(1, "Headset", 48000, 2, false);
    played_default = 0;
    Game game("Headset");
    CHECK(plays(0));
    played_plug(1, -1);
    CHECK(plays(1));
    played_unplug(1, -1);
    CHECK(plays(0));
    played_plug(1, -1);
    CHECK(plays(1));
    choose("");
    CHECK(plays(0));
    choose("no such device");
    CHECK(plays(0));
}

// How long nothing plays when a chosen headset is pulled out: the best of three, for the PC may be busy.
void test_gap()
{
    begin("the gap after a headset was pulled out");
    device(0, "Speakers", 48000, 2, true);
    device(1, "Headset", 48000, 2, true);
    played_default = 0;
    Game game("Headset");
    double best = 1e9;
    for (int n = 0; n < 3; n++) {
        CHECK(plays(1));
        within(2500, [] { return false; });  // it plays for a while, as a player's does
        SDL_SetAtomicInt(&played_devices[0].sounding, 0);
        const Uint64 from = SDL_GetTicksNS();
        played_unplug(1, -1);
        CHECK(within(g_wait_ms, [] { return SDL_GetAtomicInt(&played_devices[0].sounding) > 0; }));
        best = std::min(best, double(SDL_GetTicksNS() - from) / 1e6);
        played_plug(1, -1);
    }
    std::printf("a headset pulled out: the speakers play after %.0f ms\n", best);
    CHECK(best < 700.0);
}

// A headset without a cable that is there two seconds before it opens.
void test_slow()
{
    begin("a headset that needs time");
    device(0, "Speakers", 48000, 2, true);
    device(1, "Headset", 48000, 2, false);
    played_default = 0;
    Game game("Headset");
    CHECK(plays(0));
    SDL_SetAtomicInt(&played_devices[1].refuses, 1);
    played_plug(1, -1);
    within(2000, [] { return false; });
    CHECK(SDL_GetAtomicInt(&played_devices[1].refused) >= 1);
    SDL_SetAtomicInt(&played_devices[1].refuses, 0);
    CHECK(plays(1));
    CHECK(SDL_GetAtomicInt(&played_devices[0].closes) == 2);  // for the first look at it, and for the headset
}

// Stereo by the player's wish on a surround device.
void test_forced_stereo()
{
    begin("stereo forced on a surround device");
    device(0, "Receiver", 48000, 6, true);
    played_default = 0;
    Game game("", true);
    CHECK(game.channels() == 2 && plays(0));
    within(3000, [] { return false; });
    CHECK(SDL_GetAtomicInt(&played_devices[0].closes) == 0);
}

// The chosen device is there and does not open, because another program holds it for itself: the default plays without
// a pause, and the chosen one takes over when the other program lets it go.
void test_refused()
{
    begin("the chosen device is held by another program");
    device(0, "Speakers", 48000, 2, true);
    device(1, "Headset", 48000, 2, true);
    SDL_SetAtomicInt(&played_devices[1].refuses, 1);
    played_default = 0;
    Game game("Headset");
    CHECK(plays(0));
    const int closes = SDL_GetAtomicInt(&played_devices[0].closes);
    const int buffers = SDL_GetAtomicInt(&played_devices[0].sounding);
    const Uint64 from = SDL_GetTicksNS();
    within(6000, [] { return false; });
    const double seconds = double(SDL_GetTicksNS() - from) / 1e9;
    const int closed = SDL_GetAtomicInt(&played_devices[0].closes) - closes;
    const int sounded = SDL_GetAtomicInt(&played_devices[0].sounding) - buffers;
    std::printf("a refused device: in %.1f s the default was closed %d times and played %.1f s of sound, the chosen "
                "one was asked %d times\n",
                seconds, closed, sounded / 100.0, SDL_GetAtomicInt(&played_devices[1].refused));
    CHECK(closed == 0);
    CHECK(sounded > 100 * seconds / 2);
    CHECK(said("did not open") == 1);
    SDL_SetAtomicInt(&played_devices[1].refuses, 0);
    CHECK(plays(1));
}

}  // namespace

int main(int argc, char **argv)
{
    if (argc > 1)
        g_wait_ms = std::atoi(argv[1]) * 1000;
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    test_formats();
    test_none();
    test_default_goes();
    test_chosen();
    test_gap();
    test_slow();
    test_forced_stereo();
    test_refused();
    std::printf("played sound devices: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
