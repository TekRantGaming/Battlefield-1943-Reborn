# SPDX-License-Identifier: LicenseRef-WeatherSphere
# WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.
#
# WeatherSphere for C and C++ programs built with CMake (add_subdirectory). Three targets:
#
#   weathersphere::ffi   the Rust core's C interface (crates/weathersphere-ffi, a static library built by cargo) with
#                        its header weathersphere.h and the system libraries Rust's standard library needs.
#   weathersphere::port  a thin C++ face over the core for the game port (cpp/port: the sound mix, the weather state's
#                        sync encoding, the buffeting's stick nudge, as C++ types and functions), included as
#                        "port/<name>.h". C++17; compiled into the program that links it, with its flags; brings
#                        weathersphere::ffi, which does the work.
#   weathersphere::blocks the renderer's constant blocks as C structs (include/weathersphere/blocks/<name>.h, generated
#                        from spec/blocks by tools/ws_spec.py), included as "weathersphere/blocks/<name>.h".
# and two functions:
#   weathersphere_embed_glsl(<target> ...)  the GLSL of shaders/ as a header of raw strings for <target>, written at
#                        build time (cmake/WeatherSphereGlsl.cmake).
#   weathersphere_diligent_backend(<target> HOST_INCLUDE <dir>...)  the Diligent backend's passes (backends/diligent:
#                        sun rays, ground fog, cloud mass) compiled into <target>, a DiligentCore engine's own target
#                        (cmake/WeatherSphereDiligent.cmake says what it still takes from that engine).
#
# Needs cargo (rustup's stable toolchain; rust-version in Cargo.toml) on the build machine. Nothing is downloaded but
# the crates.io dependencies cargo fetches (Cargo.lock, --locked). cargo runs on every build of the target; it relinks
# nothing when no Rust source changed (the library's time stays the same).
#
# Options (cache):
#   WEATHERSPHERE_CARGO        the cargo program (default: found on PATH or in ~/.cargo/bin)
#   WEATHERSPHERE_RUST_TARGET  a Rust target triple to build for (default: the host's), e.g. aarch64-pc-windows-msvc
#   WEATHERSPHERE_CARGO_DIR    cargo's target folder (default: <this build folder>/cargo)
cmake_minimum_required(VERSION 3.25)
project(WeatherSphere LANGUAGES C CXX)

# ---- the NOTICE (LICENSE's condition: kept, unchanged, with every copy). Checked here, at every configure, and by the
# shaders' embedding and the Rust core's build.rs; none builds without it. weathersphere::notice: the generated
# weathersphere_notice.h (the notice's ID and text, and the marks the parts keep in the program).
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/WeatherSphereNotice.cmake")
set(_ws_notice_dir "${CMAKE_CURRENT_BINARY_DIR}/weathersphere_notice")
weathersphere_notice_header("${CMAKE_CURRENT_SOURCE_DIR}/NOTICE" "${_ws_notice_dir}/weathersphere_notice.h")
weathersphere_notice_check("${CMAKE_CURRENT_SOURCE_DIR}/NOTICE" WEATHERSPHERE_NOTICE_ID _ws_notice_line)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/NOTICE")
message(STATUS "WeatherSphere: ${WEATHERSPHERE_NOTICE_ID}, used with permission (see NOTICE)")
add_library(weathersphere_notice INTERFACE)
add_library(weathersphere::notice ALIAS weathersphere_notice)
target_include_directories(weathersphere_notice INTERFACE "${_ws_notice_dir}")
# The NOTICE and LICENSE go with every installed copy.
install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/NOTICE" "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE"
              "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE-EARLIER.md"
        DESTINATION "share/doc/WeatherSphere" COMPONENT weathersphere_notice)

# ---- the Rust core, through its C interface

find_program(WEATHERSPHERE_CARGO cargo
             HINTS "$ENV{CARGO_HOME}/bin" "$ENV{USERPROFILE}/.cargo/bin" "$ENV{HOME}/.cargo/bin"
             DOC "cargo, to build WeatherSphere's Rust core")
if(NOT WEATHERSPHERE_CARGO)
    message(FATAL_ERROR "WeatherSphere: cargo was not found. Install Rust (https://rustup.rs, the stable toolchain) "
                        "or set WEATHERSPHERE_CARGO to cargo's path.")
endif()
set(WEATHERSPHERE_RUST_TARGET "" CACHE STRING "Rust target triple for WeatherSphere's core (empty: the host's)")
set(WEATHERSPHERE_CARGO_DIR "${CMAKE_CURRENT_BINARY_DIR}/cargo" CACHE PATH "cargo's target folder for WeatherSphere")

# Windows with the MSVC ABI (MSVC, clang-cl, or clang targeting MSVC) or not.
if(WIN32 AND (MSVC OR CMAKE_CXX_SIMULATE_ID STREQUAL "MSVC" OR CMAKE_C_SIMULATE_ID STREQUAL "MSVC"))
    set(_ws_msvc_abi TRUE)
else()
    set(_ws_msvc_abi FALSE)
endif()

set(_ws_cargo_args build --release --locked -p weathersphere-ffi
    --manifest-path "${CMAKE_CURRENT_SOURCE_DIR}/Cargo.toml" --target-dir "${WEATHERSPHERE_CARGO_DIR}")
set(_ws_out "${WEATHERSPHERE_CARGO_DIR}")
if(WEATHERSPHERE_RUST_TARGET)
    list(APPEND _ws_cargo_args --target "${WEATHERSPHERE_RUST_TARGET}")
    string(APPEND _ws_out "/${WEATHERSPHERE_RUST_TARGET}")
endif()
string(APPEND _ws_out "/release")
if(_ws_msvc_abi)
    set(_ws_lib "${_ws_out}/weathersphere_ffi.lib")
else()
    set(_ws_lib "${_ws_out}/libweathersphere_ffi.a")
endif()

# The C runtime. Rust builds against the release DLL runtime (msvcrt, /MD) by default, as CMake's default for the
# non-debug configurations does. A static runtime (/MT, CMAKE_MSVC_RUNTIME_LIBRARY without "DLL") builds Rust with
# crt-static to match. A debug runtime (/MDd, /MTd) keeps Rust on the release one: its default library is dropped so
# the program links one runtime only.
set(_ws_env "")
set(_ws_runtime "${CMAKE_MSVC_RUNTIME_LIBRARY}")
if(_ws_runtime STREQUAL "")
    set(_ws_runtime "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
endif()
if(_ws_msvc_abi AND NOT _ws_runtime MATCHES "DLL")
    list(APPEND _ws_env "RUSTFLAGS=-C target-feature=+crt-static")
endif()

add_custom_target(weathersphere_cargo
    COMMAND ${CMAKE_COMMAND} -E env ${_ws_env} "${WEATHERSPHERE_CARGO}" ${_ws_cargo_args}
    BYPRODUCTS "${_ws_lib}"
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    COMMENT "WeatherSphere: cargo build --release (crates/weathersphere-ffi)"
    USES_TERMINAL
    VERBATIM)

add_library(weathersphere_ffi INTERFACE)
add_library(weathersphere::ffi ALIAS weathersphere_ffi)
add_dependencies(weathersphere_ffi weathersphere_cargo)
target_include_directories(weathersphere_ffi INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/crates/weathersphere-ffi/include")
target_link_libraries(weathersphere_ffi INTERFACE weathersphere_notice)
target_link_libraries(weathersphere_ffi INTERFACE "${_ws_lib}")
# What Rust's standard library needs from the system (`cargo rustc -- --print native-static-libs`, with a little room).
if(WIN32)
    target_link_libraries(weathersphere_ffi INTERFACE kernel32 advapi32 ntdll userenv ws2_32 bcrypt dbghelp)
    if(_ws_msvc_abi AND _ws_runtime MATCHES "Debug")
        if(_ws_runtime MATCHES "DLL")
            target_link_options(weathersphere_ffi INTERFACE "$<$<CONFIG:Debug>:LINKER:/NODEFAULTLIB:msvcrt.lib>")
        else()
            target_link_options(weathersphere_ffi INTERFACE "$<$<CONFIG:Debug>:LINKER:/NODEFAULTLIB:libcmt.lib>")
        endif()
    endif()
elseif(APPLE)
    target_link_libraries(weathersphere_ffi INTERFACE "-framework CoreFoundation" m)
else()
    find_package(Threads REQUIRED)
    target_link_libraries(weathersphere_ffi INTERFACE Threads::Threads ${CMAKE_DL_LIBS} m)
endif()

# ---- the game port's C++ face over the core (the modules themselves are Rust since the layout plan's step 5)

# An interface library: its sources (thin wrappers that convert the C++ types and call weathersphere.h) are compiled
# into each program that links it, with that program's own flags.
add_library(weathersphere_port INTERFACE)
add_library(weathersphere::port ALIAS weathersphere_port)
target_sources(weathersphere_port INTERFACE
    "${CMAKE_CURRENT_SOURCE_DIR}/cpp/port/buffet_input.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/cpp/port/weather_mix.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/cpp/port/weather_state_codec.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/cpp/port/weather_presets.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/cpp/port/storm_wander.cpp")
target_include_directories(weathersphere_port INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/cpp")
target_compile_features(weathersphere_port INTERFACE cxx_std_17)
target_link_libraries(weathersphere_port INTERFACE weathersphere_ffi)

# ---- the constant blocks (spec/blocks/*.toml), generated by tools/ws_spec.py into the GLSL blocks
# (shaders/vulkan/blocks), the C structs (include/weathersphere/blocks) and the Rust structs
# (crates/weathersphere-core/src/blocks.rs). The generated files are committed, so building needs no Python; with
# Python 3.11 or later found, each build checks them against the spec (ws_spec.py --check) and fails if one was edited
# by hand or the spec changed without running the generator.

add_library(weathersphere_blocks INTERFACE)
add_library(weathersphere::blocks ALIAS weathersphere_blocks)
target_include_directories(weathersphere_blocks INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(weathersphere_blocks INTERFACE weathersphere_notice)

find_package(Python3 3.11 QUIET COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
    file(GLOB _ws_spec_files CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/spec/blocks/*.toml")
    file(GLOB _ws_spec_out CONFIGURE_DEPENDS
         "${CMAKE_CURRENT_SOURCE_DIR}/shaders/vulkan/blocks/*.glsl"
         "${CMAKE_CURRENT_SOURCE_DIR}/include/weathersphere/blocks/*.h")
    set(_ws_spec_stamp "${CMAKE_CURRENT_BINARY_DIR}/ws_spec_check.stamp")
    add_custom_command(OUTPUT "${_ws_spec_stamp}"
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/ws_spec.py" --check --stamp "${_ws_spec_stamp}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tools/ws_spec.py" ${_ws_spec_files} ${_ws_spec_out}
                "${CMAKE_CURRENT_SOURCE_DIR}/crates/weathersphere-core/src/blocks.rs"
        COMMENT "WeatherSphere: the generated constant blocks against spec/blocks (tools/ws_spec.py --check)"
        VERBATIM)
    add_custom_target(weathersphere_spec_check ALL DEPENDS "${_ws_spec_stamp}")
else()
    message(STATUS "WeatherSphere: no Python 3.11 or later; the generated constant blocks are not checked against "
                   "spec/blocks at build time")
endif()

# ---- the host and extensions (layout plan step 7): ws::Host, what WeatherSphere asks of the engine (a C table and a
# C++ interface, weathersphere/host.h), and ws::Extension, an engine's own features inside WeatherSphere's passes
# (weathersphere/extension.h). Header-only, no graphics API's types; the engine's adapter implements the host.

add_library(weathersphere_host INTERFACE)
add_library(weathersphere::host ALIAS weathersphere_host)
target_include_directories(weathersphere_host INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(weathersphere_host INTERFACE weathersphere_notice)
target_compile_features(weathersphere_host INTERFACE cxx_std_17)

# ---- the shaders (shaders/: lib/ the functions, vulkan/ BF1943's entries; manifest.txt), embedded at build time

# weathersphere_embed_glsl(<target> ...): a header of the GLSL as raw strings for <target> (cmake/WeatherSphereGlsl.cmake
# says how; the licence headers never reach the program's shaders).
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/WeatherSphereGlsl.cmake")

# ---- the Diligent backend (backends/diligent, layout plan step 8): its passes are compiled into the engine's target
# (weathersphere_diligent_backend), not built here: they need DiligentCore and the engine's few headers.
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/WeatherSphereDiligent.cmake")

# ---- standalone: C and C++ programs over the C interface, the port's C++ face and the generated blocks (ctest)

if(PROJECT_IS_TOP_LEVEL)
    enable_testing()
    add_executable(weathersphere_ffi_smoke tests/ffi_smoke.c)
    target_link_libraries(weathersphere_ffi_smoke PRIVATE weathersphere::ffi)
    target_compile_definitions(weathersphere_ffi_smoke PRIVATE "WS_NOTICE_FILE=\"${CMAKE_CURRENT_SOURCE_DIR}/NOTICE\"")
    add_test(NAME ffi_smoke COMMAND weathersphere_ffi_smoke)
    add_executable(weathersphere_port_cpp tests/port_cpp.cpp)
    target_link_libraries(weathersphere_port_cpp PRIVATE weathersphere::port)
    add_test(NAME port_cpp COMMAND weathersphere_port_cpp)
    add_executable(weathersphere_blocks_c tests/blocks_c.c)
    target_link_libraries(weathersphere_blocks_c PRIVATE weathersphere::blocks)
    set_property(TARGET weathersphere_blocks_c PROPERTY C_STANDARD 11)
    add_test(NAME blocks_c COMMAND weathersphere_blocks_c)
    add_executable(weathersphere_host_c tests/host_c.c)
    target_link_libraries(weathersphere_host_c PRIVATE weathersphere::host)
    set_property(TARGET weathersphere_host_c PROPERTY C_STANDARD 11)
    add_test(NAME host_c COMMAND weathersphere_host_c)
    add_executable(weathersphere_extension_cpp tests/extension_cpp.cpp)
    target_link_libraries(weathersphere_extension_cpp PRIVATE weathersphere::host weathersphere::blocks)
    add_test(NAME extension_cpp COMMAND weathersphere_extension_cpp)
    # The shaders alone: every program of shaders/programs.txt composed from the embedded set with WeatherSphere's own
    # defaults at every //@ext point (no engine's pieces) and compiled by glslangValidator (tools/ws_glsl.py check).
    find_program(WS_GLSLANG glslangValidator HINTS "$ENV{VULKAN_SDK}/Bin" "$ENV{VULKAN_SDK}/bin")
    if(Python3_Interpreter_FOUND AND WS_GLSLANG)
        add_test(NAME glsl_alone COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/ws_glsl.py" check
                 --cmake "${CMAKE_COMMAND}" --glslang "${WS_GLSLANG}" --out "${CMAKE_CURRENT_BINARY_DIR}/glsl_alone")
    else()
        message(STATUS "WeatherSphere: no Python 3.11 or glslangValidator; the shaders-alone test (glsl_alone) is left out")
    endif()
endif()
