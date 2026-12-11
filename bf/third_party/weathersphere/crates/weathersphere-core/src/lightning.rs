// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.

//! The lightning: the world's clock in slots (16 s in a storm's first stage down to 5 s in its worst), most of them
//! with one flash of one to four strokes; where each strikes (D208: under the storm only, now and then near the
//! players; D232: where a storm's gathered cloud is); a bolt's channel to the ground (D192) or an in-cloud strike's
//! crawling under the cloud base (D211); how bright a flash and a bolt are over time. All from the world's clock and
//! fixed seeds, so every player of a match sees the same strikes. Ported from the renderer's sky.cpp (layout plan step
//! 6), operation for operation, the random draws in the same order.

// The C++'s literals and comparisons are kept as written (6.2831853f; `since >= 0 && since < 1.5`).
#![allow(clippy::approx_constant, clippy::manual_range_contains)]

use crate::cpp;
use crate::maths::{lerp, smooth};
use crate::noise::{split_mix, uniform};
use crate::storm::{self, Storm};

/// The most pieces a bolt has (the fog shader's `bolt_seg` holds two vec4 a piece).
pub const BOLT_PIECES: usize = 72;

/// One slot's flash (`#[repr(C)]`): when it starts on the world's clock, its strokes' strengths, where it is.
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Default)]
pub struct SlotFlash {
    /// When it starts (the world's clock, seconds).
    pub at: f64,
    /// One to four.
    pub strokes: i32,
    pub amp: [f32; 4],
    /// Its bearing (radians, x = sin, z = cos) and distance from the middle of the eye's 4 km square.
    pub angle: f32,
    pub far: f32,
    /// D192: a bolt to the ground (else a flash inside the clouds).
    pub bolt: bool,
    /// Its shape's seed.
    pub shape: u64,
}

/// D208: where the strikes may fall (`#[repr(C)]`): the storm, the middle of the eye's 4 km square (the strikes'
/// offsets are from there), and where the players are gathered (`count` x, z pairs in `groups`, at most 8).
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Default)]
pub struct StrikeWorld {
    pub storm: Storm,
    pub square: [f32; 2],
    pub groups: [f32; 16],
    pub count: i32,
}

/// Slot `s`'s flash, if it has one, in slots of `period` seconds at the storm's strength `storm` (0 to 1), placed in
/// `world`; `by_mass` (D232): a strike in the storm comes from where its gathered cloud is. None: no flash in the slot.
pub fn flash_in_slot(
    s: i64,
    period: f64,
    storm_strength: f32,
    world: &StrikeWorld,
    by_mass: bool,
) -> Option<SlotFlash> {
    let mut f = SlotFlash::default();
    let mut state = 0x1943u64 ^ (s as u64).wrapping_mul(0x9e37_79b9_7f4a_7c15);
    if uniform(&mut state) > 0.65 + 0.35 * storm_strength {
        return None;
    }
    f.at = s as f64 * period + f64::from(uniform(&mut state)) * (period - 2.0);
    f.strokes = 1 + (split_mix(&mut state) % 4) as i32;
    f.angle = uniform(&mut state) * 6.2831853;
    // Most strike 1.5 to 10 km off; about one in six within 300 m to 1.5 km (a close strike's crack).
    let u = uniform(&mut state);
    f.far = if u < 0.18 {
        300.0 + u / 0.18 * 1200.0
    } else {
        1500.0 + (u - 0.18) / 0.82 * 8500.0
    };
    for k in 0..f.strokes as usize {
        f.amp[k] = 0.45 + 0.55 * uniform(&mut state);
    }
    // D192: a bolt to the ground: always within 1.5 km, further out to 7 km now and then, more often the worse the
    // storm; the rest stay flashes inside the cloud.
    let b = uniform(&mut state);
    f.bolt = f.far < 1500.0 || (f.far < 7000.0 && b < 0.35 + 0.4 * storm_strength);
    f.shape = split_mix(&mut state);
    // D208: under the storm only, and near the players now and then: three in ten go to one of the players' groups,
    // 60 to 400 m from it, as a bolt; a strike falls only where the storm is strong (kept with the chance
    // smoothstep(0.3, 0.7, its strength there)).
    let w = world;
    if w.storm.on {
        // (The C++ first set these from the drawn bearing; both ways below set them again, so that is left out.)
        let ox: f32;
        let oz: f32;
        let near_group = uniform(&mut state);
        let pick = split_mix(&mut state);
        let ja = uniform(&mut state) * 6.2831853;
        let jr = 60.0 + 340.0 * uniform(&mut state);
        let keep = uniform(&mut state);
        if w.count > 0 && near_group < 0.3 {
            let g = (pick % w.count as u64) as usize;
            ox = w.groups[g * 2] + ja.sin() * jr - w.square[0];
            oz = w.groups[g * 2 + 1] + ja.cos() * jr - w.square[1];
            f.bolt = true;
        } else {
            // D213: in the storm itself, within its rain shield.
            let mut rr = w.storm.radius * uniform(&mut state).sqrt();
            let ra = uniform(&mut state) * 6.2831853;
            // D232: with the clouds' mass, between the eye's wall and the rain shield's edge, more of them far in.
            if by_mass {
                let wall = cpp::max(1.25 * w.storm.eye, 0.12 * w.storm.radius);
                let u01 = rr / cpp::max(w.storm.radius, 1.0);
                rr = lerp(wall, 0.95 * w.storm.radius, (u01 * u01).powf(1.4));
            }
            ox = w.storm.cx + ra.sin() * rr - w.square[0];
            oz = w.storm.cz + ra.cos() * rr - w.square[1];
        }
        let here = storm::at(&w.storm, w.square[0] + ox, w.square[1] + oz);
        // (With the clouds' mass a strike in the storm is kept: it was put where the cloud is.)
        if !(by_mass && !(w.count > 0 && near_group < 0.3)) && keep > smooth(0.3, 0.7, here) {
            return None;
        }
        f.angle = ox.atan2(oz);
        f.far = cpp::max((ox * ox + oz * oz).sqrt(), 1.0);
    }
    Some(f)
}

/// The storm's strength (0 to 1) at the weather `weather` where the strikes are reckoned (none under 60%).
#[inline]
pub fn storm_strength(weather: f32) -> f32 {
    smooth(0.6, 0.95, weather)
}

/// The slots' length at a storm's strength: 16 s to 5 s.
#[inline]
pub fn slot_period(storm_strength: f32) -> f64 {
    f64::from(lerp(16.0, 5.0, storm_strength))
}

/// A strike for the game's sounds and the like (`#[repr(C)]`: the renderer's `LightningStrike`).
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct Strike {
    /// When (the world's clock).
    pub at: f64,
    /// Where, from the middle of the eye's 4 km square (metres).
    pub x: f32,
    pub z: f32,
    pub strokes: i32,
    /// 0 to 1.
    pub strength: f32,
    /// D225: a bolt to the ground (else a flash inside the clouds).
    pub bolt: bool,
}

impl Default for Strike {
    fn default() -> Self {
        Self {
            at: 0.0,
            x: 0.0,
            z: 0.0,
            strokes: 1,
            strength: 1.0,
            bolt: false,
        }
    }
}

/// The strikes that start after `from` and by `to` (the world's clock) at the weather `weather`, into `out` (as many as
/// it holds); how many.
pub fn strikes(
    from: f64,
    to: f64,
    weather: f32,
    world: &StrikeWorld,
    by_mass: bool,
    out: &mut [Strike],
) -> usize {
    if out.is_empty() || to <= from {
        return 0;
    }
    let storm = storm_strength(weather);
    if storm <= 0.0 || to < 0.0 {
        return 0;
    }
    let period = slot_period(storm);
    let mut n = 0usize;
    let mut s = cpp::max(0i64, cpp::trunc_i64(from / period).wrapping_sub(1));
    let last = cpp::trunc_i64(to / period);
    while s <= last && n < out.len() {
        let flash = flash_in_slot(s, period, storm, world, by_mass);
        s = s.wrapping_add(1);
        let Some(f) = flash else { continue };
        if f.at <= from || f.at > to {
            continue;
        }
        {
            let o = &mut out[n];
            n += 1;
            o.at = f.at;
            o.x = f.angle.sin() * f.far;
            o.z = f.angle.cos() * f.far;
            o.strokes = f.strokes;
            o.bolt = f.bolt; // D225
            let mut sum = 0.0f32;
            for k in 0..f.strokes as usize {
                sum += f.amp[k];
            }
            o.strength = cpp::min(1.0, sum / 2.0);
        }
    }
    n
}

/// The storm's lightning at this moment of the world's clock (`#[repr(C)]`: the renderer's `SkyFlash`): its light now
/// (0: none), and where it is from the middle of the 4 km square the eye is in, metres.
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Default)]
pub struct SkyFlash {
    pub light: f32,
    pub x: f32,
    pub z: f32,
}

/// The sky's flash at `seconds` of the world's clock at the weather `weather`: each stroke swells in a few hundredths of
/// a second and dies away over half a second; a strike far off lights the scene less (a quarter at 9 km).
pub fn sky_flash_at(seconds: f64, weather: f32, world: &StrikeWorld, by_mass: bool) -> SkyFlash {
    let out = SkyFlash::default();
    let storm = storm_strength(weather);
    if storm <= 0.0 || seconds < 0.0 {
        return out;
    }
    let period = slot_period(storm);
    let slot = cpp::trunc_i64(seconds / period);
    let mut s = slot;
    while s >= slot.wrapping_sub(1) && s >= 0 {
        if let Some(f) = flash_in_slot(s, period, storm, world, by_mass) {
            let dt = seconds - f.at;
            let mut light = 0.0f32;
            for k in 0..f.strokes {
                let amp = f.amp[k as usize];
                let since = dt - f64::from(k) * 0.12;
                if since >= 0.0 && since < 1.5 {
                    light +=
                        amp * 0.6 * ((1.0 - (-since * 45.0).exp()) * (-since * 6.0).exp()) as f32;
                }
            }
            // D208: a strike far off lights the scene less (a quarter at 9 km).
            light *= 1.0 - 0.75 * smooth(1500.0, 9000.0, f.far);
            if light > 0.004 {
                return SkyFlash {
                    light,
                    x: f.angle.sin() * f.far,
                    z: f.angle.cos() * f.far,
                };
            }
        }
        s -= 1;
    }
    out
}

/// How bright the bolt is `dt` seconds into its flash: each stroke a sharp light (it flickers), and faint between them
/// until the flash is over. 0: no bolt now.
pub fn bolt_light(f: &SlotFlash, dt: f64) -> f32 {
    let end = f64::from(f.strokes - 1) * 0.12 + 0.5;
    if dt < 0.0 || dt > end {
        return 0.0;
    }
    let mut v = 0.0f32;
    for k in 0..f.strokes {
        let since = dt - f64::from(k) * 0.12;
        if since >= 0.0 {
            v = cpp::max(
                v,
                f.amp[k as usize] * ((1.0 - (-since * 150.0).exp()) * (-since * 14.0).exp()) as f32,
            );
        }
    }
    cpp::max(v, 0.1 * (1.0 - dt / end) as f32)
}

/// A piece of a bolt (`#[repr(C)]`): its two ends (world), its half width (metres), how bright it is.
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct BoltPiece {
    pub a: [f32; 3],
    pub b: [f32; 3],
    pub half: f32,
    pub bright: f32,
}

impl Default for BoltPiece {
    fn default() -> Self {
        Self {
            a: [0.0; 3],
            b: [0.0; 3],
            half: 0.0,
            bright: 1.0,
        }
    }
}

type Pt = [f32; 3];

/// A jagged line from `a` to `b` (Beachhead's `_jag`): each piece halved `levels` times with a sideways offset (a
/// sixth of the length at first, 0.55 of it each time after), into `out`.
fn jag(a: &Pt, b: &Pt, levels: i32, state: &mut u64, out: &mut Vec<Pt>) {
    out.clear();
    out.push(*a);
    out.push(*b);
    let len = ((b[0] - a[0]) * (b[0] - a[0])
        + (b[1] - a[1]) * (b[1] - a[1])
        + (b[2] - a[2]) * (b[2] - a[2]))
        .sqrt();
    let mut off = len * 0.16;
    for _ in 0..levels {
        let mut next: Vec<Pt> = Vec::with_capacity(out.len() * 2);
        for i in 0..out.len() - 1 {
            let p = out[i];
            let q = out[i + 1];
            let mut dir = [q[0] - p[0], q[1] - p[1], q[2] - p[2]];
            let dl = cpp::max(
                (dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]).sqrt(),
                1e-4,
            );
            for c in &mut dir {
                *c /= dl;
            }
            let r0 = uniform(state) * 2.0 - 1.0;
            let r1 = uniform(state) * 2.0 - 1.0;
            let r2 = uniform(state) * 2.0 - 1.0;
            let rnd = [r0, r1, r2];
            let along = rnd[0] * dir[0] + rnd[1] * dir[1] + rnd[2] * dir[2];
            let perp = [
                rnd[0] - dir[0] * along,
                rnd[1] - dir[1] * along,
                rnd[2] - dir[2] * along,
            ];
            let pl = cpp::max(
                (perp[0] * perp[0] + perp[1] * perp[1] + perp[2] * perp[2]).sqrt(),
                1e-4,
            );
            let k = off * (uniform(state) * 2.0 - 1.0) / pl;
            next.push(p);
            next.push([
                (p[0] + q[0]) * 0.5 + perp[0] * k,
                (p[1] + q[1]) * 0.5 + perp[1] * k,
                (p[2] + q[2]) * 0.5 + perp[2] * k,
            ]);
        }
        next.push(*out.last().expect("two points at least"));
        *out = next;
        off *= 0.55;
    }
}

/// Adds a polyline's pieces to `pieces` (up to [`BOLT_PIECES`]), each `half` wide and `bright`, tapering toward the end
/// by `taper` of it (0: none).
fn add(pieces: &mut Vec<BoltPiece>, pts: &[Pt], half: f32, bright: f32, taper: Option<f32>) {
    let n = pts.len();
    let mut i = 0usize;
    while i + 1 < n && pieces.len() < BOLT_PIECES {
        let t = match taper {
            Some(by) => 1.0 - by * i as f32 / n as f32,
            None => 1.0,
        };
        pieces.push(BoltPiece {
            a: pts[i],
            b: pts[i + 1],
            half: half * t,
            bright: bright * t,
        });
        i += 1;
    }
}

/// D192: the bolt of a strike `dist` metres off (Beachhead's `_build_bolt`): its foot at `foot` (x, the sea's height,
/// z), its top a little off over it at the cloud base `base` (+30 m); jagged by five halvings, with three to five
/// branches that run down and out, some splitting once more. Wider far off, so it stays seen.
pub fn bolt_shape(seed: u64, foot: &Pt, base: f32, dist: f32) -> Vec<BoltPiece> {
    let mut state = seed;
    let mut pieces = Vec::with_capacity(BOLT_PIECES);
    let width = 0.45 + dist * 0.0013;
    let ground = *foot;
    let tx = foot[0] + (uniform(&mut state) - 0.5) * 0.1 * dist;
    let tz = foot[2] + (uniform(&mut state) - 0.5) * 0.1 * dist;
    let top = [tx, base + 30.0, tz];
    let mut main = Vec::new();
    let mut branch = Vec::new();
    let mut twig = Vec::new();
    jag(&top, &ground, 5, &mut state, &mut main);
    add(&mut pieces, &main, width * 0.5, 1.0, None);
    let branches = 3 + (split_mix(&mut state) % 3) as i32;
    for _ in 0..branches {
        let at = (main.len() as f32 * (0.08 + 0.67 * uniform(&mut state))) as usize;
        let p = main[cpp::min(at, main.len() - 1)];
        let rem = [ground[0] - p[0], ground[1] - p[1], ground[2] - p[2]];
        let rl = cpp::max(
            (rem[0] * rem[0] + rem[1] * rem[1] + rem[2] * rem[2]).sqrt(),
            1e-3,
        );
        let sa = uniform(&mut state) * 6.2831853;
        let d0 = rem[0] / rl * 0.6 + sa.sin() * 0.8;
        let d1 = rem[1] / rl * 0.6 + (uniform(&mut state) * 0.3 - 0.2);
        let d2 = rem[2] / rl * 0.6 + sa.cos() * 0.8;
        let d = [d0, d1, d2];
        let dl = (d[0] * d[0] + d[1] * d[1] + d[2] * d[2]).sqrt();
        let len = rl * (0.15 + 0.25 * uniform(&mut state));
        let to = [
            p[0] + d[0] / dl * len,
            p[1] + d[1] / dl * len,
            p[2] + d[2] / dl * len,
        ];
        jag(&p, &to, 3, &mut state, &mut branch);
        add(&mut pieces, &branch, width * 0.5 * 0.45, 0.6, Some(0.7));
        if uniform(&mut state) < 0.4 {
            let q = branch[branch.len() / 2];
            let qt = [
                q[0] + (d[0] / dl + sa.sin() * 0.5) * len * 0.5,
                q[1] - len * 0.2,
                q[2] + (d[2] / dl + sa.cos() * 0.5) * len * 0.5,
            ];
            jag(&q, &qt, 2, &mut state, &mut twig);
            add(&mut pieces, &twig, width * 0.5 * 0.28, 0.45, Some(0.7));
        }
    }
    pieces
}

/// D211: an in-cloud strike's channel `dist` metres off: it crawls along under the cloud base from `start`, 1.5 to 4
/// km, dipping a little, with four to six branches forking off sideways and down, some forking once more.
pub fn crawler_shape(seed: u64, start: &Pt, dist: f32) -> Vec<BoltPiece> {
    let mut state = seed ^ 0x0c4a_71e5;
    let mut pieces = Vec::with_capacity(BOLT_PIECES);
    let width = (0.4 + dist * 0.0011) * 1.6; // D212: 1.6 times (thin and faint seen across a storm)
    let a = uniform(&mut state) * 6.2831853;
    let len = 1500.0 + 2500.0 * uniform(&mut state);
    let ex = start[0] + a.sin() * len;
    let ey = start[1] - 60.0 - 140.0 * uniform(&mut state);
    let ez = start[2] + a.cos() * len;
    let end = [ex, ey, ez];
    let mut main = Vec::new();
    let mut branch = Vec::new();
    let mut twig = Vec::new();
    jag(start, &end, 5, &mut state, &mut main);
    add(&mut pieces, &main, width * 0.5, 0.85, Some(0.6));
    let branches = 4 + (split_mix(&mut state) % 3) as i32;
    for _ in 0..branches {
        let q = main[cpp::min(
            (main.len() as f32 * (0.05 + 0.85 * uniform(&mut state))) as usize,
            main.len() - 1,
        )];
        // (The sign's draw first, then the size's: the order clang gave the C++'s two operands.)
        let sign = if uniform(&mut state) < 0.5 { -1.0 } else { 1.0 };
        let side = sign * (0.6 + 0.9 * uniform(&mut state));
        let da = a + side;
        let bl = len * (0.15 + 0.3 * uniform(&mut state));
        let to = [
            q[0] + da.sin() * bl,
            q[1] - bl * (0.05 + 0.25 * uniform(&mut state)),
            q[2] + da.cos() * bl,
        ];
        jag(&q, &to, 3, &mut state, &mut branch);
        add(&mut pieces, &branch, width * 0.5 * 0.45, 0.55, Some(0.6));
        if uniform(&mut state) < 0.45 {
            let r = branch[branch.len() / 2];
            let tt = [
                r[0] + (da + side * 0.5).sin() * bl * 0.4,
                r[1] - bl * 0.15,
                r[2] + (da + side * 0.5).cos() * bl * 0.4,
            ];
            jag(&r, &tt, 2, &mut state, &mut twig);
            add(&mut pieces, &twig, width * 0.5 * 0.28, 0.4, Some(0.6));
        }
    }
    pieces
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn storms_flash_and_calm_does_not() {
        let w = StrikeWorld::default();
        let mut out = [Strike::default(); 64];
        assert_eq!(strikes(0.0, 600.0, 0.5, &w, false, &mut out), 0);
        let n = strikes(0.0, 600.0, 1.0, &w, false, &mut out);
        assert!(n > 50, "{n}");
        assert!(out[..n].windows(2).all(|p| p[0].at < p[1].at));
        let lit = (0..6000)
            .filter(|i| sky_flash_at(f64::from(*i) * 0.1, 1.0, &w, false).light > 0.0)
            .count();
        assert!(lit > 100, "{lit}");
    }

    #[test]
    fn bolts_have_their_pieces() {
        let b = bolt_shape(0x0001_943b_0170, &[0.0, 0.0, 3000.0], 280.0, 3000.0);
        assert!(b.len() > 32 && b.len() <= BOLT_PIECES);
        assert_eq!(b[0].a[1], 310.0);
        assert_eq!(b[31].b, [0.0, 0.0, 3000.0]);
        let c = crawler_shape(0x1943_c4a7, &[0.0, 240.0, 3000.0], 3000.0);
        assert!(c.len() > 32 && c.len() <= BOLT_PIECES);
        let f = SlotFlash {
            strokes: 2,
            amp: [1.0, 0.5, 0.0, 0.0],
            ..SlotFlash::default()
        };
        assert_eq!(bolt_light(&f, -0.1), 0.0);
        assert!(bolt_light(&f, 0.05) > 0.4);
        assert_eq!(bolt_light(&f, 0.7), 0.0);
    }
}
