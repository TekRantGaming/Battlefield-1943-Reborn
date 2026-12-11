# SPDX-License-Identifier: MIT OR Apache-2.0
# WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
#
# WeatherSphere's Diligent backend (backends/diligent, layout plan step 8): its GPU passes over DiligentCore, compiled
# into the engine's own target.
#
#   weathersphere_diligent_backend(<target>
#       HOST_INCLUDE <dir>...)   the folders of the engine's headers the backend still includes by name (below)
#
# Adds backends/diligent's sources to <target> (PRIVATE), so they build with <target>'s own flags, definitions and
# include path, and puts backends/diligent on <target>'s include path, so its files include the passes' headers by
# name ("sun_rays.h", "ground_fog.h", "cloud_mass.h"). HOST_INCLUDE is put on the backend's sources only, not on the
# rest of <target>.
#
# What the backend still takes from the engine that builds it, until it reaches the engine only through ws::Host
# (weathersphere/host.h): DiligentCore's headers ("RenderDevice.h", "Texture.h", ...) and libraries; "glsl.h", the
# engine's GLSL to SPIR-V compiler (CompileGlsl, GlslStage, in namespace native_x_renderer); <rex/logging.h>
# (REXLOG_INFO, REXLOG_ERROR); and weathersphere_glsl.h from weathersphere_embed_glsl(<target>). The passes are in
# namespace native_x_renderer, as in Battlefield 1943 Reborn's NativeXRenderer, where they were written.
#
# The passes:
#   sun_rays     the sun's rays over the finished view (D279; its block weathersphere/blocks/sun_rays_constants.h)
#   ground_fog   the ground fog as a 2D fluid round the eye (D231, D267)
#   cloud_mass   the clouds' mass as particles (D232; weathersphere/blocks/cloud_mass_constants.h)

function(weathersphere_diligent_backend target)
    # (From the function's own folder: it is called from other folders, where this file's variables are not seen.)
    set(_dir "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../backends/diligent")
    cmake_path(NORMAL_PATH _dir)
    cmake_parse_arguments(PARSE_ARGV 1 A "" "" "HOST_INCLUDE")
    if(A_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "weathersphere_diligent_backend: unknown arguments ${A_UNPARSED_ARGUMENTS}")
    endif()
    set(_sources "${_dir}/sun_rays.cpp" "${_dir}/ground_fog.cpp" "${_dir}/cloud_mass.cpp")
    target_sources(${target} PRIVATE ${_sources})
    target_include_directories(${target} PRIVATE "${_dir}")
    if(A_HOST_INCLUDE)
        set(_inc "")
        foreach(_d IN LISTS A_HOST_INCLUDE)
            get_filename_component(_d "${_d}" ABSOLUTE)
            list(APPEND _inc "${_d}")
        endforeach()
        set_source_files_properties(${_sources} TARGET_DIRECTORY ${target} PROPERTIES INCLUDE_DIRECTORIES "${_inc}")
    endif()
    # The sun rays' and the cloud mass's constant blocks (weathersphere/blocks/<name>.h).
    target_link_libraries(${target} PRIVATE weathersphere::blocks)
endfunction()
