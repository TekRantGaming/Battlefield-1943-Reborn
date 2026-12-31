# port/renderer/features

Reborn's renderer features on our render layer (task T-0046). docs/renderer-parity.md lists every feature of Reborn
0.4.8 and what 0.4.8.7 adds (its section 10), what each reads, the points of a frame they run at, the split into tasks
and the parity proof. PC code (host C++20 with the standard library), not decompiled game code:
`scripts/ci/check_cpp.py` gives it the host check only.

| Folder | What |
|---|---|
| `frame/frame_points.h`, `frame/frame_points.cpp` | The points of a frame from the game's Resolve calls (the scene copy, the upscale point, the AO point) and D165, the undergrowth masks set to zero in guest memory; Battlefield 1943's profile fields |
| `frame/test/` | The test: ours against NativeXRenderer's own CaptureResolve, ResolveGuestBytes and the tests of ExecuteResolve, taken from local/reborn at test time (never committed), on random calls |
| `api/api.h`, `api/api.cpp` | The game side API (T-0209, T-0244): every call Reborn 0.4.8.12's code makes to NativeXRenderer, with its names and arguments, keeping what it is told for the features to read |
| `api/compat.h`, `api/compat.cpp`, `api/include/` | For Reborn's code on our layer: `native_x_renderer::X` reaches the API. Put `api/include` where NativeXRenderer's include folder was. Only in a build with no NativeXRenderer |
| `api/settings.cpp`, `api/settings.py` | NativeXRenderer 0.4.8.12's settings with their defaults, written by the script from its src: 257 of 308, the others would be read by nothing here; only in a build with no NativeXRenderer |
| `api/session_features.h`, `api/session_features.cpp` | The features on a session: it hears each draw, clear, Resolve and Present, tells the frame (`game/frame.h`) and attaches the features of its list. The program's (`port/app/src/bind_features.cpp`) |
| `api/sources.txt` | The files of the features of this table's last rows that the program is built with |
| `api/test/` | The test of the API's calls: the settings, the layouts and rules against NativeXRenderer's own header and functions, the names Reborn uses, and every file of Reborn's src compiled against our API |
| `api/test/program/` | The features built as in the program, on a session with a small game in place of Battlefield 1943: each does its work at the defaults and follows its settings while playing. `--bench` and `--gpu` measure what each costs |
| `api/test/effects/` | The program and the original stepped through the effects from a still camera: what each changes in the picture, and in the frame's time |
| `aa/` | Antialiasing: SMAA, FXAA and CMAA2 (docs/renderer-feature-aa.md) |
| `ao/` | Ambient occlusion and global light (docs/renderer-feature-ao.md) |
| `extras/` | Weapon skin, scope, HD textures and sharp text (docs/renderer-feature-extras.md) |
| `shadows/` | Soft shadows and the shadow maps' own scale (docs/renderer-feature-shadows.md) |

The feature tasks proposed by T-0046 (`swarm/proposed/T-0046-1.md` to `T-0046-9.md`) each own a folder here.

Tests, from the repository root (need clang++, and NativeXRenderer and the SDK under the main checkout's
`local/reborn-0814`; the last part of the API's test also needs ninja and Visual Studio, as Reborn's own build):

```
python -I port/renderer/features/frame/test/run.py [--rounds N] [--seed N ...]
python -I port/renderer/features/api/test/run.py [--part settings|names|rules|reborn ...] [--rounds N] [--seed N ...]
python -I port/renderer/features/api/test/program/run.py [--bench] [--gpu]
python -I port/renderer/features/api/test/effects/run.py shoot|pair|times ...
```
