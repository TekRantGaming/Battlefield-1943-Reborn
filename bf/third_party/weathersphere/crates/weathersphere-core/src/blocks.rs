// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.
// Generated from spec/blocks/*.toml by tools/ws_spec.py: do not edit.

//! The renderer's constant blocks (std140), as the shaders read them: generated from `spec/blocks`, with the
//! same layout as the GLSL blocks (`shaders/vulkan/blocks`) and the C structs (`include/weathersphere/blocks`).
//! Each field is one or more vec4 (`[f32; 4]`) or uvec4 (`[u32; 4]`), so `#[repr(C)]` lays them out as std140
//! does. The tests below check every size and offset.

/// The clouds' mass as particles: the grid's step constants.
///
/// The GLSL block `CloudMassConstants` (std140, 112 bytes; `spec/blocks/cloud_mass_constants.toml`).
#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct CloudMassConstants {
    /// the grid's place: its first cell's corner (x, z), its size (m), the step's dt
    ///
    /// GLSL: `c_now`.
    pub now: [f32; 4],
    /// its place at the last step (x, z), the step's number, how much of this step's count the mass takes
    ///
    /// GLSL: `c_last`.
    pub last: [f32; 4],
    /// the clouds' wind (x, z; m/s), how many tracers, the count a cell holds on average (times 256)
    ///
    /// GLSL: `c_wind`.
    pub wind: [f32; 4],
    /// the weather map: its drift (x, y; the clouds' units), cloud units a metre, 1 / its size
    ///
    /// GLSL: `c_map`.
    pub map: [f32; 4],
    /// a storm: its centre (x, z), its rain shield's radius, its strength
    ///
    /// GLSL: `c_storm`.
    pub storm: [f32; 4],
    /// the cells each way, the match's clock (s), a square's size (m), squares each way
    ///
    /// GLSL: `c_grid`.
    pub grid: [f32; 4],
    /// the storm's eye's radius
    ///
    /// GLSL: `c_eye`.
    pub eye: [f32; 4],
}

impl CloudMassConstants {
    /// Its size in bytes (std140).
    pub const SIZE: usize = 112;

    /// All zero.
    pub const ZERO: Self = Self {
        now: [0.0; 4],
        last: [0.0; 4],
        wind: [0.0; 4],
        map: [0.0; 4],
        storm: [0.0; 4],
        grid: [0.0; 4],
        eye: [0.0; 4],
    };
}

impl Default for CloudMassConstants {
    fn default() -> Self {
        Self::ZERO
    }
}

/// The weather particles' constants (the simulation and the draw).
///
/// The GLSL block `ParticleConstants` (std140, 3968 bytes; `spec/blocks/particle_constants.toml`).
#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct ParticleConstants {
    /// the view projection, column by column
    ///
    /// GLSL: `p_view_proj`.
    pub view_proj: [[f32; 4]; 4],
    /// the eye (xyz, world), the world's clock (w, s)
    ///
    /// GLSL: `p_eye`.
    pub eye: [f32; 4],
    /// the view's right (xyz), the step (w, s)
    ///
    /// GLSL: `p_right`.
    pub right: [f32; 4],
    /// the view's up (xyz), how many slots in all (w)
    ///
    /// GLSL: `p_up`.
    pub up: [f32; 4],
    /// toward the sun (xyz), the cloud base's height (w, m; a bolt is hidden above it)
    ///
    /// GLSL: `p_sun`.
    pub sun: [f32; 4],
    /// the sun's light (rgb), D468: the scene depth's collisions (w: +1 the bubbles' drops and flakes end where they cross what the view shows near the eye; +2 D469: a streak drawn between its two ends as the view shows them, a round drop end on; +4 D471: an eave's drips from its lip as the view shows it, none off a tall side; +8 D472: a bolt turned about its own world axis at each end, hidden by the scene each pixel, dimmed by the fog; +16 D475: no drips from fences, trees, palms or the undergrowth, the surface mask's alpha; +32 D476: an eave's drip from the edge the view shows, 5 cm out past it, under its lip; +64 D478: each sprite only its own cell, a wet spot not fogged grey; +128 D480: rain, drips, streams and droplets as clear water bending the scene copy; +256 D483: a crown stands on the surface, up the world's, turned to the eye about it only; +512 D484: the crowns, eave splashes and puddle jets as clear water too; +1024 D487: that clear water with no bending, the scene copy not sampled; +2048 D492: the snow's flakes lit and faded as measured)
    ///
    /// GLSL: `p_sun_color`.
    pub sun_color: [f32; 4],
    /// the sky's light (rgb), D466: the sea's height (w, m; -1e9 none: what drips over it lands there)
    ///
    /// GLSL: `p_ambient`.
    pub ambient: [f32; 4],
    /// the fog's colour (rgb), its density (w, 1/m)
    ///
    /// GLSL: `p_fog`.
    pub fog: [f32; 4],
    /// the wind (xyz, m/s), the curl field's clock (w)
    ///
    /// GLSL: `p_wind`.
    pub wind: [f32; 4],
    /// the view's width and height (px), the depth's scale (metres = z / depth), emitters
    ///
    /// GLSL: `p_screen`.
    pub screen: [f32; 4],
    /// the view's share of the depth texture (xy) and of the scene copy (zw)
    ///
    /// GLSL: `p_screen_uv`.
    pub screen_uv: [f32; 4],
    /// each emitter's first slot, its slots, where this step's spawns start, how many
    pub e_slots: [[u32; 4]; 16],
    /// life min, max (s; 0 no age limit), mass min, max
    pub e_life: [[f32; 4]; 16],
    /// size min, max (m), alpha min, max
    pub e_size: [[f32; 4]; 16],
    /// upward speed min, max (m/s), sideways spread (m/s), the share of the wind it drifts with
    pub e_vel: [[f32; 4]; 16],
    /// gravity (m/s^2, down), drag (1/s), curl noise (m/s^2), top speed (m/s; 0 none)
    pub e_force: [[f32; 4]; 16],
    /// streak: length base, random min, max (in sizes), the speed of full stretch (m/s; 0 a billboard)
    pub e_shape: [[f32; 4]; 16],
    /// size at birth, at death (times), fade in, fade out (shares of life)
    pub e_grow: [[f32; 4]; 16],
    /// flipbook columns, rows, frames (0 a random cell), texture layer; a bolt: its colour (rgb)
    pub e_look: [[f32; 4]; 16],
    /// spawn shape (0 a box round the eye, 1 points); box: half width, top, depth below the eye;
    /// points: first, count, the hot share of them (half the spawns pick from that share; 0 none)
    pub e_spawn: [[f32; 4]; 16],
    /// spawn jitter (m), offset along the point's normal (m), kill (0 age, 1 height, 2 either), blend (0 alpha, 1 add, 2 refraction, 3 a lightning bolt: added,
    /// hanging from its point along the point's normal, its brightness the measured curve cubed)
    pub e_spawn2: [[f32; 4]; 16],
    /// cull distance (m), soft depth fade (m), width (sizes), lit (0 unlit, 1 sun and sky)
    pub e_draw: [[f32; 4]; 16],
    /// the blocker map: xy the lean it is seen along (x, z a metre of fall), z the height the lean is from, w 1: read
    pub w_block_a: [f32; 4],
    /// the blocker map: xy its middle (the leaned world x and z), z a texel's width (m), w its size (texels)
    pub w_block_b: [f32; 4],
    /// the blocker map: x its lowest height, y its height range (m); z 1 with the puddles' mask; w unused
    pub w_block_c: [f32; 4],
    /// the terrain: world = (grid.x, height, grid.y) * scale + offset (xyz), unused (w)
    pub w_terr_scale: [f32; 4],
    /// the terrain's offset (xyz), unused (w)
    pub w_terr_offset: [f32; 4],
    /// the terrain: uv = grid * uv.xy + uv.zw
    pub w_terr_uv: [f32; 4],
    /// the terrain: x its heightmap's size, y how its texels are read, z 1 with one; w unused
    pub w_terr: [f32; 4],
    /// the weather here: x the rain falling (0 to 1), y the snow falling (0 to 1), z the ground's soaking (0 to 1), w the gust's factor on the wind (1 steady)
    pub w_weather: [f32; 4],
    /// the measured drift (AtmosphereKit runtime.md 13): xyz the wind's way times (W / 10)^1.5 (W the 0 to 10 wind, gusts in), w the wind's speed (m/s, gusts in)
    pub w_drift: [f32; 4],
    /// a bubble emitter (e_spawn.x 2 or 4): the box's half width round the eye (m), its top over the eye, its bottom under it (m), the drift's full speed (m/s: times w_drift); D446: on a landing emitter (e_spawn.x 3) w 1 lights its splashes white by the sky (2: D454, small, hard-edged and white under the scene's light); x its ring's final diameter at most (m; from half that), y its life at most (s; from 0.6 of that), z 1 a ring where it lands (2 only on a puddle; 0 none)
    pub e_bubble: [[f32; 4]; 16],
    /// near fade start, end (m from the eye; 0 0 none), what it dies on (1 the terrain, +2 cover: the blocker map), the quad (0 facing the eye or a streak, 1 lying flat, facing up)
    pub e_fade: [[f32; 4]; 16],
    /// the share of its slots shown (0 to 1), flutter (m/s), flutter's rate (Hz), the curl noise's scale (1/m; 0: 0.5)
    pub e_motion: [[f32; 4]; 16],
    /// D502: the reference data's Ambient Fog Color (its dark value, measured: midday 0.084 0.032 0.021, night 0.0030 0.0039 0.0070; between them by the night's share), exposed as the scene is (rgb); w: +1 D506 no particle over the first person weapon, +2 D511 the flakes thinned to the measured counts by distance and stretched 0.020 s, +4 D538 every flake the measured 1.5 to 4 times the luminance behind it and stretched 0.020 s, +8 D540 each flake's core opaque (its alpha 1, not the 0.05 to 0.15 ramp), white at least as the sky's light makes it, +16 D546 that core the measured x1.33 the luminance behind it (no floor)
    ///
    /// GLSL: `p_snow_fog`.
    pub snow_fog: [f32; 4],
}

impl ParticleConstants {
    /// Its size in bytes (std140).
    pub const SIZE: usize = 3968;

    /// All zero.
    pub const ZERO: Self = Self {
        view_proj: [[0.0; 4]; 4],
        eye: [0.0; 4],
        right: [0.0; 4],
        up: [0.0; 4],
        sun: [0.0; 4],
        sun_color: [0.0; 4],
        ambient: [0.0; 4],
        fog: [0.0; 4],
        wind: [0.0; 4],
        screen: [0.0; 4],
        screen_uv: [0.0; 4],
        e_slots: [[0; 4]; 16],
        e_life: [[0.0; 4]; 16],
        e_size: [[0.0; 4]; 16],
        e_vel: [[0.0; 4]; 16],
        e_force: [[0.0; 4]; 16],
        e_shape: [[0.0; 4]; 16],
        e_grow: [[0.0; 4]; 16],
        e_look: [[0.0; 4]; 16],
        e_spawn: [[0.0; 4]; 16],
        e_spawn2: [[0.0; 4]; 16],
        e_draw: [[0.0; 4]; 16],
        w_block_a: [0.0; 4],
        w_block_b: [0.0; 4],
        w_block_c: [0.0; 4],
        w_terr_scale: [0.0; 4],
        w_terr_offset: [0.0; 4],
        w_terr_uv: [0.0; 4],
        w_terr: [0.0; 4],
        w_weather: [0.0; 4],
        w_drift: [0.0; 4],
        e_bubble: [[0.0; 4]; 16],
        e_fade: [[0.0; 4]; 16],
        e_motion: [[0.0; 4]; 16],
        snow_fog: [0.0; 4],
    };
}

impl Default for ParticleConstants {
    fn default() -> Self {
        Self::ZERO
    }
}

/// The sky's, clouds', fog's and weather passes' constants (Sky::Fill), one block for every pass of the sky.
///
/// The GLSL block `SkyConstants` (std140, 7952 bytes; `spec/blocks/sky_constants.toml`).
#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct SkyConstants {
    /// the world from clip x, y and w, rows
    ///
    /// GLSL: `inv0, inv1, inv2`.
    pub inv: [[f32; 4]; 3],
    /// xyz the camera; w the world's time, seconds
    pub eye: [f32; 4],
    /// the view's 0 to 1 coordinate to NDC (uv * xy + zw)
    pub to_ndc: [f32; 4],
    /// xy the view's size in pixels; z the exposure; w the debug mode
    pub view: [f32; 4],
    /// xyz toward the sun; w its energy
    pub sun_dir: [f32; 4],
    /// rgb; w the night, 0 to 1
    pub sun_color: [f32; 4],
    /// xyz toward the moon; w the cirrus's cover
    pub moon_dir: [f32; 4],
    /// rgb
    pub moon_color: [f32; 4],
    /// rgb: the moon's light on the clouds
    pub moon_light: [f32; 4],
    /// the sky's palette, horizon to zenith
    ///
    /// GLSL: `fog_color`.
    pub fog: [f32; 4],
    ///
    /// GLSL: `zenith_color`.
    pub zenith: [f32; 4],
    ///
    /// GLSL: `horizon_color`.
    pub horizon: [f32; 4],
    ///
    /// GLSL: `mid_color`.
    pub mid: [f32; 4],
    /// x the cover, y the type, z the base's altitude, w the layer's thickness
    pub cloud: [f32; 4],
    /// xy the clouds' drift, m; z their slow change; w their density
    pub drift: [f32; 4],
    /// the last frame's clip x, y and w from a world direction, rows
    ///
    /// GLSL: `last0, last1, last2`.
    pub last: [[f32; 4]; 3],
    /// and its view coordinate to NDC
    pub last_to_ndc: [f32; 4],
    /// x this frame's number (the march's start in each pixel); y 1 with a last frame to blend; z the cloud layer's scale in the world; w how much of this frame the blend takes; in the wet copy (D470): x 1 the surface weather in the mesh's space (2: D473's raised beads and runs; 3: D477's, D217's beads and runs in metres from the bake), y 1 with the mesh baked, z 1 a weapon (0 a vehicle), w a developer's check (1 the mesh's facing, 2 its place's grid)
    pub misc: [f32; 4],
    /// xyz the camera in the world; w the sea's height there; in the wet copy (D482): w 1 a vehicle's controls (its bake's facing w 2) get no beads or runs (0: they do)
    pub eye_world: [f32; 4],
    /// x the haze's density at the sea, 1/m; y its scale height; z the ground fog's density; w its top over the sea
    pub fog_a: [f32; 4],
    /// x the stored depth's numerator; y the rain shafts, 0 to 1; z 1 with the sea's height known; w the rain here, 0 to 1
    pub fog_b: [f32; 4],
    /// xyz the lightning's place (x, the height over the sea, z); w its light now
    pub flash: [f32; 4],
    /// the rain's cover: three cascades' transforms from the world, three rows each
    pub cover_m: [[f32; 4]; 9],
    /// x how far the rain leans (the tangent); y 1 with a cover map; the lens: z how many of the rain's drops, w of a splash's (view.z and view.w: how strongly each shows)
    pub rain: [f32; 4],
    /// D190: x the sea's reflection of the renderer's own (0 off, 1 on); y the wind, 0 to 1
    pub ssr: [f32; 4],
    /// D192: x how many of the bolt's pieces (0: none); y its light now; z pixels a metre makes at 1 m
    ///
    /// Extension slot `sky.common_block.1` (16 bytes): this, or a program's own fields.
    pub bolt: [f32; 4],
    /// the view's pixels it may show in (x0, y0, x1, y1)
    pub bolt_box: [f32; 4],
    /// each piece: its ends in the view's pixels (ax, ay, bx, by); their distances along the view, its half width (m), how bright
    pub bolt_seg: [[f32; 4]; 144],
    /// D194: x the storm's mist, 0 to 1 (the ground fog filled in, low on the ground under what is seen)
    pub gale: [f32; 4],
    /// D208: the hurricane (storm.h): its centre (x, z), its eye's radius and its rain shield's
    pub storm_a: [f32; 4],
    /// its strength, its bands' turn, 1 while there is one, its volutus (D211)
    pub storm_b: [f32; 4],
    /// D211: x the altocumulus's cover, y its brightness; z the clouds' shadows on (D214)
    pub layers: [f32; 4],
    /// D229: the storm's clouds from the fluid: x on, y the density's gain, z the volume's width in rain shields, w the eye's opening
    pub storm_c: [f32; 4],
    /// D231: the ground fog pushed about: xy its field's corner in the world (x, z), z 1 / its size, w 1 with one
    pub ground_w: [f32; 4],
    /// D231: the surface fog: x its density (1/m), y its depth (m), z how sparse (the noise's level its patches begin at), w 1 with it
    pub surf: [f32; 4],
    /// x how high over the sea it reaches (m): low ground only
    pub surf_b: [f32; 4],
    /// D231: the terrain: world = (grid.x, height, grid.y) * scale + offset; uv = grid * uv.xy + uv.zw
    pub terr_scale: [f32; 4],
    pub terr_offset: [f32; 4],
    pub terr_uv: [f32; 4],
    /// x its heightmap's size, y how its texels are read, z 1 with one
    pub terr: [f32; 4],
    /// D232: the clouds' mass as particles: xy its grid's corner in the world (x, z), z 1 / its size, w 1 with one
    pub mass_w: [f32; 4],
    /// x the rain under its gathered mass at its most (the match's weather's)
    pub mass_b: [f32; 4],
    /// D234: the planes' wakes: each piece's ends in the world (xyz) and how long ago (w), a then b
    pub wake_seg: [[f32; 4]; 48],
    /// x how many pieces
    pub wake_n: [f32; 4],
    /// Extension slot `sky.common_block.2` (3104 bytes): a program's own fields, or nothing.
    pub ext_2: [[f32; 4]; 194],
    /// D267, third step: the ground fog's billows' two carried layers: their ages (s), layer 0's weight, 1 with them
    pub ground_f0: [f32; 4],
    /// each layer's shift in the noise (m): layer 0 xy, layer 1 zw
    pub ground_f1: [f32; 4],
    /// xy the wind (m/s; beyond the field the layers are carried by it alone)
    pub ground_f2: [f32; 4],
    /// D275: the clouds' shadow map: xy its middle (the layer's x, z), z how far across, w 1 with one
    pub shadow_map: [f32; 4],
    /// D277: x 1: the physical sky (2: and its table is drawn); y how much haze (1: a clear day's); z 1: this draw fills the sky's table; w the air's depth toward a low sun (1: as it is)
    pub phys: [f32; 4],
    /// D290: the air's volume: x 1 with it this frame; y its reach (the view's depth, m); z its slices; w its columns across
    pub frox: [f32; 4],
    /// the last frame's eye in the world (xyz); w 1 with a last volume to blend
    pub frox_eye: [f32; 4],
    /// the last frame's clip x, y and w from a world offset from its eye, rows
    ///
    /// GLSL: `frox_m0, frox_m1, frox_m2`.
    pub frox_m: [[f32; 4]; 3],
    /// the last frame's view coordinate to NDC (uv * xy + zw)
    pub frox_ndc: [f32; 4],
    /// this frame's place in a cell: xy across, z along (0 to 1); w the share of this frame in the blend
    pub frox_jit: [f32; 4],
    /// D291: the sky-light cube: x 1 while this draw makes it (the clouds' march or the sky's pass into its six faces side by side); y a face's size in texels; z 1: the fog pass reads it; w 1: the A/B test's mark (NXR_SKY_CUBE_AB)
    pub sky_cube: [f32; 4],
    /// D292: the clouds' light cache: x 1: the march reads it (+2: the A/B's mark); y the near volume's columns across; z its column's width (the layer's m); w over how many m the far one gives way to the march's own steps
    pub cloud_light: [f32; 4],
    /// x the volumes' lowest height (the layer's m), y their depth; zw the near one's middle column (whole columns, x and z)
    pub cloud_light_b: [f32; 4],
    /// x this frame's first row to make again, y every how many rows; z how far from its middle the near one is read whole (m, the larger of x and z), w over how many more m it gives way to the far one
    pub cloud_light_c: [f32; 4],
    /// the far volume: x its column's width, y how far from its middle it is read whole; zw its middle column
    pub cloud_light_d: [f32; 4],
    /// D293: the rain cloud's dark foot: x the rain's state (0 none to 1 heavy), y how dark its foot at the most (0 to 1), z the A/B's mark (NXR_RAIN_BASE_AB: 2 on, 1 off)
    pub rain_cloud: [f32; 4],
    /// D295: the world's light under the clouds: x the direct sun they leave it (1 clear), y 1: the sea's mirrored sky in their shade too, z the A/B's mark (NXR_WORLD_LIGHT_AB: 2 new, 1 old), w 1 while the clouds' shader draws the light's probe (Sky::ProbeWorldLight)
    pub world_light: [f32; 4],
    /// D296: the air in the world: x 1 with it this frame (the volume's light laid over the world); y the haze's density at the sea (1/m); z its scale height (m); w the A/B's mark (NXR_AIR_AB: 2 new, 1 old)
    pub air_a: [f32; 4],
    /// x how overcast the clouds round the eye leave the light (D295's measure, as the palette is greyed: 0 clear or broken, 1 a whole overcast); y what they let through of the sun (D295's probe, 1 clear); z D444: the distant blur (0 none, 1 the most); w 1: the sky's and the air's tables are bound for the volume
    pub air_b: [f32; 4],
    /// D297: the broken deck (stratocumulus): x its cover (0: none), y its base, z its depth (the layer's units), w the weather map's r its sheet begins at
    pub cloud_deck: [f32; 4],
    /// D297: x how far the clouds lean downwind a unit up (0: upright); y the weather map's g the rain cells begin at (2: none); z the A/B's mark (NXR_CLOUD_TYPES_AB: 2 new, 1 old); w 1: the rain's dark foot by the columns' depth, as D293 had it
    pub cloud_kinds: [f32; 4],
    /// D298: the rain map round the eye (Sky::DrawRainMap): xy its first texel's corner (whole texels, the world's x and z over z), z a texel's width (m), w 1: the fog pass reads it (+2: the A/B's mark, NXR_RAIN_MAP_AB; +4: rain cells or the rain set, read along the far shafts)
    pub rain_map: [f32; 4],
    /// x the weather outside a storm; y the rain everywhere (below 0: where the rain clouds are; native_x_renderer_rain_here); z the ground's wetness everywhere (below 0: as the rain left it; native_x_renderer_ground_wet); w the rain's fade over the cloud base (1 under it)
    pub rain_map_b: [f32; 4],
    /// the wetness's step (kRainMapCS): x seconds since the last; y how fast the rain wets (1/s at full rain); z how fast it dries (1/s with no rain); w 1: none kept (start again)
    pub rain_map_c: [f32; 4],
    /// xy the last map's first texel's corner (whole texels); z 1 with a last map to carry the wetness from; w 1 while any rain may fall (the far shafts are marched)
    pub rain_map_d: [f32; 4],
    /// D299: the wind map round the eye (Sky::DrawWindMap): xy its first texel's corner (whole texels, the world's x and z over z), z a texel's width (m), w 1: made, read (+2: the A/B's mark, NXR_WIND_FIELD_AB)
    pub wind_map: [f32; 4],
    /// xy the match's wind's way (where it blows to, the clouds' drift's and the rain's lean's, D300: -(6, 3) unit; world x and z); z its speed (m/s); w how much of the local wind (0: the match's alike everywhere, as before; 1 as derived; native_x_renderer_wind_local); in the wet copy (D470): xyz the world's down in the mesh's frame, w the texture's coordinates a metre of the mesh (D473: a bead's width in texels)
    pub wind_b: [f32; 4],
    /// the gusts carried with the wind: xyz the three sizes' offsets along it, in their own cells (wrapped at 256); in the wet copy (D470): the surface weather's layers, x wet, y frost, z dust, w snow (only the wet one drawn now)
    pub wind_c: [f32; 4],
    /// D301: the fog's glow (Sky::DrawGlow): x how much of the light the fog scatters comes back spread (0: none, the pass as before); y the A/B's mark (NXR_FOG_GLOW_AB: 2 on, 1 off); w the pyramid's last level
    pub glow: [f32; 4],
    /// D301, the pyramid's passes (kGlowPS): x 0 the first downsample, 1 a downsample, 2 an upsample; y the upsample's share of this level; zw the source's share of its texture (the view's)
    pub glow_b: [f32; 4],
    /// D301, likewise: xy the level drawn (texels); zw a texel of the source (0 to 1)
    pub glow_c: [f32; 4],
    /// D302: the snow: x the snow's share of what falls (0 all rain, 1 all snow: from the temperature), y the snow cover set everywhere (below 0: as it fell and melted; native_x_renderer_snow_cover), z 1: the fog pass draws the snow (falling and lying), w the temperature (degrees C)
    pub snow: [f32; 4],
    /// x how fast the cover grows (1/s at the heaviest snowfall), y how fast it melts (1/s), z 1 while any snow may lie in the rain map (its a), w the A/B's mark (NXR_SNOW_AB: 2 on, 1 off)
    pub snow_b: [f32; 4],
    /// D304: the blocker map (Sky::BlockerTarget): xy the lean it is seen along (x, z a metre of fall), z the height the lean is from, w 1: read (+2: the A/B's mark, NXR_BLOCKER_AB)
    pub block_a: [f32; 4],
    /// xy its middle (the leaned world x and z), z a texel's width (m), w its size (texels)
    pub block_b: [f32; 4],
    /// x its lowest height, y its height range (m), w flags: 1 the snow held by the world (D668), 2 the grass speckled (D669)
    pub block_c: [f32; 4],
    /// Extension slot `sky.common_block.3` (96 bytes): a program's own fields, or nothing.
    pub ext_3: [[f32; 4]; 6],
    /// D305: the precipitation's fall (Sky::PrecipClocks): x its clock (s: only counting on, at most 0.025 a pass, wrapped at 3600), y the height the streaks are counted from (the eye's, followed), zw the wind at the eye for the lean (world x, z; the match's of 1), followed over a moment
    pub precip_a: [f32; 4],
    /// x the height the snow's flakes are counted from (the eye's, followed); y D447, D448: the white on the grass now (D428's, 0 to 1); z D446: the particles' clock (s, mod 4096: the drops' rings'), w 1 with the drops' own rings (RainRings); in the lens pass (D451, D452): y 1 with the drops and runs from the lens's textures (+2 D455: the frost as a layer, unbent; +4 D458: the drops sparse and larger; +8 D460: the storm's edges a soft blur; +16 D464: the frost's front and colour as measured), z the frost on the lens (0 to 1, eased), w how much the lens faces the rain
    pub precip_b: [f32; 4],
    /// x D453: 1 with the rain's beads on wet walls (the fog pass; +2 D456: the roads' look from the mask's mips, smoothly; +4 D458: no beads within 1.5 m, on the weapon; +8 D467: more run-off under an opening; +16 D475: none of the run-off or beads where the surface mask's alpha is set: fences, trees, palms, undergrowth; +32 D479: one implementation per effect, the older rain rings off where the AtmosphereKit ones draw; +64 D481: no puddles where the surface mask's alpha marks what is not the ground, vehicles too; +128 D485: where that alpha is a half (the sandbags) only the wet darkening, no puddle, sheen, rings, film or beads); y the lens's runs as it faces level (the lens's pass, D451); z 1: the new fall (0: as before, NXR_SKY_DEFINES=OLD_PRECIP_FALL and the A/B's off turns; +2: the A/B's mark); w the lens's runs' clock (the lens's pass only)
    pub precip_c: [f32; 4],
    /// D495: the snow's shelter map (Sky::DrawSnowShelter): xy its corner (world x and z over a texel's width: texel 0's), z a texel's width (m), w its size (texels; 0: none, not read)
    pub snow_d: [f32; 4],
    /// D495: the shelter map's step (its compute pass only): xy the corner the last map had (texels), z the cover that grew this step on open ground, w the step's seconds (0: the last map not carried over)
    pub snow_e: [f32; 4],
    /// D501: the snow's trail field (SnowTrail, kSnowTrailCS): xy its corner (world x and z over a texel's width: texel 0's), z a texel's width (m), w its size (texels; 0: none or no print in it, not marched)
    pub snow_f: [f32; 4],
    /// D503: the wind fog, read from the ground fog's fluid (ground_w, ground_f0 to f2): x its intensity (the weather's largest term / 5; 0: none), y 1 with it switched on (D302's blowing snow then gives way to it), zw the shift of its billows beyond the fluid's own drift (m, in the billows' turned frame, wrapped at their 8.75 m tile: the real wind's, where the fluid carries the ground fog's)
    pub wind_fog: [f32; 4],
    /// D503: the wind fog's light, the original's Ambient Fog Color x 1.3, exposed as the scene is (rgb); w D658: the aurora's strength (0: none)
    pub wind_fog_b: [f32; 4],
    /// D651: what to add to a cloud's place relative to the eye (world axes, m of the world) for its place relative to the last frame's eye, when it was there: xyz the eye's way since the last frame and the clouds' own drift together; w 1: to be used (0: the clouds' history goes by direction alone)
    pub cloud_move: [f32; 4],
    /// D654: the middle and the high clouds' kinds and where they begin: x the middle layer 0 small heaps in patches to 1 a grey sheet, y the high layer 0 streaks to 1 a thin veil; z the weather map's g and w its r that the middle and the high layer's cover begin at (their covers: layers.x, moon_dir.w)
    pub cloud_high: [f32; 4],
    /// D662: the turn from the world (x east, y up, z north; read as zyx) to the stars' frame (X RA 0h, Y RA 6h, Z the north pole): a unit quaternion (cpp/port/celestial.h)
    pub night_sky: [f32; 4],
    /// D662: xyz the way of the moon's north on the sky; w 1 the night sky from real data, 0 the old one (NXR_SKY_DEFINES=OLD_NIGHT_SKY)
    pub night_moon: [f32; 4],
    /// D662: xyz toward the moon's disc (moon_dir is where the night's light comes from: the same while the moon is up); w the share of the disc that is lit
    pub night_face: [f32; 4],
}

impl SkyConstants {
    /// Its size in bytes (std140).
    pub const SIZE: usize = 7952;

    /// All zero.
    pub const ZERO: Self = Self {
        inv: [[0.0; 4]; 3],
        eye: [0.0; 4],
        to_ndc: [0.0; 4],
        view: [0.0; 4],
        sun_dir: [0.0; 4],
        sun_color: [0.0; 4],
        moon_dir: [0.0; 4],
        moon_color: [0.0; 4],
        moon_light: [0.0; 4],
        fog: [0.0; 4],
        zenith: [0.0; 4],
        horizon: [0.0; 4],
        mid: [0.0; 4],
        cloud: [0.0; 4],
        drift: [0.0; 4],
        last: [[0.0; 4]; 3],
        last_to_ndc: [0.0; 4],
        misc: [0.0; 4],
        eye_world: [0.0; 4],
        fog_a: [0.0; 4],
        fog_b: [0.0; 4],
        flash: [0.0; 4],
        cover_m: [[0.0; 4]; 9],
        rain: [0.0; 4],
        ssr: [0.0; 4],
        bolt: [0.0; 4],
        bolt_box: [0.0; 4],
        bolt_seg: [[0.0; 4]; 144],
        gale: [0.0; 4],
        storm_a: [0.0; 4],
        storm_b: [0.0; 4],
        layers: [0.0; 4],
        storm_c: [0.0; 4],
        ground_w: [0.0; 4],
        surf: [0.0; 4],
        surf_b: [0.0; 4],
        terr_scale: [0.0; 4],
        terr_offset: [0.0; 4],
        terr_uv: [0.0; 4],
        terr: [0.0; 4],
        mass_w: [0.0; 4],
        mass_b: [0.0; 4],
        wake_seg: [[0.0; 4]; 48],
        wake_n: [0.0; 4],
        ext_2: [[0.0; 4]; 194],
        ground_f0: [0.0; 4],
        ground_f1: [0.0; 4],
        ground_f2: [0.0; 4],
        shadow_map: [0.0; 4],
        phys: [0.0; 4],
        frox: [0.0; 4],
        frox_eye: [0.0; 4],
        frox_m: [[0.0; 4]; 3],
        frox_ndc: [0.0; 4],
        frox_jit: [0.0; 4],
        sky_cube: [0.0; 4],
        cloud_light: [0.0; 4],
        cloud_light_b: [0.0; 4],
        cloud_light_c: [0.0; 4],
        cloud_light_d: [0.0; 4],
        rain_cloud: [0.0; 4],
        world_light: [0.0; 4],
        air_a: [0.0; 4],
        air_b: [0.0; 4],
        cloud_deck: [0.0; 4],
        cloud_kinds: [0.0; 4],
        rain_map: [0.0; 4],
        rain_map_b: [0.0; 4],
        rain_map_c: [0.0; 4],
        rain_map_d: [0.0; 4],
        wind_map: [0.0; 4],
        wind_b: [0.0; 4],
        wind_c: [0.0; 4],
        glow: [0.0; 4],
        glow_b: [0.0; 4],
        glow_c: [0.0; 4],
        snow: [0.0; 4],
        snow_b: [0.0; 4],
        block_a: [0.0; 4],
        block_b: [0.0; 4],
        block_c: [0.0; 4],
        ext_3: [[0.0; 4]; 6],
        precip_a: [0.0; 4],
        precip_b: [0.0; 4],
        precip_c: [0.0; 4],
        snow_d: [0.0; 4],
        snow_e: [0.0; 4],
        snow_f: [0.0; 4],
        wind_fog: [0.0; 4],
        wind_fog_b: [0.0; 4],
        cloud_move: [0.0; 4],
        cloud_high: [0.0; 4],
        night_sky: [0.0; 4],
        night_moon: [0.0; 4],
        night_face: [0.0; 4],
    };
}

impl Default for SkyConstants {
    fn default() -> Self {
        Self::ZERO
    }
}

/// The screen-space sun rays' constants (mask, smear and composite passes).
///
/// The GLSL block `SunRaysConstants` (std140, 128 bytes; `spec/blocks/sun_rays_constants.toml`).
#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct SunRaysConstants {
    /// the view in the colour: width, height; the half size textures: width, height
    pub view: [f32; 4],
    /// the view's share of the colour texture (xy); 1 with the world's depth (z); what is shown (w)
    pub color_uv: [f32; 4],
    /// the view's share of the view's depth texture (xy) and of the world's (zw)
    pub depth_uv: [f32; 4],
    /// the sun in the view, 0 to 1 (xy); the strength (z); the view's width over its height (w)
    pub sun: [f32; 4],
    /// a texel's light at most this many times its blue part (x); the light's own disc's radius, a share
    /// of the height, over which little is added (y; 0 none); the sun's glow's radius likewise (z)
    pub mask: [f32; 4],
    /// this pass's share of the way to the sun (x), its fade per tap (y), the longest ray, a share of
    /// the height (z), the whole smear's share of the way (w)
    pub smear: [f32; 4],
    /// the rays' colour (rgb); how much of them shows over what is at the eye (w)
    pub tint: [f32; 4],
    /// D282: the lens's flare: its strength (x; 0 none); D284: the sun's disc's brightness (y; 0 not known)
    pub flare: [f32; 4],
}

impl SunRaysConstants {
    /// Its size in bytes (std140).
    pub const SIZE: usize = 128;

    /// All zero.
    pub const ZERO: Self = Self {
        view: [0.0; 4],
        color_uv: [0.0; 4],
        depth_uv: [0.0; 4],
        sun: [0.0; 4],
        mask: [0.0; 4],
        smear: [0.0; 4],
        tint: [0.0; 4],
        flare: [0.0; 4],
    };
}

impl Default for SunRaysConstants {
    fn default() -> Self {
        Self::ZERO
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use core::mem::{offset_of, size_of};

    #[test]
    fn cloud_mass_constants_layout() {
        assert_eq!(size_of::<CloudMassConstants>(), 112);
        assert_eq!(offset_of!(CloudMassConstants, now), 0);
        assert_eq!(offset_of!(CloudMassConstants, last), 16);
        assert_eq!(offset_of!(CloudMassConstants, wind), 32);
        assert_eq!(offset_of!(CloudMassConstants, map), 48);
        assert_eq!(offset_of!(CloudMassConstants, storm), 64);
        assert_eq!(offset_of!(CloudMassConstants, grid), 80);
        assert_eq!(offset_of!(CloudMassConstants, eye), 96);
    }

    #[test]
    fn particle_constants_layout() {
        assert_eq!(size_of::<ParticleConstants>(), 3968);
        assert_eq!(offset_of!(ParticleConstants, view_proj), 0);
        assert_eq!(offset_of!(ParticleConstants, eye), 64);
        assert_eq!(offset_of!(ParticleConstants, right), 80);
        assert_eq!(offset_of!(ParticleConstants, up), 96);
        assert_eq!(offset_of!(ParticleConstants, sun), 112);
        assert_eq!(offset_of!(ParticleConstants, sun_color), 128);
        assert_eq!(offset_of!(ParticleConstants, ambient), 144);
        assert_eq!(offset_of!(ParticleConstants, fog), 160);
        assert_eq!(offset_of!(ParticleConstants, wind), 176);
        assert_eq!(offset_of!(ParticleConstants, screen), 192);
        assert_eq!(offset_of!(ParticleConstants, screen_uv), 208);
        assert_eq!(offset_of!(ParticleConstants, e_slots), 224);
        assert_eq!(offset_of!(ParticleConstants, e_life), 480);
        assert_eq!(offset_of!(ParticleConstants, e_size), 736);
        assert_eq!(offset_of!(ParticleConstants, e_vel), 992);
        assert_eq!(offset_of!(ParticleConstants, e_force), 1248);
        assert_eq!(offset_of!(ParticleConstants, e_shape), 1504);
        assert_eq!(offset_of!(ParticleConstants, e_grow), 1760);
        assert_eq!(offset_of!(ParticleConstants, e_look), 2016);
        assert_eq!(offset_of!(ParticleConstants, e_spawn), 2272);
        assert_eq!(offset_of!(ParticleConstants, e_spawn2), 2528);
        assert_eq!(offset_of!(ParticleConstants, e_draw), 2784);
        assert_eq!(offset_of!(ParticleConstants, w_block_a), 3040);
        assert_eq!(offset_of!(ParticleConstants, w_block_b), 3056);
        assert_eq!(offset_of!(ParticleConstants, w_block_c), 3072);
        assert_eq!(offset_of!(ParticleConstants, w_terr_scale), 3088);
        assert_eq!(offset_of!(ParticleConstants, w_terr_offset), 3104);
        assert_eq!(offset_of!(ParticleConstants, w_terr_uv), 3120);
        assert_eq!(offset_of!(ParticleConstants, w_terr), 3136);
        assert_eq!(offset_of!(ParticleConstants, w_weather), 3152);
        assert_eq!(offset_of!(ParticleConstants, w_drift), 3168);
        assert_eq!(offset_of!(ParticleConstants, e_bubble), 3184);
        assert_eq!(offset_of!(ParticleConstants, e_fade), 3440);
        assert_eq!(offset_of!(ParticleConstants, e_motion), 3696);
        assert_eq!(offset_of!(ParticleConstants, snow_fog), 3952);
    }

    #[test]
    fn sky_constants_layout() {
        assert_eq!(size_of::<SkyConstants>(), 7952);
        assert_eq!(offset_of!(SkyConstants, inv), 0);
        assert_eq!(offset_of!(SkyConstants, eye), 48);
        assert_eq!(offset_of!(SkyConstants, to_ndc), 64);
        assert_eq!(offset_of!(SkyConstants, view), 80);
        assert_eq!(offset_of!(SkyConstants, sun_dir), 96);
        assert_eq!(offset_of!(SkyConstants, sun_color), 112);
        assert_eq!(offset_of!(SkyConstants, moon_dir), 128);
        assert_eq!(offset_of!(SkyConstants, moon_color), 144);
        assert_eq!(offset_of!(SkyConstants, moon_light), 160);
        assert_eq!(offset_of!(SkyConstants, fog), 176);
        assert_eq!(offset_of!(SkyConstants, zenith), 192);
        assert_eq!(offset_of!(SkyConstants, horizon), 208);
        assert_eq!(offset_of!(SkyConstants, mid), 224);
        assert_eq!(offset_of!(SkyConstants, cloud), 240);
        assert_eq!(offset_of!(SkyConstants, drift), 256);
        assert_eq!(offset_of!(SkyConstants, last), 272);
        assert_eq!(offset_of!(SkyConstants, last_to_ndc), 320);
        assert_eq!(offset_of!(SkyConstants, misc), 336);
        assert_eq!(offset_of!(SkyConstants, eye_world), 352);
        assert_eq!(offset_of!(SkyConstants, fog_a), 368);
        assert_eq!(offset_of!(SkyConstants, fog_b), 384);
        assert_eq!(offset_of!(SkyConstants, flash), 400);
        assert_eq!(offset_of!(SkyConstants, cover_m), 416);
        assert_eq!(offset_of!(SkyConstants, rain), 560);
        assert_eq!(offset_of!(SkyConstants, ssr), 576);
        assert_eq!(offset_of!(SkyConstants, bolt), 592);
        assert_eq!(offset_of!(SkyConstants, bolt_box), 608);
        assert_eq!(offset_of!(SkyConstants, bolt_seg), 624);
        assert_eq!(offset_of!(SkyConstants, gale), 2928);
        assert_eq!(offset_of!(SkyConstants, storm_a), 2944);
        assert_eq!(offset_of!(SkyConstants, storm_b), 2960);
        assert_eq!(offset_of!(SkyConstants, layers), 2976);
        assert_eq!(offset_of!(SkyConstants, storm_c), 2992);
        assert_eq!(offset_of!(SkyConstants, ground_w), 3008);
        assert_eq!(offset_of!(SkyConstants, surf), 3024);
        assert_eq!(offset_of!(SkyConstants, surf_b), 3040);
        assert_eq!(offset_of!(SkyConstants, terr_scale), 3056);
        assert_eq!(offset_of!(SkyConstants, terr_offset), 3072);
        assert_eq!(offset_of!(SkyConstants, terr_uv), 3088);
        assert_eq!(offset_of!(SkyConstants, terr), 3104);
        assert_eq!(offset_of!(SkyConstants, mass_w), 3120);
        assert_eq!(offset_of!(SkyConstants, mass_b), 3136);
        assert_eq!(offset_of!(SkyConstants, wake_seg), 3152);
        assert_eq!(offset_of!(SkyConstants, wake_n), 3920);
        assert_eq!(offset_of!(SkyConstants, ext_2), 3936);
        assert_eq!(offset_of!(SkyConstants, ground_f0), 7040);
        assert_eq!(offset_of!(SkyConstants, ground_f1), 7056);
        assert_eq!(offset_of!(SkyConstants, ground_f2), 7072);
        assert_eq!(offset_of!(SkyConstants, shadow_map), 7088);
        assert_eq!(offset_of!(SkyConstants, phys), 7104);
        assert_eq!(offset_of!(SkyConstants, frox), 7120);
        assert_eq!(offset_of!(SkyConstants, frox_eye), 7136);
        assert_eq!(offset_of!(SkyConstants, frox_m), 7152);
        assert_eq!(offset_of!(SkyConstants, frox_ndc), 7200);
        assert_eq!(offset_of!(SkyConstants, frox_jit), 7216);
        assert_eq!(offset_of!(SkyConstants, sky_cube), 7232);
        assert_eq!(offset_of!(SkyConstants, cloud_light), 7248);
        assert_eq!(offset_of!(SkyConstants, cloud_light_b), 7264);
        assert_eq!(offset_of!(SkyConstants, cloud_light_c), 7280);
        assert_eq!(offset_of!(SkyConstants, cloud_light_d), 7296);
        assert_eq!(offset_of!(SkyConstants, rain_cloud), 7312);
        assert_eq!(offset_of!(SkyConstants, world_light), 7328);
        assert_eq!(offset_of!(SkyConstants, air_a), 7344);
        assert_eq!(offset_of!(SkyConstants, air_b), 7360);
        assert_eq!(offset_of!(SkyConstants, cloud_deck), 7376);
        assert_eq!(offset_of!(SkyConstants, cloud_kinds), 7392);
        assert_eq!(offset_of!(SkyConstants, rain_map), 7408);
        assert_eq!(offset_of!(SkyConstants, rain_map_b), 7424);
        assert_eq!(offset_of!(SkyConstants, rain_map_c), 7440);
        assert_eq!(offset_of!(SkyConstants, rain_map_d), 7456);
        assert_eq!(offset_of!(SkyConstants, wind_map), 7472);
        assert_eq!(offset_of!(SkyConstants, wind_b), 7488);
        assert_eq!(offset_of!(SkyConstants, wind_c), 7504);
        assert_eq!(offset_of!(SkyConstants, glow), 7520);
        assert_eq!(offset_of!(SkyConstants, glow_b), 7536);
        assert_eq!(offset_of!(SkyConstants, glow_c), 7552);
        assert_eq!(offset_of!(SkyConstants, snow), 7568);
        assert_eq!(offset_of!(SkyConstants, snow_b), 7584);
        assert_eq!(offset_of!(SkyConstants, block_a), 7600);
        assert_eq!(offset_of!(SkyConstants, block_b), 7616);
        assert_eq!(offset_of!(SkyConstants, block_c), 7632);
        assert_eq!(offset_of!(SkyConstants, ext_3), 7648);
        assert_eq!(offset_of!(SkyConstants, precip_a), 7744);
        assert_eq!(offset_of!(SkyConstants, precip_b), 7760);
        assert_eq!(offset_of!(SkyConstants, precip_c), 7776);
        assert_eq!(offset_of!(SkyConstants, snow_d), 7792);
        assert_eq!(offset_of!(SkyConstants, snow_e), 7808);
        assert_eq!(offset_of!(SkyConstants, snow_f), 7824);
        assert_eq!(offset_of!(SkyConstants, wind_fog), 7840);
        assert_eq!(offset_of!(SkyConstants, wind_fog_b), 7856);
        assert_eq!(offset_of!(SkyConstants, cloud_move), 7872);
        assert_eq!(offset_of!(SkyConstants, cloud_high), 7888);
        assert_eq!(offset_of!(SkyConstants, night_sky), 7904);
        assert_eq!(offset_of!(SkyConstants, night_moon), 7920);
        assert_eq!(offset_of!(SkyConstants, night_face), 7936);
    }

    #[test]
    fn sun_rays_constants_layout() {
        assert_eq!(size_of::<SunRaysConstants>(), 128);
        assert_eq!(offset_of!(SunRaysConstants, view), 0);
        assert_eq!(offset_of!(SunRaysConstants, color_uv), 16);
        assert_eq!(offset_of!(SunRaysConstants, depth_uv), 32);
        assert_eq!(offset_of!(SunRaysConstants, sun), 48);
        assert_eq!(offset_of!(SunRaysConstants, mask), 64);
        assert_eq!(offset_of!(SunRaysConstants, smear), 80);
        assert_eq!(offset_of!(SunRaysConstants, tint), 96);
        assert_eq!(offset_of!(SunRaysConstants, flare), 112);
    }
}
