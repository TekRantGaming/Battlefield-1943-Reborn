// The game's spin lock on the host: the wait for a lock that another thread holds (0x825DAF10), and the word to who sleeps
// for it when it is free (0x825DB308, 0x825F75E0).
//
// The game draws the parts of its terrain, and gives its meshes their render states, on several threads at once. All of
// them need one table of states, behind a lock of one word. Whoever finds it taken looks at it again and again and never
// gives its processor away. That was right on the console: six hardware threads for six threads of the game, and nothing
// else on them.
//
// A PC takes the processor from a thread at any moment. When that thread holds the lock, the others keep theirs busy with
// looking, and the one that could end it stands ready and gets none. Windows changes nobody before the time slice is
// over: 31 ms, and the picture is late by as much. Measured on three processors on 26 Dec 2026 (docs/r2d/platform.md, "The
// lock that nobody gives up"): one such picture every two to five seconds while anything else wanted a processor.
//
// Here the wait looks for as long as the lock is held as a rule and sleeps on the word then. A processor that has nothing to
// do fetches the thread that holds the lock, and that one wakes a sleeper when it gives the lock back.
//
// - Nobody is forgotten: the sleeper counts itself first and looks at the word then, the other one frees the word first and
//   looks at the count then, both with a full barrier. And a sleep ends after a millisecond or two in any case.
// - The two ways out of the lock are the game's function for it and the end of 0x825F75E0, which has the same steps in
//   itself. The ways in are 0x825DAF10 alone.
// - Who holds the lock looks a state up or makes one. The game's own loop does not end either before the lock is free, so
//   nothing can stand here that did not stand there.
//
// BF_GAME_LOCK=game gives the game's own loop, for the whole run, to compare and as a way back. BF_DEV_LOCK_COUNT=1 writes into
// the log every ten seconds how often the lock was taken and how long the waits were.
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <iterator>

#if defined(_WIN32)
#include <windows.h>
#else
#include <linux/futex.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

#include <immintrin.h>

#include <bf/runtime/context.h>
#include <bf/runtime/function.h>
#include <bf/runtime/hook.h>
#include <bf/runtime/log.h>

REX_EXTERN(__imp__sub_825DAF10);
REX_EXTERN(__imp__sub_825DB308);
REX_EXTERN(__imp__sub_825F75E0);

namespace
{

using Word = std::atomic<u32>;

constexpr u32 kTaken = 0x01000000; // the game's 1 in its byte order
constexpr u64 kLook = 150'000;     // by the processor's clock, at 2 to 5 GHz: 30 to 75 microseconds

std::atomic<u32> g_asleep{0};       // how many sleep for a lock, or are about to
thread_local Word *t_taken = nullptr; // the lock that this thread took last

bool games_lock()
{
    static const bool games = []
    {
        const char *value = std::getenv("BF_GAME_LOCK");
        return value && std::strcmp(value, "game") == 0;
    }();
    return games;
}

bool take(Word &word)
{
    u32 free = 0;
    return word.load(std::memory_order_relaxed) == 0 && word.compare_exchange_strong(free, kTaken, std::memory_order_seq_cst);
}

void sleep_on(Word &word)
{
#if defined(_WIN32)
    u32 taken = kTaken;
    WaitOnAddress(&word, &taken, sizeof(taken), 1);
#else
    const timespec most{0, 1'000'000};
    syscall(SYS_futex, &word, FUTEX_WAIT_PRIVATE, kTaken, &most, nullptr, 0);
#endif
}

void wait_for(Word &word)
{
    const u64 begun = __builtin_ia32_rdtsc();
    while (!take(word))
    {
        if (__builtin_ia32_rdtsc() - begun < kLook)
        {
            _mm_pause();
            continue;
        }
        g_asleep.fetch_add(1, std::memory_order_seq_cst);
        if (word.load(std::memory_order_seq_cst) == kTaken)
            sleep_on(word);
        g_asleep.fetch_sub(1, std::memory_order_seq_cst);
    }
}

// After the word is free. The game frees it with a locked exchange, which is a full barrier.
void wake(Word *word)
{
    if (word == nullptr || g_asleep.load(std::memory_order_seq_cst) == 0)
        return;
#if defined(_WIN32)
    WakeByAddressSingle(word);
#else
    syscall(SYS_futex, word, FUTEX_WAKE_PRIVATE, 1, nullptr, nullptr, 0);
#endif
}

// The count for BF_DEV_LOCK_COUNT.
constexpr u64 kSteps[] = {20, 50, 100, 300, 1000, 5000}; // microseconds
std::atomic<u64> g_takes{0}, g_waits[std::size(kSteps) + 1] = {}, g_longest{0};

void count(u64 ticks)
{
    static const double ticks_a_us = []
    {
        const u64 from = __builtin_ia32_rdtsc();
        timespec a{}, b{};
        std::timespec_get(&a, TIME_UTC);
        do
            std::timespec_get(&b, TIME_UTC);
        while ((b.tv_sec - a.tv_sec) * 1e6 + (b.tv_nsec - a.tv_nsec) / 1e3 < 2000.0);
        return double(__builtin_ia32_rdtsc() - from) / 2000.0;
    }();
    static std::atomic<u64> told{__builtin_ia32_rdtsc()};
    const u64 us = u64(double(ticks) / ticks_a_us);
    std::size_t step = 0;
    while (step < std::size(kSteps) && us >= kSteps[step])
        ++step;
    if (ticks != 0)
        ++g_waits[step];
    for (u64 before = g_longest; before < us && !g_longest.compare_exchange_weak(before, us);)
        ;
    const u64 takes = ++g_takes, now = __builtin_ia32_rdtsc();
    u64 last = told;
    if (double(now - last) < ticks_a_us * 1e7 || !told.compare_exchange_strong(last, now))
        return;
    bf::runtime::log_message(bf::runtime::LogLevel::info,
                             "the game's lock: taken {} times, waited under 20 us {}, 50 us {}, 100 us {}, 300 us {}, 1 ms {}, 5 ms {}, "
                             "longer {}, the longest {} us",
                             {takes, g_waits[0].load(), g_waits[1].load(), g_waits[2].load(), g_waits[3].load(), g_waits[4].load(),
                              g_waits[5].load(), g_waits[6].load(), g_longest.exchange(0)});
}

bool counts()
{
    static const bool wanted = std::getenv("BF_DEV_LOCK_COUNT") != nullptr;
    return wanted;
}

} // namespace

REX_HOOK_RAW(sub_825DAF10)
{
    Word &word = *reinterpret_cast<Word *>(bf::runtime::guest_pointer(base, ctx.r3.u32));
    const u64 from = counts() ? __builtin_ia32_rdtsc() : 0;
    const bool free = from != 0 && word.load(std::memory_order_relaxed) == 0;
    if (games_lock())
        __imp__sub_825DAF10(ctx, base);
    else if (!take(word))
        wait_for(word);
    t_taken = &word;
    if (from != 0)
        count(free ? 0 : __builtin_ia32_rdtsc() - from);
}

REX_HOOK_RAW(sub_825DB308)
{
    Word *const word = reinterpret_cast<Word *>(bf::runtime::guest_pointer(base, ctx.r3.u32));
    __imp__sub_825DB308(ctx, base);
    wake(word);
}

REX_HOOK_RAW(sub_825F75E0)
{
    __imp__sub_825F75E0(ctx, base);
    wake(t_taken); // it takes no other lock of this kind
}
