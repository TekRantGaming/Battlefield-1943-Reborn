# NativeXRenderer - native renderer for Xbox 360 games recompiled with the ReXGlue SDK (see README.md).
#
# Phase 1: the trace (src/trace.cpp) and the observer (src/observer.cpp, with the SDK's draw observer
# of its recomp branch, D89). Phase 2: DiligentCore (Vulkan) and the renderer (docs/plan.md). This repository
# contains no game-specific code or addresses (docs/decisions.md, D3); a game adds it as a submodule
# (docs/integrating-a-game.md).
#
# A game's hook definitions (NATIVE_X_RENDERER_HOOK, include/native_x_renderer/hooks.h) are compiled into the
# game's executable, never into this static library: the generated functions are weak, and a strong
# definition inside an archive member is not guaranteed to be pulled in when the weak one is already
# defined.
#
# Add this repository after the ReXGlue SDK (the game's generated/rexglue.cmake): DiligentCore reuses the
# SDK's Vulkan-Headers, SPIRV-Headers and xxHash targets instead of defining its own.

# ---------------------------------------------------------------------------------------------------
# DiligentCore: the Vulkan backend only.
#
# The integration problems Hell's Gate documented (docs/credits.md), and what is done about them:
# - glslang and SPIRV-Tools: the SDK builds glslang (its targets would collide), and NativeXRenderer gives
#   Diligent SPIR-V from the SDK's translator, never GLSL or HLSL source: DILIGENT_NO_GLSLANG and
#   DILIGENT_NO_HLSL, which also skip SPIRV-Tools.
# - AVX2: Diligent adds -mavx2 to its release builds through a normal variable that a cache value
#   cannot override; the project builds for x86-64-v2, so the flag is removed from
#   Diligent-BuildSettings after the subdirectory is added.
# - VSync and BC1: handled where the swap chain and the texture formats are created (src/).
set(NATIVE_X_RENDERER_DILIGENT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/diligent-core" CACHE PATH
    "DiligentCore source tree (a submodule of this repository)")
foreach(_option
    DILIGENT_NO_DIRECT3D11 DILIGENT_NO_DIRECT3D12 DILIGENT_NO_OPENGL DILIGENT_NO_METAL DILIGENT_NO_WEBGPU
    DILIGENT_NO_ARCHIVER DILIGENT_NO_GLSLANG DILIGENT_NO_HLSL DILIGENT_NO_DSR DILIGENT_NO_FSR)
  set(${_option} ON CACHE BOOL "Set by native_x_renderer" FORCE)
endforeach()
# DLSS (Phase 5, D46): DiligentCore's SuperResolution module, with NVIDIA's NGX SDK and DLSS runtime fetched
# when configuring (DiligentGraphics/DLSS-Headers). DirectSR (D3D12) and FSR 1 (its shaders need the HLSL
# compiler) are left out. The module enables DLSS only with a Windows SDK of 10.0.26100 or later, which it
# reads from the WindowsSDKVersion variable that Visual Studio's prompts set; these Ninja builds have none,
# so the newest installed SDK is passed that way.
if(WIN32 AND NOT DEFINED ENV{WindowsSDKVersion})
  cmake_host_system_information(RESULT _nxr_kits_root QUERY WINDOWS_REGISTRY
      "HKLM/SOFTWARE/Microsoft/Windows Kits/Installed Roots" VALUE KitsRoot10)
  if(NOT _nxr_kits_root)
    set(_nxr_kits_root "C:/Program Files (x86)/Windows Kits/10")
  endif()
  file(GLOB _nxr_sdk_versions RELATIVE "${_nxr_kits_root}/Include" "${_nxr_kits_root}/Include/10.*")
  if(_nxr_sdk_versions)
    list(SORT _nxr_sdk_versions COMPARE NATURAL ORDER DESCENDING)
    list(GET _nxr_sdk_versions 0 _nxr_sdk_version)
    set(ENV{WindowsSDKVersion} "${_nxr_sdk_version}")
  endif()
endif()
set(DILIGENT_NO_SUPER_RESOLUTION OFF CACHE BOOL "Set by native_x_renderer" FORCE)  # DLSS, below
# NVIDIA's own DLSS SDK in place of DiligentCore's third-party copy (D805).
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/nvidia_dlss.cmake")
set(DILIGENT_BUILD_TESTS OFF CACHE BOOL "Set by native_x_renderer" FORCE)
set(DILIGENT_INSTALL_CORE OFF CACHE BOOL "Set by native_x_renderer" FORCE)
set(DILIGENT_NO_FORMAT_VALIDATION ON CACHE BOOL "Set by native_x_renderer" FORCE)
# NativeXRenderer's changes to DiligentCore (diligent_patches/, decision D22), applied before it is added.
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/apply_diligent_patches.cmake")
add_subdirectory("${NATIVE_X_RENDERER_DILIGENT_DIR}" "${CMAKE_BINARY_DIR}/diligent-core" EXCLUDE_FROM_ALL)

get_target_property(_diligent_options Diligent-BuildSettings INTERFACE_COMPILE_OPTIONS)
if(_diligent_options)
  list(TRANSFORM _diligent_options REPLACE "-mavx2" "")
  list(TRANSFORM _diligent_options REPLACE "/arch:AVX2" "")
  set_property(TARGET Diligent-BuildSettings PROPERTY INTERFACE_COMPILE_OPTIONS "${_diligent_options}")
endif()

# ---------------------------------------------------------------------------------------------------
# The SDK's graphics code NativeXRenderer uses in process (decision D15): the shader translator to SPIR-V,
# the register, texture and draw utilities. The SDK compiles it only into its GPU plugin, with hidden
# symbols. It is compiled again here, except the cvar definitions, which stay the plugin's
# (src/sdk_cvars.cpp explains why and how).
# SDK v0.11+ port (.handoff/SDK-0.11-PORT-PLAN.md): v0.11 builds that code as static libraries, rexxenos (registers,
# formats, texture layout) and rexgpu-xenos-base (the shader translator, texture cache, primitive processor), so they
# are linked instead of compiled again; v0.10's draw utilities are its draw_state (src/compat/rex/graphics/util/draw.h).
# Its settings are the bfnative driver's (XenosSettings), so only the frame counter of sdk_cvars.cpp is left here.
add_library(native_x_renderer_sdk STATIC
    src/sdk_cvars.cpp
    # glslang's default resource limits, for NativeXRenderer's utility shaders (src/glsl.cpp, decision D16).
    ${REXSDK_DIR}/thirdparty/glslang/StandAlone/ResourceLimits.cpp
)
target_compile_features(native_x_renderer_sdk PUBLIC cxx_std_23)
target_compile_options(native_x_renderer_sdk PRIVATE -Wno-unused-variable)
# v0.11's private headers (gpu/xenos/..., under src) and its generated ones, as rexgpu-xenos-base has them.
target_include_directories(native_x_renderer_sdk PUBLIC "${REXSDK_DIR}/src" "${REXSDK_DIR}"
    "${CMAKE_BINARY_DIR}/rexglue-sdk/include" "${REXSDK_DIR}/thirdparty/renderdoc" "${REXSDK_DIR}/thirdparty/glslang")
target_include_directories(native_x_renderer_sdk BEFORE PUBLIC "${CMAKE_SOURCE_DIR}/src/compat")
target_link_libraries(native_x_renderer_sdk PUBLIC bf_compat_headers rexgpu-xenos-spirv rexgpu-xenos-base rexxenos Vulkan::Headers
    glslang glslang::SPIRV PRIVATE xxHash::xxhash)
rexglue_apply_target_settings(native_x_renderer_sdk)
# D265: stop the build when the shader variant layout changes without a decision for stored records.
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/modification_layout.cmake")
native_x_renderer_check_modification_layout("${REXSDK_DIR}/src/gpu/xenos/pipeline/shader/spirv_translator.h")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
             "${REXSDK_DIR}/src/gpu/xenos/pipeline/shader/spirv_translator.h")

# ---------------------------------------------------------------------------------------------------
# The library.

add_library(native_x_renderer STATIC
    src/native_x_renderer.cpp
    src/trace.cpp
    src/observer.cpp
    src/state.cpp
    src/renderer.cpp
    src/commands.cpp
    src/cpu_cores.cpp
    src/recorder.cpp
    src/device.cpp
    src/targets.cpp
    src/blit.cpp
    src/overlay.cpp
    src/pregame.cpp
    src/aa.cpp
    src/terrain.cpp
    src/gtao.cpp
    src/christmas.cpp
    src/christmas_look.cpp
    src/christmas_hats.cpp
    src/christmas_recolour.cpp
  src/christmas_sleigh.cpp
    src/christmas_models.cpp
    src/christmas_textures.cpp
    src/christmas_ice.cpp
    src/ground_decal.cpp
    src/glb.cpp
    src/xmas_boss.cpp
    src/ground_rings.cpp  # D322: rings painted on the ground (CTF return zones)
    src/ssgi.cpp
    src/scaling.cpp
    src/upscaler.cpp
    src/capture.cpp
    src/framegen.cpp
    src/overlay_motion.cpp
    src/fsr.cpp
    src/dof.cpp
    src/shadows.cpp
    src/fluid.cpp
    src/sky.cpp
    src/snow_trail.cpp  # D501: the snow's trail field (WeatherSphere's kSnowTrailCS)
    src/weathersphere_host.cpp  # WeatherSphere's host (ws::Host) over Diligent and the game (layout plan step 7)
    src/weapon_export.cpp
    src/weapon_skin.cpp
    src/wet_bake.cpp  # D470: the mesh's frame in the wet copies' texture space
    src/fsr_source.cpp
    src/motion_blur.cpp
    src/screen_comfort.cpp  # D1201, D1211: reduce flashing lights, colour vision
    src/taa.cpp
    src/xess.cpp
    src/motion.cpp
    src/camera_vote.cpp
    src/glsl.cpp
    src/guest_memory.cpp
    src/primitives.cpp
    src/shaders.cpp
    src/spirv_patch.cpp
    src/diag.cpp
    src/pipelines.cpp
    src/textures.cpp
    src/gamma.cpp
    src/guest_textures.cpp
    src/queries.cpp
    src/storage.cpp
    src/draw.cpp
)
add_library(native_x_renderer::native_x_renderer ALIAS native_x_renderer)

target_include_directories(native_x_renderer PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
# The SDK's precompiled SPIR-V shaders (texture loading), included by guest_textures.cpp.
target_include_directories(native_x_renderer PRIVATE "${REXSDK_DIR}/src/gpu/xenos/shaders")
# The SDK's ImGui headers (overlay.cpp draws its dialogs, D75): rexruntime does not pass them on when the SDK is
# built from source; the symbols come from its DLL.
target_include_directories(native_x_renderer PRIVATE "${REXSDK_DIR}/thirdparty/imgui")
# D417: the Christmas models' reader (src/glb.cpp) decodes their PNG and JPEG textures with DiligentCore's copy of
# stb_image (static there: no symbols shared with another copy).
target_include_directories(native_x_renderer PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/diligent-core/ThirdParty/stb")
# WeatherSphere's GLSL (the sky, clouds, fog, rain, wind, lens, wetness, sun rays, storm and ground fog fluids, cloud
# mass): its shaders/ folder (bf/third_party/weathersphere, the submodule), embedded at build time as raw strings in
# weathersphere_glsl.h (WeatherSphere's cmake/WeatherSphereGlsl.cmake, from bf/CMakeLists.txt's add_subdirectory).
# shaders/weathersphere_ext.glsl holds this renderer's own lines inside those shaders (not WeatherSphere's), put at
# their extension points (with none, WeatherSphere's own lines are there); the community extensions' pieces are in
# their own files (below); shaders/manifest.txt the renderer's own GLSL beside them (the Community Night show), in
# community_show_glsl.h. The shaders the game compiles are the same, byte for byte, as when they were strings here.
if(NOT COMMAND weathersphere_embed_glsl)
  message(FATAL_ERROR "NativeXRenderer needs WeatherSphere (bf/third_party/weathersphere) added before it")
endif()
# The community extensions (layout plan step 7): TekRantGaming and contributors' Community Night show
# (src/community_show.cpp, shaders/community_show_ext.glsl and community_show.glsl) and night rooms
# (src/night_rooms.cpp, shaders/night_rooms_ext.glsl), drawn inside WeatherSphere's sky through its extension hooks
# (ws::Extension). OFF: built without them (no show, no lit rooms; the sky block's slots 2 and 3 WeatherSphere's
# padding, the shaders' points WeatherSphere's own defaults there).
option(NXR_COMMUNITY_EXTENSIONS "Build the Community Night show and the night rooms (WeatherSphere extensions)" ON)
set(_nxr_glsl_inserts "${CMAKE_CURRENT_SOURCE_DIR}/shaders/weathersphere_ext.glsl")
if(NXR_COMMUNITY_EXTENSIONS)
  target_sources(native_x_renderer PRIVATE src/community_show.cpp src/night_rooms.cpp)
  target_compile_definitions(native_x_renderer PRIVATE NXR_COMMUNITY_EXTENSIONS=1)
  list(APPEND _nxr_glsl_inserts "${CMAKE_CURRENT_SOURCE_DIR}/shaders/community_show_ext.glsl"
       "${CMAKE_CURRENT_SOURCE_DIR}/shaders/night_rooms_ext.glsl")
  weathersphere_embed_glsl(native_x_renderer HEADER community_show_glsl.h NAMESPACE nxr_glsl
                           MANIFEST "${CMAKE_CURRENT_SOURCE_DIR}/shaders/manifest.txt")
else()
  target_compile_definitions(native_x_renderer PRIVATE NXR_COMMUNITY_EXTENSIONS=0)
endif()
weathersphere_embed_glsl(native_x_renderer INSERTS ${_nxr_glsl_inserts})
# WeatherSphere's Diligent backend (its backends/diligent, layout plan step 8): the sun rays, the ground fog's fluid and
# the cloud mass, compiled into this library with its flags. They include this renderer's glsl.h (CompileGlsl) by name:
# src/ is on their include path only. The backend's folder is on this library's, so renderer.cpp includes their headers
# (sun_rays.h, ground_fog.h, cloud_mass.h) by name as before.
weathersphere_diligent_backend(native_x_renderer HOST_INCLUDE "${CMAKE_CURRENT_SOURCE_DIR}/src")
# WeatherSphere's constant blocks as C structs (weathersphere/blocks/<name>.h, generated from its spec/blocks): the
# sky's (SkyConstantBlock, with this renderer's fields in its extension slots: sky.cpp), the sun rays' and the cloud
# mass's.
target_link_libraries(native_x_renderer PRIVATE weathersphere::blocks)
# WeatherSphere's host and extensions (weathersphere/host.h, extension.h): src/weathersphere_host.cpp is this
# renderer's host; the community extensions above are ws::Extension's.
target_link_libraries(native_x_renderer PRIVATE weathersphere::host)
# WeatherSphere's Rust core through its C interface (weathersphere.h): the sky's CPU maths, the noise, the storm and
# the lightning (layout plan step 6; sky.cpp, storm.h).
target_link_libraries(native_x_renderer PRIVATE weathersphere::ffi)
target_link_libraries(native_x_renderer PRIVATE weathersphere::port)  # D662: port/celestial.h
# SMAA (thirdparty/smaa, MIT): its lookup textures are headers, and its shader source is compiled at startup
# (src/aa.cpp), so it is embedded as a string, regenerated when the file changes.
set(_nxr_smaa_hlsl "${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/smaa/SMAA.hlsl")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_nxr_smaa_hlsl}")
file(READ "${_nxr_smaa_hlsl}" _nxr_smaa_source)
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/generated/smaa_source.h"
     "// Generated by native_x_renderer/CMakeLists.txt from thirdparty/smaa/SMAA.hlsl.\n#pragma once\n"
     "constexpr const char kSmaaSource[] = R\"SMAA(${_nxr_smaa_source})SMAA\";\n")
# The spatial upscalers and sharpening of presenting (src/scaling.cpp, D115): AMD FSR 1 and CAS (thirdparty/fsr1,
# thirdparty/cas) and NVIDIA Image Scaling (thirdparty/nis), all MIT. Their shader headers are compiled at startup
# too, embedded the same way; NIS_Config.h is included as C++.
set(_nxr_scaling_header
    "// Generated by native_x_renderer/CMakeLists.txt from thirdparty/fsr1, cas and nis.\n#pragma once\n")
foreach(_nxr_entry "kFfxASource=fsr1/ffx_a.h" "kFsr1Source=fsr1/ffx_fsr1.h" "kCasSource=cas/ffx_cas.h"
                   "kNisScalerSource=nis/NIS_Scaler.h")
  string(REPLACE "=" ";" _nxr_pair "${_nxr_entry}")
  list(GET _nxr_pair 0 _nxr_name)
  list(GET _nxr_pair 1 _nxr_path)
  set(_nxr_file "${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/${_nxr_path}")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_nxr_file}")
  file(READ "${_nxr_file}" _nxr_content)
  string(APPEND _nxr_scaling_header "constexpr const char ${_nxr_name}[] = R\"NXR(${_nxr_content})NXR\";\n")
endforeach()
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/generated/scaling_sources.h" "${_nxr_scaling_header}")
target_include_directories(native_x_renderer PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/smaa"
                                                "${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/nis"
                                                "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_compile_features(native_x_renderer PUBLIC cxx_std_23)
# Cvars, logging, keybinds, and the PPC context the hooks receive.
target_include_directories(native_x_renderer BEFORE PRIVATE "${CMAKE_SOURCE_DIR}/src/compat")
target_link_libraries(native_x_renderer PUBLIC bf_compat_headers rex::sdk)
target_link_libraries(native_x_renderer PRIVATE
    native_x_renderer_sdk
    Diligent-GraphicsEngineVk-static
    Diligent-GraphicsEngineVkInterface
    Diligent-GraphicsEngineInterface
    Diligent-GraphicsAccessories
    Diligent-PlatformInterface
    Diligent-Common
    xxHash::xxhash
)
if(TARGET Diligent-SuperResolution-static AND DILIGENT_DLSS_SUPPORTED)
  target_link_libraries(native_x_renderer PRIVATE Diligent-SuperResolution-static)
  target_compile_definitions(native_x_renderer PRIVATE NATIVE_X_RENDERER_DLSS=1)
endif()
# Apple MetalFX's spatial scaler (src/metalfx.mm), presenting's fourth upscaler on macOS: Objective-C++ with ARC,
# against Metal and MetalFX.
if(APPLE)
  target_sources(native_x_renderer PRIVATE src/metalfx.mm)
  set_source_files_properties(src/metalfx.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
  target_link_libraries(native_x_renderer PRIVATE "-framework Metal" "-framework MetalFX")
endif()
# The SuperResolution interfaces' headers in every build: src/upscaler.cpp keeps empty pointers to them without DLSS
# (Linux).
target_include_directories(native_x_renderer PRIVATE
                           "${NATIVE_X_RENDERER_DILIGENT_DIR}/Graphics/SuperResolution/interface")
# AMD FSR 4.1 and FSR 3.1 (src/fsr.cpp, D116; 13 Nov 2026: AMD FSR SDK 2.4.0, the first with FSR 4 on Vulkan): the
# SDK's headers (thirdparty/ffx_api2, MIT) and AMD's signed amd_fidelityfx_loader_vk.dll and
# amd_fidelityfx_upscaler_vk.dll, fetched when configuring and checked by their hashes, then copied next to the game's
# executable (native_x_renderer_copy_runtime); the loader is loaded at run time and finds the upscaler beside it.
# thirdparty/ffx_api (SDK 1.1.4's headers) stays for frame generation's code (src/framegen.cpp), whose library
# (amd_fidelityfx_vk.dll) is no longer fetched: frame generation reports itself unavailable.
target_include_directories(native_x_renderer PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/ffx_api"
                           "${CMAKE_CURRENT_SOURCE_DIR}/thirdparty")
set(_nxr_ffx_dir "${CMAKE_BINARY_DIR}/_deps/fidelityfx")
set(_nxr_ffx_base "https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/raw/v2.4.0/Kits/FidelityFX/signedbin")
set(_nxr_ffx_ok TRUE)
foreach(_nxr_ffx "amd_fidelityfx_loader_vk.dll=38A56A01FB3565C0757D9F5C1E4E69DE4B65E5F2E5769B323B200DC1F142BAB9"
                 "amd_fidelityfx_upscaler_vk.dll=4A7E895AF6E0B615D40A84D59EB8C2B1054AD91CDD0C739567940270D51BDAB7")
  string(REPLACE "=" ";" _nxr_ffx_pair "${_nxr_ffx}")
  list(GET _nxr_ffx_pair 0 _nxr_ffx_name)
  list(GET _nxr_ffx_pair 1 _nxr_ffx_hash)
  if(WIN32 AND NOT EXISTS "${_nxr_ffx_dir}/${_nxr_ffx_name}")
    file(DOWNLOAD "${_nxr_ffx_base}/${_nxr_ffx_name}" "${_nxr_ffx_dir}/${_nxr_ffx_name}.part" STATUS _nxr_ffx_status
         EXPECTED_HASH SHA256=${_nxr_ffx_hash})
    list(GET _nxr_ffx_status 0 _nxr_ffx_code)
    if(_nxr_ffx_code EQUAL 0)
      file(RENAME "${_nxr_ffx_dir}/${_nxr_ffx_name}.part" "${_nxr_ffx_dir}/${_nxr_ffx_name}")
    else()
      file(REMOVE "${_nxr_ffx_dir}/${_nxr_ffx_name}.part")
      message(WARNING "NativeXRenderer: AMD's ${_nxr_ffx_name} could not be downloaded (${_nxr_ffx_status}): no FSR")
    endif()
  endif()
  if(NOT EXISTS "${_nxr_ffx_dir}/${_nxr_ffx_name}")
    set(_nxr_ffx_ok FALSE)
  endif()
endforeach()
# Linux (D809): AMD ships no FSR library there, so FSR 3.1 is built from AMD's source (cmake/fidelityfx_fsr3_vk.cmake,
# src/fsr_source.cpp).
option(NATIVE_X_RENDERER_FSR_FROM_SOURCE "Linux: build AMD FSR 3.1 from the FidelityFX SDK source" ON)
if(NOT WIN32 AND NOT APPLE AND NATIVE_X_RENDERER_FSR_FROM_SOURCE)
  include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/fidelityfx_fsr3_vk.cmake")
  if(NATIVE_X_RENDERER_FSR_SOURCE_TARGET)
    target_link_libraries(native_x_renderer PRIVATE ${NATIVE_X_RENDERER_FSR_SOURCE_TARGET} volk::volk)
    target_compile_definitions(native_x_renderer PRIVATE NATIVE_X_RENDERER_FSR_SOURCE=1)  # not _FSR: AMD's library (and frame generation's)
  endif()
endif()
if(_nxr_ffx_ok)
  target_compile_definitions(native_x_renderer PRIVATE NATIVE_X_RENDERER_FSR=1)
  set(NATIVE_X_RENDERER_FFX_DLL "${_nxr_ffx_dir}/amd_fidelityfx_loader_vk.dll;${_nxr_ffx_dir}/amd_fidelityfx_upscaler_vk.dll"
      CACHE INTERNAL "AMD's FSR libraries for Vulkan (FSR 4.1 and 3.1)")
else()
  unset(NATIVE_X_RENDERER_FFX_DLL CACHE)
endif()
# Intel XeSS (src/xess.cpp; 13 Nov 2026): the XeSS SDK 3.0.2's headers (thirdparty/xess, MIT) and Intel's libxess.dll
# (the Intel Simplified Software License, thirdparty/xess/LICENSE.txt), fetched when configuring and checked by its
# hash, copied next to the game's executable and loaded at run time.
set(_nxr_xess_dll "${CMAKE_BINARY_DIR}/_deps/xess/libxess.dll")
if(WIN32 AND NOT EXISTS "${_nxr_xess_dll}")
  file(DOWNLOAD "https://github.com/intel/xess/raw/v3.0.2/bin/libxess.dll" "${_nxr_xess_dll}.part" STATUS _nxr_xess_status
       EXPECTED_HASH SHA256=251659DD84A3E84DE67C886A4186E01F3ECA49B00641906FE38BB6B807E5D5B7)
  list(GET _nxr_xess_status 0 _nxr_xess_code)
  if(_nxr_xess_code EQUAL 0)
    file(RENAME "${_nxr_xess_dll}.part" "${_nxr_xess_dll}")
  else()
    file(REMOVE "${_nxr_xess_dll}.part")
    message(WARNING "NativeXRenderer: Intel's libxess.dll could not be downloaded (${_nxr_xess_status}): no XeSS")
  endif()
endif()
if(EXISTS "${_nxr_xess_dll}")
  target_compile_definitions(native_x_renderer PRIVATE NATIVE_X_RENDERER_XESS=1)
  set(NATIVE_X_RENDERER_XESS_DLL "${_nxr_xess_dll}" CACHE INTERNAL "Intel's XeSS library")
else()
  unset(NATIVE_X_RENDERER_XESS_DLL CACHE)
endif()
rexglue_apply_target_settings(native_x_renderer)

# Copies what NativeXRenderer needs at run time next to a game's executable: NVIDIA's DLSS runtime
# (nvngx_dlss.dll), which NGX loads from the application's folder, and AMD's FidelityFX library
# (amd_fidelityfx_vk.dll, FSR 3.1), which fsr.cpp loads from there.
function(native_x_renderer_copy_runtime target)
  if(COMMAND copy_dlss_dlls)
    copy_dlss_dlls(${target})
  endif()
  if(NATIVE_X_RENDERER_FFX_DLL)
    add_custom_command(TARGET ${target} POST_BUILD
                       COMMAND ${CMAKE_COMMAND} -E copy_if_different ${NATIVE_X_RENDERER_FFX_DLL}
                               "$<TARGET_FILE_DIR:${target}>"
                       COMMENT "Copying AMD's FSR libraries for ${target}")
  endif()
  if(NATIVE_X_RENDERER_XESS_DLL)
    add_custom_command(TARGET ${target} POST_BUILD
                       COMMAND ${CMAKE_COMMAND} -E copy_if_different "${NATIVE_X_RENDERER_XESS_DLL}"
                               "$<TARGET_FILE_DIR:${target}>"
                       COMMENT "Copying Intel's XeSS library for ${target}")
  endif()
endfunction()
