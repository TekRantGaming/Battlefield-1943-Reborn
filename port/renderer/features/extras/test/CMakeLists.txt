# The test build of task T-0214: the backend core (backend.cmake), scope.cpp and its test, patcher.cpp and its test,
# hd_pack.cpp and its test, skin.cpp and its test, with
# the compiler of Reborn's private build (test/run.py configures it) and every warning an error.
cmake_minimum_required(VERSION 3.20)
project(bf_render_scope_test CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT TARGET Vulkan::Headers AND BF_VULKAN_HEADERS)
    add_library(bf_vulkan_headers INTERFACE)
    target_include_directories(bf_vulkan_headers INTERFACE "${BF_VULKAN_HEADERS}")
    add_library(Vulkan::Headers ALIAS bf_vulkan_headers)
endif()
include("${CMAKE_CURRENT_LIST_DIR}/../../../backend/backend.cmake")
add_executable(bf_render_scope_test "${CMAKE_CURRENT_LIST_DIR}/test_scope.cpp" "${CMAKE_CURRENT_LIST_DIR}/../scope.cpp")
target_link_libraries(bf_render_scope_test PRIVATE bf_render_backend)
# The HD pack's keys are XXH3: the SDK's xxHash header (BF_XXHASH, test/run.py gives the folder), built into
# hd_pack.cpp and the pack's test alone.
if(NOT BF_XXHASH OR NOT EXISTS "${BF_XXHASH}/xxhash.h")
    message(FATAL_ERROR "test/CMakeLists.txt: BF_XXHASH must name the folder of xxhash.h")
endif()
set(_bf_renderer "${CMAKE_CURRENT_LIST_DIR}/../../..")
foreach(_bf_n fetch formats layout load ranges)
    list(APPEND _bf_resources "${_bf_renderer}/resources/src/${_bf_n}.cpp")
endforeach()
# The texture patcher's load hook (row 23, D142): no GPU, the draw path's host_textures.h for its types only, which read
# a texture when it is asked for (resources/src/load.cpp).
add_executable(bf_render_patcher_test "${CMAKE_CURRENT_LIST_DIR}/test_patcher.cpp" "${CMAKE_CURRENT_LIST_DIR}/../patcher.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../hd_pack.cpp" ${_bf_resources})
target_link_libraries(bf_render_patcher_test PRIVATE bf_render_backend)
# The HD pack (row 23, D149): the reader, the key and the hook's pack steps, no GPU.
add_executable(bf_render_hdpack_test "${CMAKE_CURRENT_LIST_DIR}/test_hdpack.cpp" "${CMAKE_CURRENT_LIST_DIR}/../patcher.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../hd_pack.cpp" ${_bf_resources})
target_link_libraries(bf_render_hdpack_test PRIVATE bf_render_backend)
foreach(_bf_target bf_render_patcher_test bf_render_hdpack_test)
    target_include_directories(${_bf_target} PRIVATE "${BF_XXHASH}")
endforeach()
# The weapon skins (rows 22 and 33): the copies on our own device.
add_executable(bf_render_skin_test "${CMAKE_CURRENT_LIST_DIR}/test_skin.cpp" "${CMAKE_CURRENT_LIST_DIR}/../skin.cpp")
target_link_libraries(bf_render_skin_test PRIVATE bf_render_backend)
# The overlay of the skin (row 33): its passes on our own device.
add_executable(bf_render_overlay_test "${CMAKE_CURRENT_LIST_DIR}/test_overlay.cpp" "${CMAKE_CURRENT_LIST_DIR}/../overlay.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../skin.cpp")
target_link_libraries(bf_render_overlay_test PRIVATE bf_render_backend)
# The mesh pass of the skin (row 33, mesh.cpp): kept draws of the gun drawn again with kOverPS through the draw
# path's draw_over, so every piece of ../../../draw/src a draw is made of (BF_HOST_DRAW_SOURCES, which test/run.py takes
# from port/renderer/draw/test/run.py), those of ../../../shaders that they need (BF_HOST_DRAW_SHADERS, from there too),
# the resources it uses, and features/game/kept_draws.cpp.
if(NOT BF_HOST_DRAW_SOURCES OR NOT BF_HOST_DRAW_SHADERS)
    message(FATAL_ERROR "test/CMakeLists.txt: BF_HOST_DRAW_SOURCES and _SHADERS must name files of draw/src and shaders")
endif()
set(_bf_mesh_sources "${CMAKE_CURRENT_LIST_DIR}/test_mesh.cpp" "${CMAKE_CURRENT_LIST_DIR}/../mesh.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../skin.cpp" "${_bf_renderer}/features/game/kept_draws.cpp" ${_bf_resources})
foreach(_bf_n ${BF_HOST_DRAW_SOURCES})
    list(APPEND _bf_mesh_sources "${_bf_renderer}/draw/src/${_bf_n}")
endforeach()
foreach(_bf_n ${BF_HOST_DRAW_SHADERS})
    list(APPEND _bf_mesh_sources "${_bf_renderer}/shaders/${_bf_n}")
endforeach()
add_executable(bf_render_mesh_test ${_bf_mesh_sources})
target_include_directories(bf_render_mesh_test PRIVATE "${BF_XXHASH}")
target_link_libraries(bf_render_mesh_test PRIVATE bf_render_backend)
foreach(_bf_target bf_render_backend bf_render_scope_test bf_render_patcher_test bf_render_hdpack_test bf_render_skin_test
        bf_render_overlay_test bf_render_mesh_test)
    # _CRT_SECURE_NO_WARNINGS as the program has it (port/app/build/render_build.py).
    target_compile_options(${_bf_target} PRIVATE -Wall -Wextra -Werror -Wno-missing-field-initializers
        -D_CRT_SECURE_NO_WARNINGS)
endforeach()
