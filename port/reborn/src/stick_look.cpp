// The stick's way to the view (stick_look.h).
#include <bf/reborn/stick_look.h>

#include <algorithm>
#include <cmath>

namespace bf::reborn
{
namespace
{

constexpr double kRadians = 3.14159265358979323846 / 180.0;
constexpr double kEdge = 0.995;                           // of the push after its dead zones
constexpr double kBoostAfter = 0.08, kBoostOver = 0.22; // seconds

double seconds(StickLook::Clock::duration time)
{
    return std::chrono::duration<double>(time).count();
}

} // namespace

double Push::length() const
{
    return std::hypot(x, y);
}

Push shaped(Push raw, double inner, double outer)
{
    const double length = raw.length();
    if (!std::isfinite(length))
        return {};
    inner = std::clamp(inner, 0.0, 0.5);
    outer = std::clamp(outer, 0.0, 0.5 - 0.01);
    if (length <= inner || length <= 0.0)
        return {};
    const double to = std::min(1.0, (length - inner) / (1.0 - outer - inner));
    return {raw.x / length * to, raw.y / length * to};
}

double StickCurve::at(double push) const
{
    push = std::clamp(push, 0.0, 1.0);
    return straight * push + (1.0 - straight) * std::pow(push, power);
}

void StickLook::reset()
{
    points_.clear();
    speed_ = handed_ = {};
    at_the_edge_ = 0.0;
}

Turn StickLook::speed(Push push, const StickFeel &feel, double scale, bool aiming, double time)
{
    const double length = push.length();
    if (!(length > 0.0))
    {
        at_the_edge_ = 0.0;
        return {};
    }
    // The boost is for turning round, so for a push to the side.
    const bool edge = !aiming && length >= kEdge && std::fabs(push.x) > 0.7 * length;
    at_the_edge_ = edge ? at_the_edge_ + std::max(time, 0.0) : 0.0;
    const double boost = 1.0 + feel.boost * std::clamp((at_the_edge_ - kBoostAfter) / kBoostOver, 0.0, 1.0);
    const double share = feel.curve.at(length) * scale * kRadians / length;
    return {push.x * share * feel.yaw * boost, push.y * share * feel.pitch};
}

void StickLook::frame(Clock::time_point now, Turn speed, Turn moved)
{
    if (points_.empty())
        points_.push_back({now, {}});
    else
    {
        const double time = std::max(0.0, seconds(now - points_.back().at));
        Turn sum = points_.back().sum;
        sum.yaw += speed.yaw * time + moved.yaw;
        sum.pitch += speed.pitch * time + moved.pitch;
        points_.push_back({now, sum});
    }
    speed_ = speed;
    // A tick asks for a time close to now. What is older than that nobody asks for.
    while (points_.size() > 2 && seconds(now - points_[1].at) > 0.25)
        points_.pop_front();
}

Turn StickLook::sum_at(Clock::time_point when) const
{
    if (points_.empty())
        return handed_;
    const Point &last = points_.back();
    if (when >= last.at)
    {
        const double more = seconds(when - last.at);
        return {last.sum.yaw + speed_.yaw * more, last.sum.pitch + speed_.pitch * more};
    }
    for (std::size_t i = points_.size() - 1; i > 0; --i)
    {
        const Point &from = points_[i - 1], &to = points_[i];
        if (when < from.at)
            continue;
        const double part = seconds(when - from.at) / std::max(seconds(to.at - from.at), 1e-9);
        return {from.sum.yaw + (to.sum.yaw - from.sum.yaw) * part, from.sum.pitch + (to.sum.pitch - from.sum.pitch) * part};
    }
    return points_.front().sum;
}

Turn StickLook::ahead() const
{
    if (points_.empty())
        return {};
    return {points_.back().sum.yaw - handed_.yaw, points_.back().sum.pitch - handed_.pitch};
}

Turn StickLook::take(Clock::time_point until)
{
    if (points_.empty())
        return {};
    const Turn sum = sum_at(until);
    const Turn given{sum.yaw - handed_.yaw, sum.pitch - handed_.pitch};
    handed_ = sum;
    // The sums start again from the last picture when nothing is left between it and the game, so they never grow old.
    if (speed_.yaw == 0.0 && speed_.pitch == 0.0 && ahead().yaw == 0.0 && ahead().pitch == 0.0)
    {
        const Clock::time_point at = points_.back().at;
        points_.assign(1, {at, {}});
        handed_ = {};
    }
    return given;
}

void StickLook::drop_pitch(double pitch)
{
    if (!points_.empty())
        points_.back().sum.pitch -= pitch;
}

bool StickLook::idle() const
{
    return speed_.yaw == 0.0 && speed_.pitch == 0.0 && ahead().yaw == 0.0 && ahead().pitch == 0.0;
}

void StickLook::tick(bool game_saw_a_push, double ours)
{
    strange_ = game_saw_a_push && ours <= 0.0 ? std::min(strange_ + 1, kUnseen) : 0;
    if (game_saw_a_push)
        unseen_ = rest_ = 0;
    else if (ours > 0.3)
        rest_ = ++unseen_ >= kUnseen ? kRest : rest_;
    else
        unseen_ = 0, rest_ = std::max(rest_ - 1, 0);
}

double Blend::step(bool on, double dt, double seconds)
{
    const double way = seconds > 0.0 ? std::max(dt, 0.0) / seconds : 1.0;
    at_ = std::clamp(at_ + (on ? way : -way), 0.0, 1.0);
    return at_ * at_ * (3.0 - 2.0 * at_);
}

} // namespace bf::reborn
