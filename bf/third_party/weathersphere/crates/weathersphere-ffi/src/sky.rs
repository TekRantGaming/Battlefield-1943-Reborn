// SPDX-License-Identifier: LicenseRef-WeatherSphere
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.

//! The sky's CPU maths (`weathersphere_core::sky`) through the C interface: the physical sky and its palette, the
//! time of day's light, the world's light under the clouds, the cover's curves, sRGB.

use weathersphere_core::sky::{self, CloudCover, CloudLayers, DistanceFog, PhysPalette, SkyLight, V3, WorldLight, WorldTune};

use crate::guarded;

pub type WsV3 = V3;
pub type WsPhysPalette = PhysPalette;
pub type WsSkyLight = SkyLight;
pub type WsWorldTune = WorldTune;
pub type WsWorldLight = WorldLight;
pub type WsCloudCover = CloudCover;
/// D654.
pub type WsCloudLayers = CloudLayers;
pub type WsDistanceFog = DistanceFog;

/// sRGB to linear light (`sky::to_linear`).
#[unsafe(no_mangle)]
pub extern "C" fn ws_to_linear(c: f32) -> f32 {
    sky::to_linear(c)
}

/// Linear light to sRGB (`sky::to_srgb`).
#[unsafe(no_mangle)]
pub extern "C" fn ws_to_srgb(c: f32) -> f32 {
    sky::to_srgb(c)
}

/// The physical sky's light along `rd` (`sky::phys_sky`).
#[unsafe(no_mangle)]
pub extern "C" fn ws_phys_sky(rd: WsV3, s: WsV3, haze: f64, deep: f64, eye_up: f64) -> WsV3 {
    guarded(WsV3::default(), || sky::phys_sky(rd, s, haze, deep, eye_up))
}

/// The sun's light let through to `p` (`sky::phys_to_sun`).
#[unsafe(no_mangle)]
pub extern "C" fn ws_phys_to_sun(p: WsV3, s: WsV3, haze: f64, deep: f64, steps: i32) -> WsV3 {
    guarded(WsV3::default(), || {
        sky::phys_to_sun(p, s, haze, deep, steps)
    })
}

/// The physical sky's palette (`sky::phys_palette`): `to_sun` 3 floats; `side` null (marched here) or the sky table's
/// column read back (128 rows of 3 floats).
///
/// # Safety
/// `to_sun` is null or valid for reads of 3 floats; `side` null or valid for reads of 384 floats.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn ws_phys_palette(
    to_sun: *const f32,
    haze: f32,
    deep: f32,
    side: *const f32,
    sun_steps: i32,
) -> WsPhysPalette {
    // SAFETY: as the caller promises.
    let Some(t) = (unsafe { to_sun.cast::<[f32; 3]>().as_ref() }) else {
        return WsPhysPalette::default();
    };
    // SAFETY: as the caller promises (384 floats are 128 rows of 3, f32-aligned).
    let side = unsafe { side.cast::<[[f32; 3]; 128]>().as_ref() };
    guarded(WsPhysPalette::default(), || {
        sky::phys_palette(*t, haze, deep, side, sun_steps)
    })
}

/// The time of day's light (`sky::sky_light_at`).
#[unsafe(no_mangle)]
pub extern "C" fn ws_sky_light_at(hour: f64, weather: f32) -> WsSkyLight {
    guarded(WsSkyLight::default(), || sky::sky_light_at(hour, weather))
}

/// D295: the world's light from what the clouds let through (`sky::world_light`); `tune` null: the defaults; `sky`
/// null (none read lately) or 3 floats.
///
/// # Safety
/// `tune` is null or points to a valid `WsWorldTune`; `sky` null or valid for reads of 3 floats.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn ws_world_light(
    sun: f32,
    open: f32,
    sun_elevation: f32,
    tune: *const WsWorldTune,
    sky_light: *const f32,
) -> WsWorldLight {
    // SAFETY: as the caller promises.
    let tune = unsafe { tune.as_ref() }.copied().unwrap_or_default();
    // SAFETY: as the caller promises.
    let sky_light = unsafe { sky_light.cast::<[f32; 3]>().as_ref() }.copied();
    guarded(WsWorldLight::default(), || {
        sky::world_light(sun, open, sun_elevation, &tune, sky_light)
    })
}

/// D295: `out` (`ws_sky_light_at(hour, weather)`) under the clouds as drawn (`sky::sky_light_under_clouds`); a null `w`
/// counts as off; a null `out`: the default light.
///
/// # Safety
/// `out` and `w` are null or point to valid structs.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn ws_sky_light_under_clouds(
    out: *const WsSkyLight,
    hour: f64,
    weather: f32,
    w: *const WsWorldLight,
) -> WsSkyLight {
    // SAFETY: as the caller promises.
    let Some(out) = (unsafe { out.as_ref() }).copied() else {
        return WsSkyLight::default();
    };
    // SAFETY: as the caller promises.
    let w = unsafe { w.as_ref() }.copied().unwrap_or_default();
    guarded(out, || sky::sky_light_under_clouds(out, hour, weather, &w))
}

/// Follows `to` over about a second and a half (`sky::follow`).
#[unsafe(no_mangle)]
pub extern "C" fn ws_follow(was: f32, to: f32, dt: f64, first: bool) -> f32 {
    guarded(was, || sky::follow(was, to, dt, first))
}

/// D294: the clouds' amount for a cover set (`sky::cover_amount`).
#[unsafe(no_mangle)]
pub extern "C" fn ws_cover_amount(set: f32) -> f32 {
    guarded(set, || sky::cover_amount(set))
}

/// D297: the cloud types' covers (`sky::cloud_cover`).
#[unsafe(no_mangle)]
pub extern "C" fn ws_cloud_cover(
    cover_set: f32,
    outside: f32,
    deck_set: f32,
    old_types: bool,
) -> WsCloudCover {
    guarded(WsCloudCover::default(), || {
        sky::cloud_cover(cover_set, outside, deck_set, old_types)
    })
}

/// D654: the sky's cloud layers for a weather (`sky::cloud_layers`).
#[unsafe(no_mangle)]
pub extern "C" fn ws_cloud_layers(kind: i32, amount: f32, cover_set: f32) -> WsCloudLayers {
    guarded(WsCloudLayers::default(), || {
        sky::cloud_layers(kind, amount, cover_set)
    })
}

/// D654: between two skies (`CloudLayers::toward`).
#[unsafe(no_mangle)]
pub extern "C" fn ws_cloud_layers_toward(
    from: WsCloudLayers,
    to: WsCloudLayers,
    t: f32,
) -> WsCloudLayers {
    guarded(to, || from.toward(&to, t))
}

/// D444: the distance fog's haze (`sky::distance_fog`).
#[unsafe(no_mangle)]
pub extern "C" fn ws_distance_fog(fog: f32, mist: f32, old: bool) -> WsDistanceFog {
    guarded(WsDistanceFog::default(), || sky::distance_fog(fog, mist, old))
}

/// D444: the air's haze in the world with the haze setting (`sky::air_haze`).
#[unsafe(no_mangle)]
pub extern "C" fn ws_air_haze(density: f32, haze: f32, old: bool) -> f32 {
    guarded(density, || sky::air_haze(density, haze, old))
}
