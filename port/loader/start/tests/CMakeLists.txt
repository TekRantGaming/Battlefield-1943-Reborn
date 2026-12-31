# Host tests of the kernel state and the start (task T-0165). Windows and Linux, an x86 64 bit C++20 compiler with
# SSE4.1. No ReXGlue header and no ReXGlue library.
#
#   cmake -S port/loader/start/tests -B build/T-0165/host -G Ninja
#   cmake --build build/T-0165/host
#   build/T-0165/host/start_tests local/pkg/default.xex
#
# start_rex_diff (ReXGlue's kernel state against ours) is built when REX_SDK names ReXGlue's installed SDK, on
# Windows. entry_run.py builds start_entry, the test with the recompiled game code.
cmake_minimum_required(VERSION 3.20)
project(bf_start_tests CXX)

include("${CMAKE_CURRENT_SOURCE_DIR}/../start.cmake")

add_executable(start_tests start_tests.cpp ${BF_START_SOURCES} ${BF_START_RUNTIME_SOURCES})
target_include_directories(start_tests PRIVATE ${BF_START_INCLUDES})
target_compile_features(start_tests PRIVATE cxx_std_20)
if(MSVC OR CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
    target_compile_options(start_tests PRIVATE /W4 /WX -msse4.1)
else()
    target_compile_options(start_tests PRIVATE -Wall -Wextra -Werror -msse4.1)
    find_package(Threads REQUIRED)
    target_link_libraries(start_tests PRIVATE Threads::Threads)
endif()
if(WIN32)
    # The C runtime of Windows marks std::getenv (guest_thread.cpp) and fopen (start_tests.cpp) deprecated, and
    # /W4 /WX makes that an error. Both are used as on Linux (task T-0258).
    target_compile_definitions(start_tests PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
endif()

# ReXGlue's side of the differential. Only ReXGlue's headers and library, and dump.h. Its source is kept as
# rex/start_dump_rex.cpp.in and copied here as a .cpp: the host check of check_cpp.py cannot read a file that uses
# the ReXGlue headers below port/loader, since port/loader/host_includes.txt puts our runtime's rex/ headers before
# the SDK's (swarm/proposed/T-0165-1.md). This build is its compile check.
#   cmake -S port/loader/start/tests -B build/T-0165/rex -G Ninja -DCMAKE_CXX_COMPILER=<Visual Studio's clang++>
#         -DREX_SDK=<local/reborn/sdk/src-bf/out/install/win-amd64>
set(REX_SDK "" CACHE PATH "ReXGlue's installed SDK, for start_dump_rex")
if(REX_SDK AND WIN32)
    configure_file(rex/start_dump_rex.cpp.in "${CMAKE_CURRENT_BINARY_DIR}/start_dump_rex.cpp" COPYONLY)
    add_executable(start_dump_rex "${CMAKE_CURRENT_BINARY_DIR}/start_dump_rex.cpp")
    target_include_directories(start_dump_rex PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/rex")
    target_compile_features(start_dump_rex PRIVATE cxx_std_23)
    target_include_directories(start_dump_rex PRIVATE "${REX_SDK}/include")
    target_compile_definitions(start_dump_rex PRIVATE SPDLOG_FMT_EXTERNAL SPDLOG_COMPILED_LIB NOMINMAX
        WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
    target_link_libraries(start_dump_rex PRIVATE "${REX_SDK}/lib/rexruntime.lib" "${REX_SDK}/lib/fmt.lib"
        "${REX_SDK}/lib/spdlog.lib")
endif()
