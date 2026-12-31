// Keys that run an action.

#include <bf/reborn/keybinds.h>
#include <bf/reborn/settings.h>

#include <deque>
#include <mutex>

namespace rex::ui
{
namespace
{

struct Name
{
    std::string_view text;
    VirtualKey key;
};

// The names the players' settings files have.
constexpr Name kNames[] = {
    {"Backtick", VirtualKey::kOem3},    {"Minus", VirtualKey::kOemMinus},
    {"Plus", VirtualKey::kOemPlus},     {"Comma", VirtualKey::kOemComma},
    {"Period", VirtualKey::kOemPeriod}, {"Semicolon", VirtualKey::kOem1},
    {"Slash", VirtualKey::kOem2},       {"Backslash", VirtualKey::kOem5},
    {"LBracket", VirtualKey::kOem4},    {"RBracket", VirtualKey::kOem6},
    {"Quote", VirtualKey::kOem7},       {"Escape", VirtualKey::kEscape},
    {"Return", VirtualKey::kReturn},    {"Space", VirtualKey::kSpace},
    {"Tab", VirtualKey::kTab},          {"Backspace", VirtualKey::kBack},
    {"Delete", VirtualKey::kDelete},    {"Insert", VirtualKey::kInsert},
    {"Home", VirtualKey::kHome},        {"End", VirtualKey::kEnd},
    {"PageUp", VirtualKey::kPrior},     {"PageDown", VirtualKey::kNext},
    {"Left", VirtualKey::kLeft},        {"Right", VirtualKey::kRight},
    {"Up", VirtualKey::kUp},            {"Down", VirtualKey::kDown},
    {"Shift", VirtualKey::kShift},      {"Control", VirtualKey::kControl},
    {"Alt", VirtualKey::kMenu},         {"NumpadEnter", VirtualKey::kReturn},
    {"NumpadPlus", VirtualKey::kAdd},   {"NumpadMinus", VirtualKey::kSubtract},
    {"NumpadStar", VirtualKey::kMultiply}, {"NumpadSlash", VirtualKey::kDivide},
    {"PrintScreen", VirtualKey::kSnapshot}, {"Pause", VirtualKey::kPause},
    {"CapsLock", VirtualKey::kCapital}, {"NumLock", VirtualKey::kNumLock},
    {"ScrollLock", VirtualKey::kScroll}, {"LMB", VirtualKey::kLButton},
    {"RMB", VirtualKey::kRButton},      {"MMB", VirtualKey::kMButton},
    {"MB4", VirtualKey::kXButton1},     {"MB5", VirtualKey::kXButton2},
    {"Mouse4", VirtualKey::kXButton1},  {"Mouse5", VirtualKey::kXButton2},
};

struct Bind
{
    std::string name;
    std::string key;
    std::function<void()> action;
};

struct Binds
{
    std::mutex mutex;
    std::deque<Bind> all; // never shrinks, so each setting's storage stays
};

Binds &binds()
{
    static Binds *one = new Binds;
    return *one;
}

VirtualKey offset_key(VirtualKey first, int by)
{
    return static_cast<VirtualKey>(static_cast<int>(first) + by);
}

} // namespace

VirtualKey ParseVirtualKey(std::string_view name)
{
    if (name.size() == 1)
    {
        if (name[0] >= 'A' && name[0] <= 'Z')
            return offset_key(VirtualKey::kA, name[0] - 'A');
        if (name[0] >= '0' && name[0] <= '9')
            return offset_key(VirtualKey::k0, name[0] - '0');
    }
    if ((name.size() == 2 || name.size() == 3) && name[0] == 'F' && name[1] >= '1' && name[1] <= '9')
    {
        int number = name[1] - '0';
        if (name.size() == 3)
            number = name[2] >= '0' && name[2] <= '9' ? number * 10 + (name[2] - '0') : 0;
        if (number >= 1 && number <= 24)
            return offset_key(VirtualKey::kF1, number - 1);
    }
    if (name.size() == 7 && name.starts_with("Numpad") && name[6] >= '0' && name[6] <= '9')
        return offset_key(VirtualKey::kNumpad0, name[6] - '0');
    for (const Name &entry : kNames)
        if (entry.text == name)
            return entry.key;
    return VirtualKey::kNone;
}

void RegisterBind(std::string_view name, std::string_view default_key, std::string_view /*description*/,
                  std::function<void()> callback)
{
    std::string *key;
    {
        Binds &all = binds();
        std::lock_guard lock(all.mutex);
        all.all.push_back({std::string(name), std::string(default_key), std::move(callback)});
        key = &all.all.back().key;
    }
    cvar::FlagEntry entry;
    entry.name = name;
    entry.type = cvar::FlagType::String;
    entry.category = "Input/Keybinds/System";
    entry.setter = [key](std::string_view value) {
        std::lock_guard lock(binds().mutex);
        *key = value;
        return true;
    };
    entry.getter = [key] {
        std::lock_guard lock(binds().mutex);
        return *key;
    };
    entry.default_value = default_key;
    cvar::RegisterFlag(std::move(entry));
}

bool ProcessKeyEvent(KeyEvent &event)
{
    std::function<void()> action;
    {
        Binds &all = binds();
        std::lock_guard lock(all.mutex);
        for (const Bind &bind : all.all)
        {
            const VirtualKey key = bind.action ? ParseVirtualKey(bind.key) : VirtualKey::kNone;
            if (key != VirtualKey::kNone && key == event.virtual_key())
            {
                action = bind.action;
                break;
            }
        }
    }
    if (!action)
        return false;
    action();
    event.set_handled(true);
    return true;
}

} // namespace rex::ui
