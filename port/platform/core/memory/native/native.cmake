# The guest space of the build without ReXGlue (task T-0060), for the build that links our loader (task T-0099).
# It only names the sources; the target that includes this file adds them. It needs a C++20 compiler and nothing
# else: no ReXGlue header and no ReXGlue library.
#
#   include("<repository>/port/platform/core/memory/native/native.cmake")
#   target_sources(<target> PRIVATE ${BF_MEMORY_NATIVE_SOURCES})
set(BF_MEMORY_NATIVE_DIR "${CMAKE_CURRENT_LIST_DIR}")
set(BF_MEMORY_NATIVE_SOURCES
    "${BF_MEMORY_NATIVE_DIR}/host_pages.cpp"
    "${BF_MEMORY_NATIVE_DIR}/mapped_space.cpp"
    "${BF_MEMORY_NATIVE_DIR}/../kernel_memory.cpp"
    "${BF_MEMORY_NATIVE_DIR}/../native_heap.cpp")
