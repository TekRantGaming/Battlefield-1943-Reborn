# Host tests of the loader (task T-0099). Windows and Linux, a C++20 compiler and nothing else.
#
#   cmake -S port/loader/tests -B build/T-0099/host -G Ninja
#   cmake --build build/T-0099/host
#   build/T-0099/host/loader_tests local/pkg/default.xex
#   build/T-0099/host/load_tests local/pkg/default.xex
cmake_minimum_required(VERSION 3.20)
project(bf_loader_tests CXX)

include("${CMAKE_CURRENT_SOURCE_DIR}/../loader.cmake")

add_executable(loader_tests loader_tests.cpp "${BF_LOADER_DIR}/src/crypto.cpp" "${BF_LOADER_DIR}/src/lzx.cpp"
    "${BF_LOADER_DIR}/src/xex.cpp")
target_include_directories(loader_tests PRIVATE ${BF_LOADER_INCLUDES})
add_executable(load_tests load_tests.cpp ${BF_LOADER_SOURCES})
target_include_directories(load_tests PRIVATE ${BF_LOADER_INCLUDES})

foreach(t loader_tests load_tests)
    target_compile_features(${t} PRIVATE cxx_std_20)
    if(MSVC OR CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
        target_compile_options(${t} PRIVATE /W4 /WX)
    else()
        target_compile_options(${t} PRIVATE -Wall -Wextra -Werror)
    endif()
endforeach()
