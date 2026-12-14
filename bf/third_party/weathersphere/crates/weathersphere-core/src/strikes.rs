// SPDX-License-Identifier: LicenseRef-WeatherSphere
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.

//! Cloud-to-ground strikes as measured (the parity plan; AtmosphereKit RE notes decode_lightning.md §2.1, §4.2-4.5),
//! beside the storm's own lightning (`lightning`), chosen by the host's switch.
//!
//! A roll comes every 2.14 to 6.43 s; it strikes when the thunder value (0 to 10) is over a draw from 5 to 10, so none
//! at 5 or under and every roll at 10 (14 a minute). A strike hangs from the cloud base 1.55 to 6.5 km from the eye,
//! within 100 degrees of where it looks, its bolt 750 m long within 55 degrees of straight down. All from the world's
//! clock: the rolls come in blocks of 64 whose intervals are drawn and scaled to fill the block, so any moment's
//! strikes are found without walking from the start, and every player of a match sees the same ones. (Where it looks
//! is each player's own: the strike's bearing is an offset from the eye's heading, which the host latches when the
//! strike starts.)

/// WeatherSphere's notice mark for this module (see NOTICE), kept in the library by `crate::NOTICE_MARKS`.
pub(crate) const NOTICE_MARK: &str = concat!(
    "WeatherSphere ",
    env!("WEATHERSPHERE_NOTICE_ID"),
    " (core::strikes) - see NOTICE"
);


/// Rolls a minute on average (60 / 14 s between them, half of that either way).
const ROLL_PERIOD: f64 = 60.0 / 14.0;
const BLOCK: u32 = 64;
const SEED: u64 = 0x5752_494b_4531_3934;

/// One strike (`#[repr(C)]`): the event the bolt, the flash's light and the thunder all follow.
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Default)]
pub struct ParityStrike {
    /// When it starts on the world's clock (s).
    pub start: f64,
    /// The flash's length (s, 1.75 to 2.2); the bolt lives 1.1 times it.
    pub flash_length: f32,
    /// How far from the eye (m, 1550 to 6500), along the eye's heading turned by `bearing` (degrees, -100 to 100).
    pub distance: f32,
    pub bearing: f32,
    /// The bolt's way down from the cloud base (a unit vector, y up, within 55 degrees of straight down).
    pub down: [f32; 3],
    /// Its own random number (the bolt's path).
    pub seed: u32,
    /// Its light's strength at distance (0.15 to 1) and the thunder's (1.3 near to 0.4 far) and delay (s).
    pub light_at_distance: f32,
    pub thunder_volume: f32,
    pub thunder_delay: f32,
}

fn mix64(mut z: u64) -> u64 {
    // SplitMix64's finaliser.
    z = z.wrapping_add(0x9e37_79b9_7f4a_7c15);
    z = (z ^ (z >> 30)).wrapping_mul(0xbf58_476d_1ce4_e5b9);
    z = (z ^ (z >> 27)).wrapping_mul(0x94d0_49bb_1331_11eb);
    z ^ (z >> 31)
}
fn unit(z: u64) -> f64 {
    (z >> 11) as f64 * (1.0 / (1u64 << 53) as f64)
}

fn draws(block: i64, k: u32) -> [f64; 8] {
    let mut s = mix64(SEED ^ (block as u64).wrapping_mul(0x9e37_79b9_7f4a_7c15) ^ ((k as u64) << 40));
    let mut out = [0.0; 8];
    for o in out.iter_mut() {
        s = mix64(s);
        *o = unit(s);
    }
    out
}

/// The rolls of a block: their times from the block's start, scaled to fill it.
fn block_times(block: i64) -> [f64; BLOCK as usize] {
    let mut t = [0.0; BLOCK as usize];
    let mut sum = 0.0;
    for k in 0..BLOCK {
        sum += 1.0 + (draws(block, k)[0] - 0.5);
        t[k as usize] = sum;
    }
    let scale = ROLL_PERIOD * BLOCK as f64 / sum;
    for v in t.iter_mut() {
        *v *= scale;
    }
    t
}

fn strike(block: i64, k: u32, start: f64, thunder: f32) -> Option<ParityStrike> {
    let d = draws(block, k);
    let threshold = 5.0 + 5.0 * d[1];
    if (thunder as f64) <= threshold {
        return None;
    }
    let distance = (1550.0 + (6500.0 - 1550.0) * d[2]) as f32;
    // A direction in a 55 degree cone round straight down, even over the cap.
    let cos_max = 55f64.to_radians().cos();
    let c = 1.0 - d[3] * (1.0 - cos_max);
    let s = (1.0 - c * c).max(0.0).sqrt();
    let a = d[4] * std::f64::consts::TAU;
    let near = ((distance - 1550.0) / (6500.0 - 1550.0)).clamp(0.0, 1.0);
    Some(ParityStrike {
        start,
        flash_length: (1.75 + 0.45 * d[5]) as f32,
        distance,
        bearing: (-100.0 + 200.0 * d[6]) as f32,
        down: [(s * a.cos()) as f32, -c as f32, (s * a.sin()) as f32],
        seed: (d[7] * 4_294_967_295.0) as u32,
        light_at_distance: (1.0 - near).clamp(0.15, 1.0),
        thunder_volume: 1.3 + (0.4 - 1.3) * near,
        thunder_delay: distance / 1000.0 * 0.15,
    })
}

/// The strikes alive at `seconds` (a bolt lives 1.1 times its flash), the newest first, at most two (a new one never
/// cuts off the one before). `thunder`: the weather's thunder and lightning, 0 to 10.
pub fn strikes_at(seconds: f64, thunder: f32) -> ([ParityStrike; 2], u32) {
    let mut out = [ParityStrike::default(); 2];
    let mut n = 0u32;
    let span = ROLL_PERIOD * BLOCK as f64;
    let block = (seconds / span).floor() as i64;
    for b in [block, block - 1] {
        let times = block_times(b);
        for k in (0..BLOCK).rev() {
            let start = b as f64 * span + times[k as usize];
            if start > seconds || seconds - start > 2.2 * 1.1 {
                continue;
            }
            if let Some(s) = strike(b, k, start, thunder) {
                if n < 2 {
                    out[n as usize] = s;
                    n += 1;
                }
            }
        }
    }
    (out, n)
}

/// The bolt's brightness over its life (0 to 1 of 2.2 x its scale; a fit of the measured curve): up to 1.006 by 0.098,
/// then falling to nothing by 0.87. The bolt shows its cube.
pub fn bolt_curve(t: f32) -> f32 {
    let k = t.clamp(0.0, 1.0) * 82.0;
    if k < 8.0 {
        let x = k / 8.0;
        1.006 * x * x * (3.0 - 2.0 * x)
    } else {
        1.006 * (1.0 - ((k - 8.0) / 63.0).clamp(0.0, 1.0)).powf(2.5)
    }
}

fn flicker(x: f64) -> f32 {
    // A 1D gradient noise, -1 to 1 (about), our own.
    let i = x.floor();
    let f = x - i;
    let g = |n: f64| unit(mix64(SEED ^ (n as i64 as u64))) * 2.0 - 1.0;
    let (a, b) = (g(i) * f, g(i + 1.0) * (f - 1.0));
    let u = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
    ((a + (b - a) * u) * 2.0) as f32
}

/// The flash's light at `seconds` from a strike: 0 to about 2 (times the host's light at full, measured 5 times the
/// scene's brightness): `(b (1 + n))^3` at distance, b rising to 1 at 0.177 of the flash and back to 0 at its end, n
/// a flicker of a quarter at 10 a second.
pub fn flash_light(s: &ParityStrike, seconds: f64) -> f32 {
    let u = ((seconds - s.start) / s.flash_length as f64).clamp(0.0, 1.0) as f32;
    if seconds < s.start || u >= 1.0 {
        return 0.0;
    }
    let b = (1.0 - 2.0 * (u.powf(0.4) - 0.5).abs()).max(0.0).powi(2);
    let n = 0.25 * flicker(seconds * 10.0);
    (b * (1.0 + n)).max(0.0).powi(3) * s.light_at_distance
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn rates_follow_the_thunder() {
        let count = |thunder: f32| {
            let mut starts = std::collections::BTreeSet::new();
            let mut t = 0.0;
            while t < 3600.0 {
                let (s, n) = strikes_at(t, thunder);
                for x in &s[..n as usize] {
                    starts.insert((x.start * 1000.0) as i64);
                }
                t += 0.5;
            }
            starts.len()
        };
        assert_eq!(count(5.0), 0);
        let full = count(10.0);
        assert!((780..=900).contains(&full), "{full} an hour at 10");
        let half = count(7.5);
        assert!((350..=490).contains(&half), "{half} an hour at 7.5");
    }

    #[test]
    fn strikes_lie_in_their_ranges() {
        let (s, n) = strikes_at(1000.0, 10.0);
        for x in &s[..n as usize] {
            assert!((1550.0..=6500.0).contains(&x.distance));
            assert!((-100.0..=100.0).contains(&x.bearing));
            assert!(x.down[1] <= -55f32.to_radians().cos() + 1e-4);
            assert!((x.thunder_delay - x.distance * 0.00015).abs() < 1e-4);
        }
    }

    #[test]
    fn curves() {
        assert!((bolt_curve(8.0 / 82.0) - 1.006).abs() < 1e-3);
        assert!((bolt_curve(40.0 / 82.0) - 0.162).abs() < 0.03);
        assert_eq!(bolt_curve(1.0), 0.0);
        let s = ParityStrike { start: 10.0, flash_length: 2.0, light_at_distance: 1.0, ..Default::default() };
        assert_eq!(flash_light(&s, 9.0), 0.0);
        assert!(flash_light(&s, 10.354) > 0.4);
        assert_eq!(flash_light(&s, 12.0), 0.0);
    }
}
