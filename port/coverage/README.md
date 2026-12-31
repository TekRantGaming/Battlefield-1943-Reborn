# Coverage counter (task T-0001)

Our code that records which recompiled functions of Battlefield 1943 run inside Reborn v0.4.8-testing. It is used
only in a private copy of Reborn under `local/reborn` (ignored by git). Nothing here is game code.

- `bf_coverage.h` replaces the code generator's function prologue macro `REX_FUNC_PROLOGUE`. Each recompiled
  function gets one static byte; the first time it runs it calls `bf_coverage_hit` with its own name. The
  original prologue (the alignment assumption on the guest memory base) is kept.
- `bf_coverage.cpp` turns the name into the guest address (`sub_XXXXXXXX`, or the ABI helpers such as
  `__savegprlr_22` through a table that setup writes from the generated function table), sets one bit of a
  bitmap over the image and appends new addresses to a list in the order they first ran, with the milliseconds
  since the first hit.
- The list goes to `<BF_COVERAGE_DIR>/cov_<pid>.tsv` every `BF_COVERAGE_FLUSH` seconds (30 by default) and at
  exit, through a temporary file that then replaces the old one. A process that is stopped hard keeps the last
  complete file, so up to one flush interval of new functions can be lost at the end of a run.

No generated file is edited. `scripts/coverage/setup.py` adds this header as a second precompiled header of the
recompiled code (after the generated `bf1943_pch.h`), so the new macro is the one every generated function sees.

## What it does not see

- A function that Reborn replaces by address (`hook_raw` and `hook` in `data/hooks.tsv`) and never calls through
  `__imp__` is not counted, because its generated body never runs.
- Reborn's own C++ and the SDK runtime are not recompiled functions and are not counted.

## Steps

```
python -I scripts/coverage/setup.py --force                 # local/reborn: the copy, with this counter
powershell -NoProfile -File scripts/coverage/build.ps1      # local/reborn/bf/out/build/bf-dev
python -I scripts/coverage/run.py --pass 1                  # every scenario, build/coverage/<scenario>/pass1
python -I scripts/coverage/run.py --pass 2                  # the second pass
python -I scripts/coverage/merge.py --report --json build/coverage/summary.json   # data/coverage.tsv
```

docs/coverage.md has the scenarios and the numbers.
