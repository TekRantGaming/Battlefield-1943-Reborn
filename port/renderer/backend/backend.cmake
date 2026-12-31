# The Vulkan backend core of our render layer (task T-0153), as a static library for a CMake build.
#
# Only the tests include it (our program is built by port/app/build). BF_VULKAN_HEADERS names the include folder of the
# Vulkan headers, unless there is a target Vulkan::Headers. Nothing links the Vulkan loader: the library opens it at run
# time.
#
# BF_RENDER_BACKEND_TEST (off by default) adds the test program bf_render_backend_test (test/backend_test.cpp).

set(_bf_backend_dir "${CMAKE_CURRENT_LIST_DIR}")
set(BF_VULKAN_HEADERS "" CACHE PATH "Vulkan headers include folder, when there is no Vulkan::Headers target")
option(BF_RENDER_BACKEND_TEST "Build the test program of the Vulkan backend core (task T-0153)" OFF)

add_library(bf_render_backend STATIC
    "${_bf_backend_dir}/instance.cpp"
    "${_bf_backend_dir}/device.cpp"
    "${_bf_backend_dir}/binder.cpp"
    "${_bf_backend_dir}/later.cpp"
    "${_bf_backend_dir}/watch.cpp"
    "${_bf_backend_dir}/calls.cpp"
    "${_bf_backend_dir}/memory.cpp"
    "${_bf_backend_dir}/pool.cpp"
    "${_bf_backend_dir}/pretend.cpp"
    "${_bf_backend_dir}/recipe.cpp"
    "${_bf_backend_dir}/rendering.cpp"
    "${_bf_backend_dir}/commands.cpp"
    "${_bf_backend_dir}/dxgi.cpp"
    "${_bf_backend_dir}/swapchain.cpp"
    "${_bf_backend_dir}/trail.cpp")
target_compile_features(bf_render_backend PUBLIC cxx_std_20)
target_include_directories(bf_render_backend PUBLIC "${_bf_backend_dir}")
if(TARGET Vulkan::Headers)
    target_link_libraries(bf_render_backend PUBLIC Vulkan::Headers)
elseif(BF_VULKAN_HEADERS)
    target_include_directories(bf_render_backend PUBLIC "${BF_VULKAN_HEADERS}")
else()
    message(FATAL_ERROR "backend.cmake: no Vulkan::Headers target and no BF_VULKAN_HEADERS")
endif()
if(UNIX)
    target_link_libraries(bf_render_backend PUBLIC ${CMAKE_DL_LIBS})
endif()

if(BF_RENDER_BACKEND_TEST)
    add_executable(bf_render_backend_test "${_bf_backend_dir}/test/backend_test.cpp"
        "${_bf_backend_dir}/test/pool_test.cpp")
    target_link_libraries(bf_render_backend_test PRIVATE bf_render_backend)
    if(UNIX AND NOT APPLE)
        find_library(_bf_backend_xcb xcb)
        if(_bf_backend_xcb)
            target_link_libraries(bf_render_backend_test PRIVATE "${_bf_backend_xcb}")
        endif()
    endif()
endif()
message(STATUS "[bf render backend] from ${_bf_backend_dir}")
