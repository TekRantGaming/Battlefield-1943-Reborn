# port/renderer

The native renderer: our code answers the game's Direct3D calls, with no command processor, no register model
and no memory watching. The plan is docs/renderer-native.md (task T-0020). The building is split into the
proposed tasks `swarm/proposed/T-0020-1.md` to `T-0020-7.md`, each owning a folder here.

| File | What |
|---|---|
| `surface.tsv` | The 148 rows of the Direct3D surface (`data/platform.tsv`, group d3d) with role, group, sub task and the planned native answer |
| `touches.tsv` | The device fields each library entry stores and loads, found in its instructions |
| `engine_access.tsv` | Candidates for engine code that touches the device's memory without a call (to be read one by one) |
| `tools/d3d_touches.py` | Builds `touches.tsv` |
| `tools/surface_build.py` | Builds `surface.tsv` from `touches.tsv` and the judgments in the script |
| `tools/d3d_engine_access.py` | Builds `engine_access.tsv` |

Run them from the repository root (they read `local/` of the main checkout through `scripts/fn.py`):

```
python -I port/renderer/tools/d3d_touches.py port/renderer/touches.tsv
python -I port/renderer/tools/surface_build.py port/renderer/touches.tsv port/renderer/surface.tsv
python -I port/renderer/tools/d3d_engine_access.py port/renderer/engine_access.tsv
```

This is PC code, not decompiled game code: `scripts/ci/check_cpp.py` does not build it.
