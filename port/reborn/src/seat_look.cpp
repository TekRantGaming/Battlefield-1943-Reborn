// The mouse in a seat's first person view, handed to the game (seat_look.h).
//
// THE GAME'S WAY
//
// A seat without a gun has a camera that can look about. Its step (0x822AD948) takes the stick and keeps two numbers from
// -1 to 1: how far the head is turned to the side, and up or down. The camera (0x822B6228) multiplies them by the angles
// of the seat's data. In the Willys these are 130 degrees to the left, 90 to the right, 80 up and 10 down, in the landing
// boat 130 to both sides, 80 up and 35 down. The step can also add up a mouse's movements, but no seat of the game has
// that switched on, and it takes the angle of the wrong side then.
//
// WHAT IS DONE HERE
//
// While the mouse turns the head, the two numbers are the mouse's, written after the game's step. All that follows is the
// game's own, so the view turns, stops and moves the driver's eyes as with a controller.
//
// THE OBJECTS
//
// The camera: +112 its data, +168 to the side (right is positive), +172 up and down (up is positive). The data, in degrees:
// +164 down, +168 up, +188 right, +256 left.
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <mutex>

#include <bf/reborn/log.h>
#include <bf/reborn/seat_look.h>
#include <bf/runtime/context.h>
#include <bf/runtime/function.h>
#include <bf/runtime/hook.h>

REX_EXTERN(__imp__sub_822AD948); // (camera, input): one step of its looking about

namespace
{

using namespace std::chrono_literals;
using bf::reborn::SeatLook, bf::reborn::SeatReach, bf::reborn::SeatShare;

std::mutex g_mutex;
SeatLook g_look;
SeatReach g_reach;
SeatLook::Clock::time_point g_stepped, g_asked;
double g_rest = 0.0;
u32 g_camera = 0;
std::atomic<u32> g_input = 0; // the player's own input: each camera is stepped with that of the player in its seat
bool g_mine = false; // the mouse turns the head

bool guest(u32 address) { return address >= 0x10000 && address < 0xF0000000; }

float number(u8 *base, u32 address)
{
    u32 word;
    __builtin_memcpy(&word, bf::runtime::guest_pointer(base, address), 4);
    return std::bit_cast<float>(__builtin_bswap32(word));
}

u32 word(u8 *base, u32 address) { return std::bit_cast<u32>(number(base, address)); }

void put(u8 *base, u32 address, double value)
{
    const u32 word = __builtin_bswap32(std::bit_cast<u32>(float(value)));
    __builtin_memcpy(bf::runtime::guest_pointer(base, address), &word, 4);
}

double degrees(u8 *base, u32 address)
{
    const float value = number(base, address);
    return std::isfinite(value) ? std::clamp(double(value), 0.0, 180.0) : 0.0;
}

} // namespace

REX_HOOK_RAW(sub_822AD948)
{
    const u32 camera = ctx.r3.u32, input = ctx.r4.u32;
    __imp__sub_822AD948(ctx, base);
    if (input != g_input.load(std::memory_order_relaxed)) // another player's, or a vehicle with nobody in it
        return;
    const u32 data = guest(camera) ? word(base, camera + 112) : 0;
    if (!guest(data))
        return;
    const auto now = SeatLook::Clock::now();
    const SeatReach reach{degrees(base, data + 256), degrees(base, data + 188), degrees(base, data + 168), degrees(base, data + 164)};
    if (reach.left + reach.right <= 0.0) // the vehicle's other views step too, and cannot look about
        return;
    std::lock_guard lock(g_mutex);
    g_reach = reach;
    g_stepped = now;
    if (camera != g_camera)
    {
        g_camera = camera;
        REXLOG_INFO("BF seat look: a view that turns {:.0f} degrees left, {:.0f} right, {:.0f} up, {:.0f} down",
                        g_reach.left, g_reach.right, g_reach.up, g_reach.down);
    }
    if (!g_mine || now - g_asked > 200ms)
        return;
    const SeatShare share = g_look.share(g_reach, now, g_rest);
    put(base, camera + 168, share.yaw);
    put(base, camera + 172, share.pitch);
}

namespace bf::reborn
{

bool seat_look_turned(double yaw, double pitch, double rest)
{
    // BF_SEAT_LOOK=0: the way before 30 Dec 2026, the mouse turns the picture all the way round and leaves it there.
    static const bool wanted = []
    {
        const char *text = std::getenv("BF_SEAT_LOOK");
        return !text || *text != '0';
    }();
    if (!wanted)
        return false;
    const auto now = SeatLook::Clock::now();
    std::lock_guard lock(g_mutex);
    if (now - g_stepped > 200ms)
    {
        g_mine = false;
        return false;
    }
    if (!g_mine || now - g_asked > 200ms)
        g_look.reset();
    g_mine = true, g_asked = now, g_rest = rest;
    if (std::isfinite(yaw) && std::isfinite(pitch) && (yaw != 0.0 || pitch != 0.0))
        g_look.turn(yaw, pitch, g_reach, now, rest);
    return true;
}

void seat_look_input(u32 input) { g_input.store(input, std::memory_order_relaxed); }

void seat_look_let_go()
{
    std::lock_guard lock(g_mutex);
    g_mine = false;
}

} // namespace bf::reborn
