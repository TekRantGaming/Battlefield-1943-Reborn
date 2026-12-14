# WeatherSphere

WeatherSphere is the weather, cloud, atmosphere and lighting work by Bryan J. Amrein (ZALIAS™) in this renderer:
all of its sky, clouds, atmosphere, fog, rain, snow, lightning and wind rendering. That is the physical sky and its
tables; the volumetric clouds, their light, shadows and types; the fog, the ground fog and the air in the world; the
storms and their fluid; the rain, the drops on the lens and the wetness; the snow and its cover; the lightning; the
wind round the eye; the sun's rays and lens flare; and the world's light under the sky. It is all rights reserved,
separately from the licence of the renderer it lives in (`LICENSE`) and from the game port's licence; the author
grants Battlefield 1943 Reborn permission to use it, as below.

```
WeatherSphere
Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). All rights reserved.

This software, its source code, shaders, data and documentation ("the Software") may not be used, copied, modified,
merged, published, distributed, sublicensed or sold, in whole or in part, without the prior written permission of
the copyright holder, except as granted below.

Permission granted to Battlefield 1943 Reborn

The copyright holder grants the Battlefield 1943 Reborn project
(https://github.com/TekRantGaming/Battlefield-1943-Reborn), its maintainers and its contributors permission to use,
copy, modify, build and distribute the Software, in source and binary form, as part of Battlefield 1943 Reborn. This
permission does not extend to using the Software apart from Battlefield 1943 Reborn, and is given on the condition
that the NOTICE file is kept, unchanged, with every copy of the Software, in whole or in part.

Versions of the Software published before 13 December 2026 were released under the MIT License or the Apache
License, Version 2.0; see LICENSE-WeatherSphere-EARLIER.md. Third-party assets keep their own licences.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED. IN NO EVENT SHALL THE COPYRIGHT
HOLDER BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY ARISING FROM THE SOFTWARE OR ITS USE.
```

Keep this notice with any copy or substantial portion of WeatherSphere. Its own project, with its licence and a
NOTICE file, is kept separately by the author.

## NOTICE

WeatherSphere's `NOTICE` (`bf/third_party/weathersphere/NOTICE`, shipped in the packages' `licences` folder) must be
kept, unchanged, with every copy. WeatherSphere's build checks it and stops without it ("WeatherSphere: NOTICE
missing or altered; see LICENSE"), and the game names it once in its log at startup. Its text:

```
WeatherSphere
Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). All rights reserved.

Weather, clouds, atmosphere and lighting for real-time games: the sky and its tables, volumetric clouds, fog and
ground fog, rain, snow, lightning and wind, with their sounds and sync.

Permission: the Battlefield 1943 Reborn project (https://github.com/TekRantGaming/Battlefield-1943-Reborn), its maintainers and its contributors have explicit permission from the copyright holder to use, copy, modify, build and distribute WeatherSphere, in source and binary form, as part of Battlefield 1943 Reborn.

Any other use of WeatherSphere, in whole or in part, outside Battlefield 1943 Reborn is unauthorized without the
copyright holder's written permission.

This NOTICE must be kept, unchanged, with every copy of WeatherSphere, in whole or in part, in source or binary form.
WeatherSphere's build checks for it and stops without it; the program names it at startup.

Notice ID: WS-NOTICE-BF1943-1ca5ce3e (the first 8 hex digits of the SHA-256 of the "Permission:" line above).

See LICENSE for the full terms, and LICENSE-EARLIER.md for the versions published before 13 December 2026 (MIT OR
Apache-2.0).

Third-party material, not under WeatherSphere's licence, each with its own notice:
- data/lens/NOTICE.md: the lens's textures (drops, runs, frost), CC0 1.0.
- data/particles/NOTICE.md: the weather particles' and surfaces' textures (rain, splashes, wet spots, puddle
  droplets, snow flakes, wall drips, snow scatter and normals), CC0 1.0.
- data/puddles/NOTICE.md: the puddles' textures (breakup noise, ripple flipbook), CC0 1.0.
- data/sounds/weather/NOTICE.md: the weather's sounds (rain, wind, thunder), CC0 1.0.
These are in the public domain (no rights reserved; no attribution required) and are credited there as received.
```

## What it covers

WeatherSphere covers the author's own work in these files. Where another person's work shares a file, their part
keeps its own author and licence (noted below); WeatherSphere does not claim it.

| Files | Notes |
|---|---|
| `src/storm.h`, `src/fluid.h` | The author's work throughout |
| `src/sky.cpp`, `src/sky.h` | The author's work, except the parts by TekRantGaming and contributors (among them the Community Night show: `disco`, `show_a` to `show_d`, `kShowGlsl`, the neon theme), which stay under `LICENSE` |
| `src/fluid.cpp` | The author's work, except one change by TekRantGaming and contributors, under `LICENSE` |
| `src/shadows.cpp` | The author's part only; the parts by HollywoodExplorer and by TekRantGaming and contributors stay under `LICENSE` |
| The weather, sky and lighting parts the author added to other files of this renderer (`src/renderer.cpp`, `src/draw.cpp`, `src/draw.h`, `include/native_x_renderer/native_x_renderer.h`), marked in their comments by the decision numbers in `docs/decisions.md` | The author's parts only |
| `docs/decisions.md` | The entries describing this work |

### In the game port (`bf/src`, `bf/third_party/weathersphere`)

WeatherSphere also covers the author's weather work in the game port itself:

| Files | What of it |
|---|---|
| `bf/third_party/weathersphere/` | WeatherSphere's own repository (a git submodule), the author's work throughout, with its own licence files (`LICENSE`, `LICENSE-EARLIER.md`, `NOTICE`): the Rust core and its C interface (`crates/`), with the port's modules in it since the layout plan's step 5: the weather's sound mix (`mix.rs`), the weather state and its wire encoding for the sync (`codec.rs`), and the buffeting's stick nudge (`buffet.rs`); and `cpp/port`, their thin C++ face as the game's callers use it (`weather_mix`, `weather_state_codec`, `buffet_input`); and, since the layout plan's step 8, `backends/diligent`, the renderer's GPU passes that were wholly the author's: the sun's rays (`sun_rays.cpp`, `.h`), the ground fog's fluid (`ground_fog.cpp`, `.h`) and the clouds' mass (`cloud_mass.cpp`, `.h`), formerly this renderer's `src/` files of those names, built into it from there. See its `README.md` |
| `bf/src/weather_audio.cpp` | The weather sounds' adapter to the game (decoding, threads, volumes, what the renderer says, calling `port/weather_mix`): the author's parts (the parts by TekRantGaming and contributors, among them the news window's storm and the silence between rounds, stay theirs) |
| `bf/src/world_sync.cpp`, `bf/src/world_sync.h`, and the weather parts of `bf/src/gm_host.cpp` | The weather sync's adapter (the sockets and framing, the world handed to the renderer, the host's world: its dynamic storm, an admin's change applied, the clouds' clocks), calling `port/weather_state_codec`: the author's parts only |
| `bf/src/auto_join.cpp` | The thin call that reads the pad and the cloud at the eye, calls `port/buffet_input` and writes the sticks back: the author's parts only |

Those files belong to a program licensed under the GNU GPL version 3. The author's own parts of them are used there
with the permission above; everyone else's parts of them stay under the port's licence.

Ported or third-party code the renderer uses keeps its own licence and is not part of WeatherSphere: see
`THIRD_PARTY_NOTICES.md` (for example XeGTAO, SMAA, CMAA2 and DiligentCore).
