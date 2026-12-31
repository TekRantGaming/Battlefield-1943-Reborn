// A piece of music out of a WAV file (bf/reborn/media/tune.h).
#include "bf/reborn/media/tune.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <deque>
#include <fstream>
#include <mutex>
#include <thread>
#include <vector>

#include <rex/logging.h>

#include "bf/reborn/media/sound_out.h"

namespace bf::reborn::media
{

struct Tune::Player
{
    mutable std::mutex mutex;
    bool closing = false, wants = true, over = false;
    double jump = -1, base = 0, length = 0;
    float gain = 1;
    std::shared_ptr<SoundOut> sound;
    std::deque<std::pair<double, float>> levels; // how loud each twentieth of a second is, from when on

    double now() const { return jump >= 0 ? jump : sound ? std::min(base + sound->heard(), length) : 0; }
    void run(std::filesystem::path file);
};

void Tune::Player::run(std::filesystem::path file)
{
    // Our own files: 16 bits, one or two sides, the sound behind a head of 44 bytes or a little more.
    std::ifstream f(file, std::ios::binary);
    std::uint8_t head[44] = {};
    f.read(reinterpret_cast<char *>(head), sizeof(head));
    const auto word = [&](std::size_t at, int n) {
        std::uint32_t v = 0;
        for (int i = 0; i < n; ++i)
            v |= std::uint32_t(head[at + std::size_t(i)]) << (8 * i);
        return v;
    };
    const int channels = int(word(22, 2)), rate = int(word(24, 4));
    std::error_code error;
    const std::uintmax_t size = std::filesystem::file_size(file, error);
    if (!f || std::memcmp(head, "RIFF", 4) != 0 || word(34, 2) != 16 || channels < 1 || channels > 2 || rate < 8000 || size <= 44)
    {
        REXLOG_WARN("BF extras: the music file is not one of ours");
        const std::lock_guard lock(mutex);
        over = true;
        return;
    }
    const std::uint64_t pairs = (size - 44) / std::uint64_t(channels * 2);
    {
        auto made = std::make_shared<SoundOut>(rate);
        const std::lock_guard lock(mutex);
        length = double(pairs) / rate;
        made->gain(gain), made->flow(false);
        sound = std::move(made);
    }
    REXLOG_INFO("BF extras: music of {:.0f} s", length);
    std::uint64_t next = 0;
    std::vector<std::int16_t> block;
    std::vector<float> both;
    for (;;)
    {
        bool wait = false;
        {
            const std::lock_guard lock(mutex);
            if (closing)
                break;
            if (jump >= 0)
            {
                next = std::min(pairs, std::uint64_t(jump * rate));
                f.clear();
                f.seekg(std::streamoff(44 + next * std::uint64_t(channels * 2)));
                sound->flow(false), sound->clear();
                base = double(next) / rate, jump = -1, over = false;
                levels.clear();
            }
            sound->heard();
            const double stored = sound->stored();
            over = next >= pairs && stored < 0.02;
            sound->flow(wants && (stored > 0.1 || next >= pairs));
            wait = stored > 0.8 || next >= pairs;
        }
        if (wait)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            continue;
        }
        const std::size_t count = std::size_t(std::min<std::uint64_t>(pairs - next, std::uint64_t(rate / 20)));
        block.resize(count * std::size_t(channels)), both.resize(count * 2);
        f.read(reinterpret_cast<char *>(block.data()), std::streamsize(block.size() * 2));
        double sum = 0;
        for (std::size_t i = 0; i < count; ++i)
        {
            both[i * 2] = float(block[i * std::size_t(channels)]) / 32768.0f;
            both[i * 2 + 1] = float(block[i * std::size_t(channels) + std::size_t(channels - 1)]) / 32768.0f;
            sum += both[i * 2] * both[i * 2];
        }
        sound->push(both.data(), count);
        const std::lock_guard lock(mutex);
        if (jump < 0)
            levels.emplace_back(double(next) / rate, float(std::sqrt(sum / double(std::max<std::size_t>(1, count)))));
        next += count;
    }
    sound->gain(0);
    for (int i = 0; i < 30 && !sound->silent(); ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
}

Tune::Tune(const std::filesystem::path &file) : player_(std::make_shared<Player>())
{
    std::thread([keep = player_, file] { keep->run(file); }).detach();
}
Tune::~Tune()
{
    const std::lock_guard lock(player_->mutex);
    player_->closing = true;
}
void Tune::play(bool on)
{
    const std::lock_guard lock(player_->mutex);
    if (on && player_->over)
        player_->jump = 0;
    player_->wants = on;
    if (player_->sound && !on)
        player_->sound->flow(false);
}
bool Tune::playing() const
{
    const std::lock_guard lock(player_->mutex);
    return player_->wants && !player_->over;
}
void Tune::seek(double seconds)
{
    const std::lock_guard lock(player_->mutex);
    player_->jump = std::clamp(seconds, 0.0, std::max(0.0, player_->length - 0.1));
}
void Tune::volume(float gain)
{
    const std::lock_guard lock(player_->mutex);
    player_->gain = gain;
    if (player_->sound && !player_->closing)
        player_->sound->gain(gain);
}
double Tune::at() const
{
    const std::lock_guard lock(player_->mutex);
    return player_->now();
}
double Tune::length() const
{
    const std::lock_guard lock(player_->mutex);
    return player_->length;
}
bool Tune::over() const
{
    const std::lock_guard lock(player_->mutex);
    return player_->over;
}
float Tune::level() const
{
    const std::lock_guard lock(player_->mutex);
    if (!player_->wants)
        return 0;
    const double now = player_->now();
    while (player_->levels.size() > 1 && player_->levels[1].first <= now)
        player_->levels.pop_front();
    return player_->levels.empty() ? 0 : std::min(1.0f, player_->levels.front().second * 3);
}

} // namespace bf::reborn::media
