# The puddles' textures: CC0 1.0

The two textures in this folder are in the public domain under
[CC0 1.0 Universal](https://creativecommons.org/publicdomain/zero/1.0/). No rights reserved; no attribution required.
They are not under WeatherSphere's licence, and need not be.

| File | What | From |
|---|---|---|
| `puddle_noise.png` | 512 x 512, one channel: the puddles' and the wet's breakup noise, one tile every 500 m | `surface_noise.png`'s red channel (1024 x 1024), box-filtered to half size |
| `puddle_ripples.png` | 1024 x 512 RGBA, an 8 x 4 flipbook of 32 frames: rg the rain rings' normal, ba the wind waves' (0.5 flat), one tile every 2.5 m | `puddle_ripples.png` (2048 x 1024), box-filtered to half size (frames of 128 texels) |

Source: AtmosphereKit's `samples/weather_textures/` (its NOTICE.md: repacked from a CC0 weather texture set, the
surface data textures with their channels in the original order; layouts in its `sheets.json` and
`docs/surface-weather.md` sections 3.1 and 6). The owner confirmed them CC0 for use here on 12 Dec 2026.

Used by the fog pass's puddles (D433, `shaders/vulkan/sky/fog_ps.glsl`), loaded by the Diligent backend
(`backends/diligent/puddle_textures.cpp`, embedded at build time by `cmake/WeatherSphereDiligent.cmake`).
