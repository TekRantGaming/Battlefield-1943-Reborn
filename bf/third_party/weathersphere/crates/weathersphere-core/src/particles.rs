// SPDX-License-Identifier: LicenseRef-WeatherSphere
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.

//! The weather particles' emitters: their numbers (each a row of the particle block's e_* arrays, spec/blocks/
//! particle_constants.toml) and their spawn rates. The numbers are measured behaviour (AtmosphereKit's
//! docs/runtime.md, one section an effect), written here in metres and seconds.

/// WeatherSphere's notice mark for this module (see NOTICE), kept in the library by `crate::NOTICE_MARKS`.
pub(crate) const NOTICE_MARK: &str = concat!(
    "WeatherSphere ",
    env!("WEATHERSPHERE_NOTICE_ID"),
    " (core::particles) - see NOTICE"
);

/// An emitter's numbers (`#[repr(C)]`): the block's e_life, e_size, e_vel, e_force, e_shape, e_grow, e_look, e_spawn,
/// e_spawn2, e_draw, e_bubble, e_fade and e_motion entries, in that order (see the spec for each value).
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Default)]
pub struct Emitter {
    pub numbers: [[f32; 4]; ROWS],
}

/// An emitter's rows of numbers (D434: e_bubble, e_fade and e_motion after the first ten).
pub const ROWS: usize = 13;

/// Which emitter.
#[repr(i32)]
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Kind {
    /// Drops falling from a roof edge's points to the height under each (AtmosphereKit runtime.md §16).
    RoofDrip = 0,
    /// The splash where they land (§16).
    RoofSplash = 1,
    /// A cloud-to-ground bolt, one a strike (`strikes`): its point the strike, its normal the bolt's way down.
    Bolt = 2,
    /// D434: the rain's streaks in a bubble round the eye that stands in the world (AtmosphereKit rain_fall.streaks).
    RainStreak = 3,
    /// D435: a raindrop's splash crown where it lands (impact_splash.crown).
    RainCrown = 4,
    /// D435: the droplets it throws up (impact_splash.droplets).
    RainDroplet = 5,
    /// D435: the dark wet spot it leaves, lying flat (impact_splash.wet_spots).
    RainSpot = 6,
    /// D435: a raindrop's splash on one of D433's puddles (the puddle splash's droplet sheet).
    PuddleSplash = 7,
    /// D436: drips off the eaves round the eye (runtime.md §16's drips, the eaves found in the blocker map).
    EaveDrip = 8,
    /// D436: their splashes where they land (§16's splashes).
    EaveSplash = 9,
    /// D436: run-off streams where the water leaves a roof (the eaves' hottest spots, a steady run of drops).
    RunoffStream = 10,
    /// D437: the snow's near flakes in the bubble (snow_fall.flakes_near).
    SnowNear = 11,
    /// D437: its far, fine flakes (snow_fall.flakes_far).
    SnowFar = 12,
    /// D437: snow blown along the ground by a strong wind.
    BlowingSnow = 13,
    Sleet = 14,
    /// D467: drips off the top edges of the openings the view shows near the eye (a glassless or broken window, a
    /// bunker's slit, a doorway's top, a hole in a damaged wall) with no overhang over them.
    OpeningDrip = 15,
    /// D496: a snowflake stuck where it landed (the measured stuck snow: 2.25 to 3.75 cm, alpha at most 0.59, 1.5 s).
    SnowStuck = 16,
}

impl Kind {
    /// The kind numbered `k` (the C interface's), or none.
    pub fn from_i32(k: i32) -> Option<Kind> {
        Some(match k {
            0 => Kind::RoofDrip,
            1 => Kind::RoofSplash,
            2 => Kind::Bolt,
            3 => Kind::RainStreak,
            4 => Kind::RainCrown,
            5 => Kind::RainDroplet,
            6 => Kind::RainSpot,
            7 => Kind::PuddleSplash,
            8 => Kind::EaveDrip,
            9 => Kind::EaveSplash,
            10 => Kind::RunoffStream,
            11 => Kind::SnowNear,
            12 => Kind::SnowFar,
            13 => Kind::BlowingSnow,
            14 => Kind::Sleet,
            15 => Kind::OpeningDrip,
            16 => Kind::SnowStuck,
            _ => return None,
        })
    }
}

/// The sprite array's layers (data/particles/weather_sprites.png, 256 x 256 each).
pub mod layer {
    pub const RAIN_DROPS: f32 = 0.0;  // 2 x 2 drops
    pub const SPLASH: f32 = 1.0;      // a 4 x 2 splash flipbook (8 frames)
    pub const RAIN_SPOTS: f32 = 2.0;  // 2 x 2 wet spots
    pub const PUDDLE: f32 = 3.0;      // 2 x 2 droplets: rg a facing, a the mask
    pub const SNOW: f32 = 4.0;        // 2 x 2 flakes
}

/// A roof drip line's drips a metre of line a second, raining fully.
pub const DRIPS_PER_METRE: f32 = 250.0;
/// The share of that while surfaces are only wet.
pub const DRIP_WET_SHARE: f32 = 0.01;
/// D446: where the rain lands, a second a square metre at full rain: the streaks' measured 30000 a second over their
/// 25 m cylinder (as the reference's heavy rain shows it: a splash for every drop, not only for the 600 a second of
/// impact probes within 10 m, which gave a tenth of a crown a square metre at a time).
pub const RAIN_LANDINGS_M2: f32 = 30000.0 / (std::f32::consts::PI * 25.0 * 25.0);
/// D446: how far round the eye the crowns and their droplets are born (m): seen to play's distances; the wet spots
/// and the puddles' splashes within 10 m as before.
pub const SPLASH_RADIUS: f32 = 20.0;
/// D446: the crowns and droplets that many times every streak's landing (RAIN_LANDINGS_M2): the reference's heavy rain
/// ("Splashes on the ground", "Floor") shows some 7 to 10 white specks a square metre at a time; every streak's drop
/// gave 2.3 (15 a second for 0.15 s). (Real heavy rain, 50 mm an hour of 2 mm drops, lands some 3000 a square metre a
/// second: the streaks are a thinned sample of it.)
pub const SPLASH_SHOWN: f32 = 4.0;
/// D454: the crisp splashes' sizes against impact_splash's measured ones (crowns 3 to 12 cm, droplets 0.75 to 1.8
/// cm), one scale for both so they keep their measured relative size.
pub const SPLASH_SCALE: f32 = 0.4;
/// D459: the crown draws its own two to four droplets round it (e_bubble.w 3), born with it at its landing, so the
/// RainDroplet emitter is to be left off with it (its rate 0): one event a landing.
pub const CROWN_OWN_DROPLETS: bool = true;
/// D454: the droplets thrown up a landing (D446's 1.8; the renderer's switch off divides the rate back).
pub const DROPLETS_CRISP: f32 = 4.5;
/// D454: how far round the eye the droplets are born and drawn (m).
pub const DROPLETS_RADIUS: f32 = 8.0;
/// D465: the crisp splashes (crowns, droplets, the puddles' splashes) a quarter larger than D454's SPLASH_SCALE, and
/// their rim fuller and brighter (e_bubble.w's fraction 0.25): a crown reads on a dark deck from standing height.
pub const SPLASH_PRESENCE: f32 = 1.25;
/// D466: the eaves' drips round the eye: within this many metres (twice as many looks for an eave as D436's 20 m).
pub const EAVE_RADIUS: f32 = 12.0;
/// The share of a line's points that drips more (half of its drips start there).
pub const DRIP_HOT_SHARE: f32 = 0.1;

/// The emitter's numbers; `first` and `count` the points it spawns at (the host's point list).
pub fn emitter(kind: Kind, first: u32, count: u32, layer: f32) -> Emitter {
    let (f, n) = (first as f32, count as f32);
    let ten: [[f32; 4]; 10] = match kind {
        Kind::RoofDrip => [
            [2.5, 3.5, 0.6, 1.0],                   // life (s), mass
            [0.0075, 0.0105, 0.06, 0.125],          // size (0.5-0.7 cm x 1.5), alpha
            [0.26, 0.26, 0.0, 0.0],                 // a slight upward start, no spread, no wind
            [9.8, 0.0, 1.0, 14.0],                  // gravity, no drag, curl 1 m/s^2 / mass, top speed
            [1.5, 33.5, 68.5, 12.0],                // streak: 1.5 + saturate(speed / 12) x U(33.5, 68.5) sizes long
            [1.0, 1.0, 0.0, 0.0],                   // no growth, no fades
            [2.0, 2.0, 0.0, layer],                 // a random cell of a 2x2 drop sheet
            [1.0, f, n, DRIP_HOT_SHARE],            // the points, the first tenth hot
            [0.0, 0.0, 1.0, 2.0],                   // dies under its point's landing height; refraction
            [0.0, 0.01, 1.5, 0.0],                  // no cull, 1 cm soft edge, 1.5 sizes wide, unlit
        ],
        Kind::RoofSplash => [
            [0.1, 0.2, 1.0, 1.0],                   // life (s)
            [0.025, 0.10, 1.0, 1.0],                // size (2.5-10 cm)
            [0.0, 0.0, 0.0, 0.0],                   // still
            [0.0, 0.0, 0.0, 0.0],
            [0.0, 0.0, 0.0, 0.0],                   // a billboard
            [0.112, 1.567, 0.0, 0.0],               // grows linearly over its life
            [4.0, 2.0, 7.0, layer],                 // seven frames of a 4x2 flipbook
            [1.0, f, n, 0.0],                       // the splash points
            [0.08, 0.01, 0.0, 0.0],                 // within 8 cm, 1 cm out along the normal; by age; alpha
            [40.0, 0.01, 1.0, 1.0],                 // culled past 40 m, lit
        ],
        Kind::Bolt => [
            [1.925, 2.42, 1.0, 1.0],                // 2.2 x the flash's half (1.75-2.2 s)
            [225.0, 225.0, 125.0, 125.0],           // the card 225 m wide; brightness 125 x the curve cubed
            [0.0, 0.0, 0.0, 0.0],
            [0.0, 0.0, 0.0, 0.0],                   // still
            [3.333_333, 0.0, 0.0, 1e-6],            // 750 m long, along its way down
            [1.0, 1.0, 0.0, 0.0],
            [0.311, 0.439, 0.703, 0.0],             // its colour
            [1.0, f, n, 0.0],                       // the strike's point
            [0.0, 0.0, 0.0, 3.0],                   // by age; a bolt
            [0.0, 1.0, 1.0, 0.0],                   // no cull, 1 m soft edge, thickness 1
        ],
        _ => return weather_emitter(kind, &WeatherNow::default()).0,
    };
    let mut numbers = [[0.0; 4]; ROWS];
    numbers[..10].copy_from_slice(&ten);
    Emitter { numbers }
}

/// The weather the D434 to D437 emitters are set for (each 0 to 1 but the wind).
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct WeatherNow {
    /// The rain falling at the eye.
    pub rain: f32,
    /// The snow falling at the eye.
    pub snow: f32,
    /// How wet the surfaces are (drips run on after the rain at 1% while they are).
    pub wet: f32,
    /// The wind's speed (m/s, its gusts in).
    pub wind_mps: f32,
    /// The quality's scale of the counts and rates (0.2, 0.3, 0.6, 1.0, 1.1 low to highest).
    pub quality: f32,
}

impl Default for WeatherNow {
    fn default() -> Self {
        WeatherNow { rain: 1.0, snow: 1.0, wet: 1.0, wind_mps: 0.0, quality: 1.0 }
    }
}

/// The wind on the 0 to 10 scale of the measured weather (AtmosphereKit runtime.md 13: W = (speed - 0.5) / 1.6).
pub fn wind_scale(speed_mps: f32) -> f32 {
    ((speed_mps - 0.5) / 1.6).max(0.0)
}

/// The measured drift's share of an emitter's full speed: (W / 10)^1.5 (runtime.md 13: rain 18, snow 15 m/s).
pub fn drift_share(speed_mps: f32) -> f32 {
    (wind_scale(speed_mps) / 10.0).powf(1.5)
}

fn hash1(i: i64) -> f32 {
    let mut x = (i as u64).wrapping_mul(0x9e37_79b9_7f4a_7c15) ^ 0x2545_f491_4f6c_dd1d;
    x ^= x >> 31;
    x = x.wrapping_mul(0xbf58_476d_1ce4_e5b9);
    x ^= x >> 29;
    (x >> 40) as f32 / (1u64 << 24) as f32
}

fn value_noise(t: f64) -> f32 {
    let i = t.floor();
    let f = (t - i) as f32;
    let f = f * f * (3.0 - 2.0 * f);
    let (a, b) = (hash1(i as i64), hash1(i as i64 + 1));
    a + (b - a) * f
}

/// The gusts' factor on the wind at `t` seconds (runtime.md 12: speed x (1 + intensity x noise(t x pace)), the noise
/// two octaves of value noise in about -0.6 to 0.8; measured intensity 0.25, pace 0.5).
pub fn gust(t: f64, intensity: f32, pace: f32) -> f32 {
    let p = t * pace.max(0.0) as f64;
    let n = 0.65 * value_noise(p) + 0.35 * value_noise(p * 2.3 + 17.0);
    1.0 + intensity * (n * 1.4 - 0.6)
}

fn mix(a: f32, b: f32, t: f32) -> f32 {
    a + (b - a) * t.clamp(0.0, 1.0)
}

fn smooth(a: f32, b: f32, x: f32) -> f32 {
    let t = ((x - a) / (b - a)).clamp(0.0, 1.0);
    t * t * (3.0 - 2.0 * t)
}

/// The D434 to D437 emitters' numbers for the weather now, the rate the host spawns them at (a second; 0 for the
/// bubbles, which keep their own) and their ring's size (from the quality alone: a change of the weather never
/// changes it). The numbers are AtmosphereKit's measured effects (presets/effects rain_fall, snow_fall,
/// impact_splash; docs/runtime.md 12, 13, 16), their presets' ranges spread over the weather's 0 to 1.
pub fn weather_emitter(kind: Kind, w: &WeatherNow) -> (Emitter, f32, u32) {
    let q = w.quality.clamp(0.1, 1.5);
    let rain = w.rain.clamp(0.0, 1.0);
    let snow = w.snow.clamp(0.0, 1.0);
    let wet = w.wet.clamp(0.0, 1.0);
    let wind = wind_scale(w.wind_mps);
    let mut n = [[0.0f32; 4]; ROWS];
    let (rate, slots): (f32, u32);
    match kind {
        Kind::RainStreak => {
            // 30000 a second of 1.5 to 2.5 s in a 25 m cylinder 15 m high (about 2 a cubic metre) in a box of the
            // same area, 12 m over the eye to 5 m under it; falling 4.2 m/s (light rain) to 8.8 (a thunderstorm),
            // +-15%; 4 mm wide (+-30%), about 25 cm long; opacity 0.35 to 0.6; 18 m/s full drift; faded from 0.5 to
            // 2.5 m; dying on the terrain and under cover.
            let fall = mix(4.2, 8.8, rain);
            let opacity = mix(0.35, 0.6, rain);
            let long = mix(1.0, 1.6, rain);
            n[0] = [0.0, 0.0, 1.0, 1.0];
            n[1] = [0.0028, 0.0052, 0.75 * opacity, opacity];
            n[2] = [fall * 0.85, fall * 1.15, 0.0, 0.0];
            n[4] = [8.0, 40.0 * long, 62.0 * long, 9.0];
            n[5] = [1.0, 1.0, 0.0, 0.0];
            n[6] = [2.0, 2.0, 0.0, layer::RAIN_DROPS];
            n[7] = [2.0, 0.0, 0.0, 0.0];
            // (Drawn 2.5 times its width: the measured 4 mm alone, a fraction of a pixel past a few metres, left the
            // rain all but unseen in the game, run pp_vis.)
            n[9] = [0.0, 0.3, 2.5, 0.85];
            n[10] = [22.0, 12.0, 5.0, 18.0];
            n[11] = [0.5, 2.5, 3.0, 0.0];
            n[12] = [rain, 0.0, 0.0, 0.0];
            rate = 0.0;
            slots = (64000.0 * q) as u32;
        }
        Kind::RainCrown => {
            // A crown where a drop lands within SPLASH_RADIUS (D446: every drop, RAIN_LANDINGS_M2), 3 to 12 cm growing
            // 0.6 to 1.58 times over 0.1 to 0.2 s, alpha 0.26 to 0.55 fading over its life, the 8-frame flipbook.
            let area = std::f32::consts::PI * SPLASH_RADIUS * SPLASH_RADIUS;
            // D454: small, crisp and short-lived (the reference's heavy rain: sharp bright specks and tiny crowns, not
            // the soft 3 to 19 cm blotches before): the measured 3 to 12 cm times SPLASH_SCALE (1.2 to 4.8 cm), growing
            // as measured (0.6 to 1.583 times) over 0.06 to 0.12 s, alpha 0.4 to 0.6 fading over the last 60% (clear
            // water, the owner: "the impact splashes should also maybe have some more transparency?"), drawn
            // hard-edged, its rim catching the light (e_bubble.w 2). (D446's: 0.1 to 0.2 s, 3 to 12 cm, 0.55 to 0.9, grown 0.6 to 1.583.)
            // (D463, the owner: "raindrop impacts on ground still look like they are firing off too fast, and the
            // crowns still look a bit too opaque. They look like speedy fireworks": the measured life again, 0.1 to
            // 0.2 s, the flipbook once over it, and the measured alpha, 0.2 to 0.42 times 1.3.)
            n[0] = [0.1, 0.2, 1.0, 1.0];
            n[1] = [0.03 * SPLASH_SCALE, 0.12 * SPLASH_SCALE, 0.26, 0.55];
            n[5] = [0.6, 1.583, 0.0, 0.6];
            n[6] = [4.0, 2.0, 8.0, layer::SPLASH];
            n[7] = [3.0, SPLASH_RADIUS, 0.0, 0.8];
            // (D446: lit white by the sky, D454 crisp, D459 its own droplets round it (3); its ring where it lands on a
            // puddle. With its own droplets the program leaves RainDroplet's emitter off: CROWN_OWN_DROPLETS.)
            n[10] = [0.175, 0.25, 2.0, 3.0];
            // D465 (the coordinator, of the carrier's deck: the splashes "nearly invisible from standing height"): a
            // quarter larger, a fuller and brighter rim, the measured lives and the clear body kept.
            n[1][0] *= SPLASH_PRESENCE;
            n[1][1] *= SPLASH_PRESENCE;
            n[10][3] += 0.25;
            n[8] = [0.0, 0.04, 0.0, 0.0];
            n[9] = [40.0, 0.02, 1.0, 1.0];
            n[12] = [1.0, 0.0, 0.0, 0.0];
            rate = SPLASH_SHOWN * RAIN_LANDINGS_M2 * area * rain * mix(0.25, 1.0, rain) * q;
            slots = ((SPLASH_SHOWN * RAIN_LANDINGS_M2 * area * 0.2 * 1.25 * q) as u32).max(64);
        }
        Kind::RainDroplet => {
            // Three a landing at 0.6: 0.75 to 1.8 cm, 0.12 to 0.16 s, up at 1.6 m/s +-0.4 in a 50 degree cone,
            // falling back (9.81, at most 10 m/s), stretched along their way, faded over their last 30%.
            n[0] = [0.12, 0.16, 1.0, 1.0];
            n[1] = [0.0075, 0.018, 0.25, 0.75];
            n[2] = [1.2, 2.0, 1.3, 0.0];
            n[3] = [9.81, 0.0, 0.0, 10.0];
            n[4] = [1.5, 2.0, 4.0, 3.0];
            n[5] = [1.0, 1.0, 0.0, 0.3];
            n[6] = [2.0, 2.0, 0.0, layer::RAIN_DROPS];
            n[7] = [3.0, 10.0, 0.0, 0.8];
            n[8] = [0.0, 0.01, 2.0, 0.0];
            n[9] = [40.0, 0.02, 1.0, 1.0];
            n[12] = [1.0, 0.0, 0.0, 0.0];
            n[7][1] = SPLASH_RADIUS;
            n[10][3] = 1.0;  // (D446: lit white by the sky)
            // D454 (the owner, of these: "what are the little particles that move upward from the ground (not the
            // impact splash)? They look like large dust particles", and "I believe maybe they are intended to be the same
            // size. So however small the impact splashes are, they should follow relative scale for that"): water, not
            // motes, at the crowns' scale: the measured 0.75 to 1.8 cm times SPLASH_SCALE (3 to 7.2 mm), thin streaks
            // stretched 2 + 3 to 8 sizes along their way (full at 1 m/s), see-through (alpha 0.4 to 0.6, the rim
            // catching the light), up at only 0.5 to 0.9 m/s in a narrow cone (0.3 m/s aside): 1 to 4 cm high and
            // back down in 0.1 to 0.18 s, gone in 0.08 to 0.12; born and drawn within DROPLETS_RADIUS only (past it a
            // few millimetres are under a pixel, and a pixel's floor drew them as dots); DROPLETS_CRISP a landing,
            // not 1.8 (the reference's ground holds many fine specks for each crown). Hard-edged (e_bubble.w 2).
            n[0] = [0.12, 0.16, 1.0, 1.0];  // (D463: the measured life)
            n[1] = [0.0075 * SPLASH_SCALE, 0.018 * SPLASH_SCALE, 0.26, 0.55];
            n[2] = [0.5, 0.9, 0.3, 0.0];
            n[4] = [2.0, 3.0, 8.0, 1.0];
            n[7][1] = DROPLETS_RADIUS;
            n[9][0] = DROPLETS_RADIUS;
            n[10][3] = 2.0;
            n[1][0] *= SPLASH_PRESENCE;  // (D465)
            n[1][1] *= SPLASH_PRESENCE;
            n[10][3] += 0.25;
            let area = std::f32::consts::PI * DROPLETS_RADIUS * DROPLETS_RADIUS;
            let own = if CROWN_OWN_DROPLETS { 0.0 } else { 1.0 };
            rate = SPLASH_SHOWN * RAIN_LANDINGS_M2 * area * DROPLETS_CRISP * rain * mix(0.25, 1.0, rain) * q * own;
            slots = ((SPLASH_SHOWN * RAIN_LANDINGS_M2 * area * DROPLETS_CRISP * 0.16 * 1.25 * q) as u32).max(64);
            // D459: the crowns draw their own (one event a landing): this emitter left off (its slots kept, so a host
            // may turn it back on at the rate above without `own`, the crowns' times DROPLETS_RADIUS^2 x DROPLETS_CRISP over
            // SPLASH_RADIUS^2).
        }
        Kind::RainSpot => {
            // A dark wet spot lying flat: 5 to 8.75 cm, 0.4 to 1 s, alpha 0.45 x the splashes' amount, fading over its
            // last seventh.
            let amount = mix(0.25, 1.0, rain);
            n[0] = [0.4, 1.0, 1.0, 1.0];
            n[1] = [0.05, 0.0875, 0.3 * amount, 0.45 * amount];
            n[5] = [1.0, 1.0, 0.0, 0.143];
            n[6] = [2.0, 2.0, 0.0, layer::RAIN_SPOTS];
            n[7] = [3.0, 10.0, 1.0, 0.8];
            n[8] = [0.0, 0.02, 0.0, 0.0];
            n[9] = [25.0, 0.0, 1.0, 0.0];
            n[11] = [0.0, 0.0, 0.0, 2.0];
            n[12] = [1.0, 0.0, 0.0, 0.0];
            let area = std::f32::consts::PI * 10.0 * 10.0;  // (D446: every drop, within 10 m)
            rate = RAIN_LANDINGS_M2 * area * rain * amount * q;
            slots = ((RAIN_LANDINGS_M2 * area * 1.0 * 1.25 * q) as u32).max(64);
        }
        Kind::PuddleSplash => {
            // On a puddle the drop throws up a small jet of water: the puddle splash's droplets (their facing in the
            // sheet), 4 to 10 cm, 0.15 to 0.3 s, growing 0.6 to 1.3 times, fading over its second half.
            n[0] = [0.15, 0.3, 1.0, 1.0];
            n[1] = [0.04, 0.1, 0.4, 0.7];
            n[5] = [0.6, 1.3, 0.0, 0.5];
            n[6] = [2.0, 2.0, 0.0, layer::PUDDLE];
            n[7] = [3.0, 10.0, 2.0, 0.9];
            n[8] = [0.0, 0.03, 0.0, 0.0];
            n[9] = [40.0, 0.02, 1.0, 1.0];
            n[11] = [0.0, 0.0, 0.0, 3.0];
            n[12] = [1.0, 0.0, 0.0, 0.0];
            // D446: each leaves its ring where it landed (the ring cells, read by the fog pass on the puddles):
            // impact_splash's ripple rings, measured 8.75 to 17.5 cm across at the end, 0.15 to 0.25 s (the crowns
            // that land on a puddle as well).
            n[10] = [0.175, 0.25, 1.0, 0.0];
            // D454: not a 4 to 10 cm sheet hanging for 0.3 s over the puddle: 1.5 to 3.5 cm for 0.08 to 0.14 s, alpha
            // 0.35 to 0.55, clear water with a crisp rim lit by the scene (e_bubble.w 2). Its ring as before.
            n[0] = [0.08, 0.14, 1.0, 1.0];
            n[1] = [0.015 * SPLASH_PRESENCE, 0.035 * SPLASH_PRESENCE, 0.35, 0.55];  // (D465)
            n[10][3] = 2.25;
            let area = std::f32::consts::PI * 10.0 * 10.0;  // (D446: every drop that lands on a puddle, within 10 m)
            rate = RAIN_LANDINGS_M2 * area * rain * mix(0.35, 1.0, rain) * q;
            slots = ((RAIN_LANDINGS_M2 * area * 0.3 * 1.25 * q) as u32).max(64);
        }
        Kind::EaveDrip => {
            // §16's drips (as RoofDrip's), off eaves within 20 m: lit drops (no copy of the scene to bend here).
            let ten = emitter(Kind::RoofDrip, 0, 0, layer::RAIN_DROPS).numbers;
            n[..10].copy_from_slice(&ten[..10]);
            n[7] = [4.0, 20.0, 0.1, 0.0];
            n[8] = [0.0, 0.0, 1.0, 0.0];
            n[9] = [0.0, 0.01, 1.5, 1.4];
            n[12] = [1.0, 0.0, 0.0, 0.0];
            // D466 (the owner: "do we have the run-offs yet? Those should be on edges of building overhangs, around
            // edges of exposed top cover, or tops of exposed doorways"): D436's were not seen at a hut's eave from 4 m.
            // A spawn found an eave in its 12 looks over a 20 m disc of 0.5 m texels about one time in twenty, so an
            // edge dripped some 2 to 20 a metre a second (the measured 250), each a drop of 6 to 12.5% alpha a pixel or
            // two wide: nothing to see. Now: within EAVE_RADIUS, 24 looks (e_fade.z 1: a fifth of a texel inside the
            // edge, the sea counts as where it lands), at 6000 a second, so a hot spot (a tenth of the edge) runs some
            // 160 a metre a second and the rest a tenth of that; each drawn 3 sizes wide at 0.25 to 0.45 alpha, lit by
            // the sky over it (e_bubble.w 1). (No copy of the scene is drawn for the particles here, so the measured
            // drips' bending of it, which is what shows them at their faint alpha, cannot be had.)
            n[1][2] = 0.25;
            n[1][3] = 0.45;
            n[7][1] = EAVE_RADIUS;
            // (Run eave_true, NXR_DRIP_DEBUG's eight times fatter drips: they came off the hut's eave, but some
            // fifteen in the view: now twice as many, three sizes wide, a 1.5 to 2 cm streak.)
            n[9][2] = 3.0;
            n[10][3] = 1.0;
            n[11][2] = 1.0;
            rate = (rain * 6000.0 + wet * 0.01 * 6000.0) * q;
            slots = ((6000.0 * 3.5 * 1.25 * q) as u32).max(64);
        }
        Kind::EaveSplash => {
            let ten = emitter(Kind::RoofSplash, 0, 0, layer::SPLASH).numbers;
            n[..10].copy_from_slice(&ten[..10]);
            n[6] = [4.0, 2.0, 7.0, layer::SPLASH];
            n[7] = [4.0, EAVE_RADIUS, 0.1, 2.0];  // (D466: where the drips land, as they are found)
            n[8] = [0.0, 0.01, 0.0, 0.0];
            n[11][2] = 1.0;
            n[12] = [1.0, 0.0, 0.0, 0.0];
            rate = (rain * 2000.0 + wet * 0.01 * 2000.0) * q;
            slots = ((2000.0 * 0.2 * 1.25 * q) as u32).max(64);
        }
        Kind::RunoffStream => {
            // Where the water leaves a roof at its hottest spots (3% of the eaves' texels): a steady run of larger
            // drops, close together, so they read as a stream; only while it rains (or a little after).
            n[0] = [2.5, 3.5, 1.0, 1.0];
            n[1] = [0.009, 0.016, 0.18, 0.32];
            n[2] = [-0.6, -0.3, 0.05, 0.0];
            n[3] = [9.8, 0.0, 0.0, 14.0];
            n[4] = [3.0, 20.0, 40.0, 10.0];
            n[5] = [1.0, 1.0, 0.0, 0.0];
            n[6] = [2.0, 2.0, 0.0, layer::RAIN_DROPS];
            n[7] = [4.0, 25.0, 0.03, 1.0];
            n[8] = [0.0, 0.0, 1.0, 0.0];
            n[9] = [0.0, 0.01, 1.2, 1.4];
            n[10][3] = 1.0;  // (D466: lit by the sky, inside the edge, the sea where it lands)
            n[11][2] = 1.0;
            n[12] = [1.0, 0.0, 0.0, 0.0];
            rate = (rain * rain * 3000.0 + wet * 30.0) * q;
            slots = ((3000.0 * 1.0 * 1.25 * q) as u32).max(64);
        }
        Kind::SnowNear => {
            // 1500 a second of 6 to 10 s in a 12 m cylinder: the near, large flakes, 1.5 to 3.6 cm, opacity 0.85 to
            // 0.9; falling 1 m/s (light snow) to 1.6 (a blizzard), +-30%; turbulence 0.6 m/s of 1.5 m swirls,
            // flutter 0.25 m/s at 0.7 Hz; 15 m/s full drift; stretched a little in a gale; faded 0.2 to 1 m.
            let fall = mix(1.0, 1.6, snow);
            n[0] = [0.0, 0.0, 0.8, 1.2];
            n[1] = [0.015, 0.036, 0.85, 0.9];
            n[2] = [fall * 0.7, fall * 1.3, 0.0, 0.0];
            n[3] = [0.0, 0.0, 0.6, 0.0];
            n[4] = [1.0, 0.0, 1.5 * smooth(4.0, 9.0, wind), 8.0];
            n[5] = [1.0, 1.0, 0.0, 0.0];
            n[6] = [2.0, 2.0, 0.0, layer::SNOW];
            n[7] = [2.0, 0.0, 0.0, 0.0];
            // (Drawn 3 times its size across: the measured 1.5 to 3.6 cm alone was all but unseen in the game, run
            // pp_sd, as the rain's.)
            n[9] = [0.0, 0.1, 3.0, 1.0];
            n[10] = [10.6, 10.0, 4.0, 15.0];
            n[11] = [0.2, 1.0, 3.0, 0.0];
            n[12] = [snow, 0.25, 0.7, 1.0 / 1.5];
            rate = 0.0;
            slots = (12000.0 * q) as u32;
        }
        Kind::SnowFar => {
            // 9000 a second of 7 to 11 s in a 25 m cylinder: the far, fine ones (drawn a pixel at least, fainter
            // then); turbulence 0.4 m/s of 4 m swirls; within 1 to 3 m of the eye the near ones only.
            let fall = mix(1.0, 1.6, snow);
            n[0] = [0.0, 0.0, 0.8, 1.2];
            n[1] = [0.015, 0.036, 0.8, 0.9];
            n[2] = [fall * 0.7, fall * 1.3, 0.0, 0.0];
            n[3] = [0.0, 0.0, 0.4, 0.0];
            n[4] = [1.0, 0.0, 1.5 * smooth(4.0, 9.0, wind), 8.0];
            n[5] = [1.0, 1.0, 0.0, 0.0];
            n[6] = [2.0, 2.0, 0.0, layer::SNOW];
            n[7] = [2.0, 0.0, 0.0, 0.0];
            n[9] = [0.0, 0.1, 2.0, 1.0];  // (twice its size across: as the near ones', run pp_sd)
            n[10] = [22.0, 12.0, 5.0, 15.0];
            n[11] = [1.0, 3.0, 3.0, 0.0];
            n[12] = [snow, 0.0, 0.0, 0.25];
            rate = 0.0;
            slots = (60000.0 * q) as u32;
        }
        Kind::BlowingSnow => {
            // Snow lifted off the ground and blown along it in a strong wind (from wind 4, whole by 9 of 10):
            // clumps of 4 to 10 cm within 1.2 m of the ground, 1.5 to 3 s each, at 1.2 times the snow's full drift,
            // swirling (1.5 m/s of 0.8 m swirls), stretched along their way, faint.
            n[0] = [1.5, 3.0, 1.0, 1.0];
            n[1] = [0.04, 0.1, 0.15, 0.35];
            n[2] = [0.1, 0.4, 0.0, 0.0];
            n[3] = [0.0, 0.0, 1.5, 0.0];
            n[4] = [1.0, 2.0, 4.0, 6.0];
            n[5] = [0.8, 1.3, 0.2, 0.3];
            n[6] = [2.0, 2.0, 0.0, layer::SNOW];
            n[7] = [2.0, 1.0, 0.0, 0.0];
            n[9] = [0.0, 0.2, 1.0, 1.0];
            n[10] = [15.0, 1.2, 4.0, 18.0];
            n[11] = [0.5, 2.0, 3.0, 0.0];
            n[12] = [snow * smooth(4.0, 9.0, wind), 0.0, 0.0, 1.25];
            rate = 0.0;
            slots = (6000.0 * q) as u32;
        }
        Kind::Sleet => {
            // AtmosphereKit's sleet_fall (its numbers, no code): wet half-frozen drops, short thick streaks, 16000 a
            // second of 2 to 3.5 s in a 25 m cylinder 15 m high, falling 7 m/s +-25%, 6 mm wide and about 8 cm long,
            // opacity 0.5, 18 m/s full drift, swirling 0.3 m/s of 2 m swirls; dying on the terrain and under cover.
            // Shown where what falls is part rain, part snow (4 x the two shares' product: whole at half and half).
            let sleet = if rain + snow > 1e-4 { 4.0 * rain * snow / (rain + snow) } else { 0.0 };
            n[0] = [0.0, 0.0, 1.0, 1.0];
            n[1] = [0.0045, 0.0075, 0.4, 0.6];
            n[2] = [7.0 * 0.75, 7.0 * 1.25, 0.0, 0.0];
            n[3] = [0.0, 0.0, 0.3, 0.0];
            n[4] = [6.0, 8.0, 12.0, 9.0];
            n[5] = [1.0, 1.0, 0.0, 0.0];
            n[6] = [2.0, 2.0, 0.0, layer::RAIN_DROPS];
            n[7] = [2.0, 0.0, 0.0, 0.0];
            // (Drawn 2.5 times its width, as the rain's, D434.)
            n[9] = [0.0, 0.2, 2.5, 1.0];
            n[10] = [22.0, 12.0, 5.0, 18.0];
            n[11] = [0.5, 2.5, 3.0, 0.0];
            n[12] = [sleet.clamp(0.0, 1.0), 0.0, 0.0, 0.5];
            rate = 0.0;
            slots = (40000.0 * q) as u32;
        }
        Kind::OpeningDrip => {
            // D467 (the owner: "Exposed bunker and building windows without glass (such as when glass is destroyed),
            // the run-offs apply to those if there is no overhang above them. We also would need to apply it to
            // building destruction when edges are exposed."): §16's drips (runtime.md: its lines also lie along door
            // arches), from the top edges of the openings the view shows within 15 m (spawn shape 5, the view's
            // depth): a tenth of the edge's 6 cm spots hot (all of their looks), the rest an eighth; drawn as the
            // eaves' (D466); ending in what they fall on (a sill) as the view shows it, or the ground.
            let ten = emitter(Kind::RoofDrip, 0, 0, layer::RAIN_DROPS).numbers;
            n[..10].copy_from_slice(&ten[..10]);
            n[1][2] = 0.25;
            n[1][3] = 0.45;
            n[7] = [5.0, 15.0, 0.1, 0.0];
            n[8] = [0.0, 0.0, 1.0, 0.0];
            n[9] = [0.0, 0.01, 3.0, 1.4];
            n[10][3] = 1.0;
            n[11][2] = 1.0;
            n[12] = [1.0, 0.0, 0.0, 0.0];
            rate = (rain * 1500.0 + wet * 0.01 * 1500.0) * q;
            slots = ((1500.0 * 3.5 * 1.25 * q) as u32).max(64);
        }
        Kind::SnowStuck => {
            // D496 (the owner, 13 Dec 2026: "stuck flakes (2.25-3.75 cm, 1.5 s)"; weather-spec-package.md, Stuck
            // snow): a flake where the snow lands within 10 m, lying flat on what faces up, 2.25 to 3.75 cm, alpha 0.4
            // to 0.59, for 1.5 s, fading in over its first tenth and out over its last third; as many as the near
            // flakes land (1500 a second over their 12 m cylinder), by the snow.
            n[0] = [1.5, 1.5, 1.0, 1.0];
            n[1] = [0.0225, 0.0375, 0.4, 0.59];
            n[5] = [1.0, 1.0, 0.1, 0.33];
            n[6] = [2.0, 2.0, 0.0, layer::SNOW];
            n[7] = [3.0, 10.0, 0.0, 0.5];
            n[8] = [0.0, 0.01, 0.0, 0.0];
            n[9] = [25.0, 0.0, 1.0, 1.0];
            n[11] = [0.0, 0.0, 0.0, 1.0];
            n[12] = [1.0, 0.0, 0.0, 0.0];
            let landing = 1500.0 / (std::f32::consts::PI * 12.0 * 12.0);
            let area = std::f32::consts::PI * 10.0 * 10.0;
            rate = landing * area * snow * q;
            slots = ((landing * area * 1.5 * 1.25 * q) as u32).max(64);
        }
        _ => return (emitter(kind, 0, 0, 0.0), 0.0, 64),
    }
    (Emitter { numbers: n }, rate.max(0.0), slots.max(64))
}

/// A drip line's drips a second: `length_m` of line, the rain (0 to 1), the surfaces' wetness (0 to 1), a flat
/// rate added (0 by default), the quality's scale (0.2, 0.3, 0.6, 1.0, 1.1 low to highest).
pub fn drip_rate(length_m: f32, raining: f32, wet: f32, constant: f32, quality: f32) -> f32 {
    let r = DRIPS_PER_METRE * length_m.max(0.0);
    ((raining.clamp(0.0, 1.0) * r + wet.clamp(0.0, 1.0) * DRIP_WET_SHARE * r + constant.max(0.0)) * quality).max(0.0)
}

/// The splashes a second for a line: its drip rate times the share of its points that found a splash place.
pub fn splash_rate(drip_rate: f32, splash_points: u32, points: u32) -> f32 {
    if points == 0 { 0.0 } else { drip_rate * splash_points as f32 / points as f32 }
}

/// How many to spawn this step at `rate` a second, the fraction carried to the next step in `carry`.
pub fn spawn_count(rate: f32, dt: f32, carry: &mut f32) -> u32 {
    let want = (rate * dt).max(0.0) + *carry;
    let n = want.floor();
    *carry = want - n;
    n as u32
}

/// An emitter's ring size: its rate times its longest life, with room to spare.
pub fn slots_for(rate: f32, longest_life: f32) -> u32 {
    ((rate * longest_life * 1.25).ceil() as u32).max(64)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn drip_rates() {
        assert_eq!(drip_rate(2.0, 1.0, 0.0, 0.0, 1.0), 500.0);
        assert!((drip_rate(2.0, 0.0, 1.0, 0.0, 1.0) - 5.0).abs() < 1e-4);
        assert_eq!(drip_rate(2.0, 0.0, 0.0, 0.0, 1.0), 0.0);
        assert!((drip_rate(1.0, 1.0, 0.0, 0.0, 0.2) - 50.0).abs() < 1e-3);
        assert_eq!(splash_rate(100.0, 3, 4), 75.0);
    }

    #[test]
    fn spawns_carry_fractions() {
        let mut carry = 0.0;
        let total: u32 = (0..60).map(|_| spawn_count(10.0, 1.0 / 60.0, &mut carry)).sum();
        assert!((9..=10).contains(&total));
    }

    #[test]
    fn emitters_point_at_their_points() {
        let e = emitter(Kind::RoofDrip, 5, 190, 0.0);
        assert_eq!(e.numbers[7], [1.0, 5.0, 190.0, 0.1]);
        assert_eq!(emitter(Kind::RoofSplash, 0, 10, 1.0).numbers[6], [4.0, 2.0, 7.0, 1.0]);
    }

    #[test]
    fn weather_emitters() {
        let w = WeatherNow { rain: 1.0, snow: 0.0, wet: 1.0, wind_mps: 16.5, quality: 1.0 };
        let (e, rate, slots) = weather_emitter(Kind::RainStreak, &w);
        assert_eq!(e.numbers[7][0], 2.0);
        assert_eq!(rate, 0.0);
        assert_eq!(slots, 64000);
        // A change of the weather keeps the ring's size.
        let w2 = WeatherNow { rain: 0.2, ..w };
        assert_eq!(weather_emitter(Kind::RainStreak, &w2).2, slots);
        assert_eq!(weather_emitter(Kind::RainCrown, &w2).2, weather_emitter(Kind::RainCrown, &w).2);
        assert!(weather_emitter(Kind::RainCrown, &w).1 > 500.0);
        assert!((drift_share(16.5) - 1.0).abs() < 1e-4);
        assert_eq!(drift_share(0.3), 0.0);
        for k in 0..20 {
            let g = gust(k as f64 * 0.37, 0.25, 0.5);
            assert!((0.84..=1.21).contains(&g), "{g}");
        }
        assert_eq!(Kind::from_i32(13), Some(Kind::BlowingSnow));
        assert_eq!(Kind::from_i32(14), Some(Kind::Sleet));
        assert_eq!(Kind::from_i32(15), Some(Kind::OpeningDrip));
        assert_eq!(Kind::from_i32(16), Some(Kind::SnowStuck));
        let snowy = WeatherNow { rain: 0.0, snow: 1.0, wet: 0.0, wind_mps: 3.0, quality: 1.0 };
        let (stuck, stuck_rate, _) = weather_emitter(Kind::SnowStuck, &snowy);
        assert_eq!((stuck.numbers[0][0], stuck.numbers[1][1], stuck.numbers[7][0]), (1.5, 0.0375, 3.0));
        assert!(stuck_rate > 1000.0);
        // D465 to D467: the splashes' presence, the eaves seen, the openings' drips.
        let crown = weather_emitter(Kind::RainCrown, &w).0;
        assert!((crown.numbers[10][3] - 3.25).abs() < 1e-6 && (crown.numbers[1][1] - 0.12 * SPLASH_SCALE * SPLASH_PRESENCE).abs() < 1e-6);
        let (eave, eave_rate, _) = weather_emitter(Kind::EaveDrip, &w);
        assert_eq!((eave.numbers[7][1], eave.numbers[11][2], eave.numbers[10][3]), (EAVE_RADIUS, 1.0, 1.0));
        assert!(eave_rate > 2900.0);
        let (open, open_rate, _) = weather_emitter(Kind::OpeningDrip, &w);
        assert_eq!(open.numbers[7][0], 5.0);
        assert!(open_rate > 1400.0);
        assert_eq!(emitter(Kind::Bolt, 0, 1, 0.0).numbers[10], [0.0; 4]);
    }
}
