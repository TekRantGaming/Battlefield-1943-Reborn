// The kernel as Reborn's code reads it, on the host's threads.

#include <bf/reborn/kernel.h>
#include <bf/reborn/log.h>
#include <bf/reborn/settings.h>
#include <bf/runtime/dispatch.h>

#include <SDL3/SDL_locale.h>
#include <SDL3/SDL_stdinc.h>

#include <atomic>
#include <cstdio>
#include <memory>
#include <string_view>

REXCVAR_DECLARE(std::uint32_t, user_language);

namespace bf::reborn
{
namespace
{
std::atomic<Host *> g_host{nullptr};
}

Host *host()
{
    return g_host.load(std::memory_order_acquire);
}

void set_host(Host *value)
{
    g_host.store(value, std::memory_order_release);
}

namespace
{
constexpr std::uint32_t kEnglish = 1;
constexpr std::uint32_t kLanguageEnd = 18; // one past the last, Simplified Chinese

struct LanguageCode
{
    std::string_view code;
    std::uint32_t language;
};
constexpr LanguageCode kLanguageCodes[] = {
    {"en", kEnglish}, {"ja", 2},  {"de", 3},  {"fr", 4},  {"es", 5},  {"it", 6},  {"ko", 7},
    {"pt", 9},        {"pl", 11}, {"ru", 12}, {"sv", 13}, {"tr", 14}, {"nb", 15}, {"no", 15},
    {"nl", 16},
};

// SDK 0.12's src/xam/language.cpp. 0: none of the console's.
std::uint32_t language_of(const SDL_Locale &locale)
{
    const auto is = [](const char *text, std::string_view code)
    { return text && SDL_strlen(text) == code.size() && SDL_strncasecmp(text, code.data(), code.size()) == 0; };
    if (is(locale.language, "zh"))
        return is(locale.country, "TW") || is(locale.country, "HK") || is(locale.country, "MO") ? 8 : 17;
    for (const LanguageCode &entry : kLanguageCodes)
        if (is(locale.language, entry.code))
            return entry.language;
    return 0;
}
} // namespace

std::uint32_t resolve_title_language(std::uint32_t setting)
{
    if (setting >= kLanguageEnd)
    {
        REXLOG_WARN("kernel.user_language {} is not a title language, using English", setting);
        return kEnglish;
    }
    if (setting)
        return setting;
    int count = 0;
    const std::unique_ptr<SDL_Locale *, decltype(&SDL_free)> locales(SDL_GetPreferredLocales(&count), &SDL_free);
    for (int i = 0; locales && i < count; ++i)
        if (const std::uint32_t language = locales.get()[i] ? language_of(*locales.get()[i]) : 0)
            return language;
    return kEnglish;
}

std::uint32_t title_language()
{
    static const std::uint32_t language = resolve_title_language(REXCVAR_GET(user_language));
    return language;
}

} // namespace bf::reborn

namespace rex
{
namespace
{

std::atomic<system::KernelState *> g_kernel{nullptr};

} // namespace

namespace runtime
{

ThreadState *ThreadState::Get()
{
    const bf::runtime::GuestThread thread = bf::runtime::current_thread();
    if (!thread.ctx)
        return nullptr;
    thread_local ThreadState state;
    state.bind(thread.ctx);
    return &state;
}

rex::memory::Memory *ThreadState::GetAddressSpace() const
{
    system::KernelState *kernel = system::kernel_state();
    return kernel ? kernel->memory() : nullptr;
}

u32 ThreadState::GetThreadID() const
{
    bf::reborn::Host *host = bf::reborn::host();
    return host ? host->current_thread_id() : 0;
}

PPCFunc *FunctionDispatcher::GetFunction(u32 guest_address) const
{
    const bf::runtime::FunctionTable *table = bf::runtime::FunctionTable::current();
    return table ? table->get(guest_address) : nullptr;
}

} // namespace runtime

namespace kernel
{

std::vector<std::shared_ptr<ListedThread>> ThreadRegistry::All() const
{
    std::vector<std::shared_ptr<ListedThread>> out;
    for (::bf::reborn::GuestThreadInfo &info : host_.guest_threads())
        out.push_back(std::make_shared<ListedThread>(std::move(info)));
    return out;
}

} // namespace kernel

namespace system
{

KernelState::KernelState(bf::reborn::Host &host)
    : host_(host), memory_(host.guest_space(), host.virtual_base(), host.physical_base()), runtime_(host)
{
    g_kernel.store(this, std::memory_order_release);
}

KernelState::~KernelState()
{
    KernelState *self = this;
    g_kernel.compare_exchange_strong(self, nullptr);
}

std::unique_ptr<util::XdbfGameData> KernelState::title_xdbf() const
{
    const bf::reborn::TitleData data = host_.title_data();
    return std::make_unique<util::XdbfGameData>(data.data, data.size);
}

u32 KernelState::title_id() const
{
    return host_.title_id();
}

void KernelState::LoadAchievementsData(const std::filesystem::path &user_root)
{
    const std::unique_ptr<util::XdbfGameData> data = title_xdbf();
    achievements_.ReplaceAchievements(data->is_valid() ? data->achievements(bf::reborn::title_language())
                                                       : std::vector<AchievementInfo>{});
    if (user_root.empty())
        return;
    char name[24];
    std::snprintf(name, sizeof(name), "%08X.toml", title_id());
    achievements_.SetUnlockSavePath(user_root / "achievements" / name);
    achievements_.LoadUnlockState();
}

void KernelState::TerminateTitle()
{
    host_.terminate_title();
}

KernelState *kernel_state()
{
    return g_kernel.load(std::memory_order_acquire);
}

} // namespace system
} // namespace rex
