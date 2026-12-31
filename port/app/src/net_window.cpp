// Two games that wait for each other, and the way out.
//
// The game numbers the packets it sends to the other side. Each packet also carries an answer: the number of the last
// one that came from there, and a bit for each of the 32 before it. At most 31 may be on their way without an answer.
// Then the game sends nothing but its answer, every 1.5 s, and all of these carry one number (82751D40 gives a new one
// only while there is room). 82746478 judges a packet that came: it takes one with a newer number and throws away
// every other.
//
// So when nothing passes for a while in either direction, both sides stop with 31 packets out. The first answers that
// pass then are old ones. All later ones carry a number the other side has seen, so they are thrown away with the
// answer in them. Neither side hears any more that its packets came, and after 30 s without one the server lets the
// player go. Reborn sends 20 and 30 packets a second, more than the console, so 1.6 s without a packet are enough:
// docs/r2d/net.md.
//
// Here the answer counts where the number is the one that came last. That is the only thing changed: the packet is
// still thrown away, and what the game keeps of it (the number, the bits, when the other side was heard) stays as it
// was. One side that does so frees both.
//
// The window, an object of the game (82750790 makes it; all numbers in the game's byte order):
//   +52 our last number that was answered, +56 the last number that came, +60 how many may be on their way (32),
//   +68 the mask of a number (1023), +72 our last number,
//   +80 the answer of the packet just read, +84 its number, +88 its bits
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <string>

#include <bf/runtime/hook.h>
#include <bf/runtime/log.h>

namespace
{

using bf::runtime::LogLevel;
using bf::runtime::write_log;
using std::uint32_t;
using std::uint8_t;

constexpr uint32_t kAnswered = 52, kCame = 56, kMask = 68, kSent = 72, kAnswer = 80, kNumber = 84, kBits = 88;
constexpr uint32_t kPastTheEnd = 28; // of the stream of bits: more was read than came

uint32_t load(const uint8_t *base, uint32_t address)
{
    const uint8_t *p = base + address;
    return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}

// Our packets that wait for an answer.
uint32_t waiting(const uint8_t *base, uint32_t window)
{
    return (load(base, window + kSent) - load(base, window + kAnswered)) & load(base, window + kMask);
}

} // namespace

REX_EXTERN(__imp__sub_82746478);
REX_EXTERN(__imp__sub_8274DE10);
REX_EXTERN(sub_8274F800); // (window, answer, bits): works through an answer; an old one changes nothing

REX_HOOK_RAW(sub_82746478)
{
    const uint32_t window = ctx.r3.u32, stream = ctx.r4.u32;
    __imp__sub_82746478(ctx, base);
    if (ctx.r3.u32 || base[stream + kPastTheEnd])
        return;
    if ((load(base, window + kNumber) - load(base, window + kCame)) & load(base, window + kMask))
        return;
    const uint32_t before = waiting(base, window);
    ctx.r3.u64 = window;
    ctx.r4.u64 = load(base, window + kAnswer);
    ctx.r5.u64 = load(base, window + kBits);
    sub_8274F800(ctx, base);
    ctx.r3.u64 = 0;

    static std::atomic<uint32_t> times{0};
    const uint32_t after = waiting(base, window);
    if (after == before)
        return;
    const uint32_t n = ++times;
    if (n <= 20 || n % 100 == 0)
        write_log(LogLevel::info,
                  "BF net: the line was held up and both sides waited for each other: the answer in a packet sent "
                  "again counts, {} of our {} waiting packets are answered (time {})",
                  before - after, before, n);
}

// A connection is taken down. Who asked for it stands in the log: the end of a match looks the same to a player,
// whatever ended it.
REX_HOOK_RAW(sub_8274DE10)
{
    std::string callers;
    uint32_t frame = ctx.r1.u32;
    for (int i = 0; i < 6 && frame >= 0x70000000u && frame < 0x80000000u; ++i)
    {
        const uint32_t back = load(base, frame);
        if (back <= frame || back >= 0x80000000u)
            break;
        char text[12];
        std::snprintf(text, sizeof(text), " %08X", load(base, back - 8));
        callers += text;
        frame = back;
    }
    write_log(LogLevel::info, "BF net: connection {:08X} ends (from {:08X}{})", ctx.r4.u32, uint32_t(ctx.lr), callers);
    __imp__sub_8274DE10(ctx, base);
}
