// The gyro's turn (pad_motion.h).
#include <bf/reborn/pad_motion.h>

#include <algorithm>
#include <cmath>

namespace bf::reborn
{
namespace
{

// A pad that lies on a table turns by its sensor's own error alone. Nobody holds one this still for so long.
constexpr double kStill = 0.012, kStillFor = 1.0; // radians a second, seconds
constexpr double kMostDrift = 0.15;

} // namespace

void PadMotion::accelerated(const float (&by)[3])
{
    const double length = std::sqrt(double(by[0]) * by[0] + double(by[1]) * by[1] + double(by[2]) * by[2]);
    if (!std::isfinite(length) || length < 5.0 || length > 15.0)
        return; // shaken: what it feels is not the ground's pull
    for (int i = 0; i < 3; ++i)
        down_[i] += (by[i] / length - down_[i]) * 0.02;
}

void PadMotion::turned(const float (&by)[3], double seconds)
{
    if (!std::isfinite(by[0]) || !std::isfinite(by[1]) || !std::isfinite(by[2]) || !(seconds > 0.0))
        return;
    seconds = std::min(seconds, 0.05); // a gap: the pad slept
    bool still = true;
    for (int i = 0; i < 3; ++i)
        still = still && std::fabs(by[i] - first_[i]) < kStill && std::fabs(by[i]) < kMostDrift;
    if (still)
        still_ += seconds;
    else
    {
        still_ = 0.0;
        std::copy(std::begin(by), std::end(by), first_);
    }
    if (still_ > kStillFor)
        for (int i = 0; i < 3; ++i)
            drift_[i] += (by[i] - drift_[i]) * std::min(1.0, seconds * 2.0);
    const double x = by[0] - drift_[0], y = by[1] - drift_[1], z = by[2] - drift_[2];
    // Up and down is the pad's own tilt. To the sides counts the turn round the line that goes up from the ground, with some
    // room beside it, so a pad flat in the lap and a handheld upright before the eyes both turn as one expects.
    const double round = y * down_[1] + z * down_[2];
    const double sides = std::copysign(std::min(std::fabs(round) * 1.41, std::hypot(y, z)), round);
    sum_.yaw -= sides * seconds;
    sum_.pitch += x * seconds;
}

Turn PadMotion::take()
{
    const Turn out = sum_;
    sum_ = {};
    return out;
}

} // namespace bf::reborn
