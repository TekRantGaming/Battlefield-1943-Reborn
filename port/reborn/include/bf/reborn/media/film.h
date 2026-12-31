// A film from the web, played inside our own picture (docs/r2d/extras.md).
//
// A thread of its own reads the file (web_file.h), takes it apart (mp4.h), gives it to the system's decoders (decoders.h) and keeps
// a third of a second of finished pictures and a second of sound. The sound is the clock. The thread that draws asks for the
// picture that is due now and never waits for anything.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace bf::reborn::media
{

class Film
{
public:
    enum class State
    {
        kOpening, // the file has not answered yet
        kWaiting, // it plays, but its bytes are not there yet
        kPlaying,
        kPaused,
        kEnded,
        kFailed,
    };
    enum class Why
    {
        kNone,
        kNoAnswer,  // no internet, or the archive is not there
        kNoDecoder, // this system cannot show it
        kNotAFilm,
    };

    Film(std::string url, double from); // plays as soon as it can, from there
    ~Film();                            // fades and lets go of everything by itself, nobody waits for it
    Film(const Film &) = delete;
    Film &operator=(const Film &) = delete;

    void play(bool on);
    void seek(double seconds);
    void volume(float gain); // 0 to 1

    State state() const;
    Why why() const;
    bool wants_to_play() const;
    double at() const;     // seconds
    double length() const; // 0 while it is not known
    double stored() const; // seconds from here on that are there already, about

    // The picture that is due. True when it is another one than at the last call: then `rgba` is it, `width` * `height` * 4.
    bool picture(std::vector<std::uint8_t> &rgba, int &width, int &height);
    double aspect() const;
    unsigned shown() const; // how many pictures were handed over: for the tests

private:
    struct Player;
    std::shared_ptr<Player> player_;
};

} // namespace bf::reborn::media
