# The loader of the build without ReXGlue (task T-0099). It only names the sources and the include roots; the
# target that includes this file adds them. It needs a C++20 compiler and the guest space of T-0060, nothing else.
#
#   include("<repository>/port/loader/loader.cmake")
#   target_sources(<target> PRIVATE ${BF_LOADER_SOURCES})
#   target_include_directories(<target> PRIVATE ${BF_LOADER_INCLUDES})
set(BF_LOADER_DIR "${CMAKE_CURRENT_LIST_DIR}")
include("${BF_LOADER_DIR}/../platform/core/memory/native/native.cmake")
set(BF_LOADER_SOURCES
    "${BF_LOADER_DIR}/src/crypto.cpp"
    "${BF_LOADER_DIR}/src/lzx.cpp"
    "${BF_LOADER_DIR}/src/xex.cpp"
    "${BF_LOADER_DIR}/src/load.cpp"
    ${BF_MEMORY_NATIVE_SOURCES})
set(BF_LOADER_INCLUDES "${BF_LOADER_DIR}/include" "${BF_LOADER_DIR}/..")
