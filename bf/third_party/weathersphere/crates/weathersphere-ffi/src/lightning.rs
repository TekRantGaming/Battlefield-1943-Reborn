// SPDX-License-Identifier: LicenseRef-WeatherSphere
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.

//! The lightning (`weathersphere_core::lightning`) through the C interface. A null `WsStrikeWorld` is a world with no
//! storm and no players' groups.

use weathersphere_core::lightning::{self, BoltPiece, SkyFlash, SlotFlash, Strike, StrikeWorld};

use crate::guarded;

pub type WsSlotFlash = SlotFlash;
pub type WsStrikeWorld = StrikeWorld;
pub type WsLightningStrike = Strike;
pub type WsSkyFlash = SkyFlash;
pub type WsBoltPiece = BoltPiece;

#[unsafe(no_mangle)]
pub extern "C" fn ws_set_fixes(bits: u32) {
    guarded((), || lightning::set_fixes(bits));
}

/// # Safety
/// `w` is null or points to a valid `WsStrikeWorld`.
unsafe fn world_of(w: *const WsStrikeWorld) -> WsStrikeWorld {
    // SAFETY: as the caller promises.
    unsafe { w.as_ref() }.copied().unwrap_or_default()
}

/// Slot `s`'s flash (`lightning::flash_in_slot`) into `out`: false (and `out` untouched) if the slot has none.
///
/// # Safety
/// `world` is null or points to a valid `WsStrikeWorld`; `out` null or valid for writes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn ws_flash_in_slot(
    s: i64,
    period: f64,
    storm: f32,
    world: *const WsStrikeWorld,
    by_mass: bool,
    out: *mut WsSlotFlash,
) -> bool {
    // SAFETY: as the caller promises.
    let w = unsafe { world_of(world) };
    match guarded(None, || {
        lightning::flash_in_slot(s, period, storm, &w, by_mass)
    }) {
        Some(f) => {
            // SAFETY: as the caller promises.
            if let Some(o) = unsafe { out.as_mut() } {
                *o = f;
            }
            true
        }
        None => false,
    }
}

/// The strikes after `from` and by `to` (`lightning::strikes`) into `out` (at most `max`); how many.
///
/// # Safety
/// `world` is null or points to a valid `WsStrikeWorld`; `out` null or valid for writes of `max` strikes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn ws_lightning_strikes(
    from: f64,
    to: f64,
    weather: f32,
    world: *const WsStrikeWorld,
    by_mass: bool,
    out: *mut WsLightningStrike,
    max: u32,
) -> u32 {
    if out.is_null() || max == 0 {
        return 0;
    }
    // SAFETY: as the caller promises.
    let w = unsafe { world_of(world) };
    // SAFETY: as the caller promises.
    let out = unsafe { std::slice::from_raw_parts_mut(out, max as usize) };
    guarded(0, || {
        lightning::strikes(from, to, weather, &w, by_mass, out) as u32
    })
}

/// The sky's flash now (`lightning::sky_flash_at`).
///
/// # Safety
/// `world` is null or points to a valid `WsStrikeWorld`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn ws_sky_flash_at(
    seconds: f64,
    weather: f32,
    world: *const WsStrikeWorld,
    by_mass: bool,
) -> WsSkyFlash {
    // SAFETY: as the caller promises.
    let w = unsafe { world_of(world) };
    guarded(WsSkyFlash::default(), || {
        lightning::sky_flash_at(seconds, weather, &w, by_mass)
    })
}

/// D457: the sky's flash now with only the flashes kept at the snow's share (`lightning::sky_flash_at_snow`).
///
/// # Safety
/// `world` is null or points to a valid `WsStrikeWorld`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn ws_sky_flash_at_snow(
    seconds: f64,
    weather: f32,
    world: *const WsStrikeWorld,
    by_mass: bool,
    snow_share: f32,
) -> WsSkyFlash {
    // SAFETY: as the caller promises.
    let w = unsafe { world_of(world) };
    guarded(WsSkyFlash::default(), || {
        lightning::sky_flash_at_snow(seconds, weather, &w, by_mass, snow_share)
    })
}

/// D457: whether the strike starting at `at` is kept at the snow's share (`lightning::kept_in_snow`).
#[unsafe(no_mangle)]
pub extern "C" fn ws_lightning_kept_in_snow(at: f64, snow_share: f32) -> bool {
    guarded(true, || lightning::kept_in_snow(at, snow_share))
}

/// How bright a flash's bolt is `dt` seconds in (`lightning::bolt_light`); a null flash: 0.
///
/// # Safety
/// `f` is null or points to a valid `WsSlotFlash`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn ws_bolt_light(f: *const WsSlotFlash, dt: f64) -> f32 {
    // SAFETY: as the caller promises.
    let Some(f) = (unsafe { f.as_ref() }) else {
        return 0.0;
    };
    guarded(0.0, || lightning::bolt_light(f, dt))
}

/// # Safety
/// `out` is null or valid for writes of `max` pieces.
unsafe fn put_pieces(pieces: &[BoltPiece], out: *mut WsBoltPiece, max: u32) -> u32 {
    if out.is_null() {
        return 0;
    }
    let n = pieces.len().min(max as usize);
    // SAFETY: as the caller promises.
    let out = unsafe { std::slice::from_raw_parts_mut(out, n) };
    out.copy_from_slice(&pieces[..n]);
    n as u32
}

/// D192: a bolt's pieces (`lightning::bolt_shape`) into `out` (at most `max`, WS_BOLT_PIECES at the most); how many.
///
/// # Safety
/// `foot` is null or valid for reads of 3 floats; `out` null or valid for writes of `max` pieces.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn ws_bolt_shape(
    seed: u64,
    foot: *const f32,
    base: f32,
    dist: f32,
    out: *mut WsBoltPiece,
    max: u32,
) -> u32 {
    // SAFETY: as the caller promises.
    let Some(foot) = (unsafe { foot.cast::<[f32; 3]>().as_ref() }) else {
        return 0;
    };
    let pieces = guarded(Vec::new(), || lightning::bolt_shape(seed, foot, base, dist));
    // SAFETY: as the caller promises.
    unsafe { put_pieces(&pieces, out, max) }
}

/// D211: an in-cloud strike's channel (`lightning::crawler_shape`) into `out` (at most `max`); how many.
///
/// # Safety
/// `start` is null or valid for reads of 3 floats; `out` null or valid for writes of `max` pieces.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn ws_crawler_shape(
    seed: u64,
    start: *const f32,
    dist: f32,
    out: *mut WsBoltPiece,
    max: u32,
) -> u32 {
    // SAFETY: as the caller promises.
    let Some(start) = (unsafe { start.cast::<[f32; 3]>().as_ref() }) else {
        return 0;
    };
    let pieces = guarded(Vec::new(), || lightning::crawler_shape(seed, start, dist));
    // SAFETY: as the caller promises.
    unsafe { put_pieces(&pieces, out, max) }
}

/// D521: a step's stream `i`: what its flashes are (0 off, 1 distant, 2 in the clouds, 3 to the ground), its slots'
/// length into `period`.
///
/// # Safety
/// `period` is null or valid for writes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn ws_step_stream(step: i32, i: i32, period: *mut f64) -> i32 {
    let (kind, p) = lightning::step_stream(step, i);
    if let Some(o) = unsafe { period.as_mut() } {
        *o = p;
    }
    kind
}

/// D521: slot `s`'s flash in a step's stream `i` into `out`: false if it has none.
///
/// # Safety
/// `world` is null or points to a valid `WsStrikeWorld`; `out` null or valid for writes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn ws_flash_in_step_slot(
    step: i32,
    i: i32,
    s: i64,
    world: *const WsStrikeWorld,
    by_mass: bool,
    out: *mut WsSlotFlash,
) -> bool {
    let w = unsafe { world_of(world) };
    match guarded(None, || lightning::flash_in_step_slot(step, i, s, &w, by_mass)) {
        Some(f) => {
            if let Some(o) = unsafe { out.as_mut() } {
                *o = f;
            }
            true
        }
        None => false,
    }
}

/// D521: a step's strikes that start after `from` and by `to` into `out`, at most `max`; how many.
///
/// # Safety
/// `world` is null or valid; `out` null or valid for `max` writes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn ws_step_strikes(
    step: i32,
    from: f64,
    to: f64,
    world: *const WsStrikeWorld,
    by_mass: bool,
    out: *mut WsLightningStrike,
    max: u32,
) -> u32 {
    if out.is_null() || max == 0 {
        return 0;
    }
    let w = unsafe { world_of(world) };
    let out = unsafe { std::slice::from_raw_parts_mut(out, max as usize) };
    guarded(0, || lightning::step_strikes(step, from, to, &w, by_mass, out) as u32)
}

/// D521: the sky's flash at `seconds` at a step.
///
/// # Safety
/// `world` is null or points to a valid `WsStrikeWorld`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn ws_step_sky_flash_at(
    step: i32,
    seconds: f64,
    world: *const WsStrikeWorld,
    by_mass: bool,
) -> WsSkyFlash {
    let w = unsafe { world_of(world) };
    guarded(WsSkyFlash::default(), || lightning::step_sky_flash_at(step, seconds, &w, by_mass))
}
