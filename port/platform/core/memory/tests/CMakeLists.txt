# Host tests of the memory group (task T-0035). Needs only a C++20 compiler for memory_tests (Windows and Linux).
# rex_heap_diff is built when REX_SDK names ReXGlue's installed SDK (sdk/src-bf/out/install/win-amd64 of the
# private copy of Reborn), on Windows with Visual Studio's clang, since the SDK headers need C++23 and its library.
#
#   cmake -S port/platform/core/memory/tests -B build/T-0035/host -G Ninja
#   cmake --build build/T-0035/host && build/T-0035/host/memory_tests
cmake_minimum_required(VERSION 3.20)
project(bf_memory_tests CXX)

set(BF_MEMORY_DIR "${CMAKE_CURRENT_SOURCE_DIR}/..")

add_executable(memory_tests
    memory_tests.cpp
    "${BF_MEMORY_DIR}/kernel_memory.cpp"
    "${BF_MEMORY_DIR}/native_heap.cpp")
target_compile_features(memory_tests PRIVATE cxx_std_20)
if(MSVC OR CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
    target_compile_options(memory_tests PRIVATE /W4 /WX)
else()
    target_compile_options(memory_tests PRIVATE -Wall -Wextra -Werror)
endif()

set(REX_SDK "" CACHE PATH "ReXGlue's installed SDK, for rex_heap_diff")
if(REX_SDK AND WIN32)
    add_executable(rex_heap_diff
        rex_heap_diff.cpp
        "${BF_MEMORY_DIR}/kernel_memory.cpp"
        "${BF_MEMORY_DIR}/native_heap.cpp")
    target_compile_features(rex_heap_diff PRIVATE cxx_std_23)
    target_include_directories(rex_heap_diff PRIVATE "${REX_SDK}/include")
    target_compile_definitions(rex_heap_diff PRIVATE BF_REX_HEAP_DIFF REX_PHYSICAL_OFFSET_IN_CODE=0
        NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
    target_link_libraries(rex_heap_diff PRIVATE "${REX_SDK}/lib/rexkernel.lib" "${REX_SDK}/lib/rexbase.lib")
    file(GLOB BF_REX_DLLS "${REX_SDK}/bin/*.dll")
    add_custom_command(TARGET rex_heap_diff POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different ${BF_REX_DLLS}
        "$<TARGET_FILE_DIR:rex_heap_diff>")
endif()
