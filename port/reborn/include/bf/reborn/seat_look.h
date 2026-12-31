// The mouse in the first person view of a seat without a gun: the driver of a jeep or a landing boat, a passenger. It turns
// the head as the controller's stick does, within the seat's own angles (patches/0228 calls it in Reborn's look.cpp,
// src/seat_look.cpp hands it to the game, docs/r2d/controller.md).
#pragma once

#include <algorithm>
#include <chrono>

namespace bf::reborn
{

struct SeatReach // how far the seat lets the head turn, degrees
{
    double left = 0.0, right = 0.0, up = 0.0, down = 0.0;
};

struct SeatShare // of the way to the end of the reach, -1 to 1, right and up are positive
{
    double yaw = 0.0, pitch = 0.0;
};

class SeatLook
{
public:
    using Clock = std::chrono::steady_clock;
    static constexpr double kBack = 0.6; // the way back ahead, in seconds

    void reset() { yaw_ = pitch_ = 0.0; }

    // The mouse turned the head by so many degrees, right and up are positive. What goes past the end is lost. `rest`: how
    // many seconds a mouse lies still before the head turns back ahead, 0 for never.
    void turn(double yaw, double pitch, const SeatReach &reach, Clock::time_point now, double rest)
    {
        const double left = left_of(now, rest);
        yaw_ = std::clamp(yaw_ * left + yaw, -reach.left, reach.right);
        pitch_ = std::clamp(pitch_ * left + pitch, -reach.down, reach.up);
        moved_ = now;
    }

    SeatShare share(const SeatReach &reach, Clock::time_point now, double rest) const
    {
        const double left = left_of(now, rest);
        return {part(yaw_ * left, reach.left, reach.right), part(pitch_ * left, reach.down, reach.up)};
    }

private:
    static double part(double angle, double low, double high)
    {
        const double reach = angle < 0.0 ? low : high;
        return reach > 0.001 ? std::clamp(angle / reach, -1.0, 1.0) : 0.0;
    }

    // How much of the turn is left: all of it until the mouse has rested, then ever less, with a soft start and a soft end.
    double left_of(Clock::time_point now, double rest) const
    {
        if (rest <= 0.0)
            return 1.0;
        const double t = std::clamp((std::chrono::duration<double>(now - moved_).count() - rest) / kBack, 0.0, 1.0);
        return 1.0 - t * t * (3.0 - 2.0 * t);
    }

    double yaw_ = 0.0, pitch_ = 0.0;
    Clock::time_point moved_{};
};

// For the mouse of a seat (look.cpp's pad hook, once for each reading of the controllers). False when the game has no such
// view for this seat just now: then the mouse has to go its other way.
bool seat_look_turned(double yaw, double pitch, double rest);

// The mouse no longer turns the head: another seat, another view, or the controller's stick.
void seat_look_let_go();

// The address of the player's own input in the game, by which his camera is known (native_input.cpp, once a tick).
void seat_look_input(unsigned input);

} // namespace bf::reborn
