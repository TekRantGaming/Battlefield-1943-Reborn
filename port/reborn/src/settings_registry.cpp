// SDK 0.12's settings registry on our one registry (bf/reborn/settings_registry.h). Task T-0243.

#include <bf/reborn/settings_registry.h>

#include <algorithm>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <utility>

namespace rex
{
namespace
{

// SDK 0.12's names of the settings our registry keeps under their SDK 0.10 names. The pairs are those of Reborn
// 0.4.8.7's compat/cvar_bridge.cpp and of the names its app sets (bf1943_app.cpp), in the other direction.
constexpr std::pair<std::string_view, std::string_view> kNames[] = {
    {"app.user_root", "user_data_root"},
    {"app.cache_root", "cache_root"},
    {"title.game_root", "game_data_root"},
    {"title.update_root", "update_data_root"},
    {"log.file_name", "log_file"},
    {"log.max_file_size_mb", "log_max_file_size_mb"},
    {"log.max_files", "log_max_files"},
    {"log.file_writer_thread", "log_file_writer_thread"},
    {"log.console", "log_console"},
    {"log.level", "log_level"},
    {"apu.device", "audio_device"},
    {"apu.mute", "audio_mute"},
    {"apu.mute_unfocused", "audio_mute_unfocused"},
    {"apu.mono", "audio_mono"},
    {"apu.gain", "audio_gain"},
    {"apu.center", "audio_center"},
    {"apu.surround", "audio_surround"},
    {"apu.lfe", "audio_lfe"},
    {"apu.peak_limit", "audio_peak_limit"},
    {"apu.force_stereo", "audio_force_stereo"},
    {"apu.max_queued_frames", "audio_maxqframes"},
    {"kernel.license_mask", "license_mask"},
    {"kernel.user_language", "user_language"},
    {"kernel.user_country", "user_country"},
    {"kernel.command_line", "cl"},
    {"hid.mnk_mode", "mnk_mode"},
    {"hid.mnk_mouse", "mnk_mouse"},
    {"hid.mnk_sensitivity", "mnk_sensitivity"},
    {"hid.sdl.mappings_file", "hid_mappings_file"},
    {"hid.guide_button", "guide_button"},
    {"runtime.guest_invalid_call_skip", "guest_invalid_call_skip"},
    {"runtime.job_wait_floor_ms", "job_wait_floor_ms"},
    {"runtime.protect_zero", "protect_zero"},
    {"ui.window_start", "window_start"},
    {"ui.fullscreen", "fullscreen"},
    {"ui.window_width", "window_width"},
    {"ui.window_height", "window_height"},
    {"ui.monitor", "monitor"},
    {"ui.resolution", "resolution"},
    {"ui.video_mode_width", "video_mode_width"},
    {"ui.video_mode_height", "video_mode_height"},
    {"ui.video_mode_refresh_rate", "video_mode_refresh_rate"},
    {"ui.sdl.video_driver", "video_driver"},
    {"ui.bind.debug", "bind_debug_overlay"},
    {"ui.bind.settings", "bind_settings"},
    {"ui.bind.console", "bind_console"},
    {"ui.bind.achievements", "bind_achievements"},
    {"gpu.vsync", "vsync"},
    {"gpu.anisotropic_override", "anisotropic_override"},
    {"gpu.xenos.present_letterbox", "present_letterbox"},
    {"gpu.vulkan.allow_present_mode_immediate", "vulkan_allow_present_mode_immediate"},
    {"gpu.vulkan.allow_present_mode_mailbox", "vulkan_allow_present_mode_mailbox"},
    {"gpu.d3d12.allow_tearing", "d3d12_allow_variable_refresh_rate_and_tearing"},
};

SettingLayer layer_of(cvar::Source source)
{
    switch (source)
    {
    case cvar::Source::kDefault:
        return SettingLayer::kDefault;
    case cvar::Source::kTitle:
        return SettingLayer::kTitle;
    case cvar::Source::kConfig:
        return SettingLayer::kFile;
    case cvar::Source::kEnvironment:
        return SettingLayer::kEnvironment;
    case cvar::Source::kCommandLine:
        return SettingLayer::kCommandLine;
    case cvar::Source::kRuntime:
        break;
    }
    return SettingLayer::kRuntime;
}

std::string text_of(std::string_view name, std::string_view ours)
{
    return ours == name ? std::string(name) : std::string(name) + " (" + std::string(ours) + ")";
}

} // namespace

SettingLayer SettingBase::GetLayer() const
{
    return layer_of(cvar::GetFlagSource(name_));
}

std::string_view SettingsRegistry::OurName(std::string_view name)
{
    for (const auto &[sdk, ours] : kNames)
        if (sdk == name)
            return ours;
    // The keyboard's binds: SDK 0.12 names them hid.keybind_a and so on (K07), our registry keybind_a, as SDK 0.10
    // and Reborn's own code (through the bridge) do.
    constexpr std::string_view kKeybinds = "hid.keybind_";
    if (name.starts_with(kKeybinds))
        return name.substr(4);
    return name;
}

bool SettingsRegistry::IsRuntimeSetting(std::string_view ours)
{
    return ours.find('.') != std::string_view::npos || ours.starts_with("keybind_") ||
           std::ranges::find(kNames, ours, &std::pair<std::string_view, std::string_view>::second) != std::end(kNames);
}

Result<SettingBase *> SettingsRegistry::Find(std::string_view name) const
{
    const std::string_view ours = OurName(name);
    if (!cvar::GetFlagInfo(ours))
        return MakeError("no setting " + text_of(name, ours));
    // One object for each name, kept to the end: Reborn keeps the pointer it gets.
    static std::mutex mutex;
    static auto *found = new std::map<std::string, std::unique_ptr<SettingBase>, std::less<>>;
    std::lock_guard lock(mutex);
    auto at = found->find(ours);
    if (at == found->end())
        at = found->emplace(std::string(ours), std::make_unique<SettingBase>(std::string(ours))).first;
    return at->second.get();
}

Result<void> SettingsRegistry::SetText(std::string_view name, std::string_view text)
{
    return SetText(SettingLayer::kRuntime, name, text);
}

Result<void> SettingsRegistry::SetText(SettingLayer layer, std::string_view name, std::string_view text)
{
    const std::string_view ours = OurName(name);
    if (!cvar::GetFlagInfo(ours))
        return MakeError("no setting " + text_of(name, ours));
    bool set = false;
    if (layer == SettingLayer::kTitle)
        set = cvar::SetFlagAtTitle(ours, text);
    else if (layer == SettingLayer::kRuntime)
        set = cvar::SetFlagByName(ours, text);
    else
        return MakeError("the layer of " + text_of(name, ours) + " is set by its own source here");
    if (!set)
        return MakeError(text_of(name, ours) + " refused '" + std::string(text) + "'");
    return {};
}

SettingsRegistry &GetSettingsRegistry()
{
    static SettingsRegistry registry;
    return registry;
}

} // namespace rex
