// Windows' shortcuts for its typing aids, which the keys of a game set off.
//
// Five taps on Shift ask whether Sticky Keys should be turned on, eight seconds on the right Shift ask it for Filter
// Keys, and five on Num Lock for Toggle Keys. The question comes up over the game and takes the keyboard away in the
// middle of a fight, and Shift is the key to sprint. So the shortcuts rest while the game's window has the keyboard, as
// Microsoft's "Disabling Shortcut Keys in Games" does it, and are back as soon as the player is anywhere else.
//
// Whoever uses an aid keeps all of it: one that is on is not touched, and neither is a shortcut that works without the
// question or one that the player turned off. Nothing goes into the player's profile, so a new sign in to Windows always
// has their own state. Until then a note in the registry says what is changed. Windows drops it at the same moment. When
// the game was killed while it had the keyboard, the next one of ours that gets it finds the note and gives the shortcut
// back when it loses it.
#pragma once

#include <cstdint>
#include <mutex>

namespace bf::reborn
{

enum class TypingAid
{
    sticky_keys,
    filter_keys,
    toggle_keys,
};
inline constexpr int kTypingAids = 3;

// Of an aid's flags, what the three have in common (dwFlags of STICKYKEYS, FILTERKEYS and TOGGLEKEYS).
inline constexpr std::uint32_t kAidOn = 0x1;
inline constexpr std::uint32_t kAidShortcut = 0x4;
inline constexpr std::uint32_t kAidAsksFirst = 0x8;

// An aid's flags as the player has them, and as they are while the shortcut rests.
struct AidNote
{
    std::uint32_t before = 0;
    std::uint32_t now = 0;
};

// How Windows is asked. A test plays it. Each answers false where there is no such thing.
struct TypingAidCalls
{
    bool (*get)(TypingAid aid, std::uint32_t &flags);
    bool (*set)(TypingAid aid, std::uint32_t flags);
    bool (*keep_note)(TypingAid aid, const AidNote &note); // until the player signs out
    bool (*read_note)(TypingAid aid, AidNote &note);
    void (*drop_note)(TypingAid aid);
};
const TypingAidCalls &typing_aid_calls(); // Windows itself. Elsewhere there are none

class ShortcutKeys
{
public:
    explicit ShortcutKeys(const TypingAidCalls &calls) : calls_(calls) {}
    ~ShortcutKeys() { back(); }
    ShortcutKeys(const ShortcutKeys &) = delete;
    ShortcutKeys &operator=(const ShortcutKeys &) = delete;

    void rest();      // the game's window has the keyboard
    void take_over(); // what a killed program left resting: back() gives it back
    void back();      // the window has lost it, or the program ends. Any thread, also one that is crashing

private:
    struct Changed
    {
        bool yes = false;
        AidNote note;
    };
    void take_over_locked();

    const TypingAidCalls calls_;
    std::mutex mutex_;
    Changed changed_[kTypingAids];
    bool told_[kTypingAids] = {};
};

ShortcutKeys &shortcut_keys(); // those of this PC

} // namespace bf::reborn
