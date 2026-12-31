// The steady clock of the reference program (reference.cpp): held, and moved by hand. std::chrono::steady_clock reads
// these two functions of the C++ runtime; defined here they stand in for the runtime's, in the renderer's code too.
// No header of the runtime is included, since those declare them as imported.
extern "C" {
long long held_clock = 0;  // in ten millionths of a second
long long _Query_perf_counter() { return held_clock; }
long long _Query_perf_frequency() { return 10'000'000; }
long long (*__imp__Query_perf_counter)() = &_Query_perf_counter;
long long (*__imp__Query_perf_frequency)() = &_Query_perf_frequency;
}
