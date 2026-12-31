// The Reborn controller input: from the right stick's push to the view's turn, picture by picture (patches/0101 calls it in
// Reborn's look.cpp, docs/r2d/controller.md). Nothing here knows the game, SDL or a setting.
#pragma once

#include <chrono>
#include <deque>

namespace bf::reborn
{

// Right and up are positive.
struct Push
{
    double x = 0.0, y = 0.0;
    double length() const;
};

struct Turn // radians, or radians a second
{
    double yaw = 0.0, pitch = 0.0;
};

// The push between two round dead zones: nothing below `inner`, all of it from 1 - `outer` on, and the rest stretched between
// them. The direction stays. Each is a share of the whole way, 0 to 0.5.
Push shaped(Push raw, double inner, double outer);

struct StickCurve
{
    double straight = 0.2, power = 2.2; // straight * push + (1 - straight) * push ^ power
    double at(double push) const;
};
inline constexpr StickCurve kCurveLinear{1.0, 1.0}, kCurveStandard{0.2, 2.2}, kCurvePrecise{0.1, 3.0};

struct StickFeel
{
    StickCurve curve;
    double yaw = 240.0, pitch = 160.0; // degrees a second at a full push
    double boost = 0.4;                // so much more to the sides while the stick is held at its edge
};

class StickLook
{
public:
    using Clock = std::chrono::steady_clock;

    void reset();

    // The speed for a push that is held for `seconds` more. `scale` goes over all of it. The boost rests while aiming.
    Turn speed(Push push, const StickFeel &feel, double scale, bool aiming, double seconds);

    // One picture: the stick turned at `speed` since the one before, and `moved` came on top (a gyro's).
    void frame(Clock::time_point now, Turn speed, Turn moved);

    // What the view is ahead of what the game was handed.
    Turn ahead() const;

    // The game's tick takes the turn up to `until`, which may lie before the last picture or after it.
    Turn take(Clock::time_point until);

    // The view stood at the end of its way up or down: so much of the pitch is gone.
    void drop_pitch(double pitch);

    // Nothing pushed, and all of it handed over.
    bool idle() const;

    // The game does not take the stick: a freeze before a round, a page over the match. It reads the push once a tick, so the
    // tick tells what it saw. After kUnseen in a row with a clear push of ours the stick turns nothing until the game sees one.
    void tick(bool game_saw_a_push, double ours);
    // Let go meanwhile, the stick is free again after kRest ticks, a second at most.
    bool stopped() const { return rest_ > 0; }
    // The other way round: the game reads a push that no controller of ours makes. A test's script does that, and a key that the
    // player bound to the stick. The game's own turn counts then.
    bool from_elsewhere() const { return strange_ >= kUnseen; }
    static constexpr int kUnseen = 4, kRest = 30;

private:
    struct Point
    {
        Clock::time_point at;
        Turn sum;
    };
    Turn sum_at(Clock::time_point when) const;

    std::deque<Point> points_;
    Turn speed_, handed_;
    double at_the_edge_ = 0.0;
    int unseen_ = 0, rest_ = 0, strange_ = 0;
};

// Goes from 0 to 1 and back in `seconds`, so that the turn does not jump when the sights come up.
class Blend
{
public:
    double step(bool on, double dt, double seconds);
    void reset() { at_ = 0.0; }

private:
    double at_ = 0.0;
};

} // namespace bf::reborn
