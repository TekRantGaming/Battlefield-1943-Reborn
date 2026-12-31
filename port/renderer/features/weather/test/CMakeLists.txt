# The tests of the sky, the weather and the night (docs/r2d/sky.md), with the compiler of Reborn's private build
# (test/run.py configures it) and every warning an error. BF_WEATHER_SHADERS and BF_EXTRA_SHADERS are the folders
# shaders.py wrote. BF_LOCAL is the main checkout's local folder: WeatherSphere's core comes from the finished build of
# Reborn 0.4.8.14 there, or of 0.4.8.12 while that one is not finished (its functions are the same). For Linux BF_WEATHER_CORE
# names the library of it (reborn_build.py weathersphere-for-linux).
cmake_minimum_required(VERSION 3.20)
project(bf_weather_test CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT TARGET Vulkan::Headers AND BF_VULKAN_HEADERS)
    add_library(bf_vulkan_headers INTERFACE)
    target_include_directories(bf_vulkan_headers INTERFACE "${BF_VULKAN_HEADERS}")
    add_library(Vulkan::Headers ALIAS bf_vulkan_headers)
endif()
set(_bf_weather "${CMAKE_CURRENT_LIST_DIR}/..")
include("${_bf_weather}/../../backend/backend.cmake")

set(_bf_tree "${BF_LOCAL}/reborn-0814/bf")
set(_bf_made "${_bf_tree}/out/build/bf-dev/third_party/weathersphere")
if(NOT EXISTS "${_bf_made}/cargo/release/weathersphere_ffi.lib")
    set(_bf_made "${BF_LOCAL}/reborn-0812/bf/out/build/bf-dev/third_party/weathersphere")
endif()
foreach(_bf_t ffi host blocks notice)
    add_library(weathersphere_${_bf_t} INTERFACE)
endforeach()
target_include_directories(weathersphere_notice SYSTEM INTERFACE "${_bf_made}/weathersphere_notice")
target_include_directories(weathersphere_blocks SYSTEM INTERFACE "${_bf_tree}/third_party/weathersphere/include")
target_include_directories(weathersphere_ffi SYSTEM INTERFACE
    "${_bf_tree}/third_party/weathersphere/crates/weathersphere-ffi/include"
    "${_bf_tree}/third_party/weathersphere/cpp")
if(WIN32)
    target_link_libraries(weathersphere_ffi INTERFACE "${_bf_made}/cargo/release/weathersphere_ffi.lib" kernel32 advapi32
        ntdll userenv ws2_32 bcrypt dbghelp synchronization)
    set(_bf_faults dbghelp)  # (a fault names its place)
else()
    if(NOT BF_WEATHER_CORE)  # (the one of this checkout's own build for Linux)
        set(BF_WEATHER_CORE "${_bf_weather}/../../../../build/reborn/linux/libraries/weathersphere/x86_64-unknown-linux-gnu/release/libweathersphere_ffi.a")
    endif()
    target_link_libraries(weathersphere_ffi INTERFACE "${BF_WEATHER_CORE}" gcc_s pthread dl m)
endif()
set(BF_STB_INCLUDE "${_bf_weather}/../../../third_party/stb")
include("${_bf_weather}/weather.cmake")

add_library(bf_render_api STATIC "${_bf_weather}/../api/api.cpp")
target_link_libraries(bf_render_weather PUBLIC bf_render_api)
add_library(bf_weather_harness STATIC "${CMAKE_CURRENT_LIST_DIR}/harness.cpp")
target_link_libraries(bf_weather_harness PUBLIC bf_render_weather_gfx ${_bf_faults})

set(_bf_warnings -Wall -Wextra -Werror -Wno-missing-field-initializers)
foreach(_bf_t bf_render_backend bf_render_api bf_render_weather_gfx bf_render_weather)
    target_compile_options(${_bf_t} PRIVATE ${_bf_warnings})
endforeach()
target_compile_definitions(bf_render_weather PRIVATE _CRT_SECURE_NO_WARNINGS)  # getenv, as in the program's build
target_compile_options(bf_weather_harness PRIVATE ${_bf_warnings} -Wno-deprecated-declarations)

add_executable(bf_weather_gfx_test "${CMAKE_CURRENT_LIST_DIR}/test_gfx.cpp" "${BF_EXTRA_SHADERS}/extra_shaders.cpp")
target_link_libraries(bf_weather_gfx_test PRIVATE bf_weather_harness)
target_compile_options(bf_weather_gfx_test PRIVATE ${_bf_warnings})

add_executable(bf_weather_sky_test "${CMAKE_CURRENT_LIST_DIR}/test_sky.cpp" "${CMAKE_CURRENT_LIST_DIR}/scene.cpp"
    "${_bf_weather}/game/world.cpp" "${_bf_weather}/game/wet_copy_set.cpp" "${_bf_weather}/game/texture_copy.cpp"
    "${BF_EXTRA_SHADERS}/extra_shaders.cpp")
target_link_libraries(bf_weather_sky_test PRIVATE bf_weather_harness bf_render_weather)
target_compile_options(bf_weather_sky_test PRIVATE ${_bf_warnings} -Wno-deprecated-declarations)

# The night's pass alone, without the sky.
add_executable(bf_weather_lamps_test "${CMAKE_CURRENT_LIST_DIR}/test_lamps.cpp" "${_bf_weather}/../night/night.cpp"
    "${_bf_weather}/common.cpp" "${_bf_weather}/weathersphere_host.cpp" "${BF_WEATHER_SHADERS}/weather_shaders.cpp")
target_link_libraries(bf_weather_lamps_test PRIVATE bf_weather_harness bf_render_api weathersphere_ffi weathersphere_host
    weathersphere_blocks weathersphere_notice)
target_compile_definitions(bf_weather_lamps_test PRIVATE _CRT_SECURE_NO_WARNINGS)
target_compile_options(bf_weather_lamps_test PRIVATE ${_bf_warnings})

# The event's cameras, its bulbs and its rounds' things, on the processor alone. The things stand beside the original's own
# text, which is cut out of its xmas_boss.cpp here.
set(_bf_event "${_bf_weather}/../event")
file(READ "${_bf_tree}/third_party/native-x-renderer/src/xmas_boss.cpp" _bf_text)
string(FIND "${_bf_text}" "\nenum Kind {" _bf_from)
string(FIND "${_bf_text}" "\nstruct Constants {" _bf_to)
math(EXPR _bf_long "${_bf_to} - ${_bf_from}")
string(SUBSTRING "${_bf_text}" ${_bf_from} ${_bf_long} _bf_text)
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/original/original_things.inc" "${_bf_text}")
add_executable(bf_event_things_test "${_bf_event}/test/test_things.cpp" "${_bf_event}/things.cpp")
target_include_directories(bf_event_things_test PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/original")
# The soldiers' heads beside the original's christmas_hats.cpp, from its first function on.
file(READ "${_bf_tree}/third_party/native-x-renderer/src/christmas_hats.cpp" _bf_text)
string(FIND "${_bf_text}" "\nbool ChristmasHatsOn()" _bf_from)
string(FIND "${_bf_text}" "\n}  // namespace native_x_renderer" _bf_to)
math(EXPR _bf_long "${_bf_to} - ${_bf_from}")
string(SUBSTRING "${_bf_text}" ${_bf_from} ${_bf_long} _bf_text)
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/original/original_hats.inc" "${_bf_text}")
# (Their one setting is a plain variable of the test, not the runtime's.)
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/original/rex/cvar.h"
    "#pragma once\n#define REXCVAR_DECLARE(type, name) extern type name\n#define REXCVAR_GET(name) ::name\n")
add_executable(bf_event_heads_test "${_bf_event}/test/test_heads.cpp" "${_bf_event}/hats.cpp")
target_include_directories(bf_event_heads_test PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/original")
# The event's camera beside the original's: its draw.cpp from CaptureXmasView to CaptureTerrain, and its renderer.cpp from
# XmasBand to the end of ChristmasView.
file(READ "${_bf_tree}/third_party/native-x-renderer/src/draw.cpp" _bf_text)
string(FIND "${_bf_text}" "\nvoid DrawPath::CaptureXmasView(" _bf_from)
string(FIND "${_bf_text}" "\nvoid DrawPath::CaptureTerrain(" _bf_to)
math(EXPR _bf_long "${_bf_to} - ${_bf_from}")
string(SUBSTRING "${_bf_text}" ${_bf_from} ${_bf_long} _bf_text)
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/original/original_votes.inc" "${_bf_text}")
file(READ "${_bf_tree}/third_party/native-x-renderer/src/renderer.cpp" _bf_text)
string(FIND "${_bf_text}" "\nstruct XmasBand {" _bf_from)
string(SUBSTRING "${_bf_text}" ${_bf_from} -1 _bf_text)
string(FIND "${_bf_text}" "\nconst TerrainFrame* ChristmasView(uint64_t frame) {" _bf_from)
string(SUBSTRING "${_bf_text}" ${_bf_from} -1 _bf_rest)
string(FIND "${_bf_rest}" "\n}\n" _bf_to)
math(EXPR _bf_long "${_bf_from} + ${_bf_to} + 3")
string(SUBSTRING "${_bf_text}" 0 ${_bf_long} _bf_text)
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/original/original_view.inc" "${_bf_text}")
add_executable(bf_event_view_test "${_bf_event}/test/test_view.cpp" "${_bf_event}/view.cpp")
target_include_directories(bf_event_view_test PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/original")
add_executable(bf_event_bulbs_test "${_bf_event}/test/test_bulbs.cpp" "${_bf_event}/bulbs.cpp"
    "${_bf_weather}/game/night_view.cpp" "${_bf_weather}/game/sky_camera.cpp")
foreach(_bf_t bf_event_view_test bf_event_bulbs_test bf_event_things_test bf_event_heads_test)
    target_sources(${_bf_t} PRIVATE "${_bf_weather}/common.cpp" "${_bf_weather}/weathersphere_host.cpp"
        "${BF_WEATHER_SHADERS}/weather_shaders.cpp")
    target_link_libraries(${_bf_t} PRIVATE bf_weather_harness bf_render_api weathersphere_ffi weathersphere_host
        weathersphere_blocks weathersphere_notice)
    target_compile_options(${_bf_t} PRIVATE ${_bf_warnings})
    target_compile_definitions(${_bf_t} PRIVATE _CRT_SECURE_NO_WARNINGS)
endforeach()
# Its pictures' mips and its files.
add_executable(bf_event_mips_test "${_bf_event}/test/test_mips.cpp" "${_bf_event}/mips.cpp" "${_bf_event}/files.cpp")
target_compile_options(bf_event_mips_test PRIVATE ${_bf_warnings})
# What it draws, with its own files beside the program, and with a driver that refuses.
add_executable(bf_event_draws_test "${_bf_event}/test/test_draws.cpp")
foreach(_bf_t boss decorations files glb ice mips models photos textures things)
    target_sources(bf_event_draws_test PRIVATE "${_bf_event}/${_bf_t}.cpp")
endforeach()
target_include_directories(bf_event_draws_test SYSTEM PRIVATE "${BF_STB_INCLUDE}")
target_link_libraries(bf_event_draws_test PRIVATE bf_weather_harness bf_render_weather)
target_compile_options(bf_event_draws_test PRIVATE ${_bf_warnings} -Wno-deprecated-declarations)
target_compile_definitions(bf_event_draws_test PRIVATE _CRT_SECURE_NO_WARNINGS)
file(COPY "${_bf_tree}/data/christmas" DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/data" PATTERN "music" EXCLUDE
    PATTERN "sounds" EXCLUDE)
