# bf1943 - ReXGlue Recompiled Project
#
# SDK v0.11+ port (.handoff/SDK-0.11-PORT-PLAN.md): the SDK is our copy in sdk/src-bf, built here with
# add_subdirectory (REXSDK_DIR), as upstream's project template does. Never the installed SDK package: the shared
# builds find theirs through the CMake package registry.

cmake_minimum_required(VERSION 3.25)
project(bf1943 LANGUAGES C CXX)
# macOS: NativeXRenderer's Apple MetalFX scaler is Objective-C++ (third_party/native-x-renderer/src/metalfx.mm).
if(APPLE)
    enable_language(OBJCXX)
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(REXSDK_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../sdk/src-bf" CACHE PATH "Our ReXGlue SDK copy")
# Linux x86_64: the SDK's targets in the default (small) code model too, as the game's own (rexglue_target.cmake,
# REXGLUE_SMALL_CODE_MODEL): a ThinLTO link refuses to mix the large model's objects with the small ones.
if(UNIX AND NOT APPLE AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
    set(REXGLUE_SMALL_CODE_MODEL ON CACHE BOOL "The SDK in the default code model (Linux x86_64)" FORCE)
endif()
add_subdirectory("${REXSDK_DIR}" rexglue-sdk)
rexglue_project(bf1943 OUTPUT_DIR generated/default)

# SDL: v0.11 links SDL3 as a shared library beside the exe (SDL3.dll, a runtime file of rexglue_configure_target), so
# the game no longer carries a second, static SDL (the 0.2.2 antivirus false positive, 14 Nov 2026).

# v0.10's SDK interfaces the game still uses, kept in the game (src/compat, SDK v0.11+ port phase 2): v0.10's cvar
# registry as the game's own, bridged to v0.11's settings, and headers for the names v0.11 moved. Before the SDK's
# include folders, for the game and NativeXRenderer alike.
add_library(bf_compat_headers INTERFACE)
target_include_directories(bf_compat_headers BEFORE INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/src/compat"
                           "${REXSDK_DIR}/thirdparty/cli11/include"
                           "${REXSDK_DIR}/thirdparty/xxHash")  # header only (XXH_INLINE_ALL), as before
target_link_libraries(bf_compat_headers INTERFACE rex::sdk tomlplusplus)
# The game calls SDL itself (voice chat, the launcher): the SDK's shared SDL3.dll.
target_link_libraries(bf_compat_headers INTERFACE SDL3::SDL3)
# src/gpu_preference.cpp: Vulkan's headers, the SDK's copy (thirdparty/Vulkan-Headers).
target_link_libraries(bf_compat_headers INTERFACE rex-vulkan-headers)

# Sources
set(BF1943_SOURCES
    src/compat/cvar.cpp
    src/compat/kernel_state.cpp
    src/compat/ui_compat.cpp
    src/compat/display_mode.cpp
    src/compat/graphics_hooks.cpp
    src/bf1943_app.cpp
    src/compat/cvar_bridge.cpp
    src/compat/sdk_cvars.cpp
    src/compat/input_compat.cpp
    src/main.cpp
    src/cpu_check.cpp
    src/gpu_lost.cpp
    src/fpe_guard.cpp
    src/live_layers.cpp
    src/online_services.cpp
    src/socket_fixes.cpp
    # src/socket_overlapped.cpp: v0.10 only (v0.11 has overlapped WSARecvFrom; its filtering is in socket_fixes.cpp).
    # src/kernel_fixes.cpp: v0.10 only. v0.11's ObDereferenceObject finds the object by its guest address and
    # dereferences that object, which is what this fix did (SDK v0.11+ port, phase 4).
    src/game_fixes.cpp
    src/guest_exit.cpp  # the game ending itself (exit, abort, a Lua panic): a report of why, with its stack
    src/shader_prep.cpp
    src/frame_stats.cpp
    src/frame_rate.cpp
    src/frame_throttle.cpp
    src/native_x_renderer_bf1943.cpp
    src/native_x_renderer_engine.cpp
    src/game_menu.cpp
    src/account_key.cpp
    src/launcher_kit.cpp
    src/launcher_season.cpp
    src/lang.cpp
    src/achievement_toast.cpp
    src/theme_chime.cpp
    src/reborn_achievements.cpp
    src/server_stats.cpp
    src/progression.cpp
    src/careers.cpp
    src/career_book.cpp
    src/round_medals.cpp
    src/steam_shortcut.cpp
    src/projects_art.cpp
    src/news.cpp
    src/news_video.cpp
    src/picture_decode.cpp
    src/update.cpp
    src/update_files.cpp
    src/http.cpp
    src/f8_panel.cpp
    src/spot_mark.cpp
    src/input_device.cpp
    src/sand_drawing.cpp
    src/hud_glyphs.cpp
    src/capture_points.cpp
    src/map_players.cpp
    src/clan_tags.cpp
    src/clan_tag_colours.cpp
    src/discord_presence.cpp
    src/game_music.cpp
    src/weather_audio.cpp
    src/event_music.cpp
    src/christmas_audio.cpp
    src/plane_mouse.cpp
    src/vehicle_mouse.cpp
    src/native_input.cpp
    src/mnk_actions.cpp
    src/vehicle_binds.cpp
    src/tick_rate.cpp
    src/net_rate.cpp
    src/flash_mouse.cpp
    src/flash_spawn.cpp
    src/flash_keys.cpp
    src/lan_backend.cpp
    src/bf_font.cpp
    src/bf_list_shot.cpp
    src/display_modes.cpp
    src/input_settings.cpp
    src/perf_overlay.cpp
    src/benchmark.cpp           # the built-in benchmark (docs/BENCHMARK.md)
    src/benchmark_report.cpp
    src/benchmark_overlay.cpp
    src/audio_settings.cpp
    src/ea_voice_cull.cpp
    src/ea_mixer_ready.cpp
    src/ea_xma_kicks.cpp
    src/auto_join.cpp
    src/comms.cpp
    src/audio_devices.cpp
    src/briefing_audio.cpp
    src/voiceover_audio.cpp
    src/comms_ui.cpp
    src/storm_patterns.cpp
    src/world_sync.cpp
    src/free_cam.cpp
    src/voice_mute.cpp
    src/voice_mute_icon.cpp
    src/scoreboard_ping.cpp
    src/gpu_preference.cpp
    src/hardware_info.cpp
    third_party/miniz/miniz.c
    src/server_mode.cpp
    src/break_trace.cpp
    src/dev_pad.cpp
    src/net_trace.cpp
    src/online_trace.cpp
    src/dev_stacks.cpp
    src/dev_ui_probe.cpp
    src/dev_mem_dump.cpp
    src/dev_matscan.cpp
    src/dev_call_rate.cpp
    src/job_poll.cpp
    src/dev_config_probe.cpp
    src/look.cpp
    src/playtest_mark.cpp
    src/crash_report.cpp
    src/start_failure.cpp
    src/changelog.cpp
    src/fov.cpp
    src/shadow_sun.cpp
    src/vehicle_camera.cpp
    src/vehicle_views.cpp
    src/tick_blend.cpp
    src/remote_ease.cpp
    src/linux_profiler.cpp
    src/effects.cpp
    src/night_lamps.cpp
    src/level_variants.cpp
    src/level_build.cpp
    src/map_file.cpp
    src/custom_maps.cpp
    src/terrain_shape.cpp
    src/ground_paint.cpp
    src/map_transfer.cpp
    src/dev_types.cpp
    src/dev_team_scan.cpp
    src/dev_player_scan.cpp
    src/dev_vehicle_scan.cpp
    src/modern_mode.cpp
    src/pipeline_upload.cpp
    src/report.cpp
    src/run_logs.cpp
    src/diagnostics.cpp
    src/diagnostics_health.cpp
    src/diagnostics_blackbox.cpp
    src/diagnostics_extra.cpp
    src/diagnostics_profiler.cpp
    src/game_options.cpp
    src/recoil.cpp
    src/fog_events.cpp
    src/colour_vision.cpp
    src/sound_visualiser.cpp
    src/game_install.cpp
    src/server_rotation.cpp
    src/team_balance.cpp
    src/match_rules.cpp
    src/xmas_boss.cpp
    src/xmas_boss_client.cpp
    src/xmas_coral.cpp
    src/xmas_coral_client.cpp
    src/xmas_presents.cpp
    src/xmas_presents_client.cpp
    src/xmas_frozen.cpp
    src/xmas_hud.cpp
    src/xmas_sfx.cpp
    src/bots.cpp
    src/bot_chat.cpp
    src/squad_colors.cpp
    src/sharp_text.cpp
    src/server_tick_probe.cpp
    src/squads.cpp
    src/squads_ui.cpp
    src/ctf.cpp
    src/ctf_ui.cpp
    src/ctf_pose.cpp
    src/ctf_world.cpp
    src/gm_host.cpp
    src/private_match.cpp
    src/dev_watch.cpp
    src/dev_renderdoc.cpp
    src/bench_freecam.cpp
    src/bench_explode.cpp
    src/dev_profiler.cpp
    src/dev_io_stats.cpp
)

if(WIN32)
    add_executable(bf1943 WIN32 ${BF1943_SOURCES})
else()
    add_executable(bf1943 ${BF1943_SOURCES})
endif()

# Recast & Detour (recastnavigation 1.6.0, zlib licence, third_party/recastnavigation, unchanged): the bots' navigation
# mesh (src/bot_nav.cpp, bots2-0486). Built with DT_POLYREF64 (a large level's tile count) and DT_VIRTUAL_QUERYFILTER
# (the bots' own route costs), the library and bot_nav.cpp alike; bots.cpp sees only bot_nav.h.
file(GLOB BF_RECAST_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/recastnavigation/Recast/Source/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/recastnavigation/Detour/Source/*.cpp")
add_library(bf_recast STATIC ${BF_RECAST_SOURCES} src/bot_nav.cpp)
target_include_directories(bf_recast
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src"
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/third_party/recastnavigation/Recast/Include"
            "${CMAKE_CURRENT_SOURCE_DIR}/third_party/recastnavigation/Detour/Include")
target_compile_definitions(bf_recast PRIVATE DT_POLYREF64 DT_VIRTUAL_QUERYFILTER)
target_compile_features(bf_recast PRIVATE cxx_std_20)
target_link_libraries(bf1943 PRIVATE bf_recast)
# WeatherSphere (third_party/weathersphere, a git submodule: the user's weather, sky and lighting module, MIT OR
# Apache-2.0, in its own repository; see its README, LICENSE and NOTICE: its configure stops
# without the NOTICE, D524): weathersphere::port, the port's C++ face over its core (included
# as "port/<name>.h": the sound mix, the weather state's sync encoding, the buffeting's nudge, done by the Rust core),
# compiled into the game with its own flags; and weathersphere::ffi, its Rust core through the C interface (weathersphere.h), a static library that
# cargo builds (cargo build --release --locked; its target folder <build>/third_party/weathersphere/cargo). So the build
# needs Rust (rustup's stable toolchain), on Linux too, where it builds the same way (libweathersphere_ffi.a).
set(BF_WEATHERSPHERE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/weathersphere")
if(NOT EXISTS "${BF_WEATHERSPHERE_DIR}/CMakeLists.txt")
    message(FATAL_ERROR "bf/third_party/weathersphere is empty: "
                        "git submodule update --init bf/third_party/weathersphere")
endif()
add_subdirectory("${BF_WEATHERSPHERE_DIR}" third_party/weathersphere)
target_link_libraries(bf1943 PRIVATE weathersphere::port weathersphere::ffi)
# Rust's standard library on Windows also needs synchronization.lib (WaitOnAddress, WakeByAddress*: `cargo rustc --
# --print native-static-libs` with Rust 1.100 lists it); WeatherSphere's own list leaves it out, so the link failed.
if(WIN32)
    target_link_libraries(bf1943 PRIVATE synchronization)
endif()

# Players get our Vulkan renderer only (DECISIONS.md, 5 Nov 2026 evening). The SDK's Xenos plugin (D3D12) is in the
# developer build only, to capture reference frames.
option(BF_DEV_TOOLS "Build the developer aids" OFF)
# v0.11: the graphics drivers are modules beside the exe, selected by gpu.driver (rexgpu-xenos-vulkan, -d3d12, -null;
# ours, rexgpu-xenos-bfnative, comes in phase 5).
rexglue_setup_target(bf1943)
target_link_libraries(bf1943 PRIVATE bf_compat_headers)
# The keyboard and mouse pad's additions (rex/hid/bf_mnk.h, our SDK patch; compat rex/input/mnk): exported by the
# input module, which the SDK loads as a plugin too (the same DLL).
target_link_libraries(bf1943 PRIVATE rexhid)
# The compatibility headers first, ahead of the SDK's: some keep a name v0.11 still uses (rex/ui/window.h).
target_include_directories(bf1943 BEFORE PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src/compat")
# cpuopt (2 Dec 2026): the recompiled game code's guest memory accesses (volatile in the generated code) with standard
# C++ volatile semantics on Windows, as on Linux and macOS. Clang's MSVC target defaults to -fms-volatile, which makes
# every volatile load an acquire and every store a release in LLVM: nothing in PPCContext could then stay in a host
# register across a guest load or store, so the guest stack pointer and argument registers were reloaded from ctx after
# each one (bf1943_recomp.89.cpp: 5% more instructions, the job scheduler's sub_82609000 8%). The order of the guest's
# own accesses is the same either way (volatile against volatile; x86 keeps stores in order and the generated code has
# fences for the guest's sync and lwsync), and Linux builds have always compiled it so. BF_RECOMP_MS_VOLATILE=ON: as
# before (MSVC semantics).
option(BF_RECOMP_MS_VOLATILE "The recompiled code with MSVC volatile semantics on Windows (acquire/release)" OFF)
if(WIN32 AND TARGET bf1943_recompiled AND NOT BF_RECOMP_MS_VOLATILE)
    target_compile_options(bf1943_recompiled PRIVATE -fno-ms-volatile)
endif()
# Linux: the SDK compiles every target with -mcmodel=large ("large executable support"), which makes each call and
# global access an absolute 64 bit load. The program is far under the 2 GB the default model allows, so the game's
# own code goes back to it (the flag given last wins). King Kong found this on the ROG Ally (its commit 39064772):
# its recompiled movie decoder went from 13 to 30 FPS. (The renderer's targets: after their add_subdirectory below.)
# macOS: an executable exports every symbol, and dyld merges weak (template and inline) symbols across all loaded
# images. Under SDK v0.10 the program's glslang (DiligentCore's, 16.6.0) stood in for parts of the SDK library's own:
# its GLSL compile crashed in TIntermediate::addSwizzle<int> on the first frame. The program still carries a glslang
# beside the SDK's libraries' (NativeXRenderer's utility shaders), so it exports only the global operators new and
# delete: SDK v0.11 replaces them in the program (rexglue_host_alloc_stub.cpp), and a replacement reaches the system's
# C++ library only when exported. Hidden, a string the library made with malloc was freed by the SDK's allocator: a
# crash at the start, in cvar::ApplyEnvironment.
if(APPLE)
    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/bf1943_exports.txt" "__Znw*\n__Zna*\n__Zdl*\n__Zda*\n")
    target_link_options(bf1943 PRIVATE "-Wl,-exported_symbols_list,${CMAKE_CURRENT_BINARY_DIR}/bf1943_exports.txt")
endif()
if(UNIX AND NOT APPLE AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
    foreach(_bf_target bf1943 bf1943_recomp bf1943_recompiled bf_recast)
        if(TARGET ${_bf_target})
            target_compile_options(${_bf_target} PRIVATE -mcmodel=small)
        endif()
    endforeach()
endif()


# NativeXRenderer (third_party/native-x-renderer, a submodule: github.com/ElGuslml/NativeXRenderer, MIT, Gustavo
# Garcia; DECISIONS.md, 5 Nov 2026): our native Vulkan renderer's base. It hooks the XDK Direct3D library, rebuilds
# each draw from the device and draws through DiligentCore (Apache 2.0). It compiles the SDK's shader translator and
# texture code from our SDK copy's source (REXSDK_DIR here only, after generated/rexglue.cmake, so the game still
# builds against the installed SDK), and wants the SDK's third party targets by their in tree names: given here
# from our SDK copy's own folders, so DiligentCore uses the same Vulkan and SPIR-V headers as the SDK.
set(BF_SDK_SOURCE_DIR "${REXSDK_DIR}")
# SDK v0.11+ port: the SDK's own targets are in this build (add_subdirectory), under v0.11's names. Vulkan's headers
# are its rex-vulkan-headers (thirdparty/Vulkan-Headers), xxHash's and glslang's targets keep their names. v0.11 has
# no SPIRV-Headers of its own (its translator uses glslang's spirv.hpp): DiligentCore then uses its own copy.
if(NOT TARGET Vulkan::Headers)
    add_library(Vulkan::Headers ALIAS rex-vulkan-headers)
endif()
add_subdirectory(third_party/native-x-renderer)
# Linux: the renderer back to the default code model as well (see the game's own targets above). Until 13 Nov 2026
# NativeXRenderer and its SDK glue were the only renderer of any platform built with -mcmodel=large, every call and
# global access an absolute 64 bit load (LINUX-PERFORMANCE.md).
if(UNIX AND NOT APPLE AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
    foreach(_bf_target native_x_renderer native_x_renderer_sdk)
        if(TARGET ${_bf_target})
            target_compile_options(${_bf_target} PRIVATE -mcmodel=small)
        else()
            message(WARNING "${_bf_target}: no such target, its code model is left as the SDK's")
        endif()
    endforeach()
endif()
# DiligentCore's Win32 file system includes ATL for one folder picker dialog; these Build Tools have no ATL, so that
# its libraries that include it get our CComPtr (third_party/atl_shim/atlbase.h).
foreach(_bf_atl_target Diligent-Win32Platform Diligent-ShaderTools)
  if(TARGET ${_bf_atl_target})
    target_include_directories(${_bf_atl_target} BEFORE PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/third_party/atl_shim")
  endif()
endforeach()
target_link_libraries(bf1943 PRIVATE native_x_renderer)
# The launcher's menu music from the player's game files (src/game_music.cpp): FFmpeg's XMA2 decoder from the SDK's
# own FFmpeg (LGPL 2.1, decoders only; its headers from the SDK's source).
target_link_libraries(bf1943 PRIVATE libavcodec libavutil)
set_source_files_properties(src/game_music.cpp PROPERTIES INCLUDE_DIRECTORIES
    "${CMAKE_CURRENT_SOURCE_DIR}/../sdk/src-bf/thirdparty/FFmpeg")
# The weather's sounds (src/weather_audio.cpp; D512): the measured CC0 set's Ogg Vorbis files, decoded by the same
# FFmpeg's Vorbis decoder. The SDK builds FFmpeg without it (its codec list has the MP3, WMA and XMA decoders only), so
# its sources are compiled here into a library of our own beside the SDK's libavcodec (its MDCT, VLC tables and Xiph
# header split are already in it); the SIMD inverse coupling is left out (src/vorbis_dsp.c: the C one everywhere). The
# Ogg pages are read by weather_audio.cpp itself.
set(_bf_ffmpeg "${CMAKE_CURRENT_SOURCE_DIR}/../sdk/src-bf/thirdparty/FFmpeg")
add_library(bf_vorbis STATIC
    "${_bf_ffmpeg}/libavcodec/vorbisdec.c"
    "${_bf_ffmpeg}/libavcodec/vorbis.c"
    "${_bf_ffmpeg}/libavcodec/vorbis_data.c"
    src/vorbis_dsp.c)
target_include_directories(bf_vorbis PRIVATE "${_bf_ffmpeg}" "${_bf_ffmpeg}/libavcodec")
if(WIN32)
  target_include_directories(bf_vorbis PRIVATE "${_bf_ffmpeg}/compat/atomics/win32")
else()
  target_include_directories(bf_vorbis PRIVATE "${_bf_ffmpeg}/compat/atomics/gcc")
endif()
target_compile_definitions(bf_vorbis PRIVATE HAVE_AV_CONFIG_H _USE_MATH_DEFINES)
target_compile_options(bf_vorbis PRIVATE -w)
target_link_libraries(bf_vorbis PUBLIC libavcodec libavutil)
target_link_libraries(bf1943 PRIVATE bf_vorbis)
set_source_files_properties(src/weather_audio.cpp PROPERTIES INCLUDE_DIRECTORIES "${_bf_ffmpeg}")
# Community Night 1's song from the server (src/event_music.cpp): the same MP3 decoder.
set_source_files_properties(src/event_music.cpp PROPERTIES INCLUDE_DIRECTORIES
    "${CMAKE_CURRENT_SOURCE_DIR}/../sdk/src-bf/thirdparty/FFmpeg")
# The Christmas event's recorded sound effects (src/xmas_sfx.cpp, data/christmas/sounds): the same MP3 decoder.
set_source_files_properties(src/xmas_sfx.cpp PROPERTIES INCLUDE_DIRECTORIES
    "${CMAKE_CURRENT_SOURCE_DIR}/../sdk/src-bf/thirdparty/FFmpeg")
# The first start's narrator (src/voiceover_audio.cpp): the same MP3 decoder, for TekRantGaming's recorded lines.
set_source_files_properties(src/voiceover_audio.cpp PROPERTIES INCLUDE_DIRECTORIES
    "${CMAKE_CURRENT_SOURCE_DIR}/../sdk/src-bf/thirdparty/FFmpeg")
# The launcher's PNG and JPEG pictures (src/picture_decode.cpp): stb_image from the SDK copy's thirdparty/stb, static.
set_source_files_properties(src/picture_decode.cpp PROPERTIES INCLUDE_DIRECTORIES
    "${CMAKE_CURRENT_SOURCE_DIR}/../sdk/src-bf/thirdparty/stb")
# src/gpu_preference.cpp: the SDK's Vulkan instance header includes RenderDoc's API header (in every build, not only
# the developer one's src/dev_renderdoc.cpp).
set_source_files_properties(src/gpu_preference.cpp PROPERTIES INCLUDE_DIRECTORIES
    "${CMAKE_CURRENT_SOURCE_DIR}/../sdk/src-bf/thirdparty/renderdoc")
native_x_renderer_copy_runtime(bf1943)
# The news window's embedded YouTube player (src/news_video.cpp, docs/NEWS.md): the WebView2 SDK's header, and
# Microsoft's signed loader beside the exe (loaded at run time; without it the news shows thumbnails). Windows only.
if(WIN32)
    set_source_files_properties(src/news_video.cpp PROPERTIES INCLUDE_DIRECTORIES
        "${CMAKE_CURRENT_SOURCE_DIR}/third_party/webview2/include")
    add_custom_command(TARGET bf1943 POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/third_party/webview2/x64/WebView2Loader.dll" $<TARGET_FILE_DIR:bf1943>)
endif()

# Our data next to the exe: data/shaders/bf1943-shaders.list and the pipeline descriptions (src/shader_prep.cpp),
# our menus' font (Oswald, SIL Open Font License 1.1: fonts/OFL.txt), BF's menu lettering's look, and the launcher's
# button glyphs (Xelu's and Kenney's CC0 prompts, glyphs/LICENSE.txt, as King Kong ships them). Copied on every
# build (a target of its own): as a step after linking they were left stale when only the list changed (7 Nov 2026).
add_custom_target(bf1943_data ALL
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/data $<TARGET_FILE_DIR:bf1943>/data
    # D512: the weather's sounds, WeatherSphere's copy of the measured CC0 set (its data/sounds/weather/NOTICE.md).
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/third_party/weathersphere/data/sounds/weather
            $<TARGET_FILE_DIR:bf1943>/data/sounds/weather
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/fonts $<TARGET_FILE_DIR:bf1943>/fonts
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/glyphs $<TARGET_FILE_DIR:bf1943>/glyphs
    COMMENT "Copying our shader list, fonts and button glyphs next to bf1943")
add_dependencies(bf1943 bf1943_data)

# SDK v0.11+ port: v0.10's GPU plugins (rexgpu-xenos, rexgpu-bfnative) copied from the installed SDK are gone. The
# SDK's driver modules are built here and copied beside the exe by rexglue_configure_target; NativeXRenderer's own
# driver module is phase 5.

# Developer aids (src/break_trace.cpp, src/dev_pad.cpp, src/net_trace.cpp, src/online_trace.cpp,
# src/dev_stacks.cpp). Never in a release build.
# Night Ops (src/night_ops.h): not in releases until TekRantGaming says it is ready (12 Nov 2026, for 0.3.0); ON for
# the private test builds and development.
# On since 0.4.8, the release that brings Night Ops and Daybreak to players (TekRantGaming, 27 Nov 2026).
option(BF_NIGHT_OPS "Night Ops: a night server's maps drawn at night in players' games" ON)
if(BF_NIGHT_OPS)
    target_compile_definitions(bf1943 PRIVATE BF_NIGHT_OPS=1)
endif()
# A developer's own build switches, kept out of the repository (bf/local.cmake, gitignored): for one, the SMG sight
# alignment's tuning aids (BF_INTERNAL_TOOLS: its settings row, keys and pause menu sliders), never in a release's.
include(${CMAKE_CURRENT_SOURCE_DIR}/local.cmake OPTIONAL)
# Custom maps load and download (custom_maps.cpp, map_transfer.cpp); src/map_editor_stub.cpp answers the rest.
target_sources(bf1943 PRIVATE src/map_editor_stub.cpp)
# The picture in picture sniper scope (src/scope_pip.h): taken out of 0.4.1 at TekRantGaming's word (13 Nov 2026); ON
# for the private test builds and development.
option(BF_SCOPE_PIP "The picture in picture sniper scope in Settings > Enhancements" OFF)
if(BF_SCOPE_PIP)
    target_compile_definitions(bf1943 PRIVATE BF_SCOPE_PIP=1)
endif()

if(BF_DEV_TOOLS)
    target_compile_definitions(bf1943 PRIVATE BF_DEV_TOOLS=1)
    # src/dev_renderdoc.cpp: RenderDoc's in-application API header, from our SDK copy.
    target_include_directories(bf1943 PRIVATE "${BF_SDK_SOURCE_DIR}/thirdparty/renderdoc")
endif()

# bf1943.exe's file details (src/bf1943_version.rc.in): the release's version, set for a package build
# (tools/make_packages.ps1 checks it).
set(BF_VERSION "0.1.11" CACHE STRING "The release version in bf1943.exe's file details (major.minor.patch)")
if(WIN32)
    enable_language(RC)
    string(REGEX MATCH "^([0-9]+)[.]([0-9]+)[.]([0-9]+)" _bf_version_match "${BF_VERSION}")
    set(BF_VERSION_MAJOR "${CMAKE_MATCH_1}")
    set(BF_VERSION_MINOR "${CMAKE_MATCH_2}")
    set(BF_VERSION_PATCH "${CMAKE_MATCH_3}")
    # A hotfix's fourth number (0.4.5.10, 14 Nov 2026) as the file version's fourth number.
    set(BF_VERSION_HOTFIX 0)
    if(BF_VERSION MATCHES "^[0-9]+[.][0-9]+[.][0-9]+[.]([0-9]+)")
        set(BF_VERSION_HOTFIX "${CMAKE_MATCH_1}")
    endif()
    # The program's icon (res/bf1943.ico, art by Retro (retrojimmyx), TekRantGaming 18 Dec 2026): Explorer, shortcuts,
    # and the game window and taskbar (SDL gives its window class the exe's first icon).
    set(BF_ICON_FILE "${CMAKE_CURRENT_SOURCE_DIR}/res/bf1943.ico")
    configure_file(src/bf1943_version.rc.in "${CMAKE_CURRENT_BINARY_DIR}/bf1943_version.rc" @ONLY)
    target_sources(bf1943 PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/bf1943_version.rc")
    set_source_files_properties("${CMAKE_CURRENT_BINARY_DIR}/bf1943_version.rc" PROPERTIES OBJECT_DEPENDS "${BF_ICON_FILE}")
endif()
# CHANGELOG.md, built into the program for the launcher's What's new pop-up (src/changelog.cpp), as King Kong does.
# The public changelog (the players' repository) is this file.
set(BF_CHANGELOG_MD "${CMAKE_CURRENT_SOURCE_DIR}/CHANGELOG.md")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${BF_CHANGELOG_MD}")
file(READ "${BF_CHANGELOG_MD}" BF_CHANGELOG_TEXT)
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/changelog_text.cpp"
     CONTENT "namespace bf1943 {
extern const char* const kChangelogText;
const char* const kChangelogText = R\"BFCHANGELOG(@BF_CHANGELOG_TEXT@)BFCHANGELOG\";
}
"
     @ONLY)
target_sources(bf1943 PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/changelog_text.cpp")
# The recommended settings table (hardware/recommended-settings.txt; src/recommended_settings.h reads it), built into
# the program the same way: one table for every player, read at the start (src/hardware_info.cpp).
set(BF_RECOMMENDED_TXT "${CMAKE_CURRENT_SOURCE_DIR}/hardware/recommended-settings.txt")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${BF_RECOMMENDED_TXT}")
file(READ "${BF_RECOMMENDED_TXT}" BF_RECOMMENDED_TEXT)
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/recommended_table.cpp"
     CONTENT "namespace bf1943 {
extern const char* const kRecommendedSettingsText;
const char* const kRecommendedSettingsText = R\"BFTABLE(@BF_RECOMMENDED_TEXT@)BFTABLE\";
}
"
     @ONLY)
target_sources(bf1943 PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/recommended_table.cpp")
# Report an issue (src/report.cpp): the screenshots' JPEG from stb_image_write (static), Diligent's copy of stb.
set_source_files_properties(src/report.cpp PROPERTIES INCLUDE_DIRECTORIES
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/native-x-renderer/thirdparty/diligent-core/ThirdParty/stb")
# The version the graphics pipelines are sent with (src/pipeline_upload.cpp), on that file alone.
set_source_files_properties(src/pipeline_upload.cpp PROPERTIES COMPILE_DEFINITIONS "BF_VERSION_STRING=\"${BF_VERSION}\"")
# Settings > Diagnostics' build line (diagnostics_extra.cpp): the commit and whether the tree had local changes, as of
# this configure (a build after a new commit without configuring again keeps the old one).
execute_process(COMMAND git rev-parse --short=10 HEAD WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
                OUTPUT_VARIABLE BF_GIT_COMMIT OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
execute_process(COMMAND git status --porcelain --untracked-files=no WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
                OUTPUT_VARIABLE _bf_git_status OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
if(NOT BF_GIT_COMMIT)
    set(BF_GIT_COMMIT "unknown")
endif()
if(_bf_git_status)
    set(_bf_git_dirty 1)
else()
    set(_bf_git_dirty 0)
endif()
set_source_files_properties(src/diagnostics_extra.cpp PROPERTIES COMPILE_DEFINITIONS
                            "BF_GIT_COMMIT=\"${BF_GIT_COMMIT}\";BF_GIT_DIRTY=${_bf_git_dirty}")

if(WIN32)
    target_link_libraries(bf1943 PRIVATE ws2_32)  # src/socket_fixes.cpp: WSAGetLastError
    target_link_libraries(bf1943 PRIVATE pdh)  # src/perf_overlay.cpp: the GPU counters
    target_link_libraries(bf1943 PRIVATE powrprof)  # src/diagnostics_health.cpp: the CPU's clock (CallNtPowerInformation)
    target_link_libraries(bf1943 PRIVATE dbghelp winmm bcrypt ole32 oleaut32 comdlg32)  # dev_profiler.cpp; game_install.cpp (SHA1), the setup pickers; gm_host.cpp (UPnP)
    target_link_libraries(bf1943 PRIVATE winhttp)  # src/pipeline_upload.cpp
    target_link_libraries(bf1943 PRIVATE d3d12 dxgi)  # src/gpu_preference.cpp: the high-performance GPU
    # UTF-8 as the program's code page, and a linker map for decoding crash reports.
    target_link_options(bf1943 PRIVATE "LINKER:/MANIFEST:EMBED" "LINKER:/MANIFESTUAC:NO"
                        "LINKER:/MANIFESTINPUT:${CMAKE_CURRENT_SOURCE_DIR}/src/bf1943.manifest"
                        "LINKER:/MAP")
endif()
if(APPLE)
    target_link_libraries(bf1943 PRIVATE "-framework CoreGraphics")  # src/sharp_text.cpp: the display's height
endif()

# perf-1219 (D2105): profile-guided optimisation of the program's own code on Windows (clang): the game's sources
# (bf1943) and the renderer (native_x_renderer, native_x_renderer_sdk), whose per-draw work is branchy and spread
# thin (no hot spot over 11% of the render thread), where clang's layout and inlining by measured counts pay most.
# The recompiled game code and the SDK's libraries are left as they are.
#   BF_PGO_GENERATE=ON (a measuring build only): instrumented; src/pgo_writer.cpp writes the counts every 20 s to
#     LLVM_PROFILE_FILE. This toolchain carries clang's profile runtime only as MinGW archives: they are linked from a
#     folder that names them as the MSVC target asks (clang_rt.profile.lib), with legacy_stdio_definitions.lib for
#     snprintf and the MinGW builtins for ___chkstk_ms.
#   BF_PGO_USE=<file.profdata>: optimised with those counts (code the profile does not cover stays optimised for
#     speed: -pgso=false).
option(BF_PGO_GENERATE "Instrument the game's and the renderer's code for PGO (a measuring build only)" OFF)
set(BF_PGO_USE "" CACHE FILEPATH "A merged clang profile (.profdata) to optimise the game's and the renderer's code with")
set(_bf_pgo_targets bf1943 native_x_renderer native_x_renderer_sdk)
if(WIN32 AND BF_PGO_GENERATE)
    get_filename_component(_bf_clang_dir "${CMAKE_CXX_COMPILER}" DIRECTORY)
    file(GLOB _bf_rt_profile "${_bf_clang_dir}/../lib/clang/*/lib/windows/libclang_rt.profile-x86_64.a")
    file(GLOB _bf_rt_builtins "${_bf_clang_dir}/../lib/clang/*/lib/windows/libclang_rt.builtins-x86_64.a")
    if(NOT _bf_rt_profile OR NOT _bf_rt_builtins)
        message(FATAL_ERROR "BF_PGO_GENERATE: clang's profile runtime was not found beside ${CMAKE_CXX_COMPILER}")
    endif()
    list(GET _bf_rt_profile 0 _bf_rt_profile)
    list(GET _bf_rt_builtins 0 _bf_rt_builtins)
    set(_bf_pgo_lib_dir "${CMAKE_CURRENT_BINARY_DIR}/pgo_runtime")
    file(MAKE_DIRECTORY "${_bf_pgo_lib_dir}")
    configure_file("${_bf_rt_profile}" "${_bf_pgo_lib_dir}/clang_rt.profile.lib" COPYONLY)
    configure_file("${_bf_rt_builtins}" "${_bf_pgo_lib_dir}/bf_pgo_builtins.lib" COPYONLY)
    foreach(_bf_target ${_bf_pgo_targets})
        target_compile_options(${_bf_target} PRIVATE -fprofile-instr-generate)
    endforeach()
    target_sources(bf1943 PRIVATE src/pgo_writer.cpp)
    target_compile_definitions(bf1943 PRIVATE BF_PGO_GENERATE)
    target_link_options(bf1943 PRIVATE "LINKER:/LIBPATH:${_bf_pgo_lib_dir}" "LINKER:clang_rt.profile.lib"
                        "LINKER:legacy_stdio_definitions.lib" "LINKER:bf_pgo_builtins.lib")
elseif(BF_PGO_USE)
    foreach(_bf_target ${_bf_pgo_targets})
        target_compile_options(${_bf_target} PRIVATE "-fprofile-instr-use=${BF_PGO_USE}" -Wno-profile-instr-unprofiled
                               -Wno-profile-instr-out-of-date -Wno-backend-plugin "SHELL:-mllvm -pgso=false")
    endforeach()
endif()

# perf-1219 (D2107): ThinLTO for the renderer on Windows clang builds. The render thread's per-draw path
# (DrawPath::DrawInternal) calls many small functions in other files of the renderer (Textures::View, the recorder,
# the feature hooks); compiled one file at a time none of them can be inlined into it. With BF_THINLTO=ON the
# renderer's two libraries are compiled to LLVM bitcode and optimised together at the game's link (lld-link does
# the ThinLTO step; its cache keeps unchanged modules between builds). The game's own and recompiled code are not
# included (their size would multiply the link's time for code the render thread does not run). Linux release
# builds already use CMAKE_INTERPROCEDURAL_OPTIMIZATION (CMakePresets.json linux-amd64-release).
option(BF_THINLTO "ThinLTO for the renderer's libraries (Windows clang builds)" OFF)
if(WIN32 AND BF_THINLTO AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    foreach(_bf_target native_x_renderer native_x_renderer_sdk)
        target_compile_options(${_bf_target} PRIVATE -flto=thin)
        # The SDK's GPU classes linked statically, as the SDK's own targets declare them (REX_GPU_XENOS_STATIC):
        # without it the renderer's references are dllimport ones, which lld-link fixes up for objects but not for
        # bitcode (undefined __imp_ symbols for PrimitiveProcessor).
        target_compile_definitions(${_bf_target} PRIVATE REX_GPU_XENOS_STATIC)
    endforeach()
    # The link needs an lld of the compiler's own version (bitcode from a newer LLVM is refused by an older
    # reader: Visual Studio's lld-link is LLVM 19). The retcomm toolchain ships lld only as ld.lld, a multi-call
    # binary that acts as lld-link under that name: copied beside its DLLs into the build folder, found first
    # through -B.
    get_filename_component(_bf_tc_bin "${CMAKE_CXX_COMPILER}" DIRECTORY)
    set(_bf_lto_linker "${CMAKE_BINARY_DIR}/thinlto_linker")
    if(EXISTS "${_bf_tc_bin}/ld.lld.exe" AND NOT EXISTS "${_bf_tc_bin}/lld-link.exe")
        file(GLOB _bf_tc_dlls "${_bf_tc_bin}/libLLVM-*.dll" "${_bf_tc_bin}/libc++.dll")
        file(MAKE_DIRECTORY "${_bf_lto_linker}")
        file(COPY_FILE "${_bf_tc_bin}/ld.lld.exe" "${_bf_lto_linker}/lld-link.exe" ONLY_IF_DIFFERENT)
        foreach(_bf_dll ${_bf_tc_dlls})
            get_filename_component(_bf_dll_name "${_bf_dll}" NAME)
            file(COPY_FILE "${_bf_dll}" "${_bf_lto_linker}/${_bf_dll_name}" ONLY_IF_DIFFERENT)
        endforeach()
        target_link_options(bf1943 PRIVATE "-B${_bf_lto_linker}/")
    endif()
    target_link_options(bf1943 PRIVATE -flto=thin "LINKER:/lldltocache:${CMAKE_BINARY_DIR}/thinlto_cache"
                        "LINKER:/opt:lldltojobs=all")
endif()
