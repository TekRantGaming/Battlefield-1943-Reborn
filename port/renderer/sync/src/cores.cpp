// See cores.h.
#include "cores.h"

#include <algorithm>
#include <thread>

#if defined(_WIN32)
#include <vector>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__linux__)
#include <fstream>
#include <set>
#include <string>

#include <sched.h>
#endif

namespace bf {

uint32_t processor_cores() {
  uint32_t cores = 0;
#if defined(_WIN32)
  DWORD_PTR mine = 0, system = 0;
  DWORD bytes = 0;
  GetLogicalProcessorInformation(nullptr, &bytes);
  std::vector<SYSTEM_LOGICAL_PROCESSOR_INFORMATION> all(bytes / sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION));
  if (!all.empty() && GetProcessAffinityMask(GetCurrentProcess(), &mine, &system) &&
      GetLogicalProcessorInformation(all.data(), &bytes)) {
    for (const SYSTEM_LOGICAL_PROCESSOR_INFORMATION& one : all)
      cores += one.Relationship == RelationProcessorCore && (one.ProcessorMask & mine);
  }
#elif defined(__linux__)
  cpu_set_t mine;
  if (sched_getaffinity(0, sizeof(mine), &mine) == 0) {
    std::set<std::string> seen;  // each core by the list of its hardware threads
    for (int i = 0; i < CPU_SETSIZE; ++i) {
      if (!CPU_ISSET(i, &mine)) continue;
      std::ifstream in("/sys/devices/system/cpu/cpu" + std::to_string(i) + "/topology/thread_siblings_list");
      std::string threads;
      if (!(in >> threads)) threads = std::to_string(i);
      seen.insert(threads);
    }
    cores = uint32_t(seen.size());
  }
#endif
  return cores ? cores : std::max(1u, std::thread::hardware_concurrency());
}

}  // namespace bf
