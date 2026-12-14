// SPDX-License-Identifier: LicenseRef-WeatherSphere
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.

//! Rough air in cloud on a pad's sticks (the buffeting): a vehicle's sticks nudged as the bumps come while it is
//! inside a cloud. D269 (30 Nov 2026), D286 (1 Dec 2026). Ported from the game port's C++ (`cpp/port/buffet_input`,
//! layout plan step 5) operation for operation: the same sticks for every input.

/// WeatherSphere's notice mark for this module (see NOTICE), kept in the library by `crate::NOTICE_MARKS`.
pub(crate) const NOTICE_MARK: &str = concat!(
    "WeatherSphere ",
    env!("WEATHERSPHERE_NOTICE_ID"),
    " (core::buffet) - see NOTICE"
);

use crate::cpp;

/// A pad's two sticks, as XInput gives them (-32768 to 32767).
#[repr(C)]
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
pub struct Sticks {
    /// The left stick.
    pub lx: i16,
    pub ly: i16,
    /// The right stick.
    pub rx: i16,
    pub ry: i16,
}

/// The sticks with the buffeting added. `t`: seconds on a steady clock (any start); `rough`: how rough the air is,
/// 0 to 1 (the cloud's density at the eye). At `rough` of 0.02 or less (or NaN) the sticks come back as they are.
///
/// The left stick: a slow wander of up to a tenth of its travel and, every second or two, a bump of up to a third of
/// it for a fifth of a second. The right stick (on a plane its elevator and ailerons): the same kind of wander and
/// bumps at their own pace; a game takes nothing from a stick within about a quarter of its travel of the middle, so
/// on a stick at rest the nudge starts from that edge (0.265, XInput's own dead zone for the right stick), and on a
/// stick held past it the nudge is added as it is.
pub fn buffet_sticks(input: Sticks, t: f64, rough: f32) -> Sticks {
    let mut out = input;
    #[allow(clippy::neg_cmp_op_on_partial_ord)] // (NaN too: as the C++, `!(rough > 0.02f)`)
    if !(rough > 0.02) {
        return out;
    }
    let bump = |rate: f64, phase: f64| -> f32 {
        let s = (t * rate + phase).sin();
        // pow(q, 2.0): the C++ build took it as q * q (LLVM's exact rewrite), so it is written so here.
        let q = cpp::max(s.abs() - 0.9, 0.0) / 0.1;
        (q * q * if s > 0.0 { 1.0 } else { -1.0 }) as f32
    };
    // The left stick: added as it is.
    let nx = 0.10f32 * ((t * 2.3).sin() * (t * 0.71 + 1.0).sin()) as f32 + 0.33f32 * bump(2.9, 0.4);
    let ny = 0.10f32 * ((t * 1.9 + 2.0).sin() * (t * 0.83).sin()) as f32 + 0.33f32 * bump(2.3, 1.9);
    let nudge = |v0: i16, by: f32| -> i16 {
        let v = i32::from(v0).wrapping_add(cpp::trunc_i32(by * rough * 32767.0));
        cpp::clamp(v, -32768, 32767) as i16
    };
    out.lx = nudge(input.lx, nx);
    out.ly = nudge(input.ly, ny);
    // The right stick: from the edge of the game's dead zone when at rest.
    let rx = 0.10f32 * ((t * 1.7 + 0.6).sin() * (t * 0.59 + 2.2).sin()) as f32
        + 0.20f32 * bump(2.1, 2.7);
    let ry = 0.12f32 * ((t * 2.1 + 1.1).sin() * (t * 0.67 + 0.3).sin()) as f32
        + 0.25f32 * bump(2.6, 0.9);
    let nudge_past_rest = |v0: i16, by: f32| -> i16 {
        const REST: f32 = 0.265;
        let v = f32::from(v0) / 32767.0;
        let n = by * rough;
        let mut o = v + n;
        if v.abs() < REST {
            o = if n.abs() < 1e-4 {
                v
            } else {
                (REST + n.abs() * (1.0 - REST)).copysign(n)
            };
        }
        // `std::clamp(int(o * 32767.0f), -32768, 32767)`: the C++ build (clang -O2, the conversion of a value out of
        // `int`'s range being undefined) made this one saturating, NaN to 0, as Rust's `as` is; the left stick's
        // conversion above, added to an int before its clamp, stayed x86's (out of range: INT_MIN).
        cpp::clamp((o * 32767.0) as i32, -32768, 32767) as i16
    };
    out.rx = nudge_past_rest(input.rx, rx);
    out.ry = nudge_past_rest(input.ry, ry);
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn calm_air_leaves_the_sticks() {
        let s = Sticks {
            lx: 100,
            ly: -200,
            rx: 3000,
            ry: -32768,
        };
        assert_eq!(buffet_sticks(s, 12.5, 0.0), s);
        assert_eq!(buffet_sticks(s, 12.5, 0.02), s);
        assert_eq!(buffet_sticks(s, 12.5, f32::NAN), s);
    }

    #[test]
    fn a_resting_right_stick_starts_past_the_dead_zone() {
        // Somewhere the wander is not near zero, the right stick at rest is pushed past 0.265 of its travel.
        let mut past = 0;
        for i in 0..200 {
            let s = buffet_sticks(Sticks::default(), f64::from(i) * 0.37, 1.0);
            if s.rx != 0 {
                assert!(i32::from(s.rx).abs() >= (0.265f32 * 32767.0) as i32);
                past += 1;
            }
        }
        assert!(past > 100);
    }
}
