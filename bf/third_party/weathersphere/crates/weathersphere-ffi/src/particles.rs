// SPDX-License-Identifier: LicenseRef-WeatherSphere
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.

//! The weather particles' emitters and spawn rates through the C interface (`weathersphere_core::particles`).

use weathersphere_core::particles::{self, Emitter, Kind, WeatherNow};

use crate::guarded;

/// An emitter's numbers (`WsEmitter`): the core's own `#[repr(C)]` struct.
pub type WsEmitter = Emitter;

/// The numbers of emitter `kind` (0 roof drips, 1 their splashes, 2 a lightning bolt, 3 to 15 the weather's, D434 to
/// D437, at full rain and snow; others: all zero) spawning at the host's points `first` .. `first + count`, its
/// sprites the array texture's `layer`.
#[unsafe(no_mangle)]
pub extern "C" fn ws_particle_emitter(kind: i32, first: u32, count: u32, layer: f32) -> WsEmitter {
    let Some(k) = Kind::from_i32(kind) else { return Emitter::default() };
    guarded(Emitter::default(), || particles::emitter(k, first, count, layer))
}

/// The weather we spawn by (`particles::WeatherNow`).
pub type WsWeatherNow = WeatherNow;

/// D434 to D437: the weather's emitter `kind` (3 to 16, D467: 15 the openings' drips; D496: 16 the stuck snow) for the weather now (`particles::weather_emitter`): its
/// numbers, the rate the host spawns it at (a second; 0 for a bubble, which keeps its own) in `*rate` and its ring's
/// size in `*slots` (from the quality alone). Null `rate` or `slots`: not written. Other kinds: all zero.
///
/// # Safety
/// `rate` and `slots` are null or point to a valid `float` and `uint32_t`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn ws_particle_weather_emitter(kind: i32, weather: WsWeatherNow, rate: *mut f32, slots: *mut u32) -> WsEmitter {
    let Some(k) = Kind::from_i32(kind) else { return Emitter::default() };
    let (e, r, n) = guarded((Emitter::default(), 0.0, 64), || particles::weather_emitter(k, &weather));
    // SAFETY: the caller's promise above.
    unsafe {
        if !rate.is_null() {
            *rate = r;
        }
        if !slots.is_null() {
            *slots = n;
        }
    }
    e
}

/// The gusts' factor on the wind at `t` seconds (`particles::gust`: measured intensity 0.25, pace 0.5).
#[unsafe(no_mangle)]
pub extern "C" fn ws_particle_gust(t: f64, intensity: f32, pace: f32) -> f32 {
    guarded(1.0, || particles::gust(t, intensity, pace))
}

/// The measured drift's share of an emitter's full speed at a wind of `speed_mps` (`particles::drift_share`).
#[unsafe(no_mangle)]
pub extern "C" fn ws_particle_drift_share(speed_mps: f32) -> f32 {
    guarded(0.0, || particles::drift_share(speed_mps))
}

/// A roof drip line's drips a second (`particles::drip_rate`).
#[unsafe(no_mangle)]
pub extern "C" fn ws_drip_rate(length_m: f32, raining: f32, wet: f32, constant: f32, quality: f32) -> f32 {
    guarded(0.0, || particles::drip_rate(length_m, raining, wet, constant, quality))
}

/// Its splashes a second (`particles::splash_rate`).
#[unsafe(no_mangle)]
pub extern "C" fn ws_splash_rate(drip_rate: f32, splash_points: u32, points: u32) -> f32 {
    guarded(0.0, || particles::splash_rate(drip_rate, splash_points, points))
}

/// How many to spawn this step; `carry` holds the fraction between steps (start it at 0). Null `carry`: 0.
///
/// # Safety
/// `carry` is null or points to a valid `float`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn ws_spawn_count(rate: f32, dt: f32, carry: *mut f32) -> u32 {
    if carry.is_null() {
        return 0;
    }
    // SAFETY: the caller's promise above.
    let c = unsafe { &mut *carry };
    guarded(0, || particles::spawn_count(rate, dt, c))
}

/// An emitter's ring size for `rate` a second and its longest life (`particles::slots_for`).
#[unsafe(no_mangle)]
pub extern "C" fn ws_particle_slots(rate: f32, longest_life: f32) -> u32 {
    guarded(64, || particles::slots_for(rate, longest_life))
}
