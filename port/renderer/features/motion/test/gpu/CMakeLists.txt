# The GPU test of the motion blur and the depth of field (docs/r2d/temporal.md): our passes and NativeXRenderer's own
# motion_blur.cpp and dof.cpp (BF_NXR, the private copy, never built into the program) on the same pictures, with the
# compiler of Reborn's private build (../gpu.py configures it).
cmake_minimum_required(VERSION 3.20)
project(bf_motion_gpu_test CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT TARGET Vulkan::Headers AND BF_VULKAN_HEADERS)
    add_library(bf_vulkan_headers INTERFACE)
    target_include_directories(bf_vulkan_headers INTERFACE "${BF_VULKAN_HEADERS}")
    add_library(Vulkan::Headers ALIAS bf_vulkan_headers)
endif()
set(_bf_features "${CMAKE_CURRENT_LIST_DIR}/../../..")
include("${_bf_features}/../backend/backend.cmake")

add_library(bf_motion_layer STATIC "${_bf_features}/weather/gfx/gfx.cpp" "${_bf_features}/weather/gfx/gfx_ahead.cpp"
    "${_bf_features}/weather/gfx/gfx_context.cpp" "${_bf_features}/weather/test/harness.cpp")
target_link_libraries(bf_motion_layer PUBLIC bf_render_backend $<$<PLATFORM_ID:Windows>:dbghelp>)  # (harness.cpp: a fault names its place)

add_library(bf_motion_reference STATIC "${BF_NXR}/motion_blur.cpp" "${BF_NXR}/dof.cpp")
target_include_directories(bf_motion_reference PUBLIC "${CMAKE_CURRENT_LIST_DIR}/stand_ins" "${_bf_features}" "${BF_NXR}")
target_link_libraries(bf_motion_reference PUBLIC bf_motion_layer)

add_executable(bf_motion_gpu_test "${CMAKE_CURRENT_LIST_DIR}/test_effects.cpp"
    "${_bf_features}/motion/screen_passes.cpp" "${_bf_features}/motion/motion_blur.cpp"
    "${_bf_features}/dof/depth_of_field.cpp")
target_link_libraries(bf_motion_gpu_test PRIVATE bf_motion_reference)
target_compile_options(bf_motion_gpu_test PRIVATE -Wall -Wextra -Werror -Wno-missing-field-initializers)
