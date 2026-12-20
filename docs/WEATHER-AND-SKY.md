# Weather, sky and clouds

Built from 14 to 19 Nov 2026 on `local/pc-improvements` (ThatZaliaSGuy's commits, with Claude). This page says what
each part does, how to set it, and where it lives in the code. The reasons, measurements and test runs behind each
step are in the decision log, `bf/third_party/native-x-renderer/docs/decisions.md` (D-numbers below).

Most of it is the renderer's own (NativeXRenderer, `bf/third_party/native-x-renderer/src/`): `sky.cpp` and `sky.h`
(the sky, clouds, fog, rain, lightning, lens and wetness passes), `storm.h` (the storm: a thunderstorm or a hurricane) and `renderer.cpp` (the
settings, and how the match's world reaches the passes). The game's side is in `bf/src/`: `weather_audio.cpp` (the
weather's sound), `world_sync.cpp` (the match's world in each player's game, the F9 panel) and `gm_host.cpp` (the match
host that keeps the world).

The sky and clouds started from the user's own Beachhead project (its sky, cloud and lightning shaders and its cloud
noise), brought over and rebuilt for this game.

**Since pull request 153 (ZALIAS, merged into 0.4.8.10 on 9 Dec 2026)** much of this lives in WeatherSphere, ZALIAS's
own weather module, a submodule at `bf/third_party/weathersphere`. The renderer files above still hold the passes'
glue, but the shaders, the CPU maths, the sound mix and the sync encoding are WeatherSphere's. See
[WeatherSphere](#weathersphere) below for where each part is now, and for what that pull request added.

## Contents

- [Quick reference: the settings](#quick-reference-the-settings)
- [Who decides the weather](#who-decides-the-weather)
- [The sky](#the-sky)
- [The clouds](#the-clouds)
- [The storm: a thunderstorm or a hurricane](#the-storm-a-thunderstorm-or-a-hurricane)
- [Fog and the storm's mist](#fog-and-the-storms-mist)
- [Rain](#rain)
- [Lightning](#lightning)
- [The weather's sound](#the-weathers-sound)
- [The storm's shake and blurred edges](#the-storms-shake-and-blurred-edges)
- [Wetness: weapons, hands, vehicles and the lens](#wetness-weapons-hands-vehicles-and-the-lens)
- [WeatherSphere](#weathersphere) (pull request 153: snow, rain cells, wind, the physical sky, the Christmas event)
- [Developer switches](#developer-switches)
- [Known gaps](#known-gaps)
- [In progress (not yet built or tested)](#in-progress-not-yet-built-or-tested)

## Quick reference: the settings

Since upstream's 20 Nov change (de289206, "the server decides its look"), most of the look is the server's: each join
sets it (ApplyServerLook). On a regular server it is off, as in the released game; on a Night Ops server it is on; in
a Custom Match or on LAN it is on, and the host's world decides what shows.

Since D254 (28 Nov 2026) a host says whether its match's Weather is on (the world answer's flags 32 and 64), and that
decides: Weather on, the whole look; Weather off, the game's own sky (Volumetric clouds, Rain on the lens and Wet weapon
and hands off), with Day and night, Lamp glow and Lens flare following the match's day and night switch, so the
painted sky is graded for the hour. A Custom Match's Weather is its Weather and time switch; a server's, the server
manager's Weather switch; an event always has it. A host from before keeps the rule above.

| Setting | Cvar | Who sets it | What it does |
|---|---|---|---|
| Day and night | `native_x_renderer_day_night` | the server | The time of day changes the game's own light, the sun's direction and the shadows. |
| Sky (Volumetric clouds) | `native_x_renderer_sky` | the server | The renderer's own sky in place of the game's painted one. |
| Rain on the lens | `native_x_renderer_rain_lens` | the server | Drops gather on the view in the rain and run down it. |
| Wet weapon and hands | `native_x_renderer_wetness` | the server | What you hold (and vehicles) gets wet in the rain and the sea. |
| Graphics > Weather > Lightning | `native_x_renderer_lightning` | the player (on) | A storm's flashes, bolts and their light. Off, the storm keeps its rain, mist and wind. |
| Graphics > Weather > Storm shake | `native_x_renderer_storm_sway` | the player (on) | A strong storm shakes the view lightly and blurs its edges. |
| Audio > Weather volume | `bf_weather_volume` | the player (100) | The rain, wind and thunder, 0 to 100%. |
| (no row) | `native_x_renderer_cloud_shadows` | on | The clouds' shadows on the ground by day (D214). |
| Lighting > Sun rays | `native_x_renderer_sun_rays` | the player (off) | Shafts of sun or moon light round what stands before it (D279). |
| (no row) | `native_x_renderer_sun_flare` | on | The sun's lens flare (D282). |
| (no row) | `native_x_renderer_physical_sky` | on | The sky's colours from the air's own scattering (D277); off, the painted sky. |
| (no row) | `native_x_renderer_cloud_buffet` | on | In a plane inside a cloud, the view is buffeted and the stick nudged (D269, D286). |
| (no row) | (none) | off | The Christmas event: on only while the official server's host turns it on (`events.json`, [CHRISTMAS-EVENT.md](CHRISTMAS-EVENT.md)). |

The other new settings of pull request 153 are in the [WeatherSphere](#weathersphere) section.

Most of the weather shows only with the Volumetric clouds sky.

## Who decides the weather

The time of day and the weather are the match's, not the player's (14 and 15 Nov 2026: "Players use what the server
sets"). They left the graphics settings.

- **The match's host keeps the world:** its clock, the weather, cloud cover, how fast the clouds change, distance fog,
  ground fog, wind and the cloud height (`bf/src/gm_host.cpp`, the `bf_world_*` cvars below). Every player's game asks
  for it and draws the same sky (`bf/src/world_sync.cpp`). Lightning is timed by the world's clock alone, so every
  player sees the same flashes.
- **Custom Match** sets it on its **Weather and time** page: Time passes, Time of day, A day lasts, Cloud cover,
  Cloud change rate, Weather, Storm type, Dynamic storm, Distance fog, Ground fog, Wind and Cloud height. Since D520 the
  weather is chosen by **Weather type** (Fair, Rain, Snow, Dust), **Storm type** and a storm's **Intensity**, in
  place of the old Storm type row (`bf_weather_categories`, on; off, the rows as before): see
  [The weather by category](#the-weather-by-category-d520).
- **The F9 panel** lets the match's admin change it while the match runs (the host's game in a Custom Match; on a
  server, the players in its admin list). Its rows: Time passes, Time of day, A day lasts, Cloud cover, Cloud change
  rate, Weather, Distance fog, Ground fog, Wind, Cloud height, Dynamic storm and Storm type. The mouse works on every slider, a
  value can be typed in and the arrows step it. With a host that sends the climate (D520), Storm type is Weather type,
  and the two rows under it Storm type and Intensity.
- **Changes ease in** (D211): the weather, cloud cover, fogs, wind and cloud base move toward what is set over about
  25 seconds for a whole change of the weather, instead of jumping.
- **The wind follows the weather** (D207) until its own row is set apart from it; set back to the weather's value, it
  follows again.
- **Dynamic storm** (D209): the host takes the weather up to a full storm over each round and back. See
  [BOTS-AND-CUSTOM-MATCH.md](BOTS-AND-CUSTOM-MATCH.md#dynamic-storm).
- **Night Ops servers** (upstream, 20 Nov): the world held at 18:30 (19:00 until 25 Nov), and the storm built by the round's tickets: a clear
  starry night for the first 40% of the tickets lost, the clouds gathering to 55%, the storm rolling in to 100% weather
  by 80%, then the full storm; a new round starts clear. `BF_DEV_NIGHT_RAMP=<seconds>` (tests) runs the build by time.
  **An admin's F9 on Night Ops** (24 Nov 2026, TekRantGaming's ask): what the admin moves (the time, cloud cover,
  weather, distance fog, ground fog) takes effect for every player and is held for the rest of the round, while the
  settings they did not touch still follow the schedule (move only the time, and the storm still builds). The next
  round is a plain Night Ops round again, and the panel's **Back to Night Ops (N)** button in its title bar hands
  everything back to the schedule at once. The panel sends which rows were moved, so a value the schedule changed since
  the admin's last answer is never set back (`server/gmhost.py` `World.NIGHT_OPS_HELD`, `TOUCHED`;
  `tools/test_night_ops_admin.py`).
- **Daybreak servers** (26 Nov 2026, TekRantGaming's second event; `gmhost.py --daybreak`, server.json `"daybreak"`,
  the manager's **Event** choice): the world held at 06:10, the sun just up (his rule after playing the first cut,
  which ran the clock in real time from 06:00 with a 70% storm: "the storm value was too low ... starts at 06:10 and
  stays there. follow the same rules as night ops"). The storm builds by the round's tickets on Night Ops' rows
  (`World.DAYBREAK_STAGES`): clear to 40% with a morning haze and a thin ground mist that burns off, the clouds
  gathering to 55%, the storm rolling in to 100% weather by 80% (rain over the map, lightning, its 60 m mist from 75%),
  then the full storm. Daybreak's own columns: less ground fog than Night Ops' (35% in the storm, the surface fog
  1.2 m deep in patches), and the wind rising with the storm (Night Ops leaves it to the admin). A new round is first
  light again. Admins' F9 holds as on Night Ops, the wind too (**Back to Daybreak (N)**). Joining one turns the
  server's look on as Night Ops does, from its listing or from its host's answer; the browser's events chip goes
  Events, Night Ops, Daybreak. The host sends the storm type (0) and the surface fog's depth and sparseness on every
  server since (the games' own defaults but on Daybreak). Tests: `BF_DEV_EVENT_RAMP=<seconds>` (the build by time, as
  `BF_DEV_NIGHT_RAMP`), `BF_DEV_DAYBREAK_MINUTES=<a day's minutes>` (runs its clock; it then waits while nobody is
  joined); `tools/test_daybreak.py`.
- **Reborn Operations** (1 Dec 2026, TekRantGaming: Night Ops and Daybreak in one kind of server, "a good rotation"):
  the game server's rotation (`server_rotation.cpp`, `rotation_deck.h`, `--bf_rotation_times=night,dawn`) deals each
  round a map and a time from a shuffled deck (every pair once a deck; never the same map twice in a row; at most two
  of one time in a row; a pair not again within three rounds; a round with no player for most of it back into the
  deck) and writes the pair to `user/rotation_event.txt` the moment the next level is asked for. `gmhost.py --event
  reborn_ops` reads it twice a second and switches the world as the players' games load the new map: the hour at once
  (never eased), the stage table from its start, the surface fog's depth (Daybreak's 1.2 m / 0.6, else the games' own:
  set at every switch), the server's own wind on a night round, an admin's holds of the round before gone, flag 16.
  The last round's storm rows still in `match.txt` until the new level's ticket counters exist are passed over, and a
  restart of the same level keeps the time (never counted from the rounds). The players' games change nothing between
  rounds: both times use the same look settings, and the level change's snap (D221) covers the jump.
  `tools/test_reborn_ops.py`, `tools/test_rotation_deck.cpp`, `tools/test_manager_reborn_ops.py`.

| Host cvar | Default | What it sets |
|---|---|---|
| `bf_world_day_night` | false | The light follows the match's clock. |
| `bf_world_time` | 16.0 | The time of day at the start, 0 to 24. |
| `bf_world_day_minutes` | 0 | Minutes a whole day and night take; 0: the time stands still. |
| `bf_world_cloud_cover` | 0.35 | Cloud cover, 0 to 1. |
| `bf_world_cloud_rate` | 0.33 | How fast clouds form and change, 0 to 1. |
| `bf_world_weather` | 0.0 | The weather, 0 fair to 1 a storm. |
| `bf_world_fog` | 0.0 | Distance fog, 0 to 1. |
| `bf_world_ground_fog` | 0.0 | Ground fog, 0 to 1. |
| `bf_world_wind` | 0.3 | Wind, 0 calm to 1 a gale. |
| `bf_world_cloud_height` | 250 | The cloud base over the sea, metres (100 to 1500; 450 before D293). |
| `bf_world_dynamic_storm` | false | The storm builds and eases over each round. |
| `bf_world_storm_type` | 0 | The storm's type: 0 a thunderstorm, 1 a hurricane (D224). |
| `bf_weather_categories` | true | D520: the weather chosen by category and preset in Custom Match and F9, and the match's temperature and dust sent to every player's game; off, the weather percentage and storm type alone. |
| `bf_world_weather_preset` | "" | D520: the preset the match's weather came from: `clear`, `rain`, `snow`, `dust` (Soft), or a storm (`thunderstorm`, `hurricane`, `blizzard`, `sandstorm`) with `_light`, `_medium`, `_heavy` or `_full` (bare: Full); `<line>_custom` once moved by hand; empty or `none`: none. |
| `bf_world_temperature` | 15 | D520: the match's air temperature, degrees C (snow under about 2). |
| `bf_world_dust` | 0 | D520: the match's dust, 0 to 1 (kept and sent; not drawn yet). |
| `bf_world_weather_system` | false | Weather (D254): the weather system in players' games; off, the game's own sky, and no rain, fog or storm. An event always has it. |
| `bf_world_admins` | "" | Player IDs (comma separated) allowed to change the world while it runs. |

Developers: `native_x_renderer_world_own` (off) makes a game use its own `native_x_renderer_*` world settings even in a
match whose server keeps them.

### The weather by category (D520)

The user, 13 Dec 2026: "separate our weather into categories ... Rain, Snow, Dust; and then their own storm selection,
such as Thunderstorm or Hurricane for Rain, Blizzard for Snow, and Sandstorm for Dust"; then "have 'Intensity' be 'Storm
Type', and have Intensity as it's own presets below Storm Type ... (which automatically sets the Intensity setting to
'Custom')", and "just Storm - Light, Storm - Medium, Storm - Heavy, Storm - Full, since Fair is the default weather
without a storm type" (D525, 14 Dec 2026: the first weather type is named Fair and a weather with no storm reads Off
under Storm type). Custom Match, the F9 panel and the server manager choose three rows:

| Weather type | Storm type | Intensity |
|---|---|---|
| Fair | Off | (none) |
| Rain | Off (Soft), Thunderstorm, Hurricane | a storm's Storm - Light, Medium, Heavy, Full |
| Snow | Off (Soft), Blizzard | the same |
| Dust | Off (Soft), Sandstorm | the same |

Choosing sets the clouds, weather, wind and fog rows (and the storm's type) to the measured values; moving any of those
four after makes Intensity **Custom** (the weather type, storm, temperature and dust stay). A new weather type starts at
its Soft; a new storm at its Full.

The values are the measured reference data, as the AtmosphereKit notes read AtmosphereKit's weather pack on 13 Dec
2026 (the pack's 13 preset assets, each setting seven 0-10 knobs): Clear sky is the reference data's Clear Skies, Storm - Full its Thunderstorm, Blizzard and Sand/Dust Storm. **The reference data has
only full storms and no hurricane**: Storm - Light, Medium and Heavy are a straight line in the knobs from Fair to Full
(1/4, 2/4, 3/4; the way of deriving them, not in the reference data), and the hurricane is the thunderstorm's values
with D224's hurricane. The knobs map as: cover = clouds/10; weather from the precipitation/10 through the rain's ramp
(0.55 + 0.4x, smoothstep(x) = precipitation); wind = (W/10)^1.5 (the reference data's wind force 20 (W/10)^1.5 m/s over a
20 m/s gale); fog = the fog knob/10 (it maps to no one density in the reference data; our fog curve stays); dust = the dust
knob/10. The temperature is the reference data's maps': -1.1 C for snow, 39 C to 49 C for dust, 15 C (the renderer's
default) for rain. The tables: WeatherSphere's `cpp/port/weather_presets.cpp` and the server's copy in
`server/gmhost.py` (WEATHER_LINES, WEATHER_VALUES), checked by `tools/test_weather_presets.py`.

While the match sends a preset, a player's game also sets two of its renderer settings (and puts the player's own back
after, as the temperature):
- **The rain everywhere** (`native_x_renderer_rain_here`) for rain and snow, from the weather through the rain's ramp
  (the precipitation). The renderer's weather alone rains only under the storm's rain clouds, which cover the map at
  100%: a Fair rain at 80% fell somewhere else (the user: "Fair is no rain, what?").
- **The lightning by the storm's intensity** (D521, `native_x_renderer_lightning_step`; the player's own Lightning
  switch still turns it all off). The user: "Distant thunder on light, only in the clouds at Medium, clouds and strikes
  at Heavy, and increased frequency at Full". A thunderstorm or hurricane takes its intensity's step; Fair rain, snow,
  a blizzard and dust have none; a Custom intensity or no preset leaves the lightning by the weather, as before.

  | Step | What comes (WeatherSphere `lightning.rs` `step_stream`) |
  |---|---|
  | Storm - Light | Distant thunder only: an unseen flash 5 to 8 km off once in 20 s, heard 15 to 23 s later as the clouds' rumble |
  | Storm - Medium | Flashes inside the clouds, one in 4 s; no bolts |
  | Storm - Heavy | Those, and bolts to the ground, one in 5.5 s (about 11 a minute: derived, half of Full's) |
  | Storm - Full | Those, the bolts one in 2.75 s (about 21 a minute: the reference data's measured rate) |

  The original's in-cloud flashes (AtmosphereKit `runtime.md` section 17: 2.5 clamp((thunder - 2) / 6) a second, 2.3
  to 2.5 from Medium to Full) are faint cards that add no light. Ours light the clouds, so they come one in 4 s at
  every step from Medium. The original's first ground strike is at its thunder knob 6.6, below Medium's 7.5: Medium
  with none is the user's rule. Every player of a match sees the same strikes (each stream from the world's clock and
  its own seed).

**The dynamic storm's wander** (D522, `bf_world_storm_wander`): with the dynamic storm on and a storm type chosen, the
host moves the intensity at random among Soft (the calm between storms; the user: "Yes, include Soft") and Storm -
Light to Full on the reference data's timer. Each change picks a step with even weights [chosen] (repeats allowed), waits 200 to 300 s, and blends from where the weather is over 0.35 of that
time. Clouds, wind and fog ease by quad_in_out; rain and thunder by its 3.1 power, so they lag. The lightning takes
each step once the thunder has gone halfway (WeatherSphere `cpp/port/storm_wander.h`).

**Soft** (D523; the user, 14 Dec 2026: "Correction on the 'None' option earlier for weather intensity. This should be
measured as 'Soft', and such as rain, is the state where it's wet and dripping, but no raining. For snow, this would
be snow covering the ground, but vary rare amount of snow particles falling down"): a category's weather with no
storm, in place of 13 Dec's None/Fair (the same `rain`, `snow`, `dust` ids; `rain_soft` reads too).

| Soft | Sky, wind, fog | What falls | Held on the ground (each player's game) |
|---|---|---|---|
| Rain | clouds 75%, wind 16% (the reference data's Overcast), fog 30% [chosen] | nothing (weather 50%, under the rain's 55%) [chosen] | wet 0.55 (the reference data's Wet in Foggy) |
| Snow | clouds 70%, wind 9%, fog 50% (the reference data's Light Snow); -1.1 C | a very rare few flakes (precipitation 0.02) [chosen: unmeasured] | snow cover 0.5 (Light Snow's) [held: the user's design] |
| Dust | clouds 70%, wind 3%, fog 10% (the reference data's Sand/Dust); 39 C | none in the air: the dust knob at 3 (airborne clamp((dust - 3) / 7) = 0) | (dust is not drawn) |

The reference data has no Soft presets (the weather-spec-package.md, "UPDATE 2026-12-14: Soft states"): its
measured pieces are used where they exist, the rest chosen. Dust: the user, "You're correct on Dust". A storm's Soft
(D522's calm between storms) is its category's. Not built (no such controls yet): puddles at 0.35 coverage and
sharpness 40, roof drips at the wet-only rate (about 4.4 a second on a 1.9 m line), the wetting (50 s) and drying
(333 s) into and out of Soft, the snow cover's build (0.0075 a second) and melt (about 90 s), the dust cover's.

**Dust is not drawn yet**: its quantity is kept, sent and logged, for the dust's rendering still to come.

The match's world carries the line and intensity, the temperature and the dust after everything else in both messages
(two bytes and two floats; a game or host from before reads none). A player's game takes the temperature into
`native_x_renderer_temperature` while the match sends one and its weather system is on, and puts the player's own back
after. Old settings and server configs keep working: without a preset, the nearest by weather of the thunderstorm's
(or, with the hurricane's type, the hurricane's) steps is named for them, Storm - Light at least since a Soft rain
rains no more (D523; clear under 55%), their values unchanged; 13 Dec's first names (`rain_moderate`, `thunderstorm`,
`blizzard` ...) and None/Fair are read as their line's Soft or Full. Servers: `gmhost.py --weather-preset <id> [--storm-type 0|1] [--temperature C] [--dust 0-1]`; the manager's
server page has Weather type, Storm type and Intensity above the Weather row.

## The sky

With the **Volumetric clouds** sky the renderer draws a sky of its own where the view shows no world (where the
game's sky was): a gradient from the haze at the horizon to the zenith, the sun's glow and disc, and at night the stars
and the moon. The time of day turns the sun and the moon and blends the colours from day through dusk to night.

- **On every map** (D188): the game's own sky draws (its tint, painted clouds and haze) are left out on Wake Island,
  Guadalcanal, Iwo Jima and Coral Sea.
- **No flicker on effects** (D179, D201): on frames with a muzzle flash or an explosion the game draws its sky with
  other shaders, and its daylit sky showed through for those frames. Those variants are passed over too, on every
  map, found by the sky's own shape (its vertex shader and vertex count) so ones never seen are caught as well.
- **Looking straight up** (D180): with no ground in view the sky still knows where the eye is (from the world's lit
  draws), so climbing in a plane the clouds come nearer as they should.
- **The game's light follows the sky** (`native_x_renderer_sky_light`, on; `native_x_renderer_sky_sun_moves`, on): the
  daylight on the ground and the shadows' direction turn with the sky's sun and moon. With weather the sun's light
  falls (to a quarter at a full overcast) and the sky's turns grey.
- `native_x_renderer_sky_exposure` (3.0) is the sky's brightness; `native_x_renderer_sun_azimuth` (-1: from the game's
  own sun) where the sun stands at noon.

## The night sky

Enable **Weather** and **Day and night** on the host to see the renderer's sky. With Weather off, the match
uses the original sky even if the client enabled the renderer's sky before joining.

The sky turns with the hour and the map's latitude. Wake Island is at 19.3° N, Iwo Jima at 24.8° N,
Guadalcanal at 9.4° S and the Coral Sea at 15° S. The star map keeps 8,091 stars from the Bright Star
Catalogue. NASA imagery supplies the Moon's surface. See the
[sky data credits](../bf/third_party/weathersphere/data/sky/NOTICE.md).

In **F9 → Date**, choose a day of 1943 to set the Sun's path, the star field and the Moon's approximate
position and phase. With Date off, the Sun follows its usual path and a full Moon stays opposite it.
A thin Moon or one below the horizon leaves some light for play. The chosen minimum is 45% of full
strength for the main night light.

The host accepts `bf_world_date` or `--date` (0 for Off, 1–365 for the day of the year). On Wake Island,
try these match host options with a clear sky.

| Local time | Host options | What to look for |
| --- | --- | --- |
| 5 August, 19:30 | `--weather-system --day-night --date 217 --time 19.5 --cloud-cover 0` | A crescent about 22% lit in the west |
| 16 August, midnight | `--weather-system --day-night --date 228 --time 0 --cloud-cover 0` | A full Moon high in the south |

For a renderer comparison, set `NXR_SKY_DEFINES=OLD_NIGHT_SKY` before launch.

## The clouds

The clouds are volumes, marched along each pixel's ray through tiling noise (shape and detail volumes made at start-up)
and lit toward the sun or the moon, at half the view's size and blended over the last frames to smooth them.

- **In the world, low enough to fly through** (15 Nov): the layer is a model of itself at the game's scale, its base at
  the match's cloud height over the sea (`native_x_renderer_cloud_height`, 250 m since D293, 450 before; 100 m at the
  lowest since D180). A plane in a cloud fades into it, and the ground under a cloud seen from above is hidden by it.
  Since D293 the clouds' size is apart from that height (`native_x_renderer_cloud_width`, `_depth`): big, low cumulus.
- **Taller and fuller** (D180): the low layer is 2800 m deep in its own scale, of a taller kind.
- **Layers at several heights** (D211): the low cumulus layer; an altocumulus layer about 5 km up (small rounded
  cells in patches, more of them as the weather outside the storm rises); and cirrus about 10 km up, thicker as the
  storm comes.
- **Storm clouds** (D208, D211): where the storm is strong (in a hurricane's rain bands) the low layer takes the
  cumulonimbus kind (the layer's whole depth), and over the storm the cover closes toward a whole deck, its density up
  to 1.9 times.
- **A volutus** (D211): a roll cloud low in the layer along the storm's gust front, just outside its rain shield,
  broken along its length, from about a third of the match's weather to about 95%.
- **The storm's wall from outside** (D212, D213): while the eye is outside the storm, the sky draws its towers
  toward it, 0.6 km tall as it forms and 2 km at full strength, with an anvil's flat top, dark blue-grey with the top
  lit and its foot in the haze.
- **How fast they change:** the clouds' forming clock runs at the Cloud change rate (`bf_world_cloud_rate`, 0.33,
  where 1 is Beachhead's full speed), times 1 to 3 as the match's weather goes from 25% to 100% (D213, `storm.h`
  RateFactor).
- **Cloud shadows** (D214, D215): by day (the sun over 3 degrees) each point seen looks toward the sun through the same
  clouds that are drawn, the storm's included, and loses that share of the direct sun, so their shadows move with
  them. Darkened in steps at the user's word to about 31% darker ground than in the sun. Under the weather's own
  overcast, where there is little direct sun left, they are kept lighter (D217). `native_x_renderer_cloud_shadows`.

### The cloud layers by the weather (D654)

Each weather has its own clouds at each height (`ws_cloud_layers` in WeatherSphere's `sky.rs`; chosen, not measured). They
follow the storm as it builds, the cloud cover setting moves them all, and a change of weather comes over some seconds.

| Weather | Low clouds | Middle (5 km) | High (10 km) |
|---|---|---|---|
| Fair | Heaped cloud by the cover; a low sheet from 55% | Small heaps in patches, from 15% cover | Streaks of cirrus, even with no cover |
| Rain, Soft | A broken low sheet | A grey sheet | A thin veil |
| Rain, Light to Medium | A thick, low rain sheet | A closed grey sheet | A veil |
| Thunderstorm, Full | Towers through a broken sheet | Small heaps | The storm's anvil, nearly whole |
| Hurricane | Broken, then closed and low | Broken, then a sheet | Streaks, then nearly whole |
| Snow, Soft | A broken low sheet, few heaps | A grey sheet | A veil |
| Blizzard | A closed sheet, lowest and deepest | Closed | Closed |
| Dust, sandstorm | Little low cloud | A thin sheet | A veil |

`native_x_renderer_cloud_weather` (the match sets it), `native_x_renderer_cloud_mid` and `_cloud_high` set them by hand.
`NXR_SKY_DEFINES=OLD_CLOUD_LAYERS`: one rule for every weather, as before.

Since D655 the cirrus is drawn as plumes of short fibres with clear sky between, and each layer takes the light of its own
height: after sunset the low clouds go dark first and the cirrus last, through gold, peach and pink.
Since D656 and D657 the fibres have the shape and size measured from photographs and Landsat pictures.
`NXR_SKY_DEFINES=OLD_CIRRUS_FIBRES`, `OLD_CIRRUS`, `OLD_SUNSET` and `OLD_CLOUD_FADE` bring back the earlier looks.

## The aurora

With Weather enabled, **F9 → Aurora** works with any weather type. The host can also set
`bf_world_aurora` or `--aurora` from 0 to 4.

| Value | Setting | Appearance at night |
| --- | --- | --- |
| 0 | Off (default) | Leaves the player's own aurora setting in effect |
| 1 | Calm | A dim, pale green river of light across the northern sky |
| 2 | Moderate | Brighter, with torn, smoky edges and the first violet in its tops |
| 3 | Strong | Tall violet rays, a second curtain farther north and travelling surges |
| 4 | Extreme | The brightest: a breath of red over the violet, pink in the brightest feet, and slow pulses |

It stands high in the north and fades out toward east and west. It also lights the world (D665): the land, the haze, the
sea and the clouds turn greener with the level, hardly at all on Calm, and less when clouds cover the sky.

The renderer's own `native_x_renderer_aurora` uses a strength from 0 to 1. Set
`NXR_SKY_DEFINES=NEAR_AURORA` before launch for the earlier, nearer curtains, `STEADY_AURORA` for no surges or pulses,
or `NO_AURORA_GLOW` for no light on the world.

## The storm: a thunderstorm or a hurricane

Since D208 the match's weather is a storm over the level, local to where it is (`storm.h`). Since D224 it has a type,
chosen by the match (Custom Match > Weather and time > Storm type, the F9 panel, `bf_world_storm_type`):

- **Storm** (the default): a thunderstorm. One storm cell, strongest over its middle out to about half its size and
  fading to its edge, with heavier cells in it that drift round. No eye, no spiral bands.
- **Hurricane:** a tropical hurricane, shaped as one is seen from above (D226): a clear, calm eye about a fifth of
  its size with a steep wall, a dense core of cloud round it, and two open spiral bands (anticlockwise) with thinner
  cloud between them. Where it rains, the gaps between the bands keep at least 0.75 of full strength, so at 100% the
  map is still covered.

**The storm's clouds come from a particle fluid** (D227 to D229, in progress): a GPU fluid of 16,384 particles in the
storm's own frame pulls the air toward the storm and turns it. It carries a flow map that says where the sky's own
clouds came from, so the clouds drifting in are pulled round into the storm with their own shapes, and a convection
field where cells organise into bands from a real hurricane's radar (Hurricane Michael, 2018, D228). About 0.25 ms a
step on an RX 7900 XTX. `native_x_renderer_fluid_storm` off brings back the drawn shape above.

More types can be added: each is its own shape in `storm.h` (`At()` and the GLSL's `storm_at`), placed and sized by
the same weather. A host that does not send a type (an older one, or the server package's `gmhost.py`) means Storm.

What every type shares:

- **The match's weather is the storm's stage.** Under 25% there is no storm: the weather is the same everywhere. From
  25% it forms out at sea and comes in as the weather rises; at 100% it covers the level.
- **Sized to the level** (D213): from the level's reach (its capture points' farthest from their middle, at least
  300 m; Guadalcanal about 710 m). At 25% it is 4 reaches out with a rain shield 0.45 reaches across; at 100% its
  centre is 0.3 of a reach off the middle and its shield 1.5 reaches (about the level's own size). It is never bigger
  than the map. Its bearing turns slowly with the world's clock, so every player sees it in the same place.
- **The weather where you are** is the larger of the storm's strength there and the weather outside it (at most 0.15).
  The rain, the mist, the light, the wetness and the rain's sound follow it. The wind is the match's own everywhere:
  outside the storm there is only the wind and a far rumble.
- **Its clouds:** the towers and anvil seen from outside it (at the hurricane's eyewall, at a thunderstorm's middle),
  the cumulonimbus in it, and the roll cloud along its gust front.
- **Lightning falls only under it** (D208, D213): see [Lightning](#lightning).

## Fog and the storm's mist

Drawn by the fog pass (`sky.cpp` Fog) over the view by its depth, after the game's water.

- **Distance fog** (`bf_world_fog`): a haze between the eye and what is far, thinner higher up.
- **Ground fog** (`bf_world_ground_fog`): a low layer over the sea and the shore in drifting patches; since D267 a fluid that
  swirls with the wind and parts round soldiers and vehicles ([GRAPHICS-UPGRADES.md](GRAPHICS-UPGRADES.md#the-ground-fog-as-a-fluid)).
- **The storm's mist** (D194): from 75% of the weather here the ground fog is thicker (a sight of about 60 m in it at a
  soldier's eye), lower (its top at 12 m), and all over the map, over the island's high ground too, its patches filled
  in and drifting four times as fast.
- **Far rain shafts:** curtains of rain from the cloud base down under the thicker cloud, slanted by the wind.

## Rain

Falls under heavy weather where you are (14 Nov, then D186, D189, D212).

- **Streaks** around the eye, hidden by what is nearer, slanted by the wind: the wind times 0.7, and from 80% of the
  weather up to 65 degrees from upright at a full gale (D189). A streak brightens what is behind it a little, so it
  holds against a flash.
- **What is rained on** is a little darker, with rings and small kick-up splashes where drops land on what lies flat.
- **Not under cover:** what the game's shadow map shows as covered gets no rain. Nothing on the underside of roofs or
  platforms (D186).
- **Not above the clouds** (D212): no rain is drawn with the eye over the cloud base, and the rain's sound falls away.
- The rain is not lit by the lightning (it looked held still under a strobe).

## Lightning

From about 60% of the weather (strongest by 95%), only under the storm (D184, D192, D208, D211, D212, D213):

- **When and where** come from the world's clock alone (`sky.cpp` FlashInSlot), so every player sees the same strikes
  and the thunder (below) plays the same ones. A flash every 16 seconds or so at the storm's start, every 5 at its
  worst.
- **A flash** lights the clouds from inside, glows through the fog and lights the ground; one light that swells and
  fades with a flicker, not sharp separate strokes. A far strike lights the scene less (a quarter at 9 km).
- **Bolts to the ground** (D192, from Beachhead's lightning): always within 1.5 km, and out to 7 km for a share that
  grows with the storm. Each bolt is a jagged channel from 30 m into the cloud base down to the ground, with three to
  five branches, a white-hot core in a blue glow, flickering stroke by stroke. None is drawn from in or over the clouds.
- **In-cloud lightning** (D211, D212): a strike inside the clouds within 9 km shows its channel crawling along under
  the cloud base, 1.5 to 4 km long, with four to six branches.
- **Near the players** (D208): three in ten strikes go to one of the players' groups, 60 to 400 m from it, as a bolt.
  The rest fall within the storm's rain shield, kept by the storm's strength there.
- `native_x_renderer_lightning` turns it all off.
- D521: a match's storm intensity steps the lightning instead of the weather (see the weather by type, storm and
  intensity above).

## The weather's sound

`bf/src/weather_audio.cpp` (D512), the measured sound set as WeatherSphere's `sound_set.rs` plays it (AtmosphereKit's
weather_sounds_sample.json and its docs/runtime.md sections 8 and 8.1), over the measured CC0 set of recordings in
WeatherSphere's `data/sounds/weather/` (CC0, see its `NOTICE.md`; copied next to the exe on every build).

- **Mixed into the game's own 5.1 output**, at Master x Weather volume (the Weather slider alone, heard at once; not
  Effects), silent outside a match.
- **Rain** beds on four world axes (light and medium cross-faded by the rain where you are, and a close rain loop),
  single drops in light rain; **wind** beds on the four axes, leaning toward the side the wind comes from, wobbling and
  wandering in pitch, low-passed less as it rises, and a whistle in a gale; a far **rumble** by the thunder.
- **Thunder for each strike**: the same strikes the sky draws, 0.15 s a km after them, louder near (1.3 at 1.55 km to
  0.4 at 6.5 km), one of six recordings never the same as the last five, at most three at once, from where the sky
  flashed (panned round the speakers as you turn). None past 25 km.
- **No ducking**: the game's own loudness never turns the weather down (until D512 it did, D187 and D207).
- **Under cover**: the whole at 0.2 and low-passed to 600 Hz, over 0.55 s.
- **Dead or on the deploy screen** it fades out over 2.5 s and back in over 2.5 s; out of a match, between rounds or
  under our menus out over 1 s.

## The storm's shake and blurred edges

`native_x_renderer_storm_sway` (Storm shake), D189, D193, D194:

- **The shake:** from 80% of the weather and a fresh wind, while you are on foot and in the open: a quick jitter of the
  picture (up to about 2 pixels at 1440 and 0.09 degrees, 6 to 18 Hz) in buffets that swell and ease. Two seconds to
  come, half a second to go; it ends at once in a vehicle or under a roof. It moves the picture, not the game's camera:
  the aim and the crosshair stay.
- **Blurred edges:** in the open, on foot or in a vehicle, the view's edges blur and darken a little toward the
  corners (up to 1.6% of the view's height, 15% darker).

## Wetness: weapons, hands, vehicles and the lens

`native_x_renderer_wetness` and `native_x_renderer_rain_lens` (14 Nov, then D195, D217).

- **What you hold** gets wet in about 12 seconds of rain, at once under the sea, and dries in about 30 seconds under
  cover: darker, with glass-like beads that stand up in the weapon's normal map, water running down it, and a wet
  shine. The hands get wet without drops. All six kits.
- **Vehicles** (D217): jeeps, the Sherman and the Japanese tank get wet in the rain the same way, with raindrop-sized
  drops (about 5 to 14 mm) in plenty.
- **Drip runs** (D217): more frequent and faster the harder it rains and the wetter it is, slowing and thinning as it
  dries under cover; all of it paced by the weather where you are, updated 60 times a second.
- **Rain on the lens:** while you stand in the rain, sparse drops gather on the view and bend it, clearer and catching
  the light; runners streak down it. The middle and the sights stay clear. Drops on a vehicle's glass too (D195).
- **Water from the sea:** running through shallow water splashes the lens (dries in about 3 s); going under soaks it
  (about 5 s).

## WeatherSphere

Pull request 153 by ZALIAS ("Weather and sky on WeatherSphere, and the Christmas event", decisions D267 to D307, D310
and D315 to D318) moved the weather work into WeatherSphere and added the systems below. It was merged into the local
0.4.8.10 line on 9 Dec 2026 (ccf56ce9f). Security checked first: nothing harmful found (reports in
`F:\1943 Reborn\Recomp\review\pr153`).

### Where the code is now

| Part | Where |
|---|---|
| The core in Rust: weather state and presets, the storm, wind, rain and snow maths, sky tables, lightning, noise, the sync's wire encoding, the weather's sound mix, the stick nudge in cloud | `bf/third_party/weathersphere/crates/weathersphere-core`, through its C interface (`crates/weathersphere-ffi`, `include/weathersphere.h`) |
| The game's C++ face over it (sound mix, sync encoding, stick nudge) | `bf/third_party/weathersphere/cpp/port`, used by `bf/src/weather_audio.cpp`, `world_sync.cpp`, `gm_host.cpp` and `auto_join.cpp` |
| The shaders | `bf/third_party/weathersphere/shaders` (GLSL), built into the game as strings at build time; `native-x-renderer/shaders/weathersphere_ext.glsl` holds our own lines inside them |
| The sun rays, the ground fog's fluid and the cloud mass | `bf/third_party/weathersphere/backends/diligent` (were `native-x-renderer/src/ground_fog.cpp` and `cloud_mass.cpp`) |
| The renderer's side (the passes' glue, settings, the host WeatherSphere asks for clocks, camera, textures) | `native-x-renderer/src/sky.cpp`, `sky.h`, `storm.h`, `fluid.cpp`, `weathersphere_host.cpp` |
| The Community Night show and the night rooms | `native-x-renderer/src/community_show.cpp` and `night_rooms.cpp`, drawn inside WeatherSphere's sky through its extension points. Build switch `NXR_COMMUNITY_EXTENSIONS` (on). These stay under this project's licence |
| Explosions and bullet strikes pushing the fog and clearing snow | `bf/src/fog_events.cpp` (new) |
| The Christmas event | `native-x-renderer/src/christmas.cpp`, `christmas.h`; the plan in [CHRISTMAS-EVENT.md](CHRISTMAS-EVENT.md) |

Building now needs Rust (see [BUILDING.md](../BUILDING.md)). **Licence (since 19 Dec 2026):** WeatherSphere, by
ZALIAS, is under the MIT License or the Apache License 2.0, at your option (`LICENSE-MIT`, `LICENSE-APACHE` in its folder;
it was "all rights reserved" from 13 to 19 Dec 2026). Its `NOTICE` goes with every copy: the build stops if the
`NOTICE`'s permission line is changed (`build.rs`, `cmake/WeatherSphereNotice.cmake`), and the program names it at start. The submodule's URL is ZALIAS's own
repository (`github.com/ThatZaliaSGuy/WeatherSphere`): every change of its pinned commit is new code to check like a
pull request.

**The weather update (pull requests 159 and 161, merged into local 0.4.8.10 on 14 Dec 2026).** On ZALIAS's Krampus
branch WeatherSphere is copied files; here it stays the submodule, with the update as three commits on a local branch
of it, `reborn/krampus-1214` (f8e974b, d3b6d9b, ef602bd, on aa5277a), which are not on ZALIAS's repository: they must
reach it (or the submodule's URL change) before this line's source is pushed. The update brings snow lying on the
ground and on tops, white grass and ferns while it snows, falling snow lit and counted from measured data, snow
trails, lens frost, wet gloss and run-offs from a surface mask, puddles and drips, the measured CC0 weather sounds
(D512), weather categories (D520: Weather type Fair, Rain, Snow or Dust; Storm type Off, Thunderstorm, Hurricane,
Blizzard or Sandstorm, D525; Intensity), lightning by the storm's step, and the wind's camera shake as measured (off).
It also removes the renderer's grass prototype: the game's own grass, ferns and bushes are drawn as on the Xbox 360
(D430 in ZALIAS's numbers), and saved grass settings are dropped from the settings file. Its new textures and sounds
are WeatherSphere's `data/` folder, CC0 per its NOTICE files; the source set ("AtmosphereKit") is named there only
second-hand. Security checked first: nothing harmful found (reports in `F:\1943 Reborn\Recomp\review\krampus1214`). Pull request 164 (same day) added the falling snow's new look (D538, D540, D541, D546), white snow grass and undergrowth (D533, D534, D542), the blizzard's Light, Medium and Heavy re-derived lighter (D547), the wind fog's colour by what it carries (D548, the wind fog still off), and the Christmas event's own dynamic storm (D545, in [CHRISTMAS-EVENT.md](CHRISTMAS-EVENT.md)); its WeatherSphere part is a fourth local commit, 3ee94de.

### What it adds

- **A physical sky** (D276, D277, D288): the sky's colours worked out from how the air scatters sunlight, with the
  clouds', fog's and sea's light taken from it, and a longer golden hour. On by default.
- **Heaped cumulus and cloud types** (D272, D287, D293, D297): fuller clouds with finer detail, big low cumulus (the
  base 250 m over the sea instead of 450 m, the size set apart from the height), a broken deck above, rain cells
  with dark feet, and tops that lean with the wind.
- **The clouds' light and shadows** (D273 to D275, D278, D289, D292): self shadow, one cloud's shade on another, a
  soft shadow on the ground, and a light cache that spreads the work over frames.
- **The sun** (D279, D280, D282, D284): sun rays round what stands before it (off by default, Lighting > Sun rays), a
  sun hidden by the cloud before it, and a lens flare (on).
- **The air** (D281, D290, D296, D301): the air's own light laid over what is far, by colour, and the glow of lights
  and bright sky in fog, mist and heavy rain.
- **The world's light follows the sky** (D295): less sun under heavy cover, a grey sky's light, the sea in cloud
  shade. A sky light cube (D291) lets the sea reflect the sky as drawn, clouds included.
- **Rain where the rain cloud is** (D298, D303, D305): rain falls under the rain cells and the storm, not everywhere,
  and the ground gets wet from the rain that fell there and dries again.
- **Wind** (D299, D300): one wind for the whole sky, shaped by the ground and in gusts round the player, so rain,
  clouds and the ground fog all drift the same way. The wind's sound follows it.
- **Snow** (D302, D304, D306): a temperature for the weather. Under about 2 C what falls is snow, which lies on the
  ground and melts over 0 C. A blocker map seen from above stops rain and snow under roofs and cover.
- **The ground fog as a fluid** (D267): see [GRAPHICS-UPGRADES.md](GRAPHICS-UPGRADES.md#the-ground-fog-as-a-fluid).
  Every explosion and bullet strike now pushes it (`bf/src/fog_events.cpp`).
- **Rough air in cloud** (D269, D285, D286): in a plane inside a cloud the view is buffeted and the stick nudged, on
  the elevator and ailerons. On by default, with no menu switch yet.
- **Wet ground and vehicles darkened** by their own colour (D315, OpenPBR's coat darkening).
- **The camera matrix** read from the game's constant tables (D310, `tools/matrix_constants.py`), not guessed by
  value. TAA, ambient occlusion, motion blur, tick blending and the weapon use it.
- **The Christmas event** (D316 to D318): snowmen, decorated trees in the buildings, tinsel on the telegraph poles'
  lines, a snowy dusk preset and snow that blasts clear. Its plan, rules and the assets chosen for what is left are in
  [CHRISTMAS-EVENT.md](CHRISTMAS-EVENT.md).

### Its settings

Most are for testing a look: below 0 means "worked out from the weather", the default.

| Cvar | Default | What it does |
|---|---|---|
| `native_x_renderer_cloud_height`, `bf_world_cloud_height` | 250 | The cloud base over the sea, metres (450 before D293). |
| `native_x_renderer_cloud_width`, `_cloud_depth` | 1500, 1500 | How wide the clouds are, and how deep the layer is, metres (D293). |
| `native_x_renderer_cloud_rain` | -1 | The rain clouds' dark feet, 0 none to 1 heavy (D293). |
| `native_x_renderer_cloud_weather`, `_cloud_mid`, `_cloud_high` | -1 | The weather the cloud layers are for, and the middle and high clouds' covers (D654). |
| `native_x_renderer_cloud_deck`, `_cloud_deck_height`, `_cloud_deck_depth` | -1 | The broken deck's cover, base and depth (D297). |
| `native_x_renderer_cloud_shear` | -1 | How far the clouds' tops lean downwind (D297). |
| `native_x_renderer_rain_here` | -1 | Rain everywhere, 0 none to 1 heavy (D298). |
| `native_x_renderer_ground_wet` | -1 | How wet the ground is everywhere (D298). |
| `native_x_renderer_wind_local` | -1 | How much the wind changes from place to place and in gusts (D299). |
| `native_x_renderer_fog_glow` | -1 | How strongly lights glow in fog (D301). |
| `native_x_renderer_temperature` | 15 | The air's temperature, degrees C; snow under about 2 (D302). |
| `native_x_renderer_snow_cover` | -1 | Snow on the ground everywhere, 0 none to 1 deep (D302). |
| `native_x_renderer_snow_in_world` | true | Lying snow held by the world, not the view (D668). |
| `native_x_renderer_snow_grass_speckle` | true | Grass speckled with snow, not white (D669). |
| `native_x_renderer_overcast_light` | -1 | How overcast the world's light is (D295). |
| `native_x_renderer_air_haze` | -1 | How hazy the air is (D296). |
| `native_x_renderer_physical_sky` | on | The physical sky (D277). |
| `native_x_renderer_cloud_buffet` | on | Rough air in cloud (D269). |
| `native_x_renderer_sun_rays` | 0 | Sun rays, Lighting > Sun rays (D279). |
| `native_x_renderer_sun_flare` | on | The sun's lens flare (D282). |

The cloud types, rain map, wind field and snow cover are each player's own: the match does not sync them yet. The
match's world packet is unchanged, so 0.4.8.9 players and servers still talk to 0.4.8.10 ones.

### What changes for every player

- The clouds sit at 250 m, not 450 m, and are bigger.
- The physical sky, the lens flare, the air's light, the fog's glow and the sky light cube are on.
- Rough air in cloud is on: the stick is nudged in a plane in cloud.
- The wind's direction is turned round from before (`sky.cpp`'s wind field).
- The Christmas event, when an official server's host turns it on (`events.json`). Its snowy dusk then wins over
  the match's own world, a Night Ops round's too, and every player in the match sees the same.
- 0.4.8.6's roof check for destroyed rooms is gone from the night rooms.

### Known gaps (found in the 9 Dec check)

- The cloud base is 250 m in the game, but `server/gmhost.py`, `server/manager.py` and `bf/src/map_file.cpp` still
  say 450. A Classic server is now shown at 250 m whatever gmhost.py says.
- Once it has snowed in a session (Christmas included), the fog pass and the blocker map keep running every frame
  until the game restarts (`sky.cpp`'s `g_snow_ever`).
- `bf/src/fog_events.cpp` follows two of the game's pointers without the readable checks other hooks use.
- Many new GPU passes run each frame while the sky is on. Not yet measured on the Ally or other low end hardware.
- Not yet played in a match on 0.4.8.10 (the pull request says the same of its own branch).
- Fixed in our `bf/CMakeLists.txt` at the merge: the Windows link needs `synchronization` for Rust's standard library
  (Rust 1.100; WeatherSphere's own list leaves it out), and the hint for an empty submodule no longer turns off git's
  `protocol.file` protection. WeatherSphere's own list should gain `synchronization` too.

## Developer switches

Environment variables read by the code (most in developer builds or for test runs):

| Switch | What it does |
|---|---|
| `NXR_FLASH=1` | One lightning flash held on, 5 km off. |
| `NXR_BOLT=<m>` | A bolt held on that far straight ahead of the camera. |
| `NXR_CRAWLER=<m>` | An in-cloud strike's channel held that far ahead. |
| `NXR_LENS_SPLASH=1` | The lens soaked again every six seconds. |
| `NXR_SKY_PHASE_LOG=1` | Logs the pixel shaders drawn around the sky dome once (finding the game's sky variants). |
| `NXR_SKY_DRAWS=<frame>:<count>` | Dumps that many draws of a frame. |
| `NXR_WET_TINT`, `NXR_DRAW_DROPS` | Wetness checks: the wet copies drawn tinted, drops drawn alone. |
| `BF_DEV_WORLD_PANEL=<s>` | Opens the F9 panel by itself in a test run. |
| `BF_DEV_WEATHER_SOUND_OUT` | Writes the weather's mix out for measuring. |

`native_x_renderer_sky_debug` (0) paints parts of the sky's work: 1 the sky's pixels, 4 the fog's distances in bands,
5 its heights over the sea (7 to 12: the sea's reflection, see [GRAPHICS-UPGRADES.md](GRAPHICS-UPGRADES.md)).

## Known gaps

From the decision entries' "not tested" notes, as of 19 Nov 2026:

- Not seen in a real flight: cloud shadows from the air, rain above the clouds, the clouds coming nearer in a climb.
- Not tested in a run: the roll cloud and the altocumulus layer up close; the rain bands' strength floor on screen.
- A dedicated server run by the server package (`gmhost.py`) keeps its own world without the dynamic storm (see
  [BOTS-AND-CUSTOM-MATCH.md](BOTS-AND-CUSTOM-MATCH.md#dedicated-servers)).
- Reported by the player on 19 Nov 2026: the cloud shadows showed on top of the clouds from above them, and were
  still too dark (being fixed, below).

## In progress (not yet built or tested)

Uncommitted changes in the working tree on 20 Nov 2026 (`sky.cpp`, `sky.h`, `renderer.cpp`), carried over upstream's
Night Ops performance work on the same passes (its fog and cloud march changes; `docs/NIGHT-OPS-PERFORMANCE.md`).
They have no decision entries written yet.

- **D221, cloud shadows off the clouds:** the clouds are laid over the ground before the fog pass darkens it, so the
  shadow darkened the clouds too, seen from above. The fog pass now reads the clouds as laid over and gives back what
  the shadow took from them, so only the ground through them is darkened. Lighter too: about 24% (built; checked from
  above only through thick cover, not yet through gaps).
- **D222, the shove of a close strike:** a bolt within 600 m (full within 120 m) shoves the view when its thunder
  arrives: a push away from the strike of up to 1.1% of the view's height that swings back at 2 Hz and settles in about
  a second, a little down and turned, with the thunder's rumble on it. With Storm shake on. Not built.
- **D223, storm clouds dark and lit by lightning:** clouds where the storm is strong go nearly black blue-grey (the
  denser and lower, the darker), and lightning lights them from inside in its own colour, with a wide glow and a bright
  core. While a flash lasts the clouds' frame blend takes most of the new frame, so the flash shows in them. Not built.

Also still to do: thunder for every flash and bolt seen (the sound and the sky already use the same strikes; to be
compared in a storm run). Sun rays came with pull request 153 (D279).
