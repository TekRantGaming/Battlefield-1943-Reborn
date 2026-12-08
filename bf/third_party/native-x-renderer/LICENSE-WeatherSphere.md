# WeatherSphere

WeatherSphere is the weather, cloud, atmosphere and lighting work by Bryan J. Amrein (ZALIAS™) in this renderer:
all of its sky, clouds, atmosphere, fog, rain, snow, lightning and wind rendering. That is the physical sky and its
tables; the volumetric clouds, their light, shadows and types; the fog, the ground fog and the air in the world; the
storms and their fluid; the rain, the drops on the lens and the wetness; the snow and its cover; the lightning; the
wind round the eye; the sun's rays and lens flare; and the world's light under the sky. It is licensed under either of the MIT License below or the Apache License, Version 2.0
(`LICENSE-WeatherSphere-APACHE.txt`), at your option (SPDX: `MIT OR Apache-2.0`), separately from the
licence of the renderer it lives in (`LICENSE`) and from the game port's licence.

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

Keep this notice (the name, the copyright line and the choice of licences) with any copy or substantial portion
of WeatherSphere. Its own project, with both licence texts and a NOTICE file, is kept separately by the author.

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
| `bf/third_party/weathersphere/` | WeatherSphere's own repository (a git submodule), the author's work throughout, with its own licence files (`LICENSE-MIT`, `LICENSE-APACHE`, `NOTICE`): the Rust core and its C interface (`crates/`), with the port's modules in it since the layout plan's step 5: the weather's sound mix (`mix.rs`), the weather state and its wire encoding for the sync (`codec.rs`), and the buffeting's stick nudge (`buffet.rs`); and `cpp/port`, their thin C++ face as the game's callers use it (`weather_mix`, `weather_state_codec`, `buffet_input`); and, since the layout plan's step 8, `backends/diligent`, the renderer's GPU passes that were wholly the author's: the sun's rays (`sun_rays.cpp`, `.h`), the ground fog's fluid (`ground_fog.cpp`, `.h`) and the clouds' mass (`cloud_mass.cpp`, `.h`), formerly this renderer's `src/` files of those names, built into it from there. See its `README.md` |
| `bf/src/weather_audio.cpp` | The weather sounds' adapter to the game (decoding, threads, volumes, what the renderer says, calling `port/weather_mix`): the author's parts (the parts by TekRantGaming and contributors, among them the news window's storm and the silence between rounds, stay theirs) |
| `bf/src/world_sync.cpp`, `bf/src/world_sync.h`, and the weather parts of `bf/src/gm_host.cpp` | The weather sync's adapter (the sockets and framing, the world handed to the renderer, the host's world: its dynamic storm, an admin's change applied, the clouds' clocks), calling `port/weather_state_codec`: the author's parts only |
| `bf/src/auto_join.cpp` | The thin call that reads the pad and the cloud at the eye, calls `port/buffet_input` and writes the sticks back: the author's parts only |

Those files belong to a program licensed under the GNU GPL version 3. The author's own parts of them are offered
under these licences as well; the files as a whole, and everyone else's parts of them, stay under the port's licence.

Ported or third-party code the renderer uses keeps its own licence and is not part of WeatherSphere: see
`THIRD_PARTY_NOTICES.md` (for example XeGTAO, SMAA, CMAA2 and DiligentCore).
