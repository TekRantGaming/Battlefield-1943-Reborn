# Swap harness (task T-0010)

Our functions inside the private copy of Reborn (`local/reborn`), in place of the generated ones. docs/swap.md has
how it works, the switches, the counters and the limits. Nothing here is game code.

| File | What |
|---|---|
| `swap.py` | prepare (our C++ to lowered objects and glue), build (the bf-swap build folder), run (one scenario), report, half |
| `bf_swap.h` | The switches and counters the glue defines and the runtime reads |
| `bf_swap_glue.h` | What the generated glue needs: the thread local guest stack pointer and context, the entry frame |
| `bf_swap_runtime.cpp` | Reads the switches, writes the counter file, holds the C entry points of `scripts/verify/ppc_fp.h` |
| `bf_swap_prologue.h` | The prologue macro of the recompiled code that counts generated runs (keeps the coverage counter of T-0001) |
| `linux/build.sh` | The Linux SDK and game build in WSL, in the image of `swap.py linux-image` |
| `linux/match.sh` | One Linux match in WSL (`swap.py run --platform linux`) |
| `host_includes.txt` | Include path for the host syntax check of `scripts/ci/check_cpp.py` |
