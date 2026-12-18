// The PC's readings (perf_overlay.cpp's sampler, King Kong's): the processors, the graphics card, the memory, for the
// performance overlay and the benchmark (benchmark.cpp). Each reader keeps its own window: a value is the mean since
// the reader's last Read (the first Read only starts it). Any thread; one reader per thread.
#pragma once

#include <memory>

namespace bf1943 {

struct SystemReading {
  double gpu_load = -1;  // the graphics card's busiest engine, every program (Task Manager's GPU %)
  double gpu_game = -1;  // the game's own busiest engine on that card (Windows; -1 elsewhere)
  double cpu_load = -1;  // every logical processor, percent
  double cpu_game = -1;  // the game's process, as a share of all processors
  double ram_game = -1, ram_used = -1;     // MiB
  double vram_game = -1, vram_total = -1;  // MiB
  double gpu_clock = -1, gpu_temperature = -1;
};

class SystemReader {
 public:
  SystemReader();
  ~SystemReader();
  SystemReading Read();

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace bf1943
