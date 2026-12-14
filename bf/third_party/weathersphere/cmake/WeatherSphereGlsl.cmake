# SPDX-License-Identifier: LicenseRef-WeatherSphere
# WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.
#
# WeatherSphere's GLSL embedded in a C++ program at build time.
#
#   weathersphere_embed_glsl(<target>
#       [HEADER <name.h>]        default weathersphere_glsl.h
#       [NAMESPACE <ns>]         default weathersphere::glsl
#       [MANIFEST <file>]        default WeatherSphere's shaders/manifest.txt
#       [INSERTS <file>...])     the program's own pieces for the shaders' extension points (//@ext lines)
#
# Writes <build folder of the caller>/weathersphere_glsl/<name.h> (cmake/embed_glsl.cmake, which says what it does to
# each file) before <target> compiles, adds that folder to <target>'s include path, and writes it again when the
# manifest, a shader or an insert file changes. The header holds one `inline constexpr char <constant>[]` a manifest
# line, in namespace <ns>::<the line's namespace>.
#
# A program's own GLSL (not WeatherSphere's) can go the same way with a manifest of its own.

function(weathersphere_embed_glsl target)
    # (From the function's own folder: it is called from other folders, where this file's variables are not seen.)
    set(_WEATHERSPHERE_GLSL_SCRIPT "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/embed_glsl.cmake")
    set(_WEATHERSPHERE_GLSL_MANIFEST "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../shaders/manifest.txt")
    cmake_path(NORMAL_PATH _WEATHERSPHERE_GLSL_MANIFEST)
    cmake_parse_arguments(PARSE_ARGV 1 A "" "HEADER;NAMESPACE;MANIFEST" "INSERTS")
    if(A_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "weathersphere_embed_glsl: unknown arguments ${A_UNPARSED_ARGUMENTS}")
    endif()
    if(NOT A_HEADER)
        set(A_HEADER weathersphere_glsl.h)
    endif()
    if(NOT A_NAMESPACE)
        set(A_NAMESPACE weathersphere::glsl)
    endif()
    if(NOT A_MANIFEST)
        set(A_MANIFEST "${_WEATHERSPHERE_GLSL_MANIFEST}")
    endif()
    get_filename_component(A_MANIFEST "${A_MANIFEST}" ABSOLUTE)
    get_filename_component(_dir "${A_MANIFEST}" DIRECTORY)

    # What the header is made from (the files the manifest names), so it is made again when one changes.
    # (and the NOTICE, checked by the script, whose ID marks each of WeatherSphere's own shaders: see embed_glsl.cmake)
    set(_notice "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../NOTICE")
    cmake_path(NORMAL_PATH _notice)
    set(_deps "${A_MANIFEST}" "${_WEATHERSPHERE_GLSL_SCRIPT}" "${_notice}"
              "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/WeatherSphereNotice.cmake")
    # A program's own manifest (its shaders, not WeatherSphere's) is embedded without WeatherSphere's mark.
    set(_watermark 1)
    if(NOT A_MANIFEST STREQUAL _WEATHERSPHERE_GLSL_MANIFEST)
        set(_watermark 0)
    endif()
    file(STRINGS "${A_MANIFEST}" _lines)
    foreach(_l IN LISTS _lines)
        string(REGEX REPLACE "#.*$" "" _l "${_l}")
        string(STRIP "${_l}" _l)
        if(_l STREQUAL "")
            continue()
        endif()
        string(REGEX REPLACE "[ \t]+" ";" _w "${_l}")
        list(POP_FRONT _w _ns _const)
        foreach(_f IN LISTS _w)
            list(APPEND _deps "${_dir}/${_f}")
        endforeach()
    endforeach()
    list(REMOVE_DUPLICATES _deps)
    set(_inserts "")
    foreach(_f IN LISTS A_INSERTS)
        get_filename_component(_f "${_f}" ABSOLUTE)
        list(APPEND _deps "${_f}")
        list(APPEND _inserts "${_f}")
    endforeach()
    string(REPLACE ";" "|" _inserts "${_inserts}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${A_MANIFEST}")

    set(_out_dir "${CMAKE_CURRENT_BINARY_DIR}/weathersphere_glsl")
    set(_out "${_out_dir}/${A_HEADER}")
    add_custom_command(OUTPUT "${_out}"
        COMMAND "${CMAKE_COMMAND}" "-DMANIFEST=${A_MANIFEST}" "-DOUTPUT=${_out}" "-DNAMESPACE=${A_NAMESPACE}"
                "-DINSERTS=${_inserts}" "-DWATERMARK=${_watermark}" -P "${_WEATHERSPHERE_GLSL_SCRIPT}"
        DEPENDS ${_deps}
        COMMENT "WeatherSphere: GLSL into ${A_HEADER}"
        VERBATIM)
    target_sources(${target} PRIVATE "${_out}")
    target_include_directories(${target} PRIVATE "${_out_dir}")
endfunction()
