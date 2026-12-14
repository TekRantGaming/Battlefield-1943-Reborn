# The weather's sounds: CC0 1.0

The recordings in this folder are in the public domain under
[CC0 1.0 Universal](https://creativecommons.org/publicdomain/zero/1.0/). No rights reserved; no attribution required.
They are not under WeatherSphere's licence, and need not be.

Source: AtmosphereKit's `samples/weather_audio/` (its `NOTICE.md`: public domain under CC0 1.0), the measured CC0 set,
copied unchanged (Ogg Vorbis, 44.1 kHz, no tags). Only the files the measured sound set plays are here:

| Folder | Files | What |
|---|---|---|
| `rain/` | `LightRain_1`, `LightRain_2`, `MediumRain_1`, `MediumRain_2` (mono, 8 s) | the rain's beds on the four world axes |
| `rain/` | `CloseRainLoop` (stereo, 8 s) | the rain close by |
| `rain/` | `RainHit_1` to `RainHit_3` | single drops in light rain |
| `wind/` | `BrownianNoise_1` to `_4` (mono, 6 s) | the wind's beds on the four world axes |
| `wind/` | `Wind_Whistling` (stereo, 16.2 s) | the wind's whistle in a gale |
| `distant_thunder/` | `DistantThunderLoop` (stereo, 110.9 s) | the far rumble by the thunder |
| `close_thunder/` | `CloseThunder_1` to `_6` (stereo) | each strike's thunder |

Played by `crates/weathersphere-core/src/sound_set.rs` (the measured sound set: AtmosphereKit's
`presets/audio/weather_sounds_sample.json`, rules in its `docs/runtime.md` sections 8 and 8.1).
