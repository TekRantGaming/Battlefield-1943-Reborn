// The Christmas event in a match that this PC hosts (docs/r2d/event.md).
//
// On the official event server a program beside the game's server (gmhost.py with xmas_boss.py, xmas_coral.py,
// xmas_presents.py, xmas_ctf.py) tells the players' games that the event runs, and passes the states of its modes on.
// A match hosted from the menu has no such program: its server does that itself, in gm_host.cpp.
//
// Here is what does not hang on that file: the switch, the states of the modes straight from the server's tick, and the
// music of the boss fight. The part inside the host is menu free too: christmas_host.inc, taken in by the class Host.
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace bf::reborn::christmas_host
{

// The kinds of the packets, as comms.cpp of the players' games reads them.
inline constexpr int kMusic = 13, kEvents = 17, kBoss = 18, kCoral = 19, kPresents = 20;

// This server plays the event (--bf_match_christmas).
bool on();

// The files that switch the modes on in the server's user folder. Every match that is not the event has none of them.
void write_modes(const std::filesystem::path &user);
void remove_modes(const std::filesystem::path &user);

// The maps of the event: the four in their order when none is asked for, each with its time (Coral Sea at dawn).
std::vector<std::string> rotation(const std::vector<std::string> &maps);

// What a round of the event is called, by the map's title. "" for a map without a mode.
std::string round_name(std::string_view title);

// The address (with or without its port) is this PC's or one of its own network, as lan_backend.cpp has them.
bool near_by(std::string_view address);

// The state of a mode, from the server's tick. True when it was taken, then no file is needed. Any thread.
bool state(int kind, const std::string &body);
// The state while it is fresh (3 seconds, as gmhost.py has it), else "".
std::string fresh(int kind);
// The phase in it, 0 while the mode does not play.
int phase(int kind);

// The music of the boss fight, and the light show in the countdown before it (xmas_boss.py, community_night.py).
// Its files are only in the server's package: without them it says so once and stays silent.
class Music
{
  public:
    struct Song
    {
        double seconds = 0.024; // of one frame
        float gain = 1.0f;
        std::vector<std::string> frames; // each its six bytes of light, then its sound
        std::size_t at(double time) const;
    };
    static bool load(const std::filesystem::path &file, Song *song);
    // Before the first match over, 0 when the boss sleeps or the state is not one: seconds until the tree wakes.
    static double left(std::string_view boss);

    // In every turn of the host's loop. `now` in seconds, `send` gives one packet of kMusic to every player.
    void step(double now, const std::filesystem::path &folder, std::string_view boss,
              const std::function<void(const std::string &)> &send, const std::function<void(const std::string &)> &note);

  private:
    enum class Cue
    {
        none,
        show,
        fight,
        win,
        lose
    };
    const std::string *next();
    std::string packet(bool playing, const std::string &parts, int count, float gain) const;

    bool looked_ = false, there_ = false;
    Song fight_, win_, lose_, show_;
    double loop_[2] = {}, rage_[2] = {}, branch_ = 0, rage_loop_ = 0;
    Cue cue_ = Cue::none;
    bool playing_ = false, raging_ = false, in_rage_ = false, show_done_ = false;
    std::uint16_t play_ = 0;
    std::size_t at_ = 0;
    std::uint32_t sent_ = 0;
    double from_ = 0;
    float level_ = 1.0f;
    std::string last_;
};

} // namespace bf::reborn::christmas_host
