# SPDX-License-Identifier: LicenseRef-WeatherSphere
# WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.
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
#   particles    the weather's GPU particles (their block weathersphere/blocks/particle_constants.h)
#   sun_rays     the sun's rays over the finished view (D279; its block weathersphere/blocks/sun_rays_constants.h)
#   ground_fog   the ground fog as a 2D fluid round the eye (D231, D267)
#   cloud_mass   the clouds' mass as particles (D232; weathersphere/blocks/cloud_mass_constants.h)
#   puddle_textures  the puddles' two CC0 textures (D433; data/puddles) and the particles' (D434 to D437: data/particles,
#                its sprites, the walls' run-off, the snow's scatter), embedded here as weathersphere_puddle_data.h
#                by embed_data.cmake, decoded with the engine's stb_image: DiligentCore's ThirdParty/stb on <target>'s
#                include path)

function(weathersphere_diligent_backend target)
    # (From the function's own folder: it is called from other folders, where this file's variables are not seen.)
    set(_dir "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../backends/diligent")
    cmake_path(NORMAL_PATH _dir)
    cmake_parse_arguments(PARSE_ARGV 1 A "" "" "HOST_INCLUDE")
    if(A_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "weathersphere_diligent_backend: unknown arguments ${A_UNPARSED_ARGUMENTS}")
    endif()
    set(_sources "${_dir}/sun_rays.cpp" "${_dir}/ground_fog.cpp" "${_dir}/cloud_mass.cpp" "${_dir}/particles.cpp"
                 "${_dir}/puddle_textures.cpp" "${_dir}/night_textures.cpp")
    target_sources(${target} PRIVATE ${_sources})
    target_include_directories(${target} PRIVATE "${_dir}")
    # The weather's textures as byte arrays (remade when an asset or the script changes).
    set(_data "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../data/puddles")
    cmake_path(NORMAL_PATH _data)
    set(_pdata "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../data/particles")  # D434 to D437
    cmake_path(NORMAL_PATH _pdata)
    set(_ldata "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../data/lens")  # D451, D452
    cmake_path(NORMAL_PATH _ldata)
    set(_sky "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../data/sky")
    cmake_path(NORMAL_PATH _sky)
    set(_gen_dir "${CMAKE_CURRENT_BINARY_DIR}/weathersphere_puddle_data")
    set(_gen "${_gen_dir}/weathersphere_puddle_data.h")
    set(_script "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/embed_data.cmake")
    file(MAKE_DIRECTORY "${_gen_dir}")
    add_custom_command(OUTPUT "${_gen}"
        COMMAND "${CMAKE_COMMAND}" "-DOUT=${_gen}" "-DNOISE=${_data}/puddle_noise.png"
                "-DRIPPLES=${_data}/puddle_ripples.png" "-DSPRITES=${_pdata}/weather_sprites.png"
                "-DDRIPS=${_pdata}/drip_noise.png" "-DSCATTER=${_pdata}/snow_scatter.png"
                "-DSNOW_NORMAL=${_pdata}/snow_normal.png" "-DSNOW_SWEPT=${_pdata}/snow_swept.png"
                "-DLENS_DROPS=${_ldata}/lens_droplets.png" "-DLENS_DRIPS=${_ldata}/lens_drips.png"
                "-DFROST_NORMAL=${_ldata}/frost_normal.png" "-DFROST_SCATTER=${_ldata}/frost_scatter.png"
                "-DSTARS=${_sky}/stars.bin" "-DMOON=${_sky}/moon.jpg" -P "${_script}"
        DEPENDS "${_data}/puddle_noise.png" "${_data}/puddle_ripples.png" "${_pdata}/weather_sprites.png"
                "${_pdata}/drip_noise.png" "${_pdata}/snow_scatter.png" "${_pdata}/snow_normal.png" "${_pdata}/snow_swept.png"
                "${_ldata}/lens_droplets.png"
                "${_ldata}/lens_drips.png" "${_ldata}/frost_normal.png" "${_ldata}/frost_scatter.png"
                "${_sky}/stars.bin" "${_sky}/moon.jpg" "${_script}"
        COMMENT "WeatherSphere: embedding the weather's textures (the puddles', the particles', the lens's, the night sky's)"
        VERBATIM)
    target_sources(${target} PRIVATE "${_gen}")
    target_include_directories(${target} PRIVATE "${_gen_dir}")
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
