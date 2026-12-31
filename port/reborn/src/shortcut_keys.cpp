#include <bf/reborn/log.h>
#include <bf/reborn/shortcut_keys.h>

#include <utility>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace bf::reborn
{
namespace
{

constexpr const char *kNames[kTypingAids] = {"Sticky Keys", "Filter Keys", "Toggle Keys"};

#if defined(_WIN32)

template <typename Aid>
bool aid_flags(UINT get, UINT set, std::uint32_t *read, const std::uint32_t *wanted)
{
    Aid aid{};
    aid.cbSize = sizeof(aid);
    if (!SystemParametersInfoW(get, sizeof(aid), &aid, 0))
        return false;
    if (read)
        *read = aid.dwFlags;
    if (!wanted)
        return true;
    aid.dwFlags = *wanted;
    return SystemParametersInfoW(set, sizeof(aid), &aid, 0) != FALSE; // 0: not into the player's profile
}

bool ask(TypingAid aid, std::uint32_t *read, const std::uint32_t *wanted)
{
    switch (aid)
    {
    case TypingAid::sticky_keys: return aid_flags<STICKYKEYS>(SPI_GETSTICKYKEYS, SPI_SETSTICKYKEYS, read, wanted);
    case TypingAid::filter_keys: return aid_flags<FILTERKEYS>(SPI_GETFILTERKEYS, SPI_SETFILTERKEYS, read, wanted);
    case TypingAid::toggle_keys: return aid_flags<TOGGLEKEYS>(SPI_GETTOGGLEKEYS, SPI_SETTOGGLEKEYS, read, wanted);
    }
    return false;
}

static_assert(kAidOn == SKF_STICKYKEYSON && kAidShortcut == SKF_HOTKEYACTIVE && kAidAsksFirst == SKF_CONFIRMHOTKEY);
static_assert(kAidOn == FKF_FILTERKEYSON && kAidShortcut == FKF_HOTKEYACTIVE && kAidAsksFirst == FKF_CONFIRMHOTKEY);
static_assert(kAidOn == TKF_TOGGLEKEYSON && kAidShortcut == TKF_HOTKEYACTIVE && kAidAsksFirst == TKF_CONFIRMHOTKEY);

// The notes. A volatile key is in memory only, and gone when the player signs out.
constexpr const wchar_t *kNoteKey = L"Software\\Battlefield 1943 Reborn, resting shortcuts";
constexpr const wchar_t *kNoteNames[kTypingAids] = {L"Sticky Keys", L"Filter Keys", L"Toggle Keys"};

bool keep_note(TypingAid aid, const AidNote &note)
{
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kNoteKey, 0, nullptr, REG_OPTION_VOLATILE, KEY_SET_VALUE, nullptr, &key,
                        nullptr) != ERROR_SUCCESS)
        return false;
    const std::uint64_t both = std::uint64_t(note.before) << 32 | note.now;
    const LSTATUS kept = RegSetValueExW(key, kNoteNames[static_cast<int>(aid)], 0, REG_QWORD,
                                        reinterpret_cast<const BYTE *>(&both), sizeof(both));
    RegCloseKey(key);
    return kept == ERROR_SUCCESS;
}

bool read_note(TypingAid aid, AidNote &note)
{
    std::uint64_t both = 0;
    DWORD size = sizeof(both);
    if (RegGetValueW(HKEY_CURRENT_USER, kNoteKey, kNoteNames[static_cast<int>(aid)], RRF_RT_REG_QWORD, nullptr, &both,
                     &size) != ERROR_SUCCESS)
        return false;
    note = {static_cast<std::uint32_t>(both >> 32), static_cast<std::uint32_t>(both)};
    return true;
}

void drop_note(TypingAid aid)
{
    RegDeleteKeyValueW(HKEY_CURRENT_USER, kNoteKey, kNoteNames[static_cast<int>(aid)]);
}

#else

bool ask(TypingAid, std::uint32_t *, const std::uint32_t *)
{
    return false;
}
bool keep_note(TypingAid, const AidNote &)
{
    return false;
}
bool read_note(TypingAid, AidNote &)
{
    return false;
}
void drop_note(TypingAid) {}

#endif

} // namespace

void ShortcutKeys::take_over_locked()
{
    for (int i = 0; i < kTypingAids; ++i)
    {
        const auto aid = static_cast<TypingAid>(i);
        AidNote note;
        std::uint32_t flags = 0;
        if (changed_[i].yes || !calls_.read_note(aid, note))
            continue;
        if (calls_.get(aid, flags) && flags == note.now)
            changed_[i] = {true, note};
        else
            calls_.drop_note(aid); // the player has chosen something new since
    }
}

void ShortcutKeys::take_over()
{
    const std::lock_guard lock(mutex_);
    take_over_locked();
}

void ShortcutKeys::rest()
{
    const std::lock_guard lock(mutex_);
    take_over_locked();
    for (int i = 0; i < kTypingAids; ++i)
    {
        const auto aid = static_cast<TypingAid>(i);
        std::uint32_t before = 0;
        if (changed_[i].yes || !calls_.get(aid, before))
            continue;
        if ((before & (kAidOn | kAidShortcut | kAidAsksFirst)) != (kAidShortcut | kAidAsksFirst))
            continue;
        const AidNote note{before, before & ~(kAidShortcut | kAidAsksFirst)};
        if (!calls_.keep_note(aid, note))
            continue; // nobody could give it back after a kill
        if (!calls_.set(aid, note.now))
        {
            calls_.drop_note(aid);
            continue;
        }
        changed_[i] = {true, note};
        if (!std::exchange(told_[i], true))
            REXLOG_INFO("Windows' shortcut for {} rests while the game has the keyboard", kNames[i]);
    }
}

void ShortcutKeys::back()
{
    const std::unique_lock lock(mutex_, std::try_to_lock); // a crash inside rest() waits for nobody
    if (!lock.owns_lock())
        return;
    for (int i = 0; i < kTypingAids; ++i)
    {
        Changed &change = changed_[i];
        if (!change.yes)
            continue;
        change.yes = false;
        const auto aid = static_cast<TypingAid>(i);
        std::uint32_t flags = 0;
        if (calls_.get(aid, flags) && flags == change.note.now) // else somebody has chosen something new
            calls_.set(aid, change.note.before);
        calls_.drop_note(aid);
    }
}

const TypingAidCalls &typing_aid_calls()
{
    static constexpr TypingAidCalls calls{[](TypingAid aid, std::uint32_t &flags) { return ask(aid, &flags, nullptr); },
                                          [](TypingAid aid, std::uint32_t flags) { return ask(aid, nullptr, &flags); },
                                          keep_note, read_note, drop_note};
    return calls;
}

ShortcutKeys &shortcut_keys()
{
    static ShortcutKeys keys(typing_aid_calls());
    return keys;
}

} // namespace bf::reborn
