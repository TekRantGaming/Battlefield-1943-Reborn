// A thread that must not take a processor from the game's: it goes below the program's other threads, for good.
//
// For Linux alone. Every thread has a nice value of its own there. With all processors taken, one that stands 5 steps below
// another gets a quarter of what they share, with 10 steps a tenth, and with a processor free it is as fast as before. Nobody
// goes back up without a right for it, so this is for threads that do nothing but quiet work. On Windows a thread can change
// its priority both ways, and whoever starts one there has a rule of its own.
#pragma once

#if defined(__linux__)
#include <algorithm>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

namespace bf {

// The calling thread, so many steps below where it stands now. False when the system refuses it, and on Windows.
inline bool step_back(int steps) {
#if defined(__linux__)
  const id_t self = id_t(syscall(SYS_gettid));
  return setpriority(PRIO_PROCESS, self, std::min(19, getpriority(PRIO_PROCESS, self) + steps)) == 0;
#else
  (void)steps;
  return false;
#endif
}

}  // namespace bf
