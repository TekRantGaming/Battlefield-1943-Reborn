# Host tests of the mapped guest space (task T-0060). mapped_tests needs only a C++20 compiler (Windows and Linux).
# mapped_rex_diff is built when REX_SDK names ReXGlue's installed SDK (sdk/src-bf/out/install/win-amd64 of the
# private copy of Reborn), on Windows with Visual Studio's clang, as the rex_heap_diff of T-0035.
#
#   cmake -S port/platform/core/memory/native/tests -B build/T-0060/host -G Ninja
#   cmake --build build/T-0060/host && build/T-0060/host/mapped_tests
cmake_minimum_required(VERSION 3.20)
project(bf_mapped_memory_tests CXX)

set(BF_NATIVE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/..")
set(BF_MEMORY_DIR "${BF_NATIVE_DIR}/..")
set(BF_MAPPED_SOURCES
    "${BF_NATIVE_DIR}/host_pages.cpp"
    "${BF_NATIVE_DIR}/mapped_space.cpp"
    "${BF_MEMORY_DIR}/kernel_memory.cpp"
    "${BF_MEMORY_DIR}/native_heap.cpp")

add_executable(mapped_tests mapped_tests.cpp ${BF_MAPPED_SOURCES})
target_compile_features(mapped_tests PRIVATE cxx_std_20)
if(MSVC OR CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
    target_compile_options(mapped_tests PRIVATE /W4 /WX)
else()
    target_compile_options(mapped_tests PRIVATE -Wall -Wextra -Werror)
endif()

set(REX_SDK "" CACHE PATH "ReXGlue's installed SDK, for mapped_rex_diff")
if(REX_SDK AND WIN32)
    add_executable(mapped_rex_diff rex/mapped_rex_diff.cpp ${BF_MAPPED_SOURCES})
    target_compile_features(mapped_rex_diff PRIVATE cxx_std_23)
    target_include_directories(mapped_rex_diff PRIVATE "${REX_SDK}/include")
    target_compile_definitions(mapped_rex_diff PRIVATE REX_PHYSICAL_OFFSET_IN_CODE=0 NOMINMAX
        WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
    target_link_libraries(mapped_rex_diff PRIVATE "${REX_SDK}/lib/rexkernel.lib" "${REX_SDK}/lib/rexbase.lib")
    file(GLOB BF_REX_DLLS "${REX_SDK}/bin/*.dll")
    add_custom_command(TARGET mapped_rex_diff POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different ${BF_REX_DLLS}
        "$<TARGET_FILE_DIR:mapped_rex_diff>")
endif()
