# The GPU tests of the screen's comfort and of the marks on the ground (docs/r2d/hud.md), with the compiler of Reborn's
# private build (run.py configures it) and every warning an error. BF_EXTRA_SHADERS is the folder that the weather's
# shaders.py wrote the test's own programs to.
cmake_minimum_required(VERSION 3.20)
project(bf_hud_gpu_test CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT TARGET Vulkan::Headers AND BF_VULKAN_HEADERS)
    add_library(bf_vulkan_headers INTERFACE)
    target_include_directories(bf_vulkan_headers INTERFACE "${BF_VULKAN_HEADERS}")
    add_library(Vulkan::Headers ALIAS bf_vulkan_headers)
endif()
set(_bf_features "${CMAKE_CURRENT_LIST_DIR}/../../..")
include("${_bf_features}/../backend/backend.cmake")

add_library(bf_hud_gpu STATIC
    "${_bf_features}/hud/comfort.cpp"
    "${_bf_features}/ground/marks.cpp"
    "${_bf_features}/ground/rings.cpp"
    "${_bf_features}/ground/decal.cpp"
    "${_bf_features}/weather/gfx/gfx.cpp"
    "${_bf_features}/weather/gfx/gfx_ahead.cpp"
    "${_bf_features}/weather/gfx/gfx_context.cpp")
target_link_libraries(bf_hud_gpu PUBLIC bf_render_backend)
add_executable(bf_hud_gpu_test "${CMAKE_CURRENT_LIST_DIR}/test_gpu.cpp"
    "${_bf_features}/weather/test/harness.cpp" "${BF_EXTRA_SHADERS}/extra_shaders.cpp")
target_link_libraries(bf_hud_gpu_test PRIVATE bf_hud_gpu $<$<PLATFORM_ID:Windows>:dbghelp>)  # (harness.cpp: a fault names its place)
foreach(_bf_t bf_hud_gpu bf_hud_gpu_test)
    target_compile_options(${_bf_t} PRIVATE -Wall -Wextra -Werror -Wno-missing-field-initializers)
endforeach()
target_compile_options(bf_hud_gpu_test PRIVATE -Wno-deprecated-declarations)
