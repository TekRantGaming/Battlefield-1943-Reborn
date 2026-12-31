# The sky, the weather and the night (docs/r2d/sky.md), as the static library bf_render_weather for a CMake build.
#
# Include it with include(<this file>) after these targets exist: bf_render_backend (../../backend/backend.cmake) and
# WeatherSphere's weathersphere_ffi, weathersphere_host, weathersphere_blocks and weathersphere_notice, which Reborn's
# build has (bf/third_party/weathersphere; port/celestial.h is in its cpp folder). WeatherSphere is MIT or Apache 2.0:
# see NOTICE and LICENSE-WeatherSphere.
#
#   BF_STB_INCLUDE       the folder of stb_image.h (port/third_party/stb)
#   BF_WEATHER_SHADERS   the folder shaders.py wrote its two C++ files to; empty: this build runs shaders.py itself, with
#   BF_WEATHER_SOURCES   the folder of WeatherSphere and NativeXRenderer (bf/third_party), whose GLSL and pictures it reads

set(_bf_weather_dir "${CMAKE_CURRENT_LIST_DIR}")
foreach(_bf_v BF_STB_INCLUDE BF_WEATHER_SHADERS BF_WEATHER_SOURCES)
    if(NOT DEFINED ${_bf_v})
        set(${_bf_v} "" CACHE PATH "See weather.cmake")
    endif()
endforeach()
foreach(_bf_t bf_render_backend weathersphere_ffi weathersphere_host weathersphere_blocks weathersphere_notice)
    if(NOT TARGET ${_bf_t})
        message(FATAL_ERROR "weather.cmake: no target ${_bf_t}")
    endif()
endforeach()

add_library(bf_render_weather_gfx STATIC "${_bf_weather_dir}/gfx/gfx.cpp" "${_bf_weather_dir}/gfx/gfx_ahead.cpp"
    "${_bf_weather_dir}/gfx/gfx_context.cpp")
target_link_libraries(bf_render_weather_gfx PUBLIC bf_render_backend)

if(BF_WEATHER_SHADERS)
    set(_bf_weather_made "${BF_WEATHER_SHADERS}")
else()
    find_package(Python3 3.11 REQUIRED COMPONENTS Interpreter)
    set(_bf_weather_made "${CMAKE_CURRENT_BINARY_DIR}/bf_weather_shaders")
    set(_bf_weather_from "")
    if(BF_WEATHER_SOURCES)
        set(_bf_weather_from --third-party "${BF_WEATHER_SOURCES}")
    endif()
    file(GLOB_RECURSE _bf_weather_glsl CONFIGURE_DEPENDS "${_bf_weather_dir}/shaders/*.glsl"
         "${BF_WEATHER_SOURCES}/weathersphere/shaders/*" "${BF_WEATHER_SOURCES}/native-x-renderer/shaders/*")
    add_custom_command(
        OUTPUT "${_bf_weather_made}/weather_shaders.cpp" "${_bf_weather_made}/weather_pictures.cpp"
        COMMAND "${Python3_EXECUTABLE}" -I "${_bf_weather_dir}/shaders.py" --out "${_bf_weather_made}" ${_bf_weather_from}
        COMMAND "${CMAKE_COMMAND}" -E touch "${_bf_weather_made}/weather_shaders.cpp" "${_bf_weather_made}/weather_pictures.cpp"
        DEPENDS "${_bf_weather_dir}/shaders.py" ${_bf_weather_glsl}
        COMMENT "The weather's shader programs and pictures"
        VERBATIM)
endif()

file(STRINGS "${_bf_weather_dir}/sources.txt" _bf_weather_files REGEX "^[^#]")
list(FILTER _bf_weather_files EXCLUDE REGEX "^weather/gfx/")
list(TRANSFORM _bf_weather_files PREPEND "${_bf_weather_dir}/../")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_bf_weather_dir}/sources.txt")
add_library(bf_render_weather STATIC ${_bf_weather_files}
    "${_bf_weather_made}/weather_shaders.cpp"
    "${_bf_weather_made}/weather_pictures.cpp")
target_compile_features(bf_render_weather PUBLIC cxx_std_20)
target_include_directories(bf_render_weather PRIVATE "${BF_STB_INCLUDE}")
target_link_libraries(bf_render_weather PUBLIC bf_render_weather_gfx weathersphere_ffi weathersphere_host
    weathersphere_blocks weathersphere_notice)
message(STATUS "[bf render weather] from ${_bf_weather_dir}")
