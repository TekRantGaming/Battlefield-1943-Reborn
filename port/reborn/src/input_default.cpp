// The input system the game gets.
#if defined(BF_REBORN_LAYER)

#define BF_REBORN_LOG_CATEGORY "hid" // SDK 0.12's

#include <bf/reborn/keyboard_mouse.h>
#include <bf/reborn/log.h>
#include <bf/reborn/settings.h>

#include <algorithm>
#include <string>
#include <vector>

namespace
{

// hid.drivers' names in order: each trimmed of spaces, empty names, none and repeats left out (SDK 0.12's rule).
std::vector<std::string> driver_names(std::string_view list)
{
    std::vector<std::string> names;
    while (true)
    {
        const std::size_t comma = list.find(',');
        std::string_view name = list.substr(0, comma);
        while (!name.empty() && (name.front() == ' ' || name.front() == '\t'))
            name.remove_prefix(1);
        while (!name.empty() && (name.back() == ' ' || name.back() == '\t'))
            name.remove_suffix(1);
        if (!name.empty() && name != "none" && std::find(names.begin(), names.end(), name) == names.end())
            names.emplace_back(name);
        if (comma == std::string_view::npos)
            break;
        list.remove_prefix(comma + 1);
    }
    return names;
}

} // namespace

std::unique_ptr<rex::input::InputSystem> rex::input::CreateInputSystem(bool tool_mode, std::string_view drivers,
                                                                        bool shared_pads, const FindPadDriver &find)
{
    auto input = std::make_unique<InputSystem>(nullptr);
    if (!tool_mode)
    {
        bool sdl = false;
        for (const std::string &name : driver_names(drivers))
        {
            if (name == "sdl3" || name == "xinput")
            {
                // SDK 0.12's sdl3 and xinput drivers: our SDL pads read both kinds, once.
                if (!sdl)
                    input->AddDriver(bf::reborn::create_sdl_pads());
                sdl = true;
                continue;
            }
            std::unique_ptr<InputDriver> driver = find ? find(name) : nullptr;
            if (!driver)
            {
                REXLOG_WARN("input drivers: no input driver named '{}'", name);
                continue;
            }
            REXLOG_INFO("input drivers: '{}' from an app module", name);
            input->AddDriver(std::move(driver));
        }
        input->AddDriver(std::make_unique<mnk::MnkInputDriver>(nullptr, 0));
    }
    input->AddDriver(bf::reborn::create_idle_pad());
    if (shared_pads)
        input->SetDeviceAssignment(std::make_unique<SharedAssignment>());
    else
        input->SetDeviceAssignment(std::make_unique<SlotAssignment>());
    if (!tool_mode)
        input->AnswerPadNow();
    return input;
}

#endif
