// Where the sound of a film or a piece of music goes (bf/reborn/media/sound_out.h).
#include "bf/reborn/media/sound_out.h"

#include <algorithm>
#include <chrono>
#include <mutex>
#include <vector>

#include <SDL3/SDL.h>

#include "audio_devices.h"

namespace bf::reborn::media
{
namespace
{
using Clock = std::chrono::steady_clock;
}

struct SoundOut::Store
{
    mutable std::mutex mutex;
    std::vector<float> samples; // a ring of a fixed size, two for each pair
    std::size_t read = 0, held = 0;
    int rate = 48000;
    std::uint64_t played = 0, step = 0; // pairs
    Clock::time_point at{};
    bool flows = false;
    float gain = 0, want = 1;
    SDL_AudioStream *stream = nullptr;

    // The next `pairs` of them into `out` (null: they are only counted). Silence where there are none.
    void next(float *out, std::size_t pairs)
    {
        const std::lock_guard lock(mutex);
        const std::size_t all = samples.size() / 2, take = flows || gain > 0.001f ? std::min(pairs, held) : 0; // it fades before it stands
        const float slow = 1.0f / (0.1f * float(rate));
        for (std::size_t i = 0; i < pairs; ++i)
        {
            const float to = flows ? want : 0.0f;
            gain += std::clamp(to - gain, -slow, slow);
            if (!out)
                continue;
            const bool have = i < take;
            const std::size_t from = have ? (read + i) % all * 2 : 0;
            out[i * 2] = have ? samples[from] * gain : 0;
            out[i * 2 + 1] = have ? samples[from + 1] * gain : 0;
        }
        if (all)
            read = (read + take) % all;
        held -= take;
        played += take;
        step = take;
        at = Clock::now();
    }

    static void SDLCALL give(void *user, SDL_AudioStream *stream, int more, int)
    {
        auto &store = *static_cast<Store *>(user);
        float block[1024];
        while (more > 0)
        {
            const int bytes = std::min<int>(more, sizeof(block));
            store.next(block, std::size_t(bytes) / 8);
            SDL_PutAudioStreamData(stream, block, bytes / 8 * 8);
            more -= std::max(bytes, 8);
        }
    }
};

SoundOut::SoundOut(int rate) : store_(std::make_shared<Store>())
{
    store_->rate = std::clamp(rate, 8000, 192000);
    store_->samples.resize(std::size_t(store_->rate) * 2 * 4); // four seconds
    store_->at = Clock::now();
    const SDL_AudioSpec spec{SDL_AUDIO_F32, 2, store_->rate};
    store_->stream = bf1943::audio_devices::OpenStream(bf1943::audio_devices::Role::kGame, spec, Store::give, store_.get(), "extras");
}

SoundOut::~SoundOut()
{
    if (store_->stream)
        bf1943::audio_devices::CloseStream(store_->stream);
}

void SoundOut::push(const float *samples, std::size_t pairs)
{
    const std::lock_guard lock(store_->mutex);
    Store &s = *store_;
    const std::size_t all = s.samples.size() / 2;
    pairs = std::min(pairs, all - s.held);
    for (std::size_t i = 0; i < pairs; ++i)
    {
        const std::size_t to = (s.read + s.held + i) % all * 2;
        s.samples[to] = samples[i * 2], s.samples[to + 1] = samples[i * 2 + 1];
    }
    s.held += pairs;
}

void SoundOut::clear()
{
    const std::lock_guard lock(store_->mutex);
    store_->read = store_->held = 0;
    store_->played = store_->step = 0;
    store_->gain = 0;
}

double SoundOut::stored() const
{
    const std::lock_guard lock(store_->mutex);
    return double(store_->held) / store_->rate;
}

double SoundOut::heard() const
{
    double since = 0;
    const bool bare = !store_->stream;
    {
        const std::lock_guard lock(store_->mutex);
        since = std::chrono::duration<double>(Clock::now() - store_->at).count();
    }
    // No device: the time itself plays it, so that a film goes on for somebody without a sound card.
    if (bare && since > 0.005)
        store_->next(nullptr, std::size_t(since * store_->rate)), since = 0;
    const std::lock_guard lock(store_->mutex);
    const double step = bare ? 0 : double(store_->step) / store_->rate;
    return double(store_->played) / store_->rate - step + (store_->flows ? std::min(since, step) : step);
}

void SoundOut::flow(bool on)
{
    const std::lock_guard lock(store_->mutex);
    if (on && !store_->flows)
        store_->at = Clock::now();
    store_->flows = on;
}

void SoundOut::gain(float gain)
{
    const std::lock_guard lock(store_->mutex);
    store_->want = gain;
}

bool SoundOut::silent() const
{
    const std::lock_guard lock(store_->mutex);
    return store_->want <= 0 && (store_->gain <= 0.001f || !store_->stream || !store_->flows);
}

} // namespace bf::reborn::media
