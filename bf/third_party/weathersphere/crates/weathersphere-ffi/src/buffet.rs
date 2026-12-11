// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.

//! The buffeting's stick nudge through the C interface (`weathersphere_core::buffet`).

use weathersphere_core::buffet::{Sticks, buffet_sticks};

use crate::guarded;

/// A pad's two sticks (`WsSticks`): the core's own `#[repr(C)]` struct.
pub type WsSticks = Sticks;

/// The sticks with the buffeting added (`buffet_sticks`): `t` seconds on a steady clock, `rough` 0 to 1.
#[unsafe(no_mangle)]
pub extern "C" fn ws_buffet_sticks(sticks: WsSticks, t: f64, rough: f32) -> WsSticks {
    guarded(sticks, || buffet_sticks(sticks, t, rough))
}
