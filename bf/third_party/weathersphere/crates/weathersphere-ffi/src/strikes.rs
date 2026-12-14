// SPDX-License-Identifier: LicenseRef-WeatherSphere
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.

//! The measured cloud-to-ground strikes through the C interface (`weathersphere_core::strikes`).

use weathersphere_core::strikes::{self, ParityStrike};

use crate::guarded;

/// One strike (`WsParityStrike`): the core's own `#[repr(C)]` struct.
pub type WsParityStrike = ParityStrike;

/// The strikes alive at `seconds` on the world's clock, the newest first, into `out` (room for two); how many.
///
/// # Safety
/// `out` is null or points to two valid `WsParityStrike`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn ws_parity_strikes(seconds: f64, thunder: f32, out: *mut WsParityStrike) -> u32 {
    if out.is_null() {
        return 0;
    }
    let (s, n) = guarded(([ParityStrike::default(); 2], 0), || strikes::strikes_at(seconds, thunder));
    // SAFETY: the caller's promise above.
    unsafe { std::ptr::copy_nonoverlapping(s.as_ptr(), out, 2) };
    n
}

/// A strike's light at `seconds` (`strikes::flash_light`); null: 0.
///
/// # Safety
/// `strike` is null or points to a valid `WsParityStrike`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn ws_parity_flash_light(strike: *const WsParityStrike, seconds: f64) -> f32 {
    if strike.is_null() {
        return 0.0;
    }
    // SAFETY: the caller's promise above.
    let s = unsafe { &*strike };
    guarded(0.0, || strikes::flash_light(s, seconds))
}
