// SPDX-License-Identifier: LicenseRef-WeatherSphere
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.

//! The sky's CPU maths (the layout plan's step 6, ported from the renderer's sky.cpp operation for operation, so every
//! float is the same):
//!
//! - the physical sky on the CPU (D277, D288: the GLSL `phys_sky` and `ps_to_sun` again, for the palette): [`phys_sky`],
//!   [`phys_to_sun`], and the palette from it or from the sky table's column read back ([`phys_palette`]);
//! - the time of day's light for the game's own lighting ([`sky_light_at`]), and the same under the clouds as they are
//!   drawn (D295: [`world_light`], [`sky_light_under_clouds`], [`follow`]);
//! - the cover's curves: the amount the clouds have for a cover set (D294: [`cover_amount`]) and the cloud types'
//!   cumulus and deck (D297: [`cloud_cover`]);
//! - sRGB to linear and back ([`to_linear`], [`to_srgb`]).
//!
//! The D-numbers are the renderer's decisions (Battlefield 1943 Reborn's native-x-renderer docs/decisions.md).

// The C++'s literals and expressions are kept as written (3.14159265f, -1.0 * 3.14159265358979: the same floats need
// the same constants), and its loops index several arrays at the same place.
#![allow(
    clippy::approx_constant,
    clippy::excessive_precision,
    clippy::neg_multiply,
    clippy::needless_range_loop
)]

/// WeatherSphere's notice mark for this module (see NOTICE), kept in the library by `crate::NOTICE_MARKS`.
pub(crate) const NOTICE_MARK: &str = concat!(
    "WeatherSphere ",
    env!("WEATHERSPHERE_NOTICE_ID"),
    " (core::sky) - see NOTICE"
);

use crate::cpp;
use crate::maths::{lerp, smooth};

/// sRGB to linear light.
pub fn to_linear(c: f32) -> f32 {
    if c <= 0.04045 {
        c / 12.92
    } else {
        ((c + 0.055) / 1.055).powf(2.4)
    }
}

/// Linear light to sRGB.
pub fn to_srgb(c: f32) -> f32 {
    if c <= 0.003_130_8 {
        c * 12.92
    } else {
        1.055 * c.powf(1.0 / 2.4) - 0.055
    }
}

/// An RGB colour.
#[derive(Debug, Clone, Copy, PartialEq)]
struct Rgb {
    r: f32,
    g: f32,
    b: f32,
}

const fn rgb(r: f32, g: f32, b: f32) -> Rgb {
    Rgb { r, g, b }
}

fn mix(a: Rgb, b: Rgb, t: f32) -> Rgb {
    rgb(lerp(a.r, b.r, t), lerp(a.g, b.g, t), lerp(a.b, b.b, t))
}

// ---- the physical sky (D277)

/// A vector of doubles (the physical sky's sums are in doubles).
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Default)]
pub struct V3 {
    pub x: f64,
    pub y: f64,
    pub z: f64,
}

const fn v3(x: f64, y: f64, z: f64) -> V3 {
    V3 { x, y, z }
}

impl std::ops::Add for V3 {
    type Output = V3;
    fn add(self, b: V3) -> V3 {
        v3(self.x + b.x, self.y + b.y, self.z + b.z)
    }
}

impl std::ops::Mul<f64> for V3 {
    type Output = V3;
    fn mul(self, s: f64) -> V3 {
        v3(self.x * s, self.y * s, self.z * s)
    }
}

impl std::ops::Mul for V3 {
    type Output = V3;
    fn mul(self, b: V3) -> V3 {
        v3(self.x * b.x, self.y * b.y, self.z * b.z)
    }
}

fn dot(a: V3, b: V3) -> f64 {
    a.x * b.x + a.y * b.y + a.z * b.z
}

fn exp3(a: V3) -> V3 {
    v3(a.x.exp(), a.y.exp(), a.z.exp())
}

/// The ground's radius and the top of the air's (metres).
pub const RG: f64 = 6_360_000.0;
pub const RT: f64 = 6_460_000.0;

/// Where a ray from `o` along `d` meets the sphere of radius `r` round the planet's middle: its two distances (into
/// `t0`, `t1`), false (and both left as they were) if it misses.
fn sphere(o: V3, d: V3, r: f64, t0: &mut f64, t1: &mut f64) -> bool {
    let b = dot(o, d);
    let c = dot(o, o) - r * r;
    let h = b * b - c;
    if h < 0.0 {
        return false;
    }
    let s = h.sqrt();
    *t0 = -b - s;
    *t1 = -b + s;
    true
}

/// The air's three densities at height `h` over the ground: the molecules (8 km scale height), the haze (1.2 km) and
/// the ozone (a tent round 25 km).
fn air(h: f64) -> V3 {
    v3(
        (-h / 8000.0).exp(),
        (-h / 1200.0).exp(),
        cpp::max(0.0, 1.0 - (h - 25_000.0).abs() / 15_000.0),
    )
}

fn extinction(a: V3, haze: f64) -> V3 {
    v3(5.802e-6, 13.558e-6, 33.1e-6) * a.x
        + v3(8.396e-6, 8.396e-6, 8.396e-6) * (a.y * haze)
        + v3(0.650e-6, 1.881e-6, 0.085e-6) * a.z
}

/// The sun's light let through from `p` along `s` to the top of the air (0 if the ground hides it), its optical depth
/// times `deep`, summed in `steps` (D288: 64 for the sun's own colour, 6 inside the sky's march).
pub fn phys_to_sun(p: V3, s: V3, haze: f64, deep: f64, steps: i32) -> V3 {
    let mut t0 = 0.0f64;
    let mut t1 = 0.0f64;
    if sphere(p, s, RG, &mut t0, &mut t1) && t0 > 0.0 {
        return v3(0.0, 0.0, 0.0);
    }
    sphere(p, s, RT, &mut t0, &mut t1);
    let dt = t1 / f64::from(steps);
    let mut od = v3(0.0, 0.0, 0.0);
    for i in 0..steps {
        let q = p + s * ((f64::from(i) + 0.5) * dt);
        od = od + extinction(air(dot(q, q).sqrt() - RG), haze) * dt;
    }
    exp3(od * -deep)
}

/// The sky's light along `rd` (unit) with the sun along `s`, from an eye `eye_up` metres over the sea (at least 2, plus
/// 20): single scattering in 16 steps (squared spacing), a little of the light scattered more than once, then the
/// shoulder the GLSL gives it. Linear light.
pub fn phys_sky(rd: V3, s: V3, haze: f64, deep: f64, eye_up: f64) -> V3 {
    let o = v3(0.0, RG + cpp::max(eye_up, 2.0) + 20.0, 0.0);
    let mut t0 = 0.0f64;
    let mut len = 0.0f64;
    sphere(o, rd, RT, &mut t0, &mut len);
    let mu = dot(rd, s);
    let ph_r = 0.0596831 * (1.0 + mu * mu);
    let g = 0.8f64;
    let g2 = g * g;
    let ph_m = 0.1193662 * (1.0 - g2) * (1.0 + mu * mu)
        / ((2.0 + g2) * (1.0 + g2 - 2.0 * g * mu).powf(1.5));
    let mut light = v3(0.0, 0.0, 0.0);
    let mut through = v3(1.0, 1.0, 1.0);
    let mut from = 0.0f64;
    for i in 0..16 {
        let f = f64::from(i + 1) / 16.0;
        let to = len * f * f;
        let dt = to - from;
        let p = o + rd * (0.5 * (from + to));
        let a = air(dot(p, p).sqrt() - RG);
        let sr = v3(5.802e-6, 13.558e-6, 33.1e-6) * a.x;
        let sm = v3(3.996e-6, 3.996e-6, 3.996e-6) * (a.y * haze);
        let sun = phys_to_sun(p, s, haze, deep, 6);
        let in_s = (sr * ph_r + sm * ph_m) * sun
            + (sr + sm) * (0.02 * (0.25 + 0.75 * (sun.x + sun.y + sun.z) / 3.0));
        light = light + through * in_s * dt;
        through = through * exp3(extinction(a, haze) * -dt);
        from = to;
    }
    let shoulder = |v: f64| v * 26.0 / (1.0 + 0.7 * v * 26.0) * 1.15;
    v3(shoulder(light.x), shoulder(light.y), shoulder(light.z))
}

/// The palette from the physical sky (D277): the sky's four colours a quarter turn round from the sun at 70, 22, 6 and
/// 1.5 degrees up, and the sun's own colour through the air (its brightest part 1), all sRGB.
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Default)]
pub struct PhysPalette {
    pub zenith: [f32; 3],
    pub mid: [f32; 3],
    pub horizon: [f32; 3],
    pub fog: [f32; 3],
    pub sun: [f32; 3],
}

/// The physical sky's palette for the sun along `to_sun` (unit), the haze (`phys.y`) and the air's depth toward a low
/// sun (`phys.w`). The four sky colours from `side` when given (D288: the sky table's column a quarter turn from the
/// sun, read back: 128 rows up the square root of the height's sine, linear light), else marched here; the sun's colour
/// through the air in `sun_steps` (D288: 64; 6 as before with OLD_AIR), the sun no lower than a degree under the
/// horizon.
pub fn phys_palette(
    to_sun: [f32; 3],
    haze: f32,
    deep: f32,
    side: Option<&[[f32; 3]; 128]>,
    sun_steps: i32,
) -> PhysPalette {
    let s = v3(
        f64::from(to_sun[0]),
        f64::from(to_sun[1]),
        f64::from(to_sun[2]),
    );
    let flat = f64::from(to_sun[0]).hypot(f64::from(to_sun[2]));
    let sx = if flat > 1e-6 {
        f64::from(to_sun[0]) / flat
    } else {
        1.0
    };
    let sz = if flat > 1e-6 {
        f64::from(to_sun[2]) / flat
    } else {
        0.0
    };
    let eye_up = 20.0f64;
    let (hz, dp) = (f64::from(haze), f64::from(deep));
    let at = |degrees: f64| -> [f32; 3] {
        let e = degrees * 3.14159265358979 / 180.0;
        let c = phys_sky(v3(-sz * e.cos(), e.sin(), sx * e.cos()), s, hz, dp, eye_up);
        [
            to_srgb(c.x as f32),
            to_srgb(c.y as f32),
            to_srgb(c.z as f32),
        ]
    };
    let mut out = PhysPalette::default();
    if let Some(side) = side {
        let read = |degrees: f64| -> [f32; 3] {
            let row = (degrees * 3.14159265358979 / 180.0).sin().sqrt() * 127.0;
            let i = cpp::clamp(cpp::trunc_i32_f64(row), 0, 126) as usize;
            let f = cpp::clamp((row - i as f64) as f32, 0.0, 1.0);
            let a = &side[i];
            let b = &side[i + 1];
            [
                to_srgb(lerp(a[0], b[0], f)),
                to_srgb(lerp(a[1], b[1], f)),
                to_srgb(lerp(a[2], b[2], f)),
            ]
        };
        out.zenith = read(70.0);
        out.mid = read(22.0);
        out.horizon = read(6.0);
        out.fog = read(1.5);
    } else {
        out.zenith = at(70.0);
        out.mid = at(22.0);
        out.horizon = at(6.0);
        out.fog = at(1.5);
    }
    let low = (-1.0f64 * 3.14159265358979 / 180.0).sin();
    let mut sc = s;
    if sc.y < low {
        let c = (1.0 - low * low).sqrt();
        sc = v3(sx * c, low, sz * c);
    }
    let t = phys_to_sun(v3(0.0, RG + 30.0, 0.0), sc, hz, dp, sun_steps);
    // std::max({t.x, t.y, t.z, 1e-6}): the first largest.
    let mut most = t.x;
    for v in [t.y, t.z, 1e-6] {
        if most < v {
            most = v;
        }
    }
    out.sun = [
        to_srgb((t.x / most) as f32),
        to_srgb((t.y / most) as f32),
        to_srgb((t.z / most) as f32),
    ];
    out
}

// ---- the game's own light by the time of day

/// The light the game's own lighting takes (`#[repr(C)]`: the renderer's `SkyLight`, field for field).
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct SkyLight {
    /// The sun's (key) light, the sky's light and the ground's (their mean).
    pub key: [f32; 3],
    pub sky: [f32; 3],
    pub ground: [f32; 3],
    /// What the game's own painted sky is multiplied by (dimmer and warmer at dusk than `sky`).
    pub painted: [f32; 3],
    /// The sun's elevation, degrees (under 0 the sun is down).
    pub sun_elevation: f32,
    /// Degrees the sun has gone round since noon.
    pub sun_turn: f32,
    /// D295: the sea's light as the game lights it, 0 to 1; below 0: the key's luminance.
    pub sea: f32,
}

impl Default for SkyLight {
    fn default() -> Self {
        Self {
            key: [0.0; 3],
            sky: [0.0; 3],
            ground: [0.0; 3],
            painted: [0.0; 3],
            sun_elevation: 0.0,
            sun_turn: 0.0,
            sea: -1.0,
        }
    }
}

/// The time of day's light at `hour_in` (any hour; wrapped into 0 to 24) under `weather` (0 to 1): the sun's elevation
/// as the sky's (70 degrees at noon), its colour warming toward dusk, the sky's light, a film's moonlight at night;
/// under the weather the sun's light goes (a quarter is left) and the sky's turns grey and dimmer.
pub fn sky_light_at(hour_in: f64, weather: f32) -> SkyLight {
    let hour = ((hour_in % 24.0 + 24.0) % 24.0) as f32;
    let el = 70.0 * (3.14159265f32 * (hour - 6.0) / 12.0).sin();
    let day = smooth(-14.0, 6.0, el);
    let direct = smooth(-3.0, 6.0, el);
    let ext = lerp(0.5, 1.0, smooth(0.0, 15.0, el));
    let warm = (1.0 - smooth(4.0, 28.0, el)) * smooth(-9.0, 0.0, el);
    let night = 1.0 - day;
    let noon = rgb(1.0, 0.96, 0.9);
    let moon = rgb(0.62, 0.75, 1.0);
    let sun = mix(noon, rgb(1.0, 0.42, 0.14), warm * 0.9);
    let mid_day = rgb(0.4, 0.54, 0.8);
    let mid = mix(
        mix(mid_day, rgb(0.55, 0.40, 0.55), warm * 0.3 * day),
        rgb(0.03, 0.05, 0.12),
        night,
    );
    let moon_up = smooth(0.0, 0.2, (-el * 3.14159265f32 / 180.0).sin());
    // The moon's light on the ground against the sun's at noon: far more than the real 1 in 400,000, as a film's night.
    let moonlight = 0.07 * night * moon_up;
    let mut out = SkyLight {
        sun_elevation: el,
        sun_turn: 15.0 * (hour - 12.0),
        ..SkyLight::default()
    };
    let key = [sun.r / noon.r, sun.g / noon.g, sun.b / noon.b];
    let m = [moon.r, moon.g, moon.b];
    let sky = [mid.r / mid_day.r, mid.g / mid_day.g, mid.b / mid_day.b];
    for i in 0..3 {
        out.key[i] = key[i] * direct * ext + m[i] * moonlight;
        out.sky[i] = sky[i];
        out.ground[i] = 0.5 * (out.key[i] + out.sky[i]);
    }
    // The painted sky is a picture of a blue afternoon: at dusk it is dimmed and pushed toward the sunset's colours.
    let dusk = [1.0f32, 0.6, 0.45];
    for i in 0..3 {
        out.painted[i] = lerp(out.sky[i], dusk[i], warm * 0.6) * lerp(1.0, 0.6, warm);
    }
    let w = cpp::clamp(weather, 0.0, 1.0);
    if w > 0.0 {
        let sky_grey = (out.sky[0] + out.sky[1] + out.sky[2]) / 3.0;
        let painted_grey = (out.painted[0] + out.painted[1] + out.painted[2]) / 3.0;
        for i in 0..3 {
            out.key[i] *= 1.0 - 0.75 * w;
            out.sky[i] = lerp(out.sky[i], sky_grey, 0.6 * w) * (1.0 - 0.3 * w);
            out.painted[i] = lerp(out.painted[i], painted_grey * 0.9, 0.7 * w) * (1.0 - 0.35 * w);
            out.ground[i] = 0.5 * (out.key[i] + out.sky[i]);
        }
    }
    out
}

/// D295's tuning (NXR_WORLD_LIGHT in the renderer): the sun's light left under a whole overcast, and the share let
/// through from which it begins to come back and at which it is whole again.
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct WorldTune {
    pub least: f32,
    pub from: f32,
    pub to: f32,
}

impl Default for WorldTune {
    fn default() -> Self {
        Self {
            least: 0.15,
            from: 0.03,
            to: 0.30,
        }
    }
}

/// The world's light under the clouds (D295; `#[repr(C)]`: the renderer's `WorldLight`).
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct WorldLight {
    /// Whether any of it is known (else the light is as before).
    pub on: bool,
    /// The sun's light the clouds leave the world (1 clear).
    pub key: f32,
    /// The share of the sky's light that is the clouds' (0 clear).
    pub cloudy: f32,
    /// The sky's light against a clear sky's.
    pub sky: [f32; 3],
}

impl Default for WorldLight {
    fn default() -> Self {
        Self {
            on: false,
            key: 1.0,
            cloudy: 0.0,
            sky: [1.0; 3],
        }
    }
}

/// D295: the world's light from what the sky as drawn lets through: `sun` the share of the direct light the clouds let
/// through round the eye along the light, `open` the share of the sky open overhead, `sun_elevation` degrees (none of
/// it at night), and when `sky` is given (read lately) the sky's own light against a clear sky's.
pub fn world_light(
    sun: f32,
    open: f32,
    sun_elevation: f32,
    tune: &WorldTune,
    sky: Option<[f32; 3]>,
) -> WorldLight {
    let mut w = WorldLight::default();
    let day = smooth(-3.0, 6.0, sun_elevation);
    w.on = true;
    w.key = lerp(
        1.0,
        lerp(tune.least, 1.0, smooth(tune.from, tune.to, sun)),
        day,
    );
    w.cloudy = cpp::clamp(1.0 - open, 0.0, 1.0) * day;
    if let Some(sky) = sky {
        for c in 0..3 {
            w.sky[c] = lerp(1.0, sky[c], w.cloudy);
        }
    }
    w
}

/// D295: `sky_light_at(hour, weather)` (given as `out`) under the clouds as they are drawn (`w`): the darker of the
/// weather's own dimming and the clouds', blended in over 0.08 of the sun's light; with `w` off, `out` as it is.
pub fn sky_light_under_clouds(out: SkyLight, hour: f64, weather: f32, w: &WorldLight) -> SkyLight {
    let mut out = out;
    if !w.on {
        return out;
    }
    let clear = sky_light_at(hour, 0.0);
    let left = 1.0 - 0.75 * cpp::clamp(weather, 0.0, 1.0);
    let t = smooth(0.0, 0.08, left - w.key);
    let lum = |c: &[f32; 3]| 0.2126 * c[0] + 0.7152 * c[1] + 0.0722 * c[2];
    let sea_was = cpp::clamp(lum(&out.key), 0.0, 1.0);
    // (The sea as the game lights it takes one factor for all its light: the sun's share and the sky's.)
    let sea_now =
        cpp::clamp(lum(&clear.key), 0.0, 1.0) * (0.55 * w.key + 0.45 * cpp::min(lum(&w.sky), 1.5));
    for c in 0..3 {
        out.key[c] = lerp(out.key[c], clear.key[c] * w.key, t);
        out.sky[c] = lerp(out.sky[c], clear.sky[c] * w.sky[c], t);
        out.ground[c] = 0.5 * (out.key[c] + out.sky[c]);
    }
    out.sea = cpp::clamp(lerp(sea_was, sea_now, t), 0.0, 1.0);
    out
}

/// Follows `to` from `was` over about a second and a half (`dt` seconds since the last, at most 1 counted); the first
/// read taken whole; a `to` that is not finite leaves `was`.
pub fn follow(was: f32, to: f32, dt: f64, first: bool) -> f32 {
    if !to.is_finite() {
        return was;
    }
    if first {
        to
    } else {
        was + (to - was) * (1.0 - (-cpp::clamp(dt, 0.0, 1.0) / 1.5).exp()) as f32
    }
}

// ---- the cover

/// D294: the amount of cloud the clouds' shader draws for a cover set (its `cover_amount`): less through the middle of
/// the setting, so the share of the sky seen as cloud follows the setting.
pub fn cover_amount(set: f32) -> f32 {
    let t = cpp::clamp((set - 0.3) / 0.45, 0.0, 1.0);
    let b = t * (1.0 - t);
    cpp::clamp(set - 0.12 * 16.0 * b * b, 0.0, 1.0)
}

/// D297: the cloud types' covers for a cover set.
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Default)]
pub struct CloudCover {
    /// The cumulus's share of the cover set.
    pub cumulus: f32,
    /// The broken deck's cover (0 to 1).
    pub deck: f32,
    /// The cumulus's cover as drawn (`cloud.x`): closed in toward a whole cover by the weather outside a storm.
    pub cover: f32,
}

/// D297: from 55% of the cover set the cumulus hand their cover over to a broken deck of their own (the cumulus back to
/// the 30% look by 80%, the deck from none at 55% to closed at 95%); `deck_set` 0 to 1 sets the deck's cover instead
/// (below 0 or not a number: none set). `old_types`: as before D297 (no deck). The weather outside a storm (`outside`,
/// 0 to 1) closes the cumulus in toward a whole cover.
pub fn cloud_cover(cover_set: f32, outside: f32, deck_set: f32, old_types: bool) -> CloudCover {
    let mut cumulus = cover_set;
    let mut deck = 0.0f32;
    if !old_types {
        cumulus = lerp(cover_set, 0.3, smooth(0.55, 0.8, cover_set));
        deck = cpp::clamp((cover_set - 0.55) / 0.4, 0.0, 1.0).sqrt();
        if deck_set.is_finite() && deck_set >= 0.0 {
            deck = cpp::min(deck_set, 1.0);
        }
    }
    CloudCover {
        cumulus,
        deck,
        cover: cpp::clamp(lerp(cumulus, 1.0, 0.85 * outside), 0.0, 1.0),
    }
}

// ---- D654: the cloud layers by the weather

/// The weather a set of cloud layers is for (`cloud_layers`): which clouds stand at which height.
pub const CLOUDS_FAIR: i32 = 0;
/// Rain and the thunderstorm: an overcast, then rain cloud in a thick low sheet, then thunderheads under their anvil.
pub const CLOUDS_RAIN: i32 = 1;
/// The hurricane: the rain's overcast, then broken low cloud under streaks of high cloud, then a closed sky.
pub const CLOUDS_HURRICANE: i32 = 2;
/// Snow and the blizzard: grey sheets on every level, lower and thicker the harder it snows.
pub const CLOUDS_SNOW: i32 = 3;
/// Dust and the sandstorm: little low cloud, a veil high up.
pub const CLOUDS_DUST: i32 = 4;

/// D654: the sky's clouds, layer by layer.
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Default)]
pub struct CloudLayers {
    /// The heaped low cloud's share (0 to 1), before the weather closes it in.
    pub cumulus: f32,
    /// How far the weather outside a storm closes the heaped cloud in toward a whole cover (0.85 before D654).
    pub close: f32,
    /// The low sheet's cover (0 to 1; stratocumulus, or rain and snow cloud when low and deep).
    pub deck: f32,
    /// Where the low sheet's base is, as a share of the way up the low clouds' layer.
    pub deck_base: f32,
    /// How deep the low sheet is, m.
    pub deck_depth: f32,
    /// The middle layer's cover (0 to 1).
    pub mid: f32,
    /// The middle layer's kind: 0 small heaps in patches (altocumulus) to 1 a grey sheet (altostratus).
    pub mid_sheet: f32,
    /// The high layer's cover (0 to 1).
    pub high: f32,
    /// The high layer's kind: 0 streaks (cirrus) to 1 a thin veil (cirrostratus, a thunderhead's anvil).
    pub high_sheet: f32,
}

impl CloudLayers {
    const fn of(v: [f32; 9]) -> Self {
        Self {
            cumulus: v[0],
            close: v[1],
            deck: v[2],
            deck_base: v[3],
            deck_depth: v[4],
            mid: v[5],
            mid_sheet: v[6],
            high: v[7],
            high_sheet: v[8],
        }
    }

    fn values(&self) -> [f32; 9] {
        [
            self.cumulus,
            self.close,
            self.deck,
            self.deck_base,
            self.deck_depth,
            self.mid,
            self.mid_sheet,
            self.high,
            self.high_sheet,
        ]
    }

    /// Between two skies: `t` 0 this one, 1 `to`.
    pub fn toward(&self, to: &Self, t: f32) -> Self {
        let (a, b) = (self.values(), to.values());
        Self::of(std::array::from_fn(|i| lerp(a[i], b[i], t)))
    }
}

/// One weather's skies: as it begins, at 60% of its full fall (a light to middling storm) and at its full, and the
/// cloud cover setting each is meant for. Chosen by the cloud kinds such weather has; not measured.
struct WeatherSkies {
    skies: [CloudLayers; 3],
    cover: [f32; 2],
}

//                          cumulus close deck  base  depth  mid   sheet high  veil
const OVERCAST: [f32; 9] = [0.25, 0.70, 0.75, 0.30, 350.0, 0.60, 0.70, 0.60, 0.80];
const SKIES: [WeatherSkies; 4] = [
    // rain, the thunderstorm
    WeatherSkies {
        skies: [
            CloudLayers::of(OVERCAST),
            CloudLayers::of([0.30, 0.70, 0.95, 0.15, 600.0, 0.90, 0.90, 0.80, 0.90]),
            CloudLayers::of([0.60, 0.85, 0.80, 0.40, 400.0, 0.70, 0.20, 0.95, 0.70]),
        ],
        cover: [0.75, 1.0],
    },
    // the hurricane
    WeatherSkies {
        skies: [
            CloudLayers::of(OVERCAST),
            CloudLayers::of([0.40, 0.85, 0.80, 0.25, 450.0, 0.60, 0.40, 0.75, 0.15]),
            CloudLayers::of([0.50, 0.85, 1.00, 0.15, 600.0, 0.90, 0.80, 0.90, 0.40]),
        ],
        cover: [0.75, 1.0],
    },
    // snow, the blizzard
    WeatherSkies {
        skies: [
            CloudLayers::of([0.15, 0.40, 0.75, 0.25, 350.0, 0.70, 0.80, 0.70, 0.90]),
            CloudLayers::of([0.10, 0.50, 0.95, 0.10, 600.0, 0.95, 1.00, 0.90, 1.00]),
            CloudLayers::of([0.10, 0.60, 1.00, 0.05, 800.0, 1.00, 1.00, 1.00, 1.00]),
        ],
        cover: [0.70, 1.0],
    },
    // dust, the sandstorm
    WeatherSkies {
        skies: [
            CloudLayers::of([0.25, 0.85, 0.20, 0.60, 250.0, 0.45, 0.40, 0.50, 0.30]),
            CloudLayers::of([0.20, 0.85, 0.35, 0.60, 250.0, 0.60, 0.80, 0.60, 0.60]),
            CloudLayers::of([0.15, 0.85, 0.50, 0.60, 300.0, 0.70, 0.90, 0.60, 0.80]),
        ],
        cover: [0.70, 0.85],
    },
];

/// D654 (the user, 16 Dec 2026: "We also need layers of clouds all the way up to cirrus, with cloud types and coverage
/// that match specific weather, such as Rain, Snow, Storms and their types, etc."): the sky's layers for the weather
/// `kind` (`CLOUDS_*`), how far it has come (`amount`: 0 as it begins, nothing falling, to 1 its full storm) and the
/// cloud cover set. The cover moves every layer, each from its own amount at the cover its weather comes with.
///
/// In fair weather the cover is the weather: streaks of cirrus alone at none, heaped cloud from there, patches of small
/// middle cloud from about a sixth, and the low sheet from 55% as in `cloud_cover` (D297), under a thickening veil.
pub fn cloud_layers(kind: i32, amount: f32, cover_set: f32) -> CloudLayers {
    let set = cpp::clamp(cover_set, 0.0, 1.0);
    let x = cpp::clamp(amount, 0.0, 1.0);
    let Some(w) = usize::try_from(kind - 1).ok().and_then(|i| SKIES.get(i)) else {
        let low = cloud_cover(set, 0.0, -1.0, false);
        let grey = smooth(0.55, 0.95, set);
        return CloudLayers {
            cumulus: low.cumulus,
            close: 0.85,
            deck: low.deck,
            deck_base: 0.5,
            deck_depth: 300.0,
            mid: 0.40 * smooth(0.15, 0.5, set) + 0.4 * grey,
            mid_sheet: 0.8 * grey,
            high: 0.30 + 0.15 * smooth(0.0, 0.4, set) + 0.2 * grey,
            high_sheet: 0.1 + 0.7 * grey,
        };
    };
    let mut l = if x < 0.6 {
        w.skies[0].toward(&w.skies[1], x / 0.6)
    } else {
        w.skies[1].toward(&w.skies[2], (x - 0.6) / 0.4)
    };
    let share = set / lerp(w.cover[0], w.cover[1], x);
    l.cumulus = cpp::clamp(l.cumulus * share, 0.0, 1.0);
    l.deck = cpp::clamp(l.deck * share, 0.0, 1.0);
    l.mid = cpp::clamp(l.mid * share, 0.0, 1.0);
    l.high = cpp::clamp(l.high * (0.5 + 0.5 * cpp::min(share, 1.0)), 0.0, 1.0);
    l
}

// ---- the distance fog

/// D444: the distance fog's haze as the fog pass has it (`fog_a.x`, `fog_a.y`): a density at the sea thinning upward.
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Default)]
pub struct DistanceFog {
    /// The density at the sea, 1/m (what is `d` metres off shows by `exp(-density * d)` near the sea).
    pub density: f32,
    /// How high it thins to 1/e, m.
    pub height: f32,
}

/// D444: the distance fog for the fog's setting `fog` (0 to 1) and the storm's mist `mist` (0 to 1).
///
/// Before (`old`): the setting squared times 0.0035/m, to a sight of about 860 m at its most (to a 5% contrast,
/// 3 / density): the fog only ever thickened toward the map's edge (the user, 12 Dec 2026: "For distant fog, it never
/// gets closer to the player camera like it should, it only increases it's density at the edge of the map").
///
/// Now AtmosphereKit's measured fog response (its runtime.md, the weather controls: a distance fog of `0.012 f^2` and
/// a volumetric one of `0.01 f^2` per metre, here as one): `0.022 f^2`, a sight of about 3.4 km at 0.2, 550 m at 0.5,
/// 210 m at 0.8 and 136 m at 1 (half of what stands 31 m off hidden). And the thicker the lower (a fog lies on the
/// ground: thinning to 1/e over 200 m at its most, 500 m with none), so over a light one the sky still shows, and from
/// high up the ground. The storm's mist as before (with no fog set the same, whatever `old`).
pub fn distance_fog(fog: f32, mist: f32, old: bool) -> DistanceFog {
    let fog = cpp::clamp(fog, 0.0, 1.0);
    let height = lerp(500.0, 300.0, mist * (1.0 - fog));
    if old {
        return DistanceFog {
            density: fog * fog * 0.0035 + mist * 0.0006,
            height,
        };
    }
    DistanceFog {
        density: fog * fog * 0.022 + mist * 0.0006,
        height: lerp(height, 200.0, fog),
    }
}

/// D444: the air's haze in the world (D296's `air_a.y`, 1/m at the sea) with the haze setting `haze` (0 to 1, the
/// weather menu's Haze, not the match's) over `density`, the air's own (D296: from the sky's haze, the fog's setting and
/// the weather). The haze is the air's light and colour laid over all the world by its distance, as D296's volume
/// does: far things soften and pale into the sky's colour at the horizon, nearer ones less.
///
/// Before (`old`): the setting as the fog's setting feeds the sky's haze (5 a whole setting, D296's half of it: 2.5 x
/// 2e-4/m on top), at most 7e-4/m, a sight of over 4 km: on a map a kilometre or two across it touched only the far
/// edge (the user, 12 Dec 2026: "the Atmospheric Haze should work the same way too, giving a distant blur in the world,
/// not just a band near the map edge"). Now a haze's own range, from the air's alone to a thick haze's sight of about
/// a kilometre (to a 5% contrast, 3 / density): `0.0028 haze^1.5` more, so 6.7 km at 0.2, 2.5 km at 0.5, 1.4 km at
/// 0.8 and 1 km at 1 (what stands 500 m off shows by 55% at 0.5, 22% at 1). None set: the air's own, whatever `old`.
pub fn air_haze(density: f32, haze: f32, old: bool) -> f32 {
    let haze = if haze.is_nan() { 0.0 } else { cpp::clamp(haze, 0.0, 1.0) };
    if haze <= 0.0 {
        return density;
    }
    if old {
        density + 5e-4 * haze
    } else {
        density + 0.0028 * haze * haze.sqrt()
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn srgb_round_trip() {
        for i in 0..=100 {
            let c = i as f32 / 100.0;
            assert!((to_srgb(to_linear(c)) - c).abs() < 1e-5);
        }
    }

    #[test]
    fn noon_and_midnight() {
        let noon = sky_light_at(12.0, 0.0);
        assert!((noon.sun_elevation - 70.0).abs() < 1e-4);
        assert_eq!(noon.sun_turn, 0.0);
        assert_eq!(noon.sea, -1.0);
        assert!(noon.key[0] > 0.99);
        let night = sky_light_at(-24.0, 0.0);
        assert!(night.sun_elevation < -60.0);
        assert!(night.key[0] < 0.1);
        let storm = sky_light_at(12.0, 1.0);
        assert!(storm.key[0] < noon.key[0] * 0.3);
    }

    #[test]
    fn the_physical_sky_is_blue_by_day() {
        let p = phys_palette([0.0, 0.8, 0.6], 1.0, 1.0, None, 64);
        assert!(p.zenith[2] > p.zenith[0]);
        assert!((p.sun.iter().cloned().fold(0.0f32, f32::max) - 1.0).abs() < 1e-6);
        let side = [[0.25f32; 3]; 128];
        let q = phys_palette([0.0, 0.8, 0.6], 1.0, 1.0, Some(&side), 64);
        assert_eq!(q.zenith, [to_srgb(0.25); 3]);
        assert_eq!(q.sun, p.sun);
    }

    #[test]
    fn under_clouds() {
        let out = sky_light_at(14.0, 0.0);
        let off = WorldLight::default();
        assert_eq!(sky_light_under_clouds(out, 14.0, 0.0, &off), out);
        let w = world_light(0.0, 0.0, out.sun_elevation, &WorldTune::default(), None);
        let dim = sky_light_under_clouds(out, 14.0, 0.0, &w);
        assert!(dim.key[0] < out.key[0] * 0.2);
        assert!(follow(0.0, f32::NAN, 0.1, false) == 0.0);
        assert_eq!(follow(0.0, 1.0, 0.1, true), 1.0);
    }

    #[test]
    fn covers() {
        assert_eq!(cover_amount(0.0), 0.0);
        assert_eq!(cover_amount(1.0), 1.0);
        assert!(cover_amount(0.5) < 0.5);
        let c = cloud_cover(0.3, 0.0, -1.0, false);
        assert_eq!((c.cumulus, c.deck, c.cover), (0.3, 0.0, 0.3));
        let d = cloud_cover(0.95, 0.0, -1.0, false);
        assert!(d.deck > 0.999);
        assert_eq!(cloud_cover(0.95, 0.0, 0.5, false).deck, 0.5);
        assert_eq!(cloud_cover(0.95, 0.0, 0.5, true).deck, 0.0);
    }

    #[test]
    fn layers_by_weather() {
        // Fair: the low clouds as before D654, cirrus with no cloud set at all.
        for set in [0.0f32, 0.3, 0.6, 0.95] {
            let (l, c) = (cloud_layers(CLOUDS_FAIR, 0.0, set), cloud_cover(set, 0.0, -1.0, false));
            assert_eq!((l.cumulus, l.deck), (c.cumulus, c.deck));
        }
        let clear = cloud_layers(CLOUDS_FAIR, 0.0, 0.0);
        assert!(clear.high > 0.2 && clear.mid == 0.0 && clear.cumulus == 0.0);
        assert_eq!(cloud_layers(99, 0.0, 0.3), cloud_layers(CLOUDS_FAIR, 0.0, 0.3));
        // The rain and the hurricane begin alike; the thunderstorm towers, the blizzard lies low in sheets.
        assert_eq!(cloud_layers(CLOUDS_RAIN, 0.0, 0.75), cloud_layers(CLOUDS_HURRICANE, 0.0, 0.75));
        let (thunder, blizzard) = (cloud_layers(CLOUDS_RAIN, 1.0, 1.0), cloud_layers(CLOUDS_SNOW, 1.0, 1.0));
        assert!(thunder.cumulus > blizzard.cumulus && thunder.mid_sheet < blizzard.mid_sheet);
        assert!(thunder.deck_base > blizzard.deck_base && blizzard.deck == 1.0);
        // Every layer within its bounds, none jumping as a storm builds, none left with no cover set but the high.
        for kind in CLOUDS_FAIR..=CLOUDS_DUST {
            let mut was = cloud_layers(kind, 0.0, 1.0);
            for i in 0..=100 {
                let l = cloud_layers(kind, i as f32 / 100.0, 1.0);
                for (a, b) in l.values().iter().zip(was.values()) {
                    assert!((a - b).abs() <= if b > 2.0 { 10.0 } else { 0.05 });
                }
                assert!([l.cumulus, l.deck, l.mid, l.high].iter().all(|v| (0.0..=1.0).contains(v)));
                was = l;
            }
            let none = cloud_layers(kind, 1.0, 0.0);
            assert_eq!((none.cumulus, none.deck, none.mid), (0.0, 0.0, 0.0));
        }
        let half = clear.toward(&blizzard, 0.5);
        assert!((half.deck - 0.5).abs() < 1e-6);
    }

    #[test]
    fn distance_fog_closes_in() {
        // None set: nothing, or the storm's mist alone, old or new alike.
        for old in [false, true] {
            assert_eq!(distance_fog(0.0, 0.0, old).density, 0.0);
            assert_eq!(distance_fog(0.0, 0.5, old), distance_fog(0.0, 0.5, !old));
        }
        // As before with `old`.
        let o = distance_fog(1.0, 0.0, true);
        assert_eq!((o.density, o.height), (0.0035, 500.0));
        // A sight (to 5%: 3 / density) of some 140 m at the most, some 550 m at half.
        let n = distance_fog(1.0, 0.0, false);
        assert!((3.0 / n.density - 136.0).abs() < 2.0 && n.height == 200.0);
        assert!((3.0 / distance_fog(0.5, 0.0, false).density - 545.0).abs() < 5.0);
        // Ever thicker with the setting.
        let mut was = 0.0;
        for i in 1..=20 {
            let d = distance_fog(i as f32 / 20.0, 0.3, false).density;
            assert!(d > was);
            was = d;
        }
    }

    #[test]
    fn air_haze_reaches_in() {
        for old in [false, true] {
            assert_eq!(air_haze(2e-4, 0.0, old), 2e-4);
            assert_eq!(air_haze(2e-4, f32::NAN, old), 2e-4);
        }
        assert!((air_haze(0.0, 1.0, true) - 5e-4).abs() < 1e-9);
        // A sight of about a kilometre at the most, 2.5 km at half.
        assert!((3.0 / air_haze(2e-4, 1.0, false) - 1000.0).abs() < 10.0);
        assert!((3.0 / air_haze(2e-4, 0.5, false) - 2500.0).abs() < 100.0);
    }
}
