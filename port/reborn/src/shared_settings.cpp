// The settings ReXGlue owned that Reborn's code, its saved files, its scripts or the platform groups use, with
// the defaults they had (docs/reborn-on-runtime.md has who reads each). A setting of the window, the keys or
// the log is with its code.

#include <bf/reborn/settings.h>

// The paths.
REXCVAR_DEFINE_STRING(game_data_root, "", "Runtime", "Override game data path");
REXCVAR_DEFINE_STRING(user_data_root, "", "Runtime", "Override user data path");
REXCVAR_DEFINE_STRING(update_data_root, "", "Runtime", "Override update data path");
REXCVAR_DEFINE_STRING(cache_root, "", "Runtime", "Override shader cache path");

// The kernel's side: the loader and the platform groups read them.
REXCVAR_DEFINE_STRING(cl, "", "Kernel", "Additional command line given to the game");
REXCVAR_DEFINE_UINT32(license_mask, 0, "Kernel", "License mask of activated content");
REXCVAR_DEFINE_UINT32(user_language, 1, "Kernel", "The user's language");
REXCVAR_DEFINE_BOOL(guest_invalid_call_skip, false, "Runtime",
                    "A call to an address without a function is skipped (returning 0) and logged");
REXCVAR_DEFINE_UINT32(job_wait_floor_ms, 5, "Kernel",
                      "The game's idle job threads wait at least this many milliseconds (0: as the game asks)")
    .range(0, 100);
REXCVAR_DEFINE_BOOL(protect_zero, true, "Memory", "Protect the zero page from reads and writes")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);

// The sound: the output group and the decoder group read them. SDK 0.12 names them apu.* (settings_registry.cpp), and
// Reborn's code uses the older names of three: audio_device, audio_mute and audio_mono.
REXCVAR_DEFINE_STRING(audio_device, "", "Audio", "The playback device by its name (empty: the system's default)");
REXCVAR_DEFINE_BOOL(audio_mute, false, "Audio", "Mute the audio output");
REXCVAR_DEFINE_BOOL(audio_mute_unfocused, false, "Audio", "Mute while the window does not have the focus");
REXCVAR_DEFINE_BOOL(audio_mono, false, "Audio", "Mix the output to mono, the same sound in every ear");
REXCVAR_DEFINE_DOUBLE(audio_gain, 1.0, "Audio", "Output gain, 1 is unity").range(0.0, 4.0);
REXCVAR_DEFINE_DOUBLE(audio_center, 1.0, "Audio", "Center level on a surround device").range(0.0, 2.0);
REXCVAR_DEFINE_DOUBLE(audio_surround, 1.0, "Audio", "Surround level on a surround device").range(0.0, 2.0);
REXCVAR_DEFINE_DOUBLE(audio_lfe, 1.0, "Audio", "LFE level on a surround device").range(0.0, 2.0);
REXCVAR_DEFINE_DOUBLE(audio_peak_limit, 0.0, "Audio", "Silence a stream that stays above this peak, 0 is off");
REXCVAR_DEFINE_BOOL(audio_force_stereo, false, "Audio", "Always play in stereo")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_INT32(audio_maxqframes, 8, "Audio", "Most frames a client may have queued, 4 to 64");
REXCVAR_DEFINE_INT32(audio_render_wait_ms, 12, "Audio",
                     "The longest wait for the game's mixer before a render callback (0: never)");

// The display: the renderer and the XAM system group read them.
REXCVAR_DEFINE_INT32(video_mode_width, 1280, "Display", "The game's video mode width in pixels")
    .range(640, 0x0FFF)
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_INT32(video_mode_height, 720, "Display", "The game's video mode height in pixels")
    .range(480, 0x0FFF)
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_DOUBLE(video_mode_refresh_rate, 60.0, "Display", "The game's video mode refresh rate in Hz")
    .range(24.0, 240.0)
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_STRING(resolution, "", "Display", "Preset for the video mode and the window (720p, 1080p, 1280x720)")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);

// The renderer's, under the names the player's saved settings have.
REXCVAR_DEFINE_BOOL(vsync, true, "GPU", "Vertical sync");
REXCVAR_DEFINE_INT32(anisotropic_override, 3, "GPU", "Forced anisotropic filtering");
// bf_brightness and bf_gamma: Reborn 0.4.8.7 defines them in compat/graphics_hooks.cpp, which our layer answers
// and the build leaves out (compat_files.tsv), so they stay here, with 0.4.8.7's texts.
REXCVAR_DEFINE_DOUBLE(bf_brightness, 0.0, "GPU", "Brightness of the game's picture, -50 to 50 (0: the game's own)");
REXCVAR_DEFINE_DOUBLE(bf_gamma, 1.0, "GPU", "Gamma of the game's picture, 0.5 to 1.5 (1: the game's own)");
REXCVAR_DEFINE_BOOL(present_letterbox, true, "UI/Presenter", "Letterboxing for other aspect ratios");
REXCVAR_DEFINE_BOOL(vulkan_allow_present_mode_immediate, true, "UI/Vulkan", "Allow immediate present");
REXCVAR_DEFINE_BOOL(vulkan_allow_present_mode_mailbox, true, "UI/Vulkan", "Allow mailbox present");
// Reborn's code still sets this one. Our renderer has no Direct3D 12 and does not read it. vulkan_device is Reborn
// 0.4.8.7's own (gpu_preference.cpp), so it is not defined here (task T-0243).
REXCVAR_DEFINE_BOOL(d3d12_allow_variable_refresh_rate_and_tearing, true, "UI/D3D12", "Unused: tearing");
