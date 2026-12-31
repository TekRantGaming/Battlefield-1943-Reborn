// Split screen: no player is starved of the card (docs/r2d/split-screen.md, "The same share for both").
//
// The second game's window is hidden and never has the focus. Where the graphics card is full, Windows gives nearly all of it to the
// program with the focus and has a tenth in mind for all others: a player was seen with 120 pictures a second beside one with 11.
// So where the second falls far behind and the card is what it waits for, the first game is held: it begins no further picture before the
// second's next one is whole. Both have the same number then.
//
// Nobody is held while both get along: a first player with a third more pictures takes nothing from the second, and to hold them gave
// the second none (measured). A second game that loads, whose processor is slow or that stands holds nobody up either. Now and then
// the first is let go for a moment, to see whether it still has to be held.
//
// Host C++20, nothing else.
#pragma once

#include <algorithm>
#include <cstdint>

namespace bf::split
{

class Even
{
public:
    static constexpr std::uint64_t kLead = 2;           // pictures that a held first may be ahead: both games prepare one while the card draws one
    static constexpr std::uint64_t kMost = 8;           // what is counted of them
    static constexpr std::int64_t kLongest = 60'000;    // us, of one wait
    static constexpr std::int64_t kStands = 1'000'000;  // us without a picture of the second: it stands, and gets a chance once in each such time
    static constexpr double kLately = 300'000.0;        // us that `busy_` looks back
    static constexpr double kByCard = 0.4;              // of that time the card owed the second a picture: it is what the second waits for
    static constexpr double kGap = 1.25;                // of the second's usual time for a picture: a held first waits so long though nothing is owed
    static constexpr std::int64_t kLook = 1'000'000;    // us: over so long the two are compared
    static constexpr double kStarved = 1.6;             // the first's pictures for each of the second's
    static constexpr std::int64_t kHeld = 60'000'000;   // us until the first look whether it is still needed. Each one in vain doubles it
    static constexpr std::int64_t kHeldMost = 600'000'000;

    // Another picture of the first is given to the card. `whole`: the number of the second's newest picture that the card is through with.
    // `owed`: the card has a picture of the second and is not through with it.
    void picture(std::uint64_t whole, bool owed, std::int64_t now)
    {
        if (!moved_)
            moved_ = seen_ = began_ = look_ = now, whole_ = whole;
        ahead_ = std::min(ahead_ + 1, kMost);
        began_ = now;
        ++firsts_;
        see(whole, owed, now);
        from_ = whole_;
        compare(now);
    }
    // Whether the first waits before it begins the next.
    bool waits(std::uint64_t whole, bool owed, std::int64_t now)
    {
        see(whole, owed, now);
        if (!held_ || ahead_ <= kLead || whole_ != from_) // one of the second's for one of the first's
            return false;
        const std::int64_t since = now - began_, stood = now - moved_;
        if (since >= kLongest || (stood >= kStands && stood % kStands >= 2 * kLongest))
            return false;
        return owed || (busy_ > kByCard && double(stood) < gap_ * kGap);
    }
    bool held() const { return held_; }

private:
    void see(std::uint64_t whole, bool owed, std::int64_t now)
    {
        busy_ += ((owed ? 1.0 : 0.0) - busy_) * std::min(1.0, double(now - seen_) / kLately);
        seen_ = now;
        if (whole == whole_)
            return;
        const std::uint64_t came = whole > whole_ ? whole - whole_ : ahead_; // lower: another second game
        seconds_ += whole > whole_ ? came : 0;
        ahead_ -= std::min(ahead_, came);
        gap_ += (std::min(double(now - moved_) / double(came ? came : 1), double(kLongest)) - gap_) * 0.1;
        whole_ = whole;
        moved_ = now;
    }
    void compare(std::int64_t now)
    {
        const std::int64_t time = now - look_;
        if (held_)
        {
            if (time < rest_)
                return;
            held_ = false, let_go_ = now;
        }
        else
        {
            const bool plain = firsts_ >= 3 * seconds_ + 8; // no need to look for a whole second
            if (!plain && time < kLook)
                return;
            const bool starved = busy_ > kByCard && double(firsts_) > kStarved * double(seconds_);
            if (starved)
                held_ = true, rest_ = let_go_ && now - let_go_ < kHeld / 2 ? std::min(rest_ * 2, kHeldMost) : kHeld;
        }
        look_ = now;
        firsts_ = seconds_ = 0;
    }
    std::uint64_t whole_ = 0, ahead_ = 0, from_ = 0, firsts_ = 0, seconds_ = 0;
    std::int64_t began_ = 0, moved_ = 0, seen_ = 0, look_ = 0, rest_ = 0, let_go_ = 0; // us
    double busy_ = 0.0, gap_ = 0.0;
    bool held_ = false;
};

} // namespace bf::split
