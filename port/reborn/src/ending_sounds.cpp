// The sounds that are ending: the game's list of them (0x827063C0) and its wait for them at the end of a level
// (0x826FF2F0).
//
// WHAT THE GAME DOES
//
// A sound that is stopped goes into a list and leaves it when all of its voices have ended, after 0.3 s at most. At the
// end of a level the game stops every sound and waits until the list is empty, for 401 rounds of 10 ms. Then it goes on
// and leaves what is still in the list where it is. In a half hour of 26 Dec 2026 a sound got lost there early, and each
// of the four changes of the map after it stood still for 4 seconds more.
//
// HOW A SOUND GETS LOST
//
// By reading the game's code. A source voice, the kind that plays waves, ends in two steps: its own stop (0x82708548)
// empties its list of waiting waves and asks for the end of the one that plays, and the voice is let go when that end
// has come. The stop of a whole group (0x827060A8) leaves those steps out for a group that counts as idle, since the
// voices were told when it went idle (0x82706020). But a sound that went idle can start a wave again before its voices
// have ended, and it still counts as idle then. If the game stops it now, no voice hears of it: a wave that loops plays
// on for ever, and so does a voice that has a wave waiting, since it takes none any more and does not end with one.
//
// WHAT IS DONE HERE
//
// A sound that has been ending for a second is stopped once more, by the game's own function and as a group that is not
// idle. All of its voices are told then, and it leaves the list as every other. The log has a line about it, so that a
// player's log shows it too. The wait at the end of a level does so after a quarter of a second, and it takes one second
// at most as long as the sound's own thread goes on. If that thread stands still, the sounds cannot end, and the game's
// 401 rounds stay: what follows the wait gives the waves' memory back. A sound that a wait gave up is not waited for by
// the next one.
//
// BF_ENDING_SOUNDS=game gives the game's own way, with the line in the log; =wait only the shorter wait.
// BF_DEV_LOSE_SOUND=3 loses the third sound that is stopped while it plays a wave that loops, in the way above.
//
// THE OBJECTS
//
// The list: +0 the first node, a node: +0 the next one, +8 the sound. A sound: +48 its group of voices. A group: +0 its
// voices, +4 how many, and four bytes: +12 idle, +13 a voice is busy, +14 its stop is asked for, +15 it has ended. A
// voice: +0 its functions, +20 its player, +40 its flags in 16 bits (4 its stop is asked for, 8 it has ended, 16 it is
// busy, 32 its wave is over), and a source voice: +44 and +48 the first and the last of the waves that wait, 28 bytes
// each, +208 the wave that plays, +232 its flags. A wave: +12 its path.
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <format>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#else
#include <sys/uio.h>
#include <unistd.h>
#endif

#include <bf/reborn/log.h>
#include <bf/runtime/context.h>
#include <bf/runtime/dispatch.h>
#include <bf/runtime/function.h>
#include <bf/runtime/hook.h>

REX_EXTERN(__imp__sub_827063C0);
REX_EXTERN(__imp__sub_826FF2F0);
REX_EXTERN(__imp__sub_82706148); // (sound): stops it, when it goes into the list
REX_EXTERN(sub_827060A8);        // (mixer, group): stops the group's voices
REX_EXTERN(sub_827170F0);        // the game's list of all sounds
REX_EXTERN(sub_827165B0);        // (that list): stops each of them
REX_EXTERN(sub_82652130);        // (milliseconds): sleeps
REX_EXTERN(sub_826FD920);        // what follows the wait

namespace
{

using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

constexpr u32 kMixer = 0x82CC2208, kAfterTheWait = 0x82CC3158; // where the game keeps their addresses
constexpr u32 kRound = 0x82001A20;                             // the length of a round for the sounds, a float
constexpr u32 kSourceVoice = 0x820517C4;                       // the functions of a voice that plays waves
constexpr u32 kLists = 528, kEnding = 32;                      // in the sound system: the lists, in them: those that end
constexpr u32 kUpdate = 68;                                    // the sound system's function for a round
constexpr u32 kCommands = 232;                                 // in the audio system: how often its thread took its orders
constexpr u32 kFrame = 128;
constexpr u32 kLoops = 0x02000000;

constexpr auto kInPlay = 1000ms, kAtTheEnd = 250ms, kLongest = 1000ms, kStays = 2000ms;
constexpr u32 kLooks = 20;  // a sound that was not looked at so often has not been ending for long, whatever the clock says
constexpr int kRounds = 400; // the game's

enum class Whose
{
    ours,
    wait, // the shorter wait alone
    games
};

Whose whose()
{
    static const Whose value = []
    {
        const char *text = std::getenv("BF_ENDING_SOUNDS");
        if (text && std::strcmp(text, "game") == 0)
            return Whose::games;
        return text && std::strcmp(text, "wait") == 0 ? Whose::wait : Whose::ours;
    }();
    return value;
}

struct Ending
{
    u32 node, sound;
    Clock::time_point since;
    std::string waves; // read when it comes: the end of a level gives the waves back
    u32 looks = 0;
    bool told = false, said = false, given_up = false;
};

std::mutex g_mutex; // the game has its own lock around both; this one is for the list here alone
std::vector<Ending> g_ending;
bool g_at_the_end = false; // the wait at the end of a level goes on
int g_lines = 0;

// The memory of the game, which this reads only for a line of the log and may be wrong about.
bool copy(u8 *base, u32 address, void *to, std::size_t bytes)
{
    void *const from = bf::runtime::guest_pointer(base, address);
#if defined(_WIN32)
    SIZE_T done = 0;
    return ReadProcessMemory(GetCurrentProcess(), from, to, bytes, &done) && done == bytes;
#else
    const iovec here{to, bytes}, there{from, bytes};
    return process_vm_readv(getpid(), &here, 1, &there, 1, 0) == ssize_t(bytes);
#endif
}

u32 load32(u8 *base, u32 address)
{
    u32 value;
    std::memcpy(&value, bf::runtime::guest_pointer(base, address), sizeof(value));
    return __builtin_bswap32(value);
}

u32 load8(u8 *base, u32 address)
{
    return *static_cast<const u8 *>(bf::runtime::guest_pointer(base, address));
}

void store8(u8 *base, u32 address, u8 value)
{
    *static_cast<u8 *>(bf::runtime::guest_pointer(base, address)) = value;
}

void store32(u8 *base, u32 address, u32 value)
{
    value = __builtin_bswap32(value);
    std::memcpy(bf::runtime::guest_pointer(base, address), &value, sizeof(value));
}

// A call through the table of the game's functions, as the game code makes it.
void call_address(PPCContext &ctx, u8 *base, u32 address)
{
    const bf::runtime::CodeLayout &layout = bf::runtime::FunctionTable::current()->layout;
    PPCFunc *function = nullptr;
    std::memcpy(&function, base + layout.table_address() + u64(address - layout.code_base) * 2, sizeof(function));
    function(ctx, base);
}

// A frame of the game's stack for the calls that are made here.
class Frame
{
  public:
    Frame(PPCContext &ctx, u8 *base) : ctx_(ctx), back_(ctx.lr)
    {
        store32(base, ctx.r1.u32 - 8, u32(back_));
        store32(base, ctx.r1.u32 - kFrame, ctx.r1.u32);
        ctx.r1.u32 -= kFrame;
    }
    ~Frame()
    {
        ctx_.r1.s64 = ctx_.r1.s64 + kFrame;
        ctx_.lr = back_;
    }
    Frame(const Frame &) = delete;
    Frame &operator=(const Frame &) = delete;

  private:
    PPCContext &ctx_;
    const u64 back_;
};

std::string path_of(u8 *base, u32 wave)
{
    char text[128];
    u32 at = 0;
    if (!wave || !copy(base, wave + 12, &at, sizeof(at)) || !at || !copy(base, __builtin_bswap32(at), text, sizeof(text)))
        return {};
    std::size_t length = 0;
    while (length < sizeof(text) && text[length] > ' ' && text[length] < 127)
        ++length;
    return std::string(text, length);
}

// The voices of a sound, one after the other.
template <typename Call>
void each_voice(u8 *base, u32 group, const Call &call)
{
    const u32 count = std::min(load32(base, group + 4), 32u), all = load32(base, group);
    for (u32 i = 0; i < count; ++i)
        if (const u32 voice = load32(base, all + 4 * i))
            call(voice, load32(base, voice) == kSourceVoice);
}

// How many waves wait at a source voice.
u32 waiting_at(u8 *base, u32 voice)
{
    const u32 first = load32(base, voice + 44);
    return first ? (load32(base, voice + 48) - first) / 28 : 0;
}

// The waves that a sound plays, for the log.
std::string waves_of(u8 *base, u32 sound)
{
    std::string names;
    const u32 group = load32(base, sound + 48);
    if (group)
        each_voice(base, group,
                   [&](u32 voice, bool source)
                   {
                       if (!source)
                           return;
                       std::string path = path_of(base, load32(base, voice + 208));
                       if (path.empty() && waiting_at(base, voice))
                           path = path_of(base, load32(base, load32(base, voice + 44)));
                       if (!path.empty() && names.find(path) == std::string::npos)
                           names += (names.empty() ? "" : ", ") + path;
                   });
    return names;
}

// A sound and the state of its voices, for the log.
std::string described(u8 *base, u32 sound, const std::string &waves)
{
    const u32 group = load32(base, sound + 48);
    if (!group)
        return std::format("{} (sound {:08X} without voices)", waves, sound);
    std::string states;
    u32 voices = 0, open = 0;
    each_voice(base, group,
               [&](u32 voice, bool source)
               {
                   const u32 flags = load32(base, voice + 40) >> 16;
                   ++voices;
                   open += (flags & 8) == 0;
                   states += std::format(" {}{:04X}", source ? "" : "bus ", flags);
                   if (source && (load32(base, voice + 232) & kLoops))
                       states += " loops";
                   if (const u32 waiting = source ? waiting_at(base, voice) : 0)
                       states += std::format(" {} waiting", waiting);
               });
    return std::format("{} (sound {:08X}, group {:08X} {:08X}, {} of {} voices have not ended:{})",
                       waves.empty() ? "a sound whose wave is not known" : waves, sound, group, load32(base, group + 12),
                       open, voices, states);
}

// The game's own stop for a group, with its voices told in any case.
void stop_again(PPCContext &ctx, u8 *base, u32 sound)
{
    const u32 group = load32(base, sound + 48);
    if (!group || load8(base, group + 15) != 0)
        return;
    store8(base, group + 12, 0);
    ctx.r3.u64 = load32(base, kMixer);
    ctx.r4.u64 = group;
    ctx.lr = 0x82706198;
    sub_827060A8(ctx, base);
}

// After each round: which sounds are still there, and since when.
void look(PPCContext &ctx, u8 *base, u32 lists)
{
    struct Late
    {
        u32 sound;
        std::string waves;
        double seconds;
        bool tell, line;
    };
    std::vector<Late> late;
    {
        const std::lock_guard lock(g_mutex);
        const auto now = Clock::now();
        static std::vector<Ending> before;
        before.swap(g_ending);
        g_ending.clear();
        const u32 list = lists + kEnding;
        for (u32 node = load32(base, list); node && node != list && g_ending.size() < 256; node = load32(base, node))
        {
            const u32 sound = load32(base, node + 8);
            const auto known = std::find_if(before.begin(), before.end(),
                                            [&](const Ending &e) { return e.node == node && e.sound == sound; });
            Ending entry = known == before.end() ? Ending{node, sound, now, waves_of(base, sound)} : std::move(*known);
            const auto age = now - entry.since;
            if (++entry.looks >= kLooks)
            {
                const bool first = !entry.told && age >= (g_at_the_end ? kAtTheEnd : kInPlay);
                const bool stays = entry.told && !entry.said && age >= kStays;
                entry.told |= first;
                entry.said |= stays;
                if (first || stays)
                    late.push_back({sound, entry.waves, std::chrono::duration<double>(age).count(), first,
                                    g_lines++ < 60});
            }
            g_ending.push_back(std::move(entry));
        }
    }
    for (const Late &one : late)
    {
        const bool tells = one.tell && whose() == Whose::ours;
        if (one.line)
            REXLOG_WARN("A sound has been ending for {:.1f} s{}: {}", one.seconds,
                        tells      ? ", its voices are told to stop once more"
                        : one.tell ? ""
                                   : " and does not leave the game's list",
                        described(base, one.sound, one.waves));
        if (tells)
        {
            const Frame frame(ctx, base);
            stop_again(ctx, base, one.sound);
        }
    }
}

// Whether a sound is in the list that no earlier wait gave up.
bool one_to_wait_for(u8 *base, u32 lists)
{
    const std::lock_guard lock(g_mutex);
    const u32 list = lists + kEnding;
    u32 seen = 0;
    for (u32 node = load32(base, list); node && node != list && seen < 256; node = load32(base, node), ++seen)
    {
        const u32 sound = load32(base, node + 8);
        if (std::none_of(g_ending.begin(), g_ending.end(),
                         [&](const Ending &e) { return e.node == node && e.sound == sound && e.given_up; }))
            return true;
    }
    return false;
}

void give_up(u8 *base, double seconds)
{
    const std::lock_guard lock(g_mutex);
    for (Ending &entry : g_ending)
    {
        if (!entry.given_up)
            REXLOG_WARN("The end of the level goes on after {:.1f} s without waiting for {}", seconds,
                        described(base, entry.sound, entry.waves));
        entry.given_up = true;
    }
}

u32 taken_orders(u8 *base)
{
    const u32 mixer = load32(base, kMixer), audio = mixer ? load32(base, mixer) : 0;
    return audio ? load32(base, audio + kCommands) : 0;
}

// Whether a voice of the group plays a wave that loops and has not been told to stop.
bool plays_a_loop(u8 *base, u32 group)
{
    if (load32(base, group + 12) != 0x00010000) // busy, not idle, no stop
        return false;
    bool found = false;
    each_voice(base, group,
               [&](u32 voice, bool source)
               {
                   found |= source && load32(base, voice + 20) && (load32(base, voice + 232) & kLoops) &&
                            !(load32(base, voice + 40) >> 16 & 0x2C);
               });
    return found;
}

} // namespace

// (lists): a round of the sounds that are ending. The game calls it when there is one. It gives nothing back: its one caller
// (0x8270D738) reads no register behind the call.
REX_HOOK_RAW(sub_827063C0)
{
    const u32 lists = ctx.r3.u32;
    __imp__sub_827063C0(ctx, base);
    look(ctx, base, lists);
}

// (sound): the stop of a sound.
REX_HOOK_RAW(sub_82706148)
{
    static const int wanted = []
    {
        const char *text = std::getenv("BF_DEV_LOSE_SOUND");
        return text ? std::atoi(text) : 0;
    }();
    if (wanted > 0) [[unlikely]]
    {
        static int found = 0;
        const u32 sound = ctx.r3.u32, group = load32(base, sound + 48);
        if (found < wanted && group && plays_a_loop(base, group) && ++found == wanted)
        {
            REXLOG_WARN("BF_DEV_LOSE_SOUND: from here on this one is lost: {}", described(base, sound, waves_of(base, sound)));
            store8(base, group + 12, 1);
        }
    }
    __imp__sub_82706148(ctx, base);
}

// (sound system): the end of a level's sounds.
REX_HOOK_RAW(sub_826FF2F0)
{
    if (whose() == Whose::games)
    {
        __imp__sub_826FF2F0(ctx, base);
        return;
    }
    const u32 system = ctx.r3.u32;
    const Frame frame(ctx, base);
    ctx.lr = 0x826FF314;
    sub_827170F0(ctx, base);
    ctx.lr = 0x826FF318;
    sub_827165B0(ctx, base);

    const u32 lists = load32(base, system + kLists), orders = taken_orders(base);
    const float round_length = __builtin_bit_cast(float, load32(base, kRound));
    const auto began = Clock::now();
    const auto waited = [began] { return Clock::now() - began; };
    {
        const std::lock_guard lock(g_mutex);
        g_at_the_end = true;
    }
    int round = 0;
    bool longest = false;
    while (one_to_wait_for(base, lists))
    {
        longest = round > kRounds || (waited() >= kLongest && round >= 30 && taken_orders(base) - orders >= 30);
        if (longest)
            break;
        ++round;
        ctx.r3.u64 = system;
        ctx.f1.f64 = double(round_length);
        ctx.lr = 0x826FF35C;
        call_address(ctx, base, load32(base, load32(base, system) + kUpdate));
        ctx.r3.u64 = 10;
        ctx.lr = 0x826FF364;
        sub_82652130(ctx, base);
    }
    {
        const std::lock_guard lock(g_mutex);
        g_at_the_end = false;
    }
    if (longest)
        give_up(base, std::chrono::duration<double>(waited()).count());

    ctx.r3.u64 = load32(base, kAfterTheWait);
    ctx.lr = 0x826FF3F4;
    sub_826FD920(ctx, base);
}
