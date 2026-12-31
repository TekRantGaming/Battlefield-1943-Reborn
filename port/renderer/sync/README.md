# port/renderer/sync

What the game's Direct3D library asked the console's graphics chip about time and order, without a chip (task T-0045):
the numbers of points in the work, the refresh of the screen with the game's own frame limit, and the gamma table. The
rules, where they were read and what is proven: docs/renderer-sync.md. This is PC code, not decompiled game code:
`scripts/ci/check_cpp.py` gives it the host syntax check only.

| File | What |
|---|---|
| `src/fences.h`, `src/fences.cpp` | The numbers that the engine marks its resources with. Each names a place in the stream of our own calls |
| `src/refresh.h`, `src/refresh.cpp` | The refreshes of the screen, counted by the PC's clock, and the refresh at which a frame is shown |
| `src/gamma.h`, `src/gamma.cpp` | The one gamma table that the game has |
| `src/cores.h`, `src/cores.cpp`, `src/thread_name.h` | For our own threads: how many processors the PC has, and a thread's name |
| `test/unit.py`, `test/unit.cpp` | The test of the first three |

`port/app/src/bind_frame.cpp` answers the library's calls with them, and `port/app/src/bind_play.cpp` shows the frames.

Run from the repository root:

```
python -I port/renderer/sync/test/unit.py
```
