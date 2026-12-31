# The kernel state and the title's start without ReXGlue (task T-0165). It only names the sources and the include
# roots; the target that includes this file adds them. It needs the loader (T-0099), the guest space (T-0060), the
# threads, sync and time groups of the platform core and the runtime's function table (T-0098). An x86 64 bit host with
# SSE4.1 (the runtime's headers), Windows or Linux. No ReXGlue header and no ReXGlue library.
#
#   include("<repository>/port/loader/start/start.cmake")
#   target_sources(<target> PRIVATE ${BF_START_SOURCES})
#   target_include_directories(<target> PRIVATE ${BF_START_INCLUDES})
set(BF_START_DIR "${CMAKE_CURRENT_LIST_DIR}")
include("${BF_START_DIR}/../loader.cmake")
set(BF_START_PORT "${BF_START_DIR}/../..")
set(BF_START_SOURCES
    "${BF_START_DIR}/src/kernel_state.cpp"
    "${BF_START_DIR}/src/guest_thread.cpp"
    "${BF_START_PORT}/platform/core/threads/threads_entries.cpp"
    "${BF_START_PORT}/platform/core/threads/host_sleep.cpp"
    "${BF_START_PORT}/platform/core/sync/sync_core.cpp"
    "${BF_START_PORT}/platform/core/time/time_core.cpp"
    ${BF_LOADER_SOURCES})
# The runtime's function table and log, for a build that does not link the runtime already.
set(BF_START_RUNTIME_SOURCES
    "${BF_START_PORT}/runtime/src/crash_room.cpp"
    "${BF_START_PORT}/runtime/src/dispatch.cpp"
    "${BF_START_PORT}/runtime/src/log.cpp")
set(BF_START_INCLUDES "${BF_START_DIR}/include" ${BF_LOADER_INCLUDES} "${BF_START_PORT}/runtime/include")
