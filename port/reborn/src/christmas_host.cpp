// See christmas_host.h.
#include <bf/reborn/christmas_host.h>

#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <mutex>
#include <system_error>
#include <utility>

#include <rex/cvar.h>

REXCVAR_DEFINE_BOOL(bf_match_christmas, false, "BF1943",
                    "A match hosted from the menu plays the Christmas event: the boss fight on Wake Island Frozen, "
                    "Santa's Air Raid, Capture the Flag and Present Run");

namespace bf::reborn::christmas_host
{
namespace
{

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

constexpr std::array<std::pair<const char *, const char *>, 5> kModes{{
    {"frozen_mode.txt", "frozen 1\n"},
    {"event_mode.txt", "boss 1\n"},
    {"coral_mode.txt", "coral 1\n"},
    {"presents_mode.txt", "presents 1\n"},
    {"ctf_mode.txt", "ctf 1\n"},
}};

struct State
{
    std::string body;
    Clock::time_point at;
};
std::mutex g_mutex;
std::array<State, 3> g_states; // kBoss, kCoral, kPresents

// The phases of the boss (xmas_boss_shared.h).
enum : int
{
    kMatch = 1,
    kAwaken = 2,
    kFight = 3,
    kSaved = 4,
    kLost = 5,
    kOver = 6
};
constexpr std::size_t kLook = 6;         // the bytes of light in front of a frame's sound
constexpr double kShowAt = 422.5;        // seconds before the tree wakes (server/event/christmas_show.json)
constexpr double kShowLate = 20.0;       // later than this it would end off its mark
constexpr float kShowVolume = 1.2f;      // the same file
constexpr float kCalm = 1.584893f;       // the fight before its rage: 4 dB (xmas_boss.py CALM_DB)
constexpr std::uint8_t kShowFlags = 4 << 1; // the Christmas look, without the disco

std::uint32_t u32(std::string_view b, std::size_t at)
{
    std::uint32_t v = 0;
    for (std::size_t i = 0; i < 4; ++i)
        v = v << 8 | static_cast<std::uint8_t>(b[at + i]);
    return v;
}
std::uint32_t u16(std::string_view b, std::size_t at)
{
    return static_cast<std::uint32_t>(static_cast<std::uint8_t>(b[at])) << 8 | static_cast<std::uint8_t>(b[at + 1]);
}
void put(std::string &out, std::uint32_t v, int bytes)
{
    for (int i = bytes - 1; i >= 0; --i)
        out += static_cast<char>(v >> (8 * i) & 0xFF);
}
std::string text_of(const fs::path &file)
{
    std::ifstream in(file, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), {});
}
// The numbers after "name" in the small file of cues, one or two of them.
bool numbers(const std::string &text, const char *name, double *out, int count)
{
    std::size_t at = text.find('"' + std::string(name) + '"');
    if (at == std::string::npos || (at = text.find(':', at)) == std::string::npos)
        return false;
    for (int i = 0; i < count; ++i)
    {
        at = text.find_first_of("0123456789", at);
        if (at == std::string::npos)
            return false;
        char *end = nullptr;
        out[i] = std::strtod(text.c_str() + at, &end);
        at = static_cast<std::size_t>(end - text.c_str());
    }
    return true;
}

} // namespace

bool on()
{
    return REXCVAR_GET(bf_match_christmas);
}

void write_modes(const fs::path &user)
{
    for (const auto &[file, text] : kModes)
        std::ofstream(user / file, std::ios::binary | std::ios::trunc) << text;
}
void remove_modes(const fs::path &user)
{
    std::error_code ignored;
    for (const auto &mode : kModes)
        fs::remove(user / mode.first, ignored);
}

std::vector<std::string> rotation(const std::vector<std::string> &maps)
{
    const std::vector<std::string> all = {"wake", "coral", "guadalcanal", "iwo"};
    std::vector<std::string> out;
    for (const std::string &asked : maps.empty() ? all : maps)
    {
        const std::string map = asked.substr(0, asked.find(':'));
        out.push_back(map + (map == "coral" ? ":dawn" : ":plain"));
    }
    return out;
}

std::string round_name(std::string_view title)
{
    if (title.starts_with("Wake"))
        return "the Christmas tree on Wake Island Frozen";
    if (title.starts_with("Coral"))
        return "Santa's Air Raid on Coral Sea";
    if (title.starts_with("Guadal"))
        return "Capture the Flag on Guadalcanal";
    if (title.starts_with("Iwo"))
        return "Present Run on Iwo Jima";
    return {};
}

bool near_by(std::string_view address)
{
    std::array<unsigned, 4> part{};
    const char *at = address.data(), *const end = at + address.size();
    for (std::size_t i = 0; i < part.size(); ++i)
    {
        if (i && (at == end || *at++ != '.'))
            return false;
        const auto [next, error] = std::from_chars(at, end, part[i]);
        if (error != std::errc() || part[i] > 255)
            return false;
        at = next;
    }
    if (at != end && *at != ':')
        return false;
    return part[0] == 10 || part[0] == 127 || (part[0] == 172 && part[1] >= 16 && part[1] < 32) ||
           (part[0] == 192 && part[1] == 168) || (part[0] == 169 && part[1] == 254);
}

bool state(int kind, const std::string &body)
{
    if (!on() || kind < kBoss || kind > kPresents)
        return false;
    const std::scoped_lock lock(g_mutex);
    State &s = g_states[static_cast<std::size_t>(kind - kBoss)];
    s.body = body, s.at = Clock::now();
    return true;
}
std::string fresh(int kind)
{
    if (kind < kBoss || kind > kPresents)
        return {};
    const std::scoped_lock lock(g_mutex);
    const State &s = g_states[static_cast<std::size_t>(kind - kBoss)];
    return s.body.size() >= 2 && Clock::now() - s.at < std::chrono::seconds(3) ? s.body : std::string();
}
int phase(int kind)
{
    const std::string body = fresh(kind);
    return body.empty() ? 0 : static_cast<std::uint8_t>(body[1]);
}

// "BFMUSIC1", then the rate, the samples of a frame, the number of frames, the beats and the gain, then the frames.
bool Music::load(const fs::path &file, Song *song)
{
    const std::string data = text_of(file);
    if (data.size() < 28 || !data.starts_with("BFMUSIC1"))
        return false;
    const std::uint32_t rate = u32(data, 8), samples = u32(data, 12), count = u32(data, 16);
    if (rate == 0 || samples == 0)
        return false;
    song->seconds = static_cast<double>(samples) / rate;
    song->gain = std::bit_cast<float>(u32(data, 24));
    song->frames.clear();
    std::size_t at = 28;
    for (std::uint32_t i = 0; i < count; ++i)
    {
        if (at + 2 > data.size())
            return false;
        const std::size_t size = kLook + u16(data, at);
        if (at + 2 + size > data.size())
            return false;
        song->frames.push_back(data.substr(at + 2, size));
        at += 2 + size;
    }
    return !song->frames.empty();
}
std::size_t Music::Song::at(double time) const
{
    return static_cast<std::size_t>(std::max(0.0, std::round(time / seconds)));
}

double Music::left(std::string_view boss)
{
    if (boss.size() < 61 || static_cast<std::uint8_t>(boss[0]) < 2 || boss[1] != kMatch)
        return 0;
    const double into = std::bit_cast<float>(u32(boss, 4));
    std::size_t at = 60;
    for (const std::size_t size : {21u, 22u, 8u, 10u}) // projectiles, minions, waves, events
    {
        if (at >= boss.size())
            return 0;
        at += 1 + static_cast<std::uint8_t>(boss[at]) * size;
    }
    if (at + 2 > boss.size())
        return 0;
    const double limit = u16(boss, at);
    return limit >= 60 && limit <= 3600 && into >= 0 && into < limit ? limit - into : 0;
}

std::string Music::packet(bool playing, const std::string &parts, int count, float gain) const
{
    std::string body;
    put(body, 2, 1), put(body, playing ? 1 : 0, 1), put(body, play_, 2), put(body, std::bit_cast<std::uint32_t>(gain), 4);
    put(body, static_cast<std::uint32_t>(count), 1), put(body, 0, 1), put(body, cue_ == Cue::show ? kShowFlags : 0u, 1);
    return body + parts;
}

const std::string *Music::next()
{
    if (cue_ != Cue::fight)
    {
        const Song &song = cue_ == Cue::show ? show_ : cue_ == Cue::win ? win_ : lose_;
        return at_ < song.frames.size() ? &song.frames[at_++] : nullptr;
    }
    // The fight's file is its rise, a loop, and a rage that begins at a branch and has a loop of its own.
    if (raging_ && !in_rage_ && at_ == fight_.at(branch_))
        at_ = fight_.at(rage_[0]), in_rage_ = true;
    if (!in_rage_ && at_ >= fight_.at(loop_[1]))
        at_ = fight_.at(loop_[0]);
    if (in_rage_ && at_ >= fight_.at(rage_[1]))
        at_ = fight_.at(rage_loop_);
    return &fight_.frames[std::min(at_++, fight_.frames.size() - 1)];
}

void Music::step(double now, const fs::path &folder, std::string_view boss,
                 const std::function<void(const std::string &)> &send, const std::function<void(const std::string &)> &note)
{
    const int phase = boss.size() > 41 ? static_cast<std::uint8_t>(boss[1]) : 0;
    if (phase != kMatch)
        show_done_ = false;
    Cue want = Cue::none;
    if (phase == kAwaken || phase == kFight)
        want = Cue::fight;
    else if (phase == kSaved)
        want = Cue::win;
    else if (phase == kLost)
        want = Cue::lose;
    else if (phase == kOver && (cue_ == Cue::win || cue_ == Cue::lose))
        want = cue_; // the ending plays on over the end of the round
    else if (phase == kMatch && !show_done_)
    {
        const double before = left(boss);
        if (before > 0 && (cue_ == Cue::show || (before <= kShowAt && before >= kShowAt - kShowLate)))
            want = Cue::show;
    }
    if (want == Cue::none && cue_ == Cue::none)
        return;
    if (!looked_)
    {
        looked_ = true;
        const std::string cues = text_of(folder / "xmas_boss_music.json");
        there_ = numbers(cues, "loop", loop_, 2) && numbers(cues, "rage", rage_, 2) && numbers(cues, "rage_branch", &branch_, 1) &&
                 numbers(cues, "rage_loop_start", &rage_loop_, 1) && load(folder / "xmas_boss_fight.bfmusic", &fight_) &&
                 load(folder / "xmas_boss_win.bfmusic", &win_) && load(folder / "xmas_boss_lose.bfmusic", &lose_);
        const bool show = load(folder / "kinetic_krampus.bfmusic", &show_);
        note(std::string("christmas: ") +
             (show ? "the light show's song is there" : "the light show has no song: it is not in " + folder.string()) +
             (there_ ? ", and the fight's music" : ", the fight's music is left out on purpose"));
    }
    if (want != cue_)
    {
        if (playing_)
            for (int i = 0; i < 3; ++i)
                send(packet(false, {}, 0, 0));
        // An ending waits for the two seconds in which the fight fades out.
        from_ = now + (playing_ && (want == Cue::win || want == Cue::lose) ? 2.0 : 0.0);
        cue_ = want;
        playing_ = want == Cue::show ? !show_.frames.empty() : want != Cue::none && there_;
        raging_ = in_rage_ = false, at_ = 0, sent_ = 0, last_.clear();
        level_ = want == Cue::fight ? kCalm : 1.0f;
        if (playing_)
        {
            play_ = static_cast<std::uint16_t>(play_ % 0xFFFF + 1);
            note(std::string("christmas: music: ") + (want == Cue::show    ? "the light show"
                                                      : want == Cue::fight ? "the fight"
                                                      : want == Cue::win   ? "the island is saved"
                                                                           : "the island is lost"));
        }
    }
    if (!playing_ || now < from_)
        return;
    if (cue_ == Cue::fight && (boss[41] & 1) != 0)
        raging_ = true;
    const Song &song = cue_ == Cue::show ? show_ : cue_ == Cue::fight ? fight_ : cue_ == Cue::win ? win_ : lose_;
    const auto due = static_cast<std::uint32_t>((now - from_) / song.seconds) + 1;
    while (sent_ < due)
    {
        const std::string *frame = next();
        if (!frame)
        {
            playing_ = false;
            show_done_ = cue_ == Cue::show;
            if (cue_ == Cue::show)
                send(packet(false, {}, 0, 0));
            return;
        }
        level_ += ((cue_ == Cue::fight && !in_rage_ ? kCalm : 1.0f) - level_) * 0.07f;
        std::string part;
        put(part, sent_, 4), put(part, static_cast<std::uint32_t>(frame->size() - kLook), 2);
        part += *frame;
        // Each frame twice, with the one after it: a packet that is lost costs nothing.
        const float gain = std::min(4.0f, song.gain * level_ * (cue_ == Cue::show ? kShowVolume : 1.0f));
        send(packet(true, last_ + part, last_.empty() ? 1 : 2, gain));
        last_ = std::move(part);
        ++sent_;
        if (due - sent_ > 50) // more than a second behind: on to now
            sent_ = due;
    }
}

} // namespace bf::reborn::christmas_host
