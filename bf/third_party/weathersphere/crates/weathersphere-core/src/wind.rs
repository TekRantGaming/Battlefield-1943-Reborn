// SPDX-License-Identifier: LicenseRef-WeatherSphere
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.

//! The wind's gust noise on the CPU (D299): the fog pass's `h21` and the wind map's `WindNoise` (shaders/lib), in
//! floats as the shader works them, for the gusts at the eye. Ported from the renderer's C++ (layout plan step 6),
//! operation for operation.

/// WeatherSphere's notice mark for this module (see NOTICE), kept in the library by `crate::NOTICE_MARKS`.
pub(crate) const NOTICE_MARK: &str = concat!(
    "WeatherSphere ",
    env!("WEATHERSPHERE_NOTICE_ID"),
    " (core::wind) - see NOTICE"
);

use crate::cpp;
use crate::maths::lerp;

#[inline]
fn fract(x: f32) -> f32 {
    x - x.floor()
}

/// The shaders' `h21`: a hash of a 2D point into 0 to 1.
pub fn h21(x: f32, y: f32) -> f32 {
    let mut x = fract(x * 123.34);
    let mut y = fract(y * 456.21);
    // (With two NaNs the C++'s x86 code keeps x's: so here, see cpp::add_f32.)
    let d = cpp::add_f32(x * (x + 45.32), y * (y + 45.32));
    x = cpp::add_f32(x, d);
    y = cpp::add_f32(y, d);
    fract(cpp::mul_f32(x, y))
}

#[inline]
fn mod256(x: f32) -> f32 {
    x - 256.0 * (x / 256.0).floor()
}

/// Value noise over the unit lattice (wrapping every 256), smoothstepped between the corners' [`h21`]: 0 to 1.
pub fn noise(px: f32, py: f32) -> f32 {
    let ix = px.floor();
    let iy = py.floor();
    let mut fx = px - ix;
    let mut fy = py - iy;
    fx = fx * fx * (3.0 - 2.0 * fx);
    fy = fy * fy * (3.0 - 2.0 * fy);
    let ax = mod256(ix);
    let ay = mod256(iy);
    let bx = mod256(ix + 1.0);
    let by = mod256(iy + 1.0);
    lerp(
        lerp(h21(ax, ay), h21(bx, ay), fx),
        lerp(h21(ax, by), h21(bx, by), fx),
        fy,
    )
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn noise_is_in_range_and_wraps() {
        for i in 0..1000 {
            let x = i as f32 * 0.37 - 100.0;
            let v = noise(x, x * 0.7 + 3.0);
            assert!((0.0..=1.0).contains(&v), "{v}");
        }
        assert_eq!(noise(3.0, 5.0), noise(3.0 + 256.0, 5.0));
    }
}
