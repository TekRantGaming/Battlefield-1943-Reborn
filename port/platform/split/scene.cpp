// The picture behind the main menu (scene.h).
#include "scene.h"

#include "screen.h"

#include <cstdlib>
#include <mutex>
#include <utility>

namespace bf::split::scene
{

namespace detail
{
std::atomic<bool> g_alive{false}, g_wanted{false}, g_refused{false};
std::atomic<std::uint64_t> g_drawn{0};
}

namespace
{
std::atomic<Link *> g_link{nullptr};
std::mutex g_still_lock;
std::function<void(Still)> g_take; // under g_still_lock
std::atomic<bool> g_asked{false}, g_own{false};
std::atomic<std::uint64_t> g_memory{0};
}

bool mine()
{
    static const bool is = [] {
#if defined(_MSC_VER)
#pragma warning(suppress : 4996)
#endif
        const char *const word = std::getenv(kWord);
        return word && *word == '1';
    }();
    return is;
}

Link *link() { return g_link.load(std::memory_order_acquire); }

Link *make(std::string *error)
{
    if (Link *const there = link())
        return there;
    auto *const made = new Link(); // its end is the program's
    if (!made->make(error))
    {
        delete made;
        return nullptr;
    }
    g_link.store(made, std::memory_order_release);
    return made;
}

bool ready()
{
    const Link *const l = link();
    return l && alive() && Second(l->block()->state.load()) == Second::kPlays;
}

void tell_ready()
{
    if (Block *const b = mine() ? block() : nullptr)
        b->state.store(std::uint32_t(Second::kPlays));
}

void ask_still(std::function<void(Still)> take)
{
    std::lock_guard hold(g_still_lock);
    g_take = std::move(take);
    g_asked.store(true, std::memory_order_release);
}

bool still_asked() { return g_asked.load(std::memory_order_acquire); }

void give_still(Still still)
{
    std::function<void(Still)> take;
    {
        std::lock_guard hold(g_still_lock);
        take = std::exchange(g_take, nullptr);
        g_asked.store(false, std::memory_order_release);
    }
    if (take)
        take(std::move(still));
}

void tell_card(Card card)
{
    g_own.store(card.own, std::memory_order_relaxed);
    g_memory.store(card.memory, std::memory_order_release);
}

Card card() { return {g_memory.load(std::memory_order_acquire), g_own.load(std::memory_order_relaxed)}; }

} // namespace bf::split::scene
