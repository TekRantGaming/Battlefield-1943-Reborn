# Notice

`port/renderer/` is our own renderer on Vulkan. Its picture must be the one that players know, so it keeps the rules, the
numbers and many of the shaders of NativeXRenderer, the renderer of Battlefield 1943 Reborn 0.4.8.12. Some files were
taken over nearly whole, most were written again. `python -I scripts/r2d/origin.py port/renderer` says for each file how
much of its text stands in NativeXRenderer or in ReXGlue's SDK. No file of either is compiled into the program.

| From | Where | Licence |
|---|---|---|
| NativeXRenderer, Copyright (c) 2026 Gustavo Garcia | In `features`, `draw` and `shaders` | MIT: [LICENSE-NativeXRenderer](LICENSE-NativeXRenderer) |
| ReXGlue SDK 0.12, Copyright (c) 2026 Tom Clay, made from Xenia, Copyright (c) 2022 Ben Vanik and Xenia project contributors | `shaders/translate`, and what the console's graphics chip means by its numbers: `resources/src/formats.h`, `resources/src/layout.cpp`, `draw/src/primitives.h` | BSD 3 clause: [shaders/translate/NOTICE.md](shaders/translate/NOTICE.md) |

What others made for a single effect has its notice in the folder of that effect: WeatherSphere (`features/weather`,
`features/sky`), King Kong Recompiled (`features/motion`), XeGTAO (`features/ao/shaders`), SMAA (`features/aa`), FSR 1, CAS
and Image Scaling (`features/present/third_party`), three.js particle fluids (`features/sky`).
