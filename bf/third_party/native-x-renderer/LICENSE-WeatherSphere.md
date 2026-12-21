# WeatherSphere

WeatherSphere is the weather, cloud, atmosphere and lighting work by Bryan J. Amrein (ZALIAS™) in this renderer:
all of its sky, clouds, atmosphere, fog, rain, snow, lightning and wind rendering. That is the physical sky and its
tables; the volumetric clouds, their light, shadows and types; the fog, the ground fog and the air in the world; the
storms and their fluid; the rain, the drops on the lens and the wetness; the snow and its cover; the lightning; the
wind round the eye; the sun's rays and lens flare; and the world's light under the sky. It is licensed under
either of the MIT License or the Apache License, Version 2.0, at your option, separately from the licence of the renderer
it lives in (`LICENSE`) and from the game port's licence. SPDX: `MIT OR Apache-2.0`. The Apache licence's text is
[`../weathersphere/LICENSE-APACHE`](../weathersphere/LICENSE-APACHE); the MIT licence's:

```
MIT License

WeatherSphere
Copyright (c) 2026 Bryan J. Amrein (ZALIAS™)

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

Keep this notice with any copy or substantial portion of WeatherSphere. From 13 to 19 December 2026 it was
all rights reserved.

## NOTICE

WeatherSphere's `NOTICE` (`bf/third_party/weathersphere/NOTICE`, shipped in the packages' `licences` folder) must be
kept with every copy. WeatherSphere's build checks it and stops without it ("WeatherSphere: NOTICE
missing or altered; see LICENSE"), and the game names it once in its log at startup. Its text:

```
WeatherSphere
Copyright (c) 2026 Bryan J. Amrein (ZALIAS™).

Weather, clouds, atmosphere and lighting for real-time games: the sky and its tables, volumetric clouds, fog and
ground fog, rain, snow, lightning and wind, with their sounds and sync.

Permission: WeatherSphere may be used, copied, modified, built and distributed by anyone, in any project, under the MIT License or the Apache License, Version 2.0, at their option.

Keep this NOTICE, with the copyright line above, with every copy or substantial portion of WeatherSphere.
WeatherSphere's build checks for it; the program names it at startup.

Notice ID: WS-NOTICE-BF1943-7f3966d5 (the first 8 hex digits of the SHA-256 of the "Permission:" line above).

See LICENSE, LICENSE-MIT and LICENSE-APACHE for the full terms.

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
| `bf/third_party/weathersphere/` | WeatherSphere's own repository (a git submodule), the author's work throughout, with its own licence files (`LICENSE`, `LICENSE-MIT`, `LICENSE-APACHE`, `NOTICE`): the Rust core and its C interface (`crates/`), with the port's modules in it since the layout plan's step 5: the weather's sound mix (`mix.rs`), the weather state and its wire encoding for the sync (`codec.rs`), and the buffeting's stick nudge (`buffet.rs`); and `cpp/port`, their thin C++ face as the game's callers use it (`weather_mix`, `weather_state_codec`, `buffet_input`); and, since the layout plan's step 8, `backends/diligent`, the renderer's GPU passes that were wholly the author's: the sun's rays (`sun_rays.cpp`, `.h`), the ground fog's fluid (`ground_fog.cpp`, `.h`) and the clouds' mass (`cloud_mass.cpp`, `.h`), formerly this renderer's `src/` files of those names, built into it from there. See its `README.md` |
| `bf/src/weather_audio.cpp` | The weather sounds' adapter to the game (decoding, threads, volumes, what the renderer says, calling `port/weather_mix`): the author's parts (the parts by TekRantGaming and contributors, among them the news window's storm and the silence between rounds, stay theirs) |
| `bf/src/world_sync.cpp`, `bf/src/world_sync.h`, and the weather parts of `bf/src/gm_host.cpp` | The weather sync's adapter (the sockets and framing, the world handed to the renderer, the host's world: its dynamic storm, an admin's change applied, the clouds' clocks), calling `port/weather_state_codec`: the author's parts only |
| `bf/src/auto_join.cpp` | The thin call that reads the pad and the cloud at the eye, calls `port/buffet_input` and writes the sticks back: the author's parts only |

Those files belong to a program licensed under the GNU GPL version 3. The author's own parts of them are used there
under the licences above; everyone else's parts of them stay under the port's licence.

Ported or third-party code the renderer uses keeps its own licence and is not part of WeatherSphere: see
`THIRD_PARTY_NOTICES.md` (for example XeGTAO, SMAA, CMAA2 and DiligentCore).
