// A film from the web, played inside our own picture (bf/reborn/media/film.h).
#include "bf/reborn/media/film.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <optional>
#include <thread>

#include <rex/logging.h>

#include "bf/reborn/media/decoders.h"
#include "bf/reborn/media/mp4.h"
#include "bf/reborn/media/sound_out.h"
#include "bf/reborn/media/web_file.h"

namespace bf::reborn::media
{
namespace
{
constexpr std::size_t kPictures = 10; // finished ones that wait: 10 of 1280 x 720 are 37 MB
constexpr double kSound = 1.0;        // seconds of it that wait
}

struct Film::Player
{
    struct Picture
    {
        std::vector<std::uint8_t> rgba;
        int width = 0, height = 0;
        double show = 0;
    };

    explicit Player(const std::string &from) : file(from) {}

    WebFile file;
    mutable std::mutex mutex;
    std::condition_variable changed;

    // Under the mutex.
    bool closing = false, wants = true, flows = false, all_read = false, first = true;
    State state = State::kOpening;
    Why why = Why::kNone;
    std::optional<double> jump;
    double base = 0;         // where the clock's zero is in the film
    double last = 0;         // the last place that was known, while there is no clock
    double length = 0, aspect = 0;
    double bytes_a_second = 0;
    std::uint64_t reads_at = 0;
    float gain = 1;
    unsigned handed = 0;
    std::deque<Picture> due;
    std::vector<std::vector<std::uint8_t>> spare;
    std::shared_ptr<SoundOut> sound;

    double now() const // with the mutex
    {
        if (jump)
            return *jump;
        return sound ? std::min(base + sound->heard(), length > 0 ? length : 1e9) : last;
    }

    void fail(Why reason, const std::string &words)
    {
        REXLOG_WARN("BF extras: the film does not play: {}", words);
        const std::lock_guard lock(mutex);
        last = now();
        state = State::kFailed, why = reason;
        if (sound)
            sound->flow(false);
    }

    bool closed() const
    {
        const std::lock_guard lock(mutex);
        return closing;
    }

    void run();
};

void Film::Player::run()
{
    Mp4 film;
    const auto read = [this](std::uint64_t at, void *to, std::size_t size) { return file.read(at, to, size); };
    if (!read_mp4(read, film))
    {
        if (closed())
            return;
        return file.failed() ? fail(Why::kNoAnswer, "its file does not answer") : fail(Why::kNotAFilm, "its file is of another kind");
    }
    std::string words;
    const auto pictures = picture_decoder(film.picture.width, film.picture.height, words);
    if (!pictures)
        return fail(Why::kNoDecoder, words);
    std::unique_ptr<SoundDecoder> sounds;
    if (!film.sound.samples.empty() && !(sounds = sound_decoder(film.sound.rate, film.sound.channels, words)))
        return fail(Why::kNoDecoder, words);
    {
        const std::lock_guard lock(mutex);
        length = film.seconds, aspect = film.picture.aspect;
        std::uint64_t all = 0;
        for (const Mp4Sample &s : film.picture.samples)
            all += s.size;
        for (const Mp4Sample &s : film.sound.samples)
            all += s.size;
        bytes_a_second = length > 1 ? double(all) / length : 0;
        if (!jump)
            jump = 0;
        if (*jump > length - 1)
            jump = 0;
        state = State::kWaiting;
    }
    REXLOG_INFO("BF extras: a film of {:.0f} s, {} x {}, {}", film.seconds, film.picture.width, film.picture.height,
                film.sound.samples.empty() ? "without sound" : "with sound");

    std::vector<std::uint8_t> bytes, packet;
    std::size_t p = 0, s = 0; // the next picture, the next piece of sound
    double from = 0;          // nothing before it is shown or heard
    bool drained = false;
    double silence = 0; // of a film without sound: how much was put
    int rate = film.sound.rate;
    const double frame = film.picture.samples.size() > 1 ? film.seconds / double(film.picture.samples.size()) : 0.033;

    const auto take_picture = [&](const RawPicture &raw) {
        if (raw.show < from - frame * 0.6)
            return;
        Picture made;
        {
            const std::lock_guard lock(mutex);
            if (flows && !due.empty() && raw.show < now() - 0.12)
                return; // too late, and the next one is there: nobody will see it
            if (!spare.empty())
                made.rgba = std::move(spare.back()), spare.pop_back();
        }
        made.width = raw.width, made.height = raw.height, made.show = raw.show;
        made.rgba.resize(std::size_t(raw.width) * std::size_t(raw.height) * 4);
        to_rgba(raw, made.rgba.data());
        const std::lock_guard lock(mutex);
        due.push_back(std::move(made));
    };
    const auto out = [&](int wanted) -> SoundOut & {
        if (!sound || rate != wanted)
        {
            auto made = std::make_shared<SoundOut>(rate = wanted);
            const std::lock_guard lock(mutex);
            made->gain(gain), made->flow(false);
            sound = std::move(made);
        }
        return *sound;
    };

    for (;;)
    {
        double have_sound = 0;
        std::size_t have_pictures = 0;
        bool pictures_wait = false;
        {
            std::unique_lock lock(mutex);
            if (closing)
                break;
            if (jump)
            {
                const double to = std::clamp(*jump, 0.0, std::max(0.0, film.seconds - 0.2));
                jump.reset();
                pictures->clear();
                if (sounds)
                    sounds->clear();
                p = picture_before(film.picture, to), s = sound_at(film.sound, to);
                from = base = to, silence = 0, drained = all_read = false, first = true, flows = false;
                for (Picture &old : due)
                    spare.push_back(std::move(old.rgba));
                due.clear();
                if (sound)
                    sound->flow(false), sound->clear();
                state = State::kWaiting;
            }
            if (sound)
                sound->heard(); // without a device its time goes on by this
            have_sound = sound ? sound->stored() : 0, have_pictures = due.size();
            const bool sound_over = sounds ? s >= film.sound.samples.size() : silence >= film.seconds - from;
            all_read = drained && sound_over;
            // It begins, or goes on after a stop, when enough is there.
            if (!flows && ((have_sound > 0.4 || sound_over) && (have_pictures >= 4 || drained)))
                flows = true;
            else if (flows && have_sound < 0.02 && !sound_over)
                flows = false;
            if (sound)
                sound->flow(flows && wants);
            if (all_read && due.size() <= 1 && have_sound < 0.02)
                state = State::kEnded;
            else
                state = !wants ? State::kPaused : flows ? State::kPlaying : State::kWaiting;
            // Its sound may be shorter than its pictures: silence is the clock then.
            pictures_wait = !drained || have_pictures > 1;
            const bool full_sound = have_sound >= kSound || (sound_over && (have_sound > 0.5 || !pictures_wait));
            const bool full_pictures = have_pictures >= kPictures || drained;
            if (full_sound && full_pictures)
            {
                changed.wait_for(lock, std::chrono::milliseconds(8), [&] { return closing || jump; });
                continue;
            }
        }
        // Whichever is due first, so that the file is read in one direction.
        const bool sound_left = sounds && s < film.sound.samples.size() && have_sound < kSound;
        const bool pictures_left = !drained && have_pictures < kPictures;
        const double sound_due = sound_left ? film.sound.samples[s].decode : 1e9;
        const double picture_due = pictures_left ? (p < film.picture.samples.size() ? film.picture.samples[p].decode : 1e8) : 1e9;
        if (pictures_wait && have_sound < 0.5 && (!sounds || s >= film.sound.samples.size()))
        {
            static constexpr float kNothing[2048] = {};
            out(sound ? rate : 48000).push(kNothing, 1024), silence += 1024.0 / rate;
        }
        if (sound_left && sound_due <= picture_due)
        {
            const Mp4Sample &sample = film.sound.samples[s++];
            bytes.resize(sample.size);
            if (!sample.size)
                continue;
            if (!file.read(sample.at, bytes.data(), bytes.size()))
            {
                if (closed())
                    break;
                return fail(Why::kNoAnswer, "the connection ended");
            }
            sound_packet(film.sound, bytes.data(), bytes.size(), packet);
            sounds->put(packet, [&](const float *data, std::size_t pairs, int made_rate) {
                SoundOut &to = out(made_rate);
                // The piece in which it begins is cut, so that the clock's zero is the place that was asked for.
                const double early = to.stored() <= 0 && to.heard() <= 0 ? from - sample.show : 0;
                const std::size_t skip = early > 0 ? std::min(pairs, std::size_t(early * made_rate)) : 0;
                to.push(data + skip * 2, pairs - skip);
            });
        }
        else if (pictures_left)
        {
            if (p >= film.picture.samples.size())
            {
                pictures->rest(take_picture), drained = true;
                continue;
            }
            const Mp4Sample &sample = film.picture.samples[p++];
            bytes.resize(sample.size);
            if (!sample.size)
                continue;
            if (!file.read(sample.at, bytes.data(), bytes.size()))
            {
                if (closed())
                    break;
                return fail(Why::kNoAnswer, "the connection ended");
            }
            {
                const std::lock_guard lock(mutex);
                reads_at = sample.at;
            }
            picture_packet(film.picture, sample, bytes.data(), packet);
            pictures->put(packet, sample.show, take_picture);
        }
    }
    // It was closed: the sound goes softly.
    if (sound)
    {
        sound->gain(0);
        for (int i = 0; i < 30 && !sound->silent(); ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        const std::lock_guard lock(mutex);
        sound.reset();
    }
}

Film::Film(std::string url, double from) : player_(std::make_shared<Player>(url))
{
    REXLOG_INFO("BF extras: the film {} from {:.0f} s", url, from);
    player_->jump = std::max(0.0, from);
    std::thread([keep = player_] { keep->run(); }).detach();
}

Film::~Film()
{
    {
        const std::lock_guard lock(player_->mutex);
        player_->closing = true;
        if (player_->sound)
            player_->sound->gain(0);
        player_->changed.notify_all();
    }
    player_->file.stop();
    REXLOG_INFO("BF extras: the film is closed at {:.1f} s, {} pictures shown", at(), shown());
}

void Film::play(bool on)
{
    const std::lock_guard lock(player_->mutex);
    player_->wants = on;
    if (player_->sound)
        player_->sound->flow(on && player_->flows);
    if (on && player_->state == State::kEnded)
        player_->jump = 0;
    player_->changed.notify_all();
}

void Film::seek(double seconds)
{
    const std::lock_guard lock(player_->mutex);
    if (player_->state == State::kFailed)
        return;
    player_->jump = std::clamp(seconds, 0.0, player_->length > 0 ? player_->length : 0.0);
    player_->changed.notify_all();
}

void Film::volume(float gain)
{
    const std::lock_guard lock(player_->mutex);
    player_->gain = gain;
    if (player_->sound && !player_->closing)
        player_->sound->gain(gain);
}

Film::State Film::state() const
{
    const std::lock_guard lock(player_->mutex);
    return player_->state;
}

Film::Why Film::why() const
{
    const std::lock_guard lock(player_->mutex);
    return player_->why;
}

bool Film::wants_to_play() const
{
    const std::lock_guard lock(player_->mutex);
    return player_->wants;
}

double Film::at() const
{
    const std::lock_guard lock(player_->mutex);
    return player_->now();
}

double Film::length() const
{
    const std::lock_guard lock(player_->mutex);
    return player_->length;
}

double Film::stored() const
{
    const std::lock_guard lock(player_->mutex);
    return player_->bytes_a_second > 0 ? double(player_->file.ahead(player_->reads_at)) / player_->bytes_a_second : 0;
}

double Film::aspect() const
{
    const std::lock_guard lock(player_->mutex);
    return player_->aspect;
}

unsigned Film::shown() const
{
    const std::lock_guard lock(player_->mutex);
    return player_->handed;
}

bool Film::picture(std::vector<std::uint8_t> &rgba, int &width, int &height)
{
    const std::lock_guard lock(player_->mutex);
    Player &p = *player_;
    if (p.jump || p.due.empty())
        return false;
    const double now = p.now();
    std::size_t take = 0;
    while (take < p.due.size() && p.due[take].show <= now + 0.004)
        ++take;
    if (!take && p.first)
        take = 1; // where it was put, while it stands or before it runs
    if (!take)
        return false;
    p.first = false;
    for (std::size_t i = 0; i + 1 < take; ++i)
    {
        if (p.spare.size() < kPictures)
            p.spare.push_back(std::move(p.due.front().rgba));
        p.due.pop_front();
    }
    Player::Picture picture = std::move(p.due.front());
    p.due.pop_front();
    if (!rgba.empty() && p.spare.size() < kPictures)
        p.spare.push_back(std::move(rgba));
    rgba = std::move(picture.rgba), width = picture.width, height = picture.height;
    ++p.handed;
    return true;
}

} // namespace bf::reborn::media
