// The weapons of vehicles: where their barrels really point, and a bomber's bombs that come back in 30 seconds.
//
// THE BOMBS
//
// The bomber's bombs are the Corsair's, whose file says that a reload goes on when the pilot changes to another weapon. The
// game does that so: leaving the weapon while it is empty puts it into the last part of its reload with the whole time
// before it again, and coming back sets the clock to what it was when they left. For the Corsair's 10 seconds nobody saw it.
// For the bomber every look from the gunner's seat, and every landing, began the whole wait again, and so its bombs never
// came back (TekRantGaming, 30 December 2026). Here the time when they are back is written down at the first leaving, and
// the clock is set by it on return. So the wait is the same whoever sits where, and an empty bomber loads too.
//
// THE BARRELS
//
// The bots' trigger knew where a bot wanted to look, not where the gun pointed, and the gun never moved (docs/r2d/bots.md).
// Its place and direction stand in the weapon after each step of the server.
//
// HERE
//
// A weapon that fires (f): its data at +8, and of that the numbers at +60 (seconds of the reload +148, bombs in a magazine
// +32, shots a minute +88). Its state is at +68, the next one at +76, how long until then at +92, the time kept for a return
// at +80, what is loaded at +148, and at +104 what grows with each shot.
// sub_822E1348 (r3: f, r4: no return) leaves it, sub_822E1170 (r3: f) takes it in hand. sub_822E77D8 is one step of a weapon
// on the server, f at +112 and its two places at +116, r5 who holds it. sub_821FE890 is one step on the player's side, f at +4, r5 the player.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <mutex>
#include <unordered_map>
#include <utility>

#include <bf/reborn/log.h>
#include <bf/reborn/vehicle_guns.h>
#include <bf/runtime/context.h>
#include <bf/runtime/dispatch.h>
#include <bf/runtime/function.h>
#include <bf/runtime/hook.h>

REX_EXTERN(__imp__sub_821FE890);
REX_EXTERN(__imp__sub_822E77D8);
REX_EXTERN(__imp__sub_822E1348);
REX_EXTERN(__imp__sub_822E1170);
REX_EXTERN(sub_822DCDF8);

namespace bf::reborn
{
namespace
{

constexpr u32 kReloadDelay = 10, kReloadFirst = 11, kReloadLast = 12, kDone = 1;
constexpr float kBombsWait = 30; // as game/large_vehicles.h writes it: no other weapon has this time

std::mutex guard;
std::unordered_map<u32, double> ready;    // a rack that was left while empty, and when it is loaded again
std::unordered_map<u32, Barrel> barrels;  // by the server's weapon
std::vector<Barrel> shots;
bool looking = false, counting = false;
Bombs bombs;
double bombs_at = -1e9;

u32 word(u8 *base, u32 at) { return __builtin_bswap32(*reinterpret_cast<const u32 *>(bf::runtime::guest_pointer(base, at))); }
void set_word(u8 *base, u32 at, u32 v) { *reinterpret_cast<u32 *>(bf::runtime::guest_pointer(base, at)) = __builtin_bswap32(v); }
float number(u8 *base, u32 at) { return __builtin_bit_cast(float, word(base, at)); }
void set_number(u8 *base, u32 at, float v) { set_word(base, at, __builtin_bit_cast(u32, v)); }

u32 numbers_of(u8 *base, u32 f)
{
    const u32 data = f ? word(base, f + 8) : 0;
    return data ? word(base, data + 60) : 0;
}
bool is_rack(u8 *base, u32 f)
{
    const u32 n = numbers_of(base, f);
    return n && number(base, n + 148) == kBombsWait && word(base, n + 32) == 5;
}
// Seconds until an empty rack is loaded, 0 for a loaded one.
float wait_of(u8 *base, u32 f)
{
    const u32 state = word(base, f + 68);
    if (state == kReloadFirst || (state == kReloadLast && word(base, f + 76) == kDone)) return std::max(number(base, f + 92), 0.f);
    return state == kReloadDelay || word(base, f + 148) == 0 ? kBombsWait : 0.f;
}

} // namespace

double guns_clock() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

void keep_barrels() { looking = true; }

bool barrel_of(u32 soldier, u32 player, Barrel &out)
{
    std::lock_guard lock(guard);
    const double now = guns_clock();
    for (const auto &[weapon, b] : barrels)
        if (b.who && (b.who == soldier || b.who == player) && now - b.seen < .3) return out = b, true;
    return false;
}

std::vector<Barrel> shots_since_last()
{
    std::lock_guard lock(guard);
    counting = true;
    return std::exchange(shots, {});
}

bool bombs_of_player(Bombs &out)
{
    std::lock_guard lock(guard);
    if (guns_clock() - bombs_at > .4) return false;
    out = bombs;
    return true;
}

} // namespace bf::reborn

using namespace bf::reborn;

REX_HOOK_RAW(sub_821FE890)
{
    const u32 f = ctx.r3.u32 + 4, player = ctx.r5.u32;
    __imp__sub_821FE890(ctx, base);
    // (Without a player it is the server's word that is worked out again, from an earlier moment.)
    if (!player || !is_rack(base, f)) return;
    std::lock_guard lock(guard);
    const float left = wait_of(base, f);
    bombs = {left > 0 ? 0 : int(word(base, f + 148)), 5, left, kBombsWait};
    bombs_at = guns_clock();
}

REX_HOOK_RAW(sub_822E1348)
{
    const u32 f = ctx.r3.u32;
    const float left = !(ctx.r4.u32 & 0xFF) && is_rack(base, f) ? wait_of(base, f) : 0;
    __imp__sub_822E1348(ctx, base);
    if (left <= 0) return;
    set_word(base, f + 68, kReloadLast), set_word(base, f + 76, kDone);
    set_number(base, f + 92, left), set_number(base, f + 80, left);
    std::lock_guard lock(guard);
    if (ready.size() > 256) ready.clear();
    ready[f] = guns_clock() + left;
}

REX_HOOK_RAW(sub_822E1170)
{
    const u32 f = ctx.r3.u32;
    if (is_rack(base, f) && word(base, f + 68) == kReloadLast && word(base, f + 76) == kDone)
    {
        std::lock_guard lock(guard);
        if (const auto it = ready.find(f); it != ready.end()) set_number(base, f + 80, float(std::clamp(it->second - guns_clock(), 0., double(kBombsWait))));
    }
    __imp__sub_822E1170(ctx, base);
}

REX_HOOK_RAW(sub_822E77D8)
{
    const u32 self = ctx.r3.u32, f = word(base, self + 112), who = ctx.r5.u32;
    const float before = f ? number(base, f + 104) : 0;
    __imp__sub_822E77D8(ctx, base);
    const u32 n = looking ? numbers_of(base, f) : 0, places = n ? word(base, self + 116) : 0;
    if (!places) return;
    PPCContext call = ctx;
    call.r1.u64 = ctx.r1.u64 - 0x400;
    const u32 out = (call.r1.u32 + 0x200) & ~15u;
    call.r3.u64 = out, call.r4.u64 = places;
    sub_822DCDF8(call, base);
    Barrel b;
    for (u32 k = 0; k < 3; ++k) b.to[k] = number(base, out + 32 + k * 4), b.at[k] = number(base, out + 48 + k * 4);
    b.rate = number(base, n + 88), b.seen = guns_clock(), b.who = who;
    std::lock_guard lock(guard);
    if (barrels.size() > 1024) barrels.clear();
    Barrel &kept = barrels[self];
    b.fired = kept.fired;
    if (number(base, f + 104) > before)
    {
        b.fired = guns_clock();
        if (counting && shots.size() < 4096) shots.push_back(b);
    }
    kept = b;
}
