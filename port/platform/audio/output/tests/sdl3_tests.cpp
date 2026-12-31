// Host tests of our SDL3 device (sdl3_device.h) with the SDL3 of Reborn's own build, on SDL's test drivers "dummy"
// (a device that plays nothing) and "disk" (one that writes to a file), so no sound card is needed or heard.
//
//   sdl3_tests <folder for its files>
#include <SDL3/SDL.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "output_system.h"
#include "sdl3_device.h"

namespace audio = bf::platform::audio;
using audio::u32;

namespace {

int g_checks = 0;
int g_failures = 0;

void check(bool ok, const char *what, int line)
{
    g_checks++;
    if (!ok) {
        g_failures++;
        std::printf("FAIL line %d: %s (SDL: %s)\n", line, what, SDL_GetError());
    }
}

#define CHECK(x) check((x), #x, __LINE__)

std::mutex g_mutex;
std::vector<std::string> g_lines;
void note_line(audio::AudioLogLevel, const std::string &line)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    g_lines.push_back(line);
}
bool said(const std::string &text)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    for (const std::string &line : g_lines)
        if (line.find(text) != std::string::npos)
            return true;
    return false;
}

std::string g_name;
std::string device_name()
{
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_name;
}
void set_device_name(const std::string &name)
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

template <typename F> bool within(int ms, F done)
{
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (!done()) {
        if (std::chrono::steady_clock::now() > until)
            return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return true;
}

// Sample n of the stream, the same on every channel, small enough to pass the folds without a clamp.
float value(u32 n)
{
    return float(n % 4096) / 8192.0f;
}

std::vector<float> read_floats(const std::string &path)
{
    std::vector<float> out;
    size_t bytes = 0;
    if (void *data = SDL_LoadFile(path.c_str(), &bytes)) {
        out.resize(bytes / 4);
        std::memcpy(out.data(), data, out.size() * 4);
        SDL_free(data);
    }
    return out;
}

// The whole way on SDL's dummy device: the frames the game submits are the samples that go to the device, in order and
// whole, as the REX_APU_DEVICE_OUT file has them.
void test_dummy(const std::string &folder)
{
    const std::string prefix = folder + "/device_out";
    SDL_setenv_unsafe("REX_APU_DEVICE_OUT", prefix.c_str(), 1);
    SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy");
    Memory memory;
    audio::ClientSignals signals(8);
    audio::Sdl3Device::Options device_options;
    device_options.device_name = &device_name;
    device_options.log = &note_line;
    audio::Sdl3Device device(device_options);
    audio::OutputSystem::Options options;
    options.log = &note_line;
    audio::OutputSystem system(&device, signals, memory, options);
    system.start();
    const u32 channels = system.channels();
    CHECK(channels == 2 || channels == 6);
    CHECK(said("audio endpoint '"));
    CHECK(said("(system default)"));
    const char *driver = SDL_GetCurrentAudioDriver();
    CHECK(driver && std::string(driver) == "dummy");

    audio::Driver *stream = system.create(0);
    signals.release(0, 8);
    u32 submitted = 0;
    const u32 want = 200;
    const auto began = std::chrono::steady_clock::now();
    CHECK(within(5000, [&] {
        while (submitted < want && signals.try_acquire(0)) {
            for (u32 n = 0; n < 256; n++) {
                const float v = value(submitted * 256 + n);
                std::uint32_t bits;
                std::memcpy(&bits, &v, 4);
                for (u32 c = 0; c < 6; c++)
                    audio::store_be32(memory.translate((c * 256 + n) * 4), c < 2 ? bits : 0);
            }
            stream->submit(0);
            submitted++;
        }
        return submitted == want && system.stats().queued_frames == 0;
    }));
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
    system.stop();
    device.shutdown();

    std::string path;
    for (const std::string &line : g_lines) {
        const size_t end = line.find(".f32");
        if (line.rfind("audio device out: ", 0) == 0 && end != std::string::npos)
            path = line.substr(18, end + 4 - 18);
    }
    CHECK(!path.empty());
    const std::vector<float> out = read_floats(path);
    // The frames start after some silence and may have holes of whole periods where this test's thread was late.
    const float scale = channels == 2 ? 0.58578644f : 1.0f;
    u32 found = 0, wrong = 0;
    for (size_t period = 0; (period + 1) * 256 * channels <= out.size(); period++) {
        const float *p = &out[period * 256 * channels];
        if (p[5 * channels] == 0.0f)
            continue;  // silence: sample 5 of every frame of ours is above 0
        for (u32 n = 0; n < 256; n++) {
            const float expect = value(found * 256 + n) * scale;
            wrong += p[n * channels] != expect || p[n * channels + 1] != expect;
        }
        found++;
    }
    CHECK(found == want);
    CHECK(wrong == 0);
    std::printf("sdl3 device: dummy driver, %u channels, %u frames in %.2f s, all of them at the device in order: "
                "%u found, %u samples wrong\n",
                channels, want, seconds, found, wrong);
    SDL_RemovePath(path.c_str());
}

// The choice of the device by its name, and the watcher.
void test_choice()
{
    SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy");
    g_lines.clear();
    set_device_name("no such device");
    Memory memory;
    audio::ClientSignals signals(8);
    audio::Sdl3Device::Options device_options;
    device_options.device_name = &device_name;
    device_options.log = &note_line;
    audio::Sdl3Device device(device_options);
    audio::OutputSystem::Options options;
    options.log = &note_line;
    audio::OutputSystem system(&device, signals, memory, options);
    system.start();
    CHECK(said("(system default)"));  // the default plays while no device has the name
    int count = 0;
    SDL_AudioDeviceID *devices = SDL_GetAudioPlaybackDevices(&count);
    CHECK(count >= 1);
    const std::string real = count ? SDL_GetAudioDeviceName(devices[0]) : "";
    SDL_free(devices);
    set_device_name(real);
    CHECK(within(3000, [] { return said("audio: the setting changed, moving the output"); }));
    CHECK(within(3000, [&] { return said("audio endpoint '" + real + "': "); }));
    set_device_name("gone again");
    CHECK(within(3000, [&] {
        std::lock_guard<std::mutex> lock(g_mutex);
        int n = 0;
        for (const std::string &line : g_lines)
            n += line == "audio: the setting changed, moving the output";
        return n == 2;
    }));
    system.stop();
    device.shutdown();
}

// A driver that does not exist: no device, but the system runs.
void test_no_driver()
{
    SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "there is no such driver");
    g_lines.clear();
    set_device_name("");
    Memory memory;
    audio::ClientSignals signals(8);
    audio::Sdl3Device::Options device_options;
    device_options.log = &note_line;
    audio::Sdl3Device device(device_options);
    audio::OutputSystem::Options options;
    options.log = &note_line;
    audio::OutputSystem system(&device, signals, memory, options);
    system.start();
    CHECK(said("the audio device did not open, SDL_InitSubSystem(SDL_INIT_AUDIO) failed: "));
    audio::Driver *stream = system.create(0);
    stream->submit(0);
    CHECK(within(1000, [&] { return signals.count(0) == 1; }));
    // The driver is there again: the next try opens it.
    SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy");
    CHECK(within(4000, [] { return said("the audio device opened"); }));
    system.stop();
    device.shutdown();
}

}  // namespace

int main(int argc, char **argv)
{
    const std::string folder = argc > 1 ? argv[1] : ".";
    test_dummy(folder);
    test_choice();
    test_no_driver();
    std::printf("sdl3 device tests: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
