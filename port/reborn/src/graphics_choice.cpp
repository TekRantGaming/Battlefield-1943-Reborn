// On a laptop with two graphics chips, the driver reads these two names from the program and gives it the fast one.
// ReXGlue's build adds the same two to each program (cmake/rexglue_optimus.cpp.in). Windows only.
#if defined(_WIN32)

extern "C"
{
    __declspec(dllexport) unsigned long NvOptimusEnablement = 1;        // NVIDIA
    __declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1; // AMD
}

#endif
