// A piece of music out of a WAV file (ours, made from the player's game files), for the EXTRAS pages.
#pragma once

#include <filesystem>
#include <memory>

namespace bf::reborn::media
{

class Tune
{
public:
    explicit Tune(const std::filesystem::path &file); // plays at once
    ~Tune();                                          // fades by itself
    Tune(const Tune &) = delete;
    Tune &operator=(const Tune &) = delete;

    void play(bool on);
    bool playing() const;
    void seek(double seconds);
    void volume(float gain);
    double at() const;
    double length() const;
    bool over() const;
    float level() const; // how loud it is now, 0 to 1, for what moves with it

private:
    struct Player;
    std::shared_ptr<Player> player_;
};

} // namespace bf::reborn::media
