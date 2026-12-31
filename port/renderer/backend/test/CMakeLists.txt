# The test build of the Vulkan backend core (task T-0153): backend.cmake on its own, with the compiler of Reborn's
# private build (test/run.py configures it) and every warning an error.
cmake_minimum_required(VERSION 3.20)
project(bf_render_backend_test CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(BF_RENDER_BACKEND_TEST ON CACHE BOOL "" FORCE)
# The Vulkan::Headers target made the way Reborn's bf/CMakeLists.txt makes it from the SDK's copy, so that
# backend.cmake takes the same branch here as in the private build.
if(NOT TARGET Vulkan::Headers AND BF_VULKAN_HEADERS)
    add_library(bf_vulkan_headers INTERFACE)
    target_include_directories(bf_vulkan_headers INTERFACE "${BF_VULKAN_HEADERS}")
    add_library(Vulkan::Headers ALIAS bf_vulkan_headers)
endif()
include("${CMAKE_CURRENT_LIST_DIR}/../backend.cmake")
foreach(_bf_target bf_render_backend bf_render_backend_test)
    target_compile_options(${_bf_target} PRIVATE -Wall -Wextra -Werror -Wno-missing-field-initializers)
endforeach()
