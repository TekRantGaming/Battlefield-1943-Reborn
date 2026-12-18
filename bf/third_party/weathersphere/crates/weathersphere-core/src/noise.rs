// SPDX-License-Identifier: LicenseRef-WeatherSphere
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.

//! The clouds' noise: tiling volumes and a map from fixed seeds (Beachhead's `cloudnoise.rs`, as the renderer had it
//! in C++ until the layout plan's step 6, ported back operation for operation so every byte is the same):
//!
//! - the shape volume (RGBA8, 128^3 in the renderer): R a Perlin fractal remapped by Worley cells ("Perlin-Worley"),
//!   G, B and A Worley fractals of rising frequency ([`shape_volume`]);
//! - the detail volume (RGB8 kept as RGBA8, 32^3): three Worley fractals ([`detail_volume`]);
//! - the weather map (RGBA8, 512^2): r the cover (a value-noise fractal, with cells since D272), g the cloud kind,
//!   b and a the turbulence, the curl of a four-octave Perlin potential (D268) ([`weather_map`]);
//! - each next mip level of a volume ([`halve_volume`]), and the weather map's r and g levels by the share of the map
//!   under them (D297: [`weather_levels`], [`weather_level`]).
//!
//! The D-numbers are the renderer's decisions (Battlefield 1943 Reborn's native-x-renderer docs/decisions.md).

// The loops index as the C++ did (several arrays at the same place).
#![allow(clippy::needless_range_loop)]

/// WeatherSphere's notice mark for this module (see NOTICE), kept in the library by `crate::NOTICE_MARKS`.
pub(crate) const NOTICE_MARK: &str = concat!(
    "WeatherSphere ",
    env!("WEATHERSPHERE_NOTICE_ID"),
    " (core::noise) - see NOTICE"
);

use std::sync::Mutex;
use std::sync::atomic::{AtomicU32, Ordering};

use crate::cpp;

/// The weather map's levels table: for r (0) and g (1), the level under which `i / 64` of the map lies, `i` 0 to 64.
pub type WeatherLevels = [[f32; 65]; 2];

/// SplitMix64's next number.
#[inline]
pub fn split_mix(state: &mut u64) -> u64 {
    *state = state.wrapping_add(0x9e37_79b9_7f4a_7c15);
    let mut z = *state;
    z = (z ^ (z >> 30)).wrapping_mul(0xbf58_476d_1ce4_e5b9);
    z = (z ^ (z >> 27)).wrapping_mul(0x94d0_49bb_1331_11eb);
    z ^ (z >> 31)
}

/// A float in (0, 1] from the next number's top 24 bits.
#[inline]
pub fn uniform(state: &mut u64) -> f32 {
    ((split_mix(state) >> 40) as f32 + 1.0) / 16_777_216.0
}

/// A lattice cell's own state.
#[inline]
fn cell_state(seed: u64, ix: u32, iy: u32, iz: u32) -> u64 {
    let key = (u64::from(iz) << 42) ^ (u64::from(iy) << 21) ^ u64::from(ix);
    seed ^ key.wrapping_mul(0x9e37_79b9_7f4a_7c15)
}

/// The `k`th stream of a seed.
#[inline]
fn stream(seed: u64, k: u64) -> u64 {
    let mut s = seed ^ k.wrapping_mul(0xd6e8_feb8_6659_fd93);
    split_mix(&mut s)
}

/// `v` modulo `n` into 0 to n - 1.
#[inline]
fn wrap(v: i32, n: i32) -> i32 {
    let r = v % n;
    if r < 0 { r + n } else { r }
}

/// A tiling grid of `cells`^3 Worley feature points, one in each cell.
struct WorleyGrid {
    cells: u32,
    points: Vec<[f32; 3]>,
}

impl WorleyGrid {
    fn new(n: u32, seed: u64) -> Self {
        let mut points = Vec::with_capacity((n as usize) * (n as usize) * (n as usize));
        for z in 0..n {
            for y in 0..n {
                for x in 0..n {
                    let mut s = cell_state(seed, x, y, z);
                    let a = uniform(&mut s);
                    let b = uniform(&mut s);
                    let c = uniform(&mut s);
                    points.push([a, b, c]);
                }
            }
        }
        Self { cells: n, points }
    }

    /// 1 at a feature point, falling to 0 a cell away.
    #[inline]
    fn sample(&self, p: &[f32; 3]) -> f32 {
        let c = self.cells as i32;
        let n = self.cells as f32;
        let q = [p[0] * n, p[1] * n, p[2] * n];
        let base = [
            cpp::trunc_i32(q[0].floor()),
            cpp::trunc_i32(q[1].floor()),
            cpp::trunc_i32(q[2].floor()),
        ];
        let cells = self.cells as usize;
        let mut best = 1e30f32;
        for dz in -1..=1 {
            let cz = base[2] + dz;
            let wz = wrap(cz, c);
            for dy in -1..=1 {
                let cy = base[1] + dy;
                let wy = wrap(cy, c);
                for dx in -1..=1 {
                    let cx = base[0] + dx;
                    let f = &self.points
                        [(wz as usize * cells + wy as usize) * cells + wrap(cx, c) as usize];
                    let ex = cx as f32 + f[0] - q[0];
                    let ey = cy as f32 + f[1] - q[1];
                    let ez = cz as f32 + f[2] - q[2];
                    best = cpp::min(best, ex * ex + ey * ey + ez * ez);
                }
            }
        }
        1.0 - cpp::min(best.sqrt(), 1.0)
    }
}

#[inline]
fn worley_fbm(a: &WorleyGrid, b: &WorleyGrid, c: &WorleyGrid, p: &[f32; 3]) -> f32 {
    0.625 * a.sample(p) + 0.25 * b.sample(p) + 0.125 * c.sample(p)
}

const GRADIENTS: [[f32; 3]; 12] = [
    [1.0, 1.0, 0.0],
    [-1.0, 1.0, 0.0],
    [1.0, -1.0, 0.0],
    [-1.0, -1.0, 0.0],
    [1.0, 0.0, 1.0],
    [-1.0, 0.0, 1.0],
    [1.0, 0.0, -1.0],
    [-1.0, 0.0, -1.0],
    [0.0, 1.0, 1.0],
    [0.0, -1.0, 1.0],
    [0.0, 1.0, -1.0],
    [0.0, -1.0, -1.0],
];

/// `a + (b - a) * t`: [`crate::maths::lerp`] without its care for two NaNs (the noise's points are never NaN).
#[inline]
fn lerp(a: f32, b: f32, t: f32) -> f32 {
    a + (b - a) * t
}

#[inline]
fn fade(t: f32) -> f32 {
    t * t * t * (t * (t * 6.0 - 15.0) + 10.0)
}

/// Gradient noise tiling over `cells`, -1 to 1.
#[inline]
fn perlin(p: &[f32; 3], cells: u32, seed: u64) -> f32 {
    let c = cells as i32;
    let n = cells as f32;
    let q = [p[0] * n, p[1] * n, p[2] * n];
    let base = [q[0].floor(), q[1].floor(), q[2].floor()];
    let t = [q[0] - base[0], q[1] - base[1], q[2] - base[2]];
    let i = [
        cpp::trunc_i32(base[0]),
        cpp::trunc_i32(base[1]),
        cpp::trunc_i32(base[2]),
    ];
    let u = [fade(t[0]), fade(t[1]), fade(t[2])];
    // (Inlined: a closure the optimiser left as a call took the noise half as long again as the C++'s.)
    #[inline(always)]
    fn corner_at(i: &[i32; 3], t: &[f32; 3], c: i32, seed: u64, dx: i32, dy: i32, dz: i32) -> f32 {
        let mut s = cell_state(
            seed,
            wrap(i[0] + dx, c) as u32,
            wrap(i[1] + dy, c) as u32,
            wrap(i[2] + dz, c) as u32,
        );
        let g = &GRADIENTS[(split_mix(&mut s) % 12) as usize];
        g[0] * (t[0] - dx as f32) + g[1] * (t[1] - dy as f32) + g[2] * (t[2] - dz as f32)
    }
    let corner = |dx: i32, dy: i32, dz: i32| corner_at(&i, &t, c, seed, dx, dy, dz);
    let x00 = lerp(corner(0, 0, 0), corner(1, 0, 0), u[0]);
    let x10 = lerp(corner(0, 1, 0), corner(1, 1, 0), u[0]);
    let x01 = lerp(corner(0, 0, 1), corner(1, 0, 1), u[0]);
    let x11 = lerp(corner(0, 1, 1), corner(1, 1, 1), u[0]);
    cpp::clamp(
        lerp(lerp(x00, x10, u[1]), lerp(x01, x11, u[1]), u[2]),
        -1.0,
        1.0,
    )
}

/// Five octaves of [`perlin`], 0 to 1.
#[inline]
fn perlin_fbm(p: &[f32; 3], cells: u32, seed: u64) -> f32 {
    let mut sum = 0.0f32;
    let mut amp = 1.0f32;
    for o in 0..5u32 {
        sum += amp * perlin(p, cells << o, seed.wrapping_add(u64::from(o)));
        amp *= 0.5;
    }
    cpp::clamp(0.5 + 0.5 * sum, 0.0, 1.0)
}

#[inline]
fn to_u8(v: f32) -> u8 {
    cpp::lround(cpp::clamp(v, 0.0, 1.0) * 255.0) as u8
}

#[inline]
fn remap01(v: f32, lo: f32, hi: f32) -> f32 {
    cpp::clamp((v - lo) / (hi - lo), 0.0, 1.0)
}

/// A texel's middle along one axis, 0 to 1.
#[inline]
fn centre(i: u32, size: u32) -> f32 {
    (i as f32 + 0.5) / size as f32
}

/// The bytes a volume of `size`^3 texels of 4 bytes takes (None if it does not fit in memory's sizes).
pub fn volume_len(size: u32) -> Option<usize> {
    (size as usize)
        .checked_mul(size as usize)?
        .checked_mul(size as usize)?
        .checked_mul(4)
        .filter(|&n| n <= isize::MAX as usize)
}

/// What makes one texel: `(x, y, z, its 4 bytes)`.
type Texel<'a> = &'a (dyn Fn(u32, u32, u32, &mut [u8]) + Sync);

/// Fills `out` (`size`^3 texels of 4 bytes, x fastest) slice by slice with `texel(x, y, z, its 4 bytes)`, on up to 16
/// threads (as many as the processor has, no more than the slices). The texels do not depend on the threads.
fn fill_volume(size: u32, out: &mut [u8], texel: Texel) {
    let slice = size as usize * size as usize * 4;
    if size == 0 || slice == 0 {
        return;
    }
    let threads = std::thread::available_parallelism().map_or(1, |n| n.get());
    let threads = cpp::clamp(
        u32::try_from(threads).unwrap_or(u32::MAX),
        1,
        cpp::min(size, 16),
    );
    let slices: Vec<Mutex<&mut [u8]>> = out.chunks_mut(slice).map(Mutex::new).collect();
    let next = AtomicU32::new(0);
    std::thread::scope(|scope| {
        for _ in 0..threads {
            scope.spawn(|| {
                loop {
                    let z = next.fetch_add(1, Ordering::Relaxed);
                    if z >= size {
                        break;
                    }
                    let mut s = slices[z as usize].lock().unwrap_or_else(|e| e.into_inner());
                    for y in 0..size {
                        for x in 0..size {
                            let at = (y as usize * size as usize + x as usize) * 4;
                            texel(x, y, z, &mut s[at..at + 4]);
                        }
                    }
                }
            });
        }
    });
}

/// The shape volume (`size`^3 RGBA8, x fastest) into `out`, which holds [`volume_len`]`(size)` bytes. R: a five
/// octave Perlin fractal remapped by the first three Worley fractals ("Perlin-Worley"); G, B, A: Worley fractals of
/// rising frequency (cells of 4 to 128 across the volume).
pub fn shape_volume_into(size: u32, seed: u64, out: &mut [u8]) {
    let ws = stream(seed, 1);
    let ps = stream(seed, 2);
    let grids: Vec<WorleyGrid> = (0..6u32)
        .map(|k| WorleyGrid::new(4u32 << k, ws.wrapping_add(u64::from(k))))
        .collect();
    fill_volume(size, out, &|x, y, z, o: &mut [u8]| {
        let p = [centre(x, size), centre(y, size), centre(z, size)];
        let w: [f32; 6] = std::array::from_fn(|i| grids[i].sample(&p));
        let fbm = |i: usize| 0.625 * w[i] + 0.25 * w[i + 1] + 0.125 * w[i + 2];
        o[0] = to_u8(remap01(perlin_fbm(&p, 4, ps), fbm(0) - 1.0, 1.0));
        o[1] = to_u8(fbm(1));
        o[2] = to_u8(fbm(2));
        o[3] = to_u8(fbm(3));
    });
}

/// [`shape_volume_into`] into a new buffer.
pub fn shape_volume(size: u32, seed: u64) -> Vec<u8> {
    let mut v = vec![0u8; volume_len(size).unwrap_or(0)];
    shape_volume_into(size, seed, &mut v);
    v
}

/// The detail volume (`size`^3 texels of 4 bytes) into `out`: three Worley fractals in RGB, A 255.
pub fn detail_volume_into(size: u32, seed: u64, out: &mut [u8]) {
    let ws = stream(seed, 3);
    let grids: Vec<WorleyGrid> = (0..5u32)
        .map(|k| WorleyGrid::new(4u32 << k, ws.wrapping_add(u64::from(k))))
        .collect();
    fill_volume(size, out, &|x, y, z, o: &mut [u8]| {
        let p = [centre(x, size), centre(y, size), centre(z, size)];
        let w: [f32; 5] = std::array::from_fn(|i| grids[i].sample(&p));
        for c in 0..3 {
            o[c] = to_u8(0.625 * w[c] + 0.25 * w[c + 1] + 0.125 * w[c + 2]);
        }
        o[3] = 255;
    });
}

/// [`detail_volume_into`] into a new buffer.
pub fn detail_volume(size: u32, seed: u64) -> Vec<u8> {
    let mut v = vec![0u8; volume_len(size).unwrap_or(0)];
    detail_volume_into(size, seed, &mut v);
    v
}

#[inline]
fn value_noise(px: f32, py: f32, cells: u32, seed: u64) -> f32 {
    let c = cells as i32;
    let n = cells as f32;
    let qx = px * n;
    let qy = py * n;
    let fx = qx.floor();
    let fy = qy.floor();
    let tx = fade(qx - fx);
    let ty = fade(qy - fy);
    let at = |dx: i32, dy: i32| -> f32 {
        let mut s = cell_state(
            seed,
            wrap(cpp::trunc_i32(fx) + dx, c) as u32,
            wrap(cpp::trunc_i32(fy) + dy, c) as u32,
            0,
        );
        uniform(&mut s)
    };
    lerp(
        lerp(at(0, 0), at(1, 0), tx),
        lerp(at(0, 1), at(1, 1), tx),
        ty,
    )
}

#[inline]
fn value_fbm(px: f32, py: f32, cells: u32, seed: u64) -> f32 {
    let mut sum = 0.0f32;
    let mut amp = 1.0f32;
    let mut norm = 0.0f32;
    for o in 0..4u32 {
        sum += amp * value_noise(px, py, cells << o, seed.wrapping_add(u64::from(o)));
        norm += amp;
        amp *= 0.5;
    }
    sum / norm
}

/// The bytes a map of `size`^2 texels of 4 bytes takes.
pub fn map_len(size: u32) -> Option<usize> {
    (size as usize)
        .checked_mul(size as usize)?
        .checked_mul(4)
        .filter(|&n| n <= isize::MAX as usize)
}

/// The weather map (`size`^2 RGBA8, x fastest) into `out` ([`map_len`]`(size)` bytes). r the cover: a four octave
/// value-noise fractal, and (unless `smooth`, the map before D272) a little over half of it cells of three sizes, so a
/// mass of cloud is a field of heaps with gaps between them (after three-geospatial's local weather, a cell noise:
/// Takram, MIT); g the cloud kind (two octaves); b and a the turbulence (D268, after three-geospatial's turbulence
/// texture): the curl of a four octave Perlin potential, three swirls across at its largest, each octave's push a third
/// of the one before's, each component scaled into -1 to 1 and kept as 0 to 1.
pub fn weather_map_into(size: u32, seed: u64, smooth: bool, out: &mut [u8]) {
    let rs = stream(seed, 4);
    let gs = stream(seed, 5);
    let ts = stream(seed, 6);
    let count = size as usize * size as usize;
    let mut potential = vec![0.0f32; count];
    let cells_a = WorleyGrid::new(8, stream(seed, 7));
    let cells_b = WorleyGrid::new(16, stream(seed, 8));
    let cells_c = WorleyGrid::new(32, stream(seed, 9));
    for y in 0..size {
        for x in 0..size {
            let i = y as usize * size as usize + x as usize;
            let mut cover = value_fbm(centre(x, size), centre(y, size), 4, rs);
            if !smooth {
                let q = [centre(x, size), centre(y, size), 0.5];
                cover = 0.45 * cover + 0.55 * (worley_fbm(&cells_a, &cells_b, &cells_c, &q) - 0.12);
            }
            out[i * 4] = to_u8(cover);
            out[i * 4 + 1] = to_u8(value_fbm(centre(x, size), centre(y, size), 2, gs));
            let p = [centre(x, size), centre(y, size), 0.37];
            let mut sum = 0.0f32;
            let mut amp = 1.0f32;
            for o in 0..4u32 {
                sum += amp * perlin(&p, 3u32 << o, ts.wrapping_add(u64::from(o)));
                amp *= 1.0 / 6.0;
            }
            potential[i] = sum;
        }
    }
    let mut curl = vec![0.0f32; count * 2];
    let mut most = 1e-6f32;
    let n = size as i32;
    let at =
        |ax: i32, ay: i32| potential[wrap(ay, n) as usize * size as usize + wrap(ax, n) as usize];
    for y in 0..n {
        for x in 0..n {
            let cx = at(x, y + 1) - at(x, y - 1);
            let cy = -(at(x + 1, y) - at(x - 1, y));
            let i = y as usize * size as usize + x as usize;
            curl[i * 2] = cx;
            curl[i * 2 + 1] = cy;
            most = cpp::max(most, cpp::max(cx.abs(), cy.abs()));
        }
    }
    for i in 0..count {
        out[i * 4 + 2] = to_u8(0.5 + 0.5 * curl[i * 2] / most);
        out[i * 4 + 3] = to_u8(0.5 + 0.5 * curl[i * 2 + 1] / most);
    }
}

/// [`weather_map_into`] into a new buffer.
pub fn weather_map(size: u32, seed: u64, smooth: bool) -> Vec<u8> {
    let mut v = vec![0u8; map_len(size).unwrap_or(0)];
    weather_map_into(size, seed, smooth, &mut v);
    v
}

/// The next mip level of a volume of 4 byte texels (`src`: `size`^3) into `dst` ((`size` / 2)^3): each texel the mean
/// of 2x2x2, rounded half up.
pub fn halve_volume_into(src: &[u8], size: u32, dst: &mut [u8]) {
    let n = size / 2;
    let size = size as usize;
    let nn = n as usize;
    for z in 0..nn {
        for y in 0..nn {
            for x in 0..nn {
                for c in 0..4 {
                    let mut sum = 0u32;
                    for k in 0..8usize {
                        sum += u32::from(
                            src[(((z * 2 + (k >> 2)) * size + y * 2 + ((k >> 1) & 1)) * size
                                + x * 2
                                + (k & 1))
                                * 4
                                + c],
                        );
                    }
                    dst[((z * nn + y) * nn + x) * 4 + c] = ((sum + 4) / 8) as u8;
                }
            }
        }
    }
}

/// [`halve_volume_into`] into a new buffer.
pub fn halve_volume(src: &[u8], size: u32) -> Vec<u8> {
    let mut v = vec![0u8; volume_len(size / 2).unwrap_or(0)];
    halve_volume_into(src, size, &mut v);
    v
}

/// D297: the weather map's r and g levels by the share of the map under them: for each channel and `k` 0 to 64, the
/// level (0 to 1, in the texels' units) that `k / 64` of the map's texels lie under, within a level's own texels as far
/// as the share wanted goes into them. `data`: the map's RGBA8 texels.
pub fn weather_levels(data: &[u8]) -> WeatherLevels {
    let mut levels = [[0.0f32; 65]; 2];
    for (c, level) in levels.iter_mut().enumerate() {
        let mut count = [0u32; 256];
        for i in (c..data.len()).step_by(4) {
            count[data[i] as usize] += 1;
        }
        let total = (data.len() / 4) as f64;
        let mut under = 0.0f64;
        let mut v = 0usize;
        for (k, out) in level.iter_mut().enumerate() {
            let want = total * k as f64 / 64.0;
            while v < 255 && under + f64::from(count[v]) < want {
                under += f64::from(count[v]);
                v += 1;
            }
            let into = if count[v] > 0 {
                cpp::clamp((want - under) / f64::from(count[v]), 0.0, 1.0)
            } else {
                0.5
            };
            *out = ((v as f64 - 0.5 + into) / 255.0) as f32;
        }
    }
    levels
}

/// D297: the level of the weather map's r (`channel` 0) or g (1) that `share_under` of the map lies under (0 to 1; a
/// share that is not a number counts as a half): a cover `c` of the map over a level is `weather_level(.., 1 - c)`.
/// Without the table (`levels` None: the map is not made yet), the share itself.
pub fn weather_level(levels: Option<&WeatherLevels>, channel: i32, share_under: f32) -> f32 {
    let s = cpp::clamp(
        if share_under.is_finite() {
            share_under
        } else {
            0.5
        },
        0.0,
        1.0,
    );
    let Some(levels) = levels else {
        return s;
    };
    let q = &levels[cpp::clamp(channel, 0, 1) as usize];
    let f = s * 64.0;
    let i = cpp::min(cpp::trunc_i32(f), 63) as usize;
    q[i] + (q[i + 1] - q[i]) * (f - i as f32)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn split_mix_is_splitmix64() {
        // SplitMix64 from 0: its well-known first outputs.
        let mut s = 0u64;
        assert_eq!(split_mix(&mut s), 0xe220_a839_7b1d_cdaf);
        assert_eq!(split_mix(&mut s), 0x6e78_9e6a_a1b9_65f4);
    }

    #[test]
    fn volumes_have_their_sizes_and_do_not_depend_on_threads() {
        let a = shape_volume(8, 1942);
        assert_eq!(a.len(), 8 * 8 * 8 * 4);
        assert_eq!(a, shape_volume(8, 1942));
        let d = detail_volume(8, 1943);
        assert!(d.chunks(4).all(|t| t[3] == 255));
        assert_eq!(halve_volume(&a, 8).len(), 4 * 4 * 4 * 4);
        let w = weather_map(16, 1944, false);
        assert_eq!(w.len(), 16 * 16 * 4);
        assert_ne!(w, weather_map(16, 1944, true));
    }

    #[test]
    fn halving_rounds_the_mean() {
        let src: Vec<u8> = (0..8 * 4).map(|i| (i % 4 * 10 + i / 4) as u8).collect();
        let dst = halve_volume(&src, 2);
        // channel c: the mean of c*10 + 0..8 = c*10 + 3.5, rounded half up.
        assert_eq!(dst, vec![4, 14, 24, 34]);
    }

    #[test]
    fn levels_follow_the_share() {
        let w = weather_map(32, 1944, false);
        let l = weather_levels(&w);
        for c in 0..2 {
            assert!(l[c].windows(2).all(|p| p[0] <= p[1]));
        }
        assert_eq!(weather_level(None, 0, 0.25), 0.25);
        assert_eq!(weather_level(None, 0, f32::NAN), 0.5);
        assert_eq!(weather_level(Some(&l), 0, 0.0), l[0][0]);
        assert_eq!(weather_level(Some(&l), 5, 1.0), l[1][64]);
    }
}
