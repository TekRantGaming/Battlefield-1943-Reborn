// Where the sound of a film or a piece of music goes: a store that somebody fills, played on the device that the player chose for
// the game (audio_devices.h). What was heard of it is the clock of whoever plays.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>

namespace bf::reborn::media
{

class SoundOut
{
public:
    explicit SoundOut(int rate); // two sides, `rate` pairs of samples a second
    ~SoundOut();                 // at once: fade() goes before it
    SoundOut(const SoundOut &) = delete;
    SoundOut &operator=(const SoundOut &) = delete;

    void push(const float *samples, std::size_t pairs);
    void clear();
    double stored() const; // seconds in the store
    double heard() const;  // seconds played since clear(), between two calls of the device as well

    void flow(bool on);    // it plays, or it is silent and its clock stands
    void gain(float gain); // goes there within a tenth of a second
    bool silent() const;   // it was told to be, and has got there

private:
    struct Store;
    std::shared_ptr<Store> store_;
};

} // namespace bf::reborn::media
