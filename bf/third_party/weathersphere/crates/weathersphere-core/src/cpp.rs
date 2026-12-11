// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.

//! The C++ standard library's comparisons and conversions as the game port's C++ had them (MSVC's STL, built by clang
//! for x86-64), so the modules ported from it (the layout plan's step 5) give the same bits for every input, NaN, -0
//! and out-of-range values included. Rust's own `f32::max`, `clamp` and `as` casts differ from these for NaN, signed
//! zeros and values out of range.

/// `std::max(a, b)` (MSVC: `a < b ? b : a`): the first when they compare equal or either is NaN.
#[inline]
pub(crate) fn max<T: PartialOrd>(a: T, b: T) -> T {
    if a < b { b } else { a }
}

/// `std::min(a, b)` (MSVC: `b < a ? b : a`): the first when they compare equal or either is NaN.
#[inline]
pub(crate) fn min<T: PartialOrd>(a: T, b: T) -> T {
    if b < a { b } else { a }
}

/// `std::clamp(v, lo, hi)` (MSVC: `hi < v ? hi : v < lo ? lo : v`): NaN comes back as it is. Never panics.
#[inline]
pub(crate) fn clamp<T: PartialOrd>(v: T, lo: T, hi: T) -> T {
    if hi < v {
        hi
    } else if v < lo {
        lo
    } else {
        v
    }
}

/// `a + b` with x86's choice of NaN kept explicit: when both are NaN, the first's (x86's `addss`/`addsd` keep the
/// destination's, which the C++ build had as the first operand). Rust's optimiser may swap the operands of an addition
/// (it does when it unrolls a sum), which changes only which NaN comes out; these few sums whose inputs may carry two
/// different NaNs use this, so even the NaN's sign and payload are the C++'s. (`a` quietened, as x86 gives a signalling
/// NaN back: in bits, since the optimiser may give any NaN for a NaN that arithmetic makes.)
#[inline]
pub(crate) fn add_f32(a: f32, b: f32) -> f32 {
    if a.is_nan() { quiet_f32(a) } else { a + b }
}

/// [`add_f32`] for doubles.
#[inline]
pub(crate) fn add_f64(a: f64, b: f64) -> f64 {
    if a.is_nan() { quiet_f64(a) } else { a + b }
}

/// A NaN `a` quietened (its quiet bit set), as x86's arithmetic gives it back.
#[inline]
fn quiet_f32(a: f32) -> f32 {
    f32::from_bits(a.to_bits() | 0x0040_0000)
}

/// [`quiet_f32`] for doubles.
#[inline]
fn quiet_f64(a: f64) -> f64 {
    f64::from_bits(a.to_bits() | 0x0008_0000_0000_0000)
}

/// `a * b` with x86's choice of NaN kept explicit, as [`add_f32`]: when both are NaN, the first's.
#[inline]
pub(crate) fn mul_f32(a: f32, b: f32) -> f32 {
    if a.is_nan() { quiet_f32(a) } else { a * b }
}

/// `int(f)` for a float as x86-64 does it (cvttss2si): toward zero; NaN and values out of `int`'s range give
/// `INT_MIN` (where Rust's `as` saturates).
#[inline]
pub(crate) fn trunc_i32(f: f32) -> i32 {
    if (-2_147_483_648.0..2_147_483_648.0).contains(&f) {
        f as i32
    } else {
        i32::MIN
    }
}

/// `int(d)` for a double as x86-64 does it (cvttsd2si into 32 bits): toward zero; NaN and values out of `int`'s range
/// give `INT_MIN`.
#[inline]
pub(crate) fn trunc_i32_f64(d: f64) -> i32 {
    if (-2_147_483_648.0..2_147_483_648.0).contains(&d) {
        d as i32
    } else {
        i32::MIN
    }
}

/// `int64_t(d)` for a double as x86-64 does it (cvttsd2si): toward zero; NaN and values out of range give `INT64_MIN`.
#[inline]
pub(crate) fn trunc_i64(d: f64) -> i64 {
    if (-9_223_372_036_854_775_808.0..9_223_372_036_854_775_808.0).contains(&d) {
        d as i64
    } else {
        i64::MIN
    }
}

/// `std::lround(f)` for a float with a 32-bit `long` (Windows): half away from zero; NaN and values out of `long`'s
/// range give `LONG_MIN`, as the Universal C Runtime's `lroundf` does.
#[inline]
pub(crate) fn lround(f: f32) -> i32 {
    let r = f.round();
    if (-2_147_483_648.0..2_147_483_648.0).contains(&r) {
        r as i32
    } else {
        i32::MIN
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn as_the_cpp_library() {
        assert!(max(-0.0f32, 0.0).is_sign_negative());
        assert!(min(0.0f32, -0.0).is_sign_positive());
        assert!(max(1.0f32, f32::NAN) == 1.0);
        assert!(max(f32::NAN, 1.0).is_nan());
        assert!(clamp(f32::NAN, 0.0, 1.0).is_nan());
        assert!(clamp(-0.0f32, 0.0, 1.0).is_sign_negative());
        assert_eq!(clamp(5, 0, 1), 1);
        assert_eq!(trunc_i32(f32::NAN), i32::MIN);
        assert_eq!(trunc_i32(f32::INFINITY), i32::MIN);
        assert_eq!(trunc_i32(-2.9), -2);
        assert_eq!(trunc_i32_f64(f64::NAN), i32::MIN);
        assert_eq!(trunc_i32_f64(-2.9), -2);
        assert_eq!(trunc_i64(f64::INFINITY), i64::MIN);
        assert_eq!(trunc_i64(1e18), 1_000_000_000_000_000_000);
        assert_eq!(lround(2.5), 3);
        assert_eq!(lround(-2.5), -3);
        assert_eq!(lround(f32::NAN), i32::MIN);
    }
}
