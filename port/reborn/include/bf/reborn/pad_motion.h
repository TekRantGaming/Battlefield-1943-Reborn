// A turned controller as a turn of the view: the gyro's way to it, whatever way up the controller is held.
#pragma once

#include <bf/reborn/stick_look.h>

namespace bf::reborn
{

class PadMotion
{
public:
    // SDL's axes, for a pad flat before the player: x to the right, y up, z towards the player. Metres a second squared, and
    // radians a second against the clock seen from the axis' end.
    void accelerated(const float (&by)[3]);
    void turned(const float (&by)[3], double seconds);

    // The turn since the last call. Right and up are positive.
    Turn take();

private:
    double down_[3] = {0.0, 1.0, 0.0}; // which way is up, in the pad's axes
    double drift_[3] = {}, first_[3] = {}, still_ = 0.0;
    Turn sum_;
};

} // namespace bf::reborn
