// SPDX-License-Identifier: LicenseRef-WeatherSphere
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.

//! Small curves the renderer's CPU maths share (the layout plan's step 6), each as the C++ had it, operation for
//! operation: `Smooth` (a smoothstep through `std::clamp`, so NaN passes through as it did) and `Lerp`.

/// WeatherSphere's notice mark for this module (see NOTICE), kept in the library by `crate::NOTICE_MARKS`.
pub(crate) const NOTICE_MARK: &str = concat!(
    "WeatherSphere ",
    env!("WEATHERSPHERE_NOTICE_ID"),
    " (core::maths) - see NOTICE"
);

use crate::cpp;

/// Smoothstep from `a` to `b` (the renderer's `Smooth` and storm.h's `storm::Smooth`): `t = clamp((x - a) / (b - a),
/// 0, 1)`, then `t * t * (3 - 2 t)`. A NaN `x` (or `a == b` at `x == a`) gives NaN, as `std::clamp` passes NaN.
#[inline]
pub fn smooth(a: f32, b: f32, x: f32) -> f32 {
    let t = cpp::clamp((x - a) / (b - a), 0.0, 1.0);
    t * t * (3.0 - 2.0 * t)
}

/// `a + (b - a) * t` (the renderer's `Lerp`), with the C++'s NaN when two meet (see `cpp::add_f32`): `b - a`'s over
/// `t`'s, then `a`'s.
#[inline]
pub fn lerp(a: f32, b: f32, t: f32) -> f32 {
    cpp::add_f32(a, cpp::mul_f32(b - a, t))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn curves() {
        assert_eq!(smooth(0.0, 1.0, -1.0), 0.0);
        assert_eq!(smooth(0.0, 1.0, 2.0), 1.0);
        assert_eq!(smooth(0.0, 1.0, 0.5), 0.5);
        assert!(smooth(0.0, 1.0, f32::NAN).is_nan());
        assert_eq!(lerp(2.0, 4.0, 0.5), 3.0);
    }
}
