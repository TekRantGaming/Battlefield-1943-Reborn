# SPDX-License-Identifier: LicenseRef-WeatherSphere
# WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.
#
# WeatherSphere's NOTICE, checked whenever WeatherSphere is built (the licence's condition: the NOTICE is kept, unchanged,
# with every copy). Included by CMakeLists.txt (configure time) and by embed_glsl.cmake (the shaders' build step).
#
#   weathersphere_notice_check(<NOTICE file> <id var> <line var>)
#       Fails the configure or build ("WeatherSphere: NOTICE missing or altered; see LICENSE") when the file is
#       missing, has no copyright line, or its "Permission:" line is not the one granted (its SHA-256 below). Sets
#       <id var> to the notice's ID, WS-NOTICE-BF1943-<the first 8 hex digits of that SHA-256>, and <line var> to the
#       line. crates/weathersphere-core/build.rs checks the same for cargo.
#   weathersphere_notice_header(<NOTICE file> <header>)
#       Writes a C and C++ header (when its text changes): WEATHERSPHERE_NOTICE_ID, WEATHERSPHERE_NOTICE_LINE,
#       WEATHERSPHERE_NOTICE_TEXT (the whole NOTICE), WEATHERSPHERE_NOTICE_MARK(where) and
#       weathersphere_notice_keep(mark), which keeps a mark in the program (one pointer store, where a part starts).

function(weathersphere_notice_check notice out_id out_line)
    # The "Permission:" line's SHA-256 (UTF-8, without its line end). Changing the line needs this and build.rs's
    # PERMISSION_SHA256 changed with it: only the copyright holder grants permission.
    set(_want "1ca5ce3ebea320d602c2ab58e2bc21804a1ec5e35d80b4ca5efd5704d8ef07a1")
    set(_fail "WeatherSphere: NOTICE missing or altered; see LICENSE")
    if(NOT EXISTS "${notice}" OR IS_DIRECTORY "${notice}")
        message(FATAL_ERROR "${_fail} (no file ${notice})")
    endif()
    file(READ "${notice}" _t)
    string(REPLACE "\r\n" "\n" _t "\n${_t}")
    string(FIND "${_t}" "\nCopyright (c) 2026 Bryan J. Amrein" _c)
    string(FIND "${_t}" "\nPermission: " _p)
    if(_c LESS 0 OR _p LESS 0)
        message(FATAL_ERROR "${_fail} (${notice}: no copyright or permission line)")
    endif()
    math(EXPR _p "${_p} + 1")
    string(SUBSTRING "${_t}" ${_p} -1 _line)
    string(FIND "${_line}" "\n" _e)
    if(_e GREATER_EQUAL 0)
        string(SUBSTRING "${_line}" 0 ${_e} _line)
    endif()
    string(REGEX REPLACE "[ \t]+$" "" _line "${_line}")
    string(SHA256 _h "${_line}")
    if(NOT _h STREQUAL _want)
        message(FATAL_ERROR "${_fail} (${notice}: the permission line is not the one granted)")
    endif()
    string(SUBSTRING "${_h}" 0 8 _h8)
    set(${out_id} "WS-NOTICE-BF1943-${_h8}" PARENT_SCOPE)
    set(${out_line} "${_line}" PARENT_SCOPE)
endfunction()

function(weathersphere_notice_header notice header)
    weathersphere_notice_check("${notice}" _id _line)
    string(REPLACE "\\" "\\\\" _line "${_line}")
    string(REPLACE "\"" "\\\"" _line "${_line}")
    # The whole NOTICE, byte for byte, as \x escapes (no source character set in the way), 32 bytes a line.
    file(READ "${notice}" _hex HEX)
    string(REGEX REPLACE "([0-9a-fA-F][0-9a-fA-F])" "\\\\x\\1" _esc "${_hex}")
    set(_text "")
    string(LENGTH "${_esc}" _n)
    set(_at 0)
    while(_at LESS _n)
        string(SUBSTRING "${_esc}" ${_at} 128 _piece)
        string(APPEND _text " \\\n  \"${_piece}\"")
        math(EXPR _at "${_at} + 128")
    endwhile()
    if(_text STREQUAL "")
        set(_text " \"\"")
    endif()
    set(_h "/* Generated from WeatherSphere's NOTICE by cmake/WeatherSphereNotice.cmake: do not edit. */\n")
    string(APPEND _h "/* WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS). All rights reserved. See LICENSE and NOTICE. */\n")
    string(APPEND _h "#ifndef WEATHERSPHERE_NOTICE_H\n#define WEATHERSPHERE_NOTICE_H\n\n")
    string(APPEND _h "/* The notice's ID: WS-NOTICE-BF1943-<the first 8 hex digits of the permission line's SHA-256>. */\n")
    string(APPEND _h "#define WEATHERSPHERE_NOTICE_ID \"${_id}\"\n")
    string(APPEND _h "/* The permission line, as NOTICE has it. */\n")
    string(APPEND _h "#define WEATHERSPHERE_NOTICE_LINE \"${_line}\"\n")
    string(APPEND _h "/* The whole NOTICE (UTF-8). */\n")
    string(APPEND _h "#define WEATHERSPHERE_NOTICE_TEXT${_text}\n\n")
    string(APPEND _h "/* A mark of the notice where a part of WeatherSphere is used, kept in the program by weathersphere_notice_keep. */\n")
    string(APPEND _h "#define WEATHERSPHERE_NOTICE_MARK(where) (\"WeatherSphere \" WEATHERSPHERE_NOTICE_ID \" (\" where \") - see NOTICE\")\n\n")
    string(APPEND _h "/* Keeps a mark in the program: one store of its address, where a part starts (no effect, no cost to speak of). */\n")
    string(APPEND _h "static inline void weathersphere_notice_keep(const char* mark) {\n")
    string(APPEND _h "  static const char* volatile kept;\n  kept = mark;\n}\n\n#endif /* WEATHERSPHERE_NOTICE_H */\n")
    if(EXISTS "${header}")
        file(READ "${header}" _old)
        string(REPLACE "\r\n" "\n" _old "${_old}")
        if(_old STREQUAL _h)
            return()
        endif()
    endif()
    file(WRITE "${header}" "${_h}")
endfunction()
