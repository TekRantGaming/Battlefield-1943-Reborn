// SPDX-License-Identifier: LicenseRef-WeatherSphere
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.

//! The storm over a level (D208, D213, D224, D226, D234): the match's weather as a storm's stage, where it is and how
//! strong at each place. Ported from the renderer's storm.h (layout plan step 6), operation for operation; the GLSL's
//! `storm_at` (shaders/lib) is the same shape on the GPU.
//!
//! The match's weather is the storm's stage. Its size is the level's own (from the level's reach: its capture points'
//! farthest from their middle, and 300 m): from a quarter of the weather the storm is out at sea, 4 reaches from the
//! middle, its rain shield 0.45 of a reach across; it comes in as the weather rises, and at 100% its centre is 0.3 of a
//! reach off the middle and its rain shield 1.5 reaches, about the level's own size. Its bearing turns slowly with the
//! world's clock (a full turn in about 87 hours), so every player sees it in the same place. Under a quarter of the
//! weather there is no storm: the weather is the same everywhere.
//!
//! Two types: a thunderstorm (one cell, strongest over its middle, with heavier cells in it that drift round; the
//! default) and a hurricane (a calm eye, the eyewall, two spiral rain bands).

/// WeatherSphere's notice mark for this module (see NOTICE), kept in the library by `crate::NOTICE_MARKS`.
pub(crate) const NOTICE_MARK: &str = concat!(
    "WeatherSphere ",
    env!("WEATHERSPHERE_NOTICE_ID"),
    " (core::storm) - see NOTICE"
);

use crate::cpp;
pub use crate::maths::smooth;

/// A thunderstorm: one storm cell, no eye and no bands. The default.
pub const STORM: i32 = 0;
/// A tropical hurricane: a calm eye, the eyewall, two spiral rain bands.
pub const HURRICANE: i32 = 1;
/// How many types there are.
pub const STORM_TYPES: i32 = 2;

/// The storm now (`#[repr(C)]`: the renderer's `storm::Storm`, field for field).
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct Storm {
    /// Its type ([`STORM`] or [`HURRICANE`]).
    pub kind: i32,
    /// Whether there is one (the match's weather a quarter or more).
    pub on: bool,
    /// Its centre (world metres).
    pub cx: f32,
    pub cz: f32,
    /// The eye's radius (0 for a thunderstorm).
    pub eye: f32,
    /// The rain shield's radius.
    pub radius: f32,
    /// How strong it is (its stage).
    pub gain: f32,
    /// The bands' turn now (radians).
    pub spin: f32,
    /// The weather outside it.
    pub outside: f32,
}

impl Default for Storm {
    fn default() -> Self {
        Self {
            kind: STORM,
            on: false,
            cx: 0.0,
            cz: 0.0,
            eye: 600.0,
            radius: 9000.0,
            gain: 0.0,
            spin: 0.0,
            outside: 0.0,
        }
    }
}

/// The storm of a match's `weather` (0 to 1) at `seconds` of its world clock, over a level whose middle is (`mx`, `mz`)
/// and whose reach (metres from the middle) is `reach`, of type `kind` (an unknown type is a thunderstorm).
#[allow(clippy::approx_constant)] // (6.283185307, as the C++ wrote it)
pub fn of(weather: f32, seconds: f64, mx: f32, mz: f32, reach: f32, kind: i32) -> Storm {
    let mut s = Storm {
        kind: if (0..STORM_TYPES).contains(&kind) {
            kind
        } else {
            STORM
        },
        ..Storm::default()
    };
    let w = cpp::clamp(weather, 0.0, 1.0);
    s.outside = cpp::min(w, 0.15); // D211
    if w < 0.25 {
        s.outside = w;
        return s;
    }
    s.on = true;
    let stage = smooth(0.25, 1.0, w);
    s.gain = smooth(0.25, 0.6, w);
    let r = cpp::clamp(reach, 500.0, 4000.0);
    let distance = cpp::mul_f32(4.0 + (0.3 - 4.0) * stage, r);
    s.radius = cpp::mul_f32(0.45 + (1.5 - 0.45) * stage, r);
    // D226: a hurricane's eye 0.18 of its rain shield; a thunderstorm has none.
    s.eye = if s.kind == HURRICANE {
        0.18 * s.radius
    } else {
        0.0
    };
    let bearing = 0.7 + (seconds % 312_000.0) / 312_000.0 * 6.283185307;
    s.cx = cpp::add_f32(mx, cpp::mul_f32(distance, bearing.sin() as f32));
    s.cz = cpp::add_f32(mz, cpp::mul_f32(distance, bearing.cos() as f32));
    s.spin = ((seconds * 0.004) % 6.283185307) as f32;
    s
}

/// D213: how fast the clouds form and change under the match's weather: 1 in fair weather to 3 at 100% (the cloud change
/// rate set times this; the host's clock runs it so too).
pub fn rate_factor(weather: f32) -> f32 {
    1.0 + 2.0 * smooth(0.25, 1.0, weather)
}

/// The storm's strength at (`x`, `z`), 0 to 1 (before the weather outside it).
pub fn at(s: &Storm, x: f32, z: f32) -> f32 {
    if !s.on {
        return 0.0;
    }
    let dx = x - s.cx;
    let dz = z - s.cz;
    let r = cpp::add_f32(dx * dx, dz * dz).sqrt();
    if r >= s.radius {
        return 0.0;
    }
    if s.kind == STORM {
        // D224, a thunderstorm: full strength out to 0.55 of its rain shield, fading to its edge, and heavier cells in
        // it (three lobes that drift round with the clock): never under 0.8 of full inside the core.
        let core = 1.0 - smooth(0.55 * s.radius, s.radius, r);
        let cells =
            0.5 + 0.5 * (cpp::add_f32(3.0 * dz.atan2(dx), 5.0 * r / s.radius) - s.spin).cos();
        return cpp::mul_f32(0.8 + 0.2 * cells, cpp::mul_f32(core, s.gain));
    }
    // D226: a calm eye with a steep wall (calm inside 0.85 of the eye, full by 1.25 of it), the central dense overcast
    // full out to 0.4 of the rain shield, then two open spiral bands (pitched about 20 degrees, anticlockwise); between
    // the bands still at least 0.75 (D213).
    let calm = 0.85 * s.eye;
    let wall = 1.25 * s.eye;
    if r < wall {
        return cpp::mul_f32(smooth(calm, wall, r), s.gain); // (D234: calm and clear inside the eye, no rain)
    }
    let shield = 1.0 - smooth(0.6 * s.radius, s.radius, r);
    let core = 1.0 - smooth(0.4 * s.radius, 0.55 * s.radius, r);
    let band =
        0.5 + 0.5 * (cpp::add_f32((r / wall).ln() * -5.5, 2.0 * dz.atan2(dx)) - s.spin).cos();
    cpp::mul_f32(
        cpp::mul_f32(shield, s.gain),
        cpp::max(core, 0.75 + 0.25 * smooth(0.35, 0.8, band)),
    )
}

/// The weather at (`x`, `z`): the storm's there, or the weather outside it.
pub fn weather_at(s: &Storm, x: f32, z: f32) -> f32 {
    cpp::max(s.outside, at(s, x, z))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn no_storm_under_a_quarter() {
        let s = of(0.2, 1000.0, 0.0, 0.0, 1200.0, HURRICANE);
        assert!(!s.on);
        assert_eq!(s.outside, 0.2);
        assert_eq!(weather_at(&s, 0.0, 0.0), 0.2);
    }

    #[test]
    fn a_full_storm_covers_the_level() {
        let s = of(1.0, 1000.0, 0.0, 0.0, 1200.0, STORM);
        assert!(s.on && s.gain == 1.0);
        assert!(at(&s, s.cx, s.cz) >= 0.8);
        assert_eq!(at(&s, s.cx + s.radius, s.cz), 0.0);
        let h = of(1.0, 1000.0, 0.0, 0.0, 1200.0, HURRICANE);
        assert_eq!(at(&h, h.cx, h.cz), 0.0); // the calm eye
        assert_eq!(of(1.0, 0.0, 0.0, 0.0, 1200.0, 7).kind, STORM);
        assert_eq!(rate_factor(1.0), 3.0);
    }
}
