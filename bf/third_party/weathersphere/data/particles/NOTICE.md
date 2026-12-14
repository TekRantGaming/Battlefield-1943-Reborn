# The weather particles' and surfaces' textures: CC0 1.0

The textures in this folder are in the public domain under
[CC0 1.0 Universal](https://creativecommons.org/publicdomain/zero/1.0/). No rights reserved; no attribution required.
They are not under WeatherSphere's licence, and need not be.

| File | What | From |
|---|---|---|
| `weather_sprites.png` | 256 x 1280 RGBA: five 256 x 256 layers top to bottom, made a 2D array (D434 to D437): 0 rain drops (2 x 2 cells, the shape in alpha), 1 the rain's splash crown (a 4 x 2 flipbook of 8 frames), 2 wet spots (2 x 2), 3 puddle droplets (2 x 2: rg a droplet's facing, 0.5 flat; a its mask), 4 snow flakes (2 x 2) | `rain_drops.png` (64 x 128), `splash_flipbook.png` (512 x 256), `rain_spots.png` (64 x 128), `puddle_splash.png` (1024 x 1024), `snow_flakes.png` (64 x 128), each resampled to 256 x 256 (Lanczos) |
| `drip_noise.png` | 512 x 512 RGBA: water running down walls (r a streak's mask, gb its facing, a its length and timing; D436), one tile every 1.5 m stretched twice down the wall | `drip_noise.png` (1024 x 1024), box-filtered to half size |
| `snow_scatter.png` | 512 x 512 RGBA: r the lying snow's edge breakup (D438), one tile every 5 m (and its frost's every 1.2 m); g and b the snow's surface facing (0.5 flat); a unused | r: `snow_scatter.png`'s red channel; g, b: `snow_normal.png`'s red and green (both 1024 x 1024), box-filtered to half size; a (D494): `surface_noise.png`'s green channel (the snow's cover breakup, read at a tile every 500 m), box-filtered to half size |
| `snow_normal.png` | 512 x 512 RGBA (D494): rg the settled snow's normal, ba the trodden snow's (0.5 flat), one tile every 5 m | rg: `snow_normal.png`'s red and green, ba: `snow_rough_normal.png`'s red and green (both 1024 x 1024), box-filtered to half size |
| `snow_swept.png` | 512 x 512 RGBA (D494): two wind-swept drift layers' normals (rg and ba, 0.5 flat), one tile every 5 m | `snow_windswept_normal.png` (512 x 512), as it is |

Source: AtmosphereKit's `samples/weather_textures/` (repacked there from a CC0 weather texture set; layouts in its
`sheets.json` and `docs/surface-weather.md` section 6). The owner confirmed them CC0 for use here on 12 Dec 2026.

Used by the weather particles (`backends/diligent/particles.cpp`, `shaders/vulkan/particles/`) and the fog pass's
walls' run-off and lying snow (`shaders/vulkan/sky/fog_ps.glsl`), loaded by `backends/diligent/puddle_textures.cpp`,
embedded at build time by `cmake/WeatherSphereDiligent.cmake` (`cmake/embed_data.cmake`).
