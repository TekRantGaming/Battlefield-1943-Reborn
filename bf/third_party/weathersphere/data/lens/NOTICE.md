# The lens's textures: CC0 1.0

The four textures in this folder are in the public domain under
[CC0 1.0 Universal](https://creativecommons.org/publicdomain/zero/1.0/). No rights reserved; no attribution required.
They are not under WeatherSphere's licence, and need not be.

| File | What | From |
|---|---|---|
| `lens_droplets.png` | 1024 x 1024 RGBA: rg the drops' refraction normal (0.5 flat), b a drop's coverage, a each drop's own random phase | `lens_droplets.png`, as it is |
| `lens_drips.png` | 512 x 128 RGBA: r a run's trail, g its sideways normal (0.5 flat), b its head's highlight | `lens_drips.png`, as it is |
| `frost_normal.png` | 512 x 512 RGBA: rg the frost's surface normal (0.5 flat) | `frost_normal.png`, as it is |
| `frost_scatter.png` | 1024 x 1024, one channel: the frost's growth noise | `frost_scatter.png`'s red channel (its three colour channels are the same) |

Source: AtmosphereKit's `samples/weather_textures/` (its NOTICE.md: repacked from a CC0 weather texture set; layouts
in its `sheets.json`). The owner confirmed them CC0 for use here on 12 Dec 2026.

Used by the lens pass (`shaders/vulkan/sky/lens_ps.glsl`): the drops and runs on the lens (D451) and the frost on it
(D452), and `lens_droplets.png` by the fog pass (`fog_ps.glsl`) for the rain's beads on wet walls (D453); loaded by the Diligent backend (`backends/diligent/puddle_textures.cpp`, embedded at build time by
`cmake/WeatherSphereDiligent.cmake`).
