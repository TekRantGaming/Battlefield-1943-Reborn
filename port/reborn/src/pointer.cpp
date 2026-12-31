// The mouse's arrow while a controller is in the hand (bf/reborn/pointer.h).
#include "bf/reborn/pointer.h"

#include <atomic>
#include <cmath>
#include <cstdlib>

namespace bf::reborn::pointer
{
namespace
{

constexpr float kWay = 12; // pixels within kWithin: a hand on the mouse, and no nudge
constexpr Clock::duration kWithin = std::chrono::milliseconds(300);

std::atomic<bool> g_away{false};
float g_way = 0;
Clock::time_point g_since{};

} // namespace

void controller_used()
{
    static const bool off = [] {
        const char *wish = std::getenv("BF_POINTER_ALWAYS");
        return wish && *wish == '1';
    }();
    if (!off)
        g_away.store(true, std::memory_order_relaxed);
}

void mouse_moved(float x, float y, Clock::time_point at)
{
    if (at - g_since > kWithin)
        g_since = at, g_way = 0;
    g_way += std::fabs(x) + std::fabs(y);
    if (g_way >= kWay)
        mouse_used();
}

void mouse_used()
{
    g_way = 0;
    g_away.store(false, std::memory_order_relaxed);
}

bool away()
{
    return g_away.load(std::memory_order_relaxed);
}

} // namespace bf::reborn::pointer
