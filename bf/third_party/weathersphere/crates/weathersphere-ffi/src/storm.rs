// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.

//! The storm over a level (`weathersphere_core::storm`) and the shared smoothstep through the C interface.

use weathersphere_core::{maths, storm};

use crate::guarded;

/// The storm now (`WsStorm`): the core's own `#[repr(C)]` struct (its `kind` is C's `type`).
pub type WsStorm = storm::Storm;

/// Smoothstep from `a` to `b` (`maths::smooth`; NaN passes through).
#[unsafe(no_mangle)]
pub extern "C" fn ws_smooth(a: f32, b: f32, x: f32) -> f32 {
    maths::smooth(a, b, x)
}

/// The storm of a match's weather (`storm::of`).
#[unsafe(no_mangle)]
pub extern "C" fn ws_storm_of(
    weather: f32,
    seconds: f64,
    mx: f32,
    mz: f32,
    reach: f32,
    kind: i32,
) -> WsStorm {
    guarded(WsStorm::default(), || {
        storm::of(weather, seconds, mx, mz, reach, kind)
    })
}

/// D213: the clouds' change rate's factor under the weather (`storm::rate_factor`).
#[unsafe(no_mangle)]
pub extern "C" fn ws_storm_rate_factor(weather: f32) -> f32 {
    guarded(1.0, || storm::rate_factor(weather))
}

/// The storm's strength at (`x`, `z`) (`storm::at`); a null storm: 0.
///
/// # Safety
/// `s` is null or points to a valid `WsStorm`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn ws_storm_at(s: *const WsStorm, x: f32, z: f32) -> f32 {
    // SAFETY: as the caller promises.
    let Some(s) = (unsafe { s.as_ref() }) else {
        return 0.0;
    };
    guarded(0.0, || storm::at(s, x, z))
}

/// The weather at (`x`, `z`) (`storm::weather_at`); a null storm: 0.
///
/// # Safety
/// `s` is null or points to a valid `WsStorm`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn ws_storm_weather_at(s: *const WsStorm, x: f32, z: f32) -> f32 {
    // SAFETY: as the caller promises.
    let Some(s) = (unsafe { s.as_ref() }) else {
        return 0.0;
    };
    guarded(s.outside, || storm::weather_at(s, x, z))
}
