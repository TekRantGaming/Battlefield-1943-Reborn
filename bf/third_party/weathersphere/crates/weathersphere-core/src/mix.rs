// SPDX-License-Identifier: LicenseRef-WeatherSphere
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.

//! The weather's sound mix: rain in three strengths cross-faded with the weather, the wind with its wind, a far rumble
//! under a storm, and each lightning strike's thunder after the time its sound takes to come (343 m/s), placed round
//! four corner speakers by its bearing; the rain and the wind muffled under cover; the whole turned down for a moment
//! while the game is loud. Also the storm's aim (the level's middle and reach, the groups of players the strikes go
//! for).
//!
//! Ported from the game port's C++ (`cpp/port/weather_mix`, layout plan step 5) operation for operation, in the same
//! order, with no fused multiply-adds: the same samples, bit for bit. The levels and their reasons are in the
//! decisions they come from: D185 (thunder placed round the speakers), D187 and D207 (the weather turned down while
//! the game is loud; the levels against the game's own), D208 and D225 (the strikes' sounds and gains by distance),
//! D212 (the rain quiet above the cloud base), D298 and D299 (the rain and the wind where the listener is).
//!
//! The caller owns the decoded sounds, the threads and the locking: it decodes each file to floats and calls
//! [`resample`] (and [`make_loop`] for a loop), asks [`loop_targets`] ten times a second for what each loop should
//! play and [`strike_shot`] for each lightning strike, and on its sound thread calls [`mix`] for each block of up to
//! [`BLOCK`] samples, adding the result into its 5.1 output.

// The C++'s literals are kept as written (1.5707963f and 0.7071068f round to other floats than the library's
// FRAC_PI_2 and FRAC_1_SQRT_2: the same samples need the same constants).
// The loops index as the C++ did (several arrays at the same place).
#![allow(clippy::approx_constant, clippy::needless_range_loop)]

/// WeatherSphere's notice mark for this module (see NOTICE), kept in the library by `crate::NOTICE_MARKS`.
pub(crate) const NOTICE_MARK: &str = concat!(
    "WeatherSphere ",
    env!("WEATHERSPHERE_NOTICE_ID"),
    " (core::mix) - see NOTICE"
);

use std::io::Write;

use crate::cpp;

/// The mix's sample rate.
pub const RATE: i32 = 48000;

/// The sounds, by the files' names: the loops first, then one per strike.
pub const RAIN_SOFT: i32 = 0;
pub const RAIN_MEDIUM: i32 = 1;
pub const RAIN_STORM: i32 = 2;
pub const WIND_HURRICANE: i32 = 3;
pub const WIND_TORNADO: i32 = 4;
pub const THUNDER_DISTANT: i32 = 5;
pub const STRIKE_CLOSE: i32 = 6;
pub const STRIKE_DISTANT: i32 = 7;
pub const STRIKE_CLOUDS: i32 = 8;
pub const SOUND_COUNT: usize = 9;
/// The loops (the sounds before [`STRIKE_CLOSE`]).
pub const LOOPS: usize = 6;

/// Each sound's file name.
pub const SOUND_FILES: [&str; SOUND_COUNT] = [
    "Rain_soft.mp3",
    "Rain_medium.mp3",
    "Rain_storm.mp3",
    "Wind_hurricane.mp3",
    "Wind_tornado.mp3",
    "Thunder_distant.mp3",
    "Lightning_strike-close.mp3",
    "Lightning_strike-distant.mp3",
    "Lightning_clouds.mp3",
];

/// A block's 5.1 channels (front left, front right, centre, LFE, back left, back right): the mix uses the four
/// corners.
pub const FL: usize = 0;
pub const FR: usize = 1;
pub const BL: usize = 4;
pub const BR: usize = 5;
/// The most samples mixed at once.
pub const BLOCK: usize = 256;

/// A block of 5.1 output, `[channel][sample]`.
pub type Block = [[f32; BLOCK]; 6];

/// The frames a decoded file of `frames` stereo frames at `rate` has at [`RATE`] ([`resample`]'s length); 0 for a
/// rate that is not positive.
pub fn resampled_frames(frames: usize, rate: i32) -> usize {
    if rate <= 0 {
        return 0;
    }
    (frames as f64 * f64::from(RATE) / f64::from(rate)) as usize
}

/// A decoded file's interleaved stereo floats at its own `rate` as 16-bit stereo at [`RATE`] (linear resampling:
/// rain and wind are noise, and the files are 44.1 or 48 kHz), written to `out`, which must hold
/// `2 * resampled_frames(lr.len() / 2, rate)` samples.
pub fn resample_into(lr: &[f32], rate: i32, out: &mut [i16]) {
    let frames = lr.len() / 2;
    let out_frames = resampled_frames(frames, rate).min(out.len() / 2);
    for i in 0..out_frames {
        let src = i as f64 * f64::from(rate) / f64::from(RATE);
        let i0 = cpp::min(src as usize, frames - 1);
        let i1 = cpp::min(i0 + 1, frames - 1);
        let t = (src - i0 as f64) as f32;
        for c in 0..2 {
            let v = lr[i0 * 2 + c] * (1.0 - t) + lr[i1 * 2 + c] * t;
            out[i * 2 + c] = cpp::lround(cpp::clamp(v, -1.0, 1.0) * 32767.0) as i16;
        }
    }
}

/// [`resample_into`], into a new buffer. `lr` should hold at least two frames and `rate` be positive.
pub fn resample(lr: &[f32], rate: i32) -> Vec<i16> {
    let mut out = vec![0i16; resampled_frames(lr.len() / 2, rate) * 2];
    resample_into(lr, rate, &mut out);
    out
}

/// A loop's end faded into its start (equal power, over two seconds or a tenth of it), the faded end cut: played round
/// and round it has no seam. `lr` is interleaved stereo; returns the samples kept (the caller cuts the rest). Under 64
/// frames of fade nothing changes.
pub fn make_loop(lr: &mut [i16]) -> usize {
    let frames = lr.len() / 2;
    let fade = cpp::min((RATE * 2) as usize, frames / 10);
    if fade < 64 {
        return lr.len();
    }
    let keep = frames - fade;
    for i in 0..fade {
        let t = (i as f32 + 0.5) / fade as f32;
        let fin = (t * 1.570_796_3f32).sin();
        let fout = (t * 1.570_796_3f32).cos();
        for c in 0..2 {
            let a = f32::from(lr[i * 2 + c]);
            let b = f32::from(lr[(keep + i) * 2 + c]);
            lr[i * 2 + c] = cpp::clamp(cpp::lround(a * fin + b * fout), -32768, 32767) as i16;
        }
    }
    keep * 2
}

/// A bearing's gains in the four corner speakers (front left, front right, back left, back right): equal power
/// between the two either side of it, the speakers at -30, 30, -110 and 110 degrees. `bearing` in radians from the
/// listener's facing, to the right positive.
pub fn quad_pan(bearing: f32) -> [f32; 4] {
    let mut deg = bearing * 57.295_78f32 + 30.0;
    deg %= 360.0;
    if deg < 0.0 {
        deg += 360.0;
    }
    deg -= 30.0; // -30 to 330, round from the front left
    // (Indices: 0 front left, 1 front right, 2 back left, 3 back right.)
    const PAIRS: [(usize, usize, f32, f32); 4] = [
        (0, 1, -30.0, 30.0),
        (1, 3, 30.0, 110.0),
        (3, 2, 110.0, 250.0),
        (2, 0, 250.0, 330.0),
    ];
    let mut g = [0.0f32; 4];
    for (a, b, from, to) in PAIRS {
        if deg >= from && deg < to {
            let t = (deg - from) / (to - from) * 1.570_796_3f32;
            g[a] = t.cos();
            g[b] = t.sin();
            return g;
        }
    }
    g[0] = 0.707_106_8;
    g[1] = 0.707_106_8;
    g
}

/// Smoothstep from a to b.
pub fn smooth(a: f32, b: f32, x: f32) -> f32 {
    let t = cpp::clamp((x - a) / (b - a), 0.0, 1.0);
    t * t * (3.0 - 2.0 * t)
}

/// A loop's state.
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct Loop {
    /// Now (moved toward `target` a little each sample).
    pub gain: f32,
    /// What the weather asks for.
    pub target: f32,
    /// Its place, frames.
    pub at: usize,
    /// The caller's (when it fell silent; -1 not silent).
    pub silent_since: f64,
    /// Its muffling's low pass (the listener under cover).
    pub low: [f32; 2],
}

impl Default for Loop {
    fn default() -> Self {
        Self {
            gain: 0.0,
            target: 0.0,
            at: 0,
            silent_since: -1.0,
            low: [0.0; 2],
        }
    }
}

/// A strike's thunder, playing or waiting.
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct Shot {
    pub sound: i32,
    /// Frames before it starts (the thunder's way to the listener).
    pub wait: i64,
    pub at: usize,
    pub gain: f32,
    /// Where the sky flashed (world metres, x and z), when the listener was known: the thunder comes from there,
    /// panned by where the listener faces as it plays. Unplaced: from all round, as the file is.
    pub placed: bool,
    pub x: f32,
    pub z: f32,
    pub begun: bool,
    /// Its gains now in the front left, front right, back left and back right speakers.
    pub pan: [f32; 4],
    /// Its low pass now (behind the listener, or under cover, duller).
    pub cut: f32,
    pub low: [f32; 2],
}

impl Default for Shot {
    fn default() -> Self {
        Self {
            sound: 0,
            wait: 0,
            at: 0,
            gain: 1.0,
            placed: false,
            x: 0.0,
            z: 0.0,
            begun: false,
            pan: [0.0; 4],
            cut: 1.0,
            low: [0.0; 2],
        }
    }
}

/// The mix's state between blocks (its strikes' [`Shot`]s are the caller's, handed to [`mix`] with it). The caller
/// sets `volume_target` (0 to 1: its master, effects and weather volumes and its fades), `shelter_target` (1 under
/// cover, 0 in the open), `master` (its master volume, 0 to 1) and each loop's target; [`mix`] moves the rest.
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct MixerState {
    pub loops: [Loop; LOOPS],
    pub volume: f32,
    pub volume_target: f32,
    pub shelter: f32,
    pub shelter_target: f32,
    /// The game's loud moments: how far the weather is turned down now (dB), the game's usual loudness (dB, followed
    /// over some seconds; -200 none yet), its loudness now (power) and how long the turn down is held before it lets
    /// go.
    pub duck_db: f32,
    pub usual_db: f32,
    pub game_power: f32,
    pub duck_hold: f32,
    /// The rain and the wind's own loudness as the game's is measured (power and dB, over about 60 ms, before the turn
    /// down), and the master volume (the game's loudness is taken before it, the weather's after it).
    pub bed_power: f32,
    pub bed_db: f32,
    pub master: f32,
    /// The last block's turn down (eased across the next).
    pub last_duck: f32,
    pub last_duck_shot: f32,
    /// The most it was turned down since the caller last reset it, and the game's loudness then.
    pub duck_most: f32,
    pub duck_game: f32,
}

impl Default for MixerState {
    fn default() -> Self {
        Self {
            loops: [Loop::default(); LOOPS],
            volume: 0.0,
            volume_target: 0.0,
            shelter: 0.0,
            shelter_target: 0.0,
            duck_db: 0.0,
            usual_db: -200.0,
            game_power: 0.0,
            duck_hold: 0.0,
            bed_power: 0.0,
            bed_db: -200.0,
            master: 1.0,
            last_duck: 1.0,
            last_duck_shot: 1.0,
            duck_most: 0.0,
            duck_game: -99.0,
        }
    }
}

/// The listener: where it is and faces (world metres; y up), when known.
#[repr(C)]
#[derive(Debug, Clone, Copy, Default, PartialEq)]
pub struct Listener {
    pub known: bool,
    pub eye: [f32; 3],
    pub right: [f32; 3],
    pub forward: [f32; 3],
}

/// What [`mix`] did: the samples mixed, and the shots kept (moved to the front of the caller's slice, in order).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Mixed {
    pub samples: i32,
    pub shots_kept: usize,
}

fn wave_of<'a>(waves: &[Option<&'a [i16]>; SOUND_COUNT], sound: i32) -> Option<&'a [i16]> {
    usize::try_from(sound)
        .ok()
        .and_then(|s| waves.get(s).copied().flatten())
}

/// One block: the loops at their gains and the strikes due, mixed into `add` (zeroed first; only [`FL`], [`FR`],
/// [`BL`] and [`BR`] written), each sample ready to add into the caller's 5.1 at the same place. `waves[s]` is sound
/// s's interleaved 16-bit stereo or None (not decoded). `game_db`: the game's own loudness in its block (dB, RMS),
/// before its master volume. Returns the samples mixed (`n`, at most [`BLOCK`]) and how many of `shots` are kept:
/// shots that are done, or whose sound is None (or not a sound), are dropped, the rest moved to the front in order.
///
/// The loops at their gains and the strikes due. The file's own stereo: left in the front left and, softer, the back
/// left; so the right. A strike's thunder is panned round the four corners by its bearing, part of the file's stereo
/// kept. Under cover the rain and the wind are quieter and duller; while the game is loud for a moment (an explosion,
/// a shell, gunfire near) the whole is turned down and comes back over a second or so.
pub fn mix(
    m: &mut MixerState,
    shots: &mut [Shot],
    waves: &[Option<&[i16]>; SOUND_COUNT],
    view: &Listener,
    game_db: f32,
    n: i32,
    add: &mut Block,
) -> Mixed {
    for ch in add.iter_mut() {
        ch.fill(0.0); // the rain, the wind and the far rumble
    }
    let mut shot: Block = [[0.0; BLOCK]; 6]; // the strikes' thunder (turned down less in the game's loud moments)
    let n = cpp::min(n, BLOCK as i32);
    let count = usize::try_from(n).unwrap_or(0);
    let dt = n as f32 / RATE as f32;
    let mut game_db = game_db;

    // The game's loud moments: its loudness over the last 60 ms or so (one 5 ms block alone rose and fell with every
    // sound's peaks, and the weather pumped by 4 dB all the time) over its usual (from the first block, rising over
    // 10 s, falling over 1.5 s; never taken under -50 dB). D207: 3 dB over the usual and more turns the rain and the
    // wind down by a dB a dB, and in a loud moment they are also turned down until the game stands 12 dB over them;
    // 18 dB at the most; at once (12 ms), held a quarter second, let go at 10 dB a second. The thunder is turned down
    // by 3 dB at most.
    {
        m.game_power += (10.0f32.powf(game_db / 10.0) - m.game_power) * (1.0 - (-dt / 0.06).exp());
        let now_db = 10.0 * (m.game_power + 1e-12).log10();
        if m.usual_db < -199.0 {
            m.usual_db = now_db;
        }
        m.usual_db += (now_db - m.usual_db)
            * cpp::min(1.0, dt / if now_db > m.usual_db { 10.0 } else { 1.5 });
        game_db = now_db;
        let over = now_db - cpp::max(m.usual_db, -50.0);
        let mut want = cpp::clamp(over - 3.0, 0.0, 18.0);
        // The weather's loudness as the game's is taken (before the master volume).
        let bed_cmp = m.bed_db - 20.0 * cpp::max(m.master, 1e-3).log10();
        if over > 2.0 && m.bed_db > -150.0 {
            want = cpp::max(want, cpp::clamp(bed_cmp + 12.0 - now_db, 0.0, 18.0));
        }
        if want >= m.duck_db {
            m.duck_db += (want - m.duck_db) * (1.0 - (-dt / 0.012).exp());
            m.duck_hold = 0.25;
        } else if m.duck_hold > 0.0 {
            m.duck_hold -= dt;
        } else {
            m.duck_db = cpp::max(want, m.duck_db - 10.0 * dt);
        }
        if m.duck_db > m.duck_most {
            m.duck_most = m.duck_db;
            m.duck_game = game_db;
        }
    }
    m.shelter += cpp::clamp(m.shelter_target - m.shelter, -dt / 0.8, dt / 0.8);
    let shelter = m.shelter;

    // About 1.5 s from silent to full for a loop.
    let loop_step = 1.0f32 / (1.5f32 * RATE as f32);
    for l in 0..LOOPS {
        let p = &mut m.loops[l];
        let Some(w) = waves[l] else { continue };
        let frames = w.len() / 2;
        if frames == 0 {
            continue;
        }
        if p.gain <= 0.0 && p.target <= 0.0 {
            continue;
        }
        // Under cover: the rain most muffled, the wind less, the far rumble least (to about 1.2 kHz, 2 kHz and 5 kHz).
        let li = l as i32;
        let mu = shelter
            * if li <= RAIN_STORM {
                1.0
            } else if li <= WIND_TORNADO {
                0.75
            } else {
                0.45
            };
        let cut = 1.0 - 0.85 * mu;
        let keep = 1.0 - 0.45 * mu;
        for i in 0..count {
            p.gain += cpp::clamp(p.target - p.gain, -loop_step, loop_step);
            if p.at >= frames {
                p.at = 0;
            }
            let g = p.gain * p.gain * keep / 32768.0; // the gain squared: a fade sounds even to the ear
            p.low[0] += (f32::from(w[p.at * 2]) - p.low[0]) * cut;
            p.low[1] += (f32::from(w[p.at * 2 + 1]) - p.low[1]) * cut;
            add[FL][i] += p.low[0] * g;
            add[FR][i] += p.low[1] * g;
            add[BL][i] += p.low[0] * g * 0.7;
            add[BR][i] += p.low[1] * g * 0.7;
            p.at += 1;
        }
    }

    // The listener now, for the thunder's direction.
    let eye = view.eye;
    let view_right = view.right;
    let view_forward = view.forward;
    for s in shots.iter_mut() {
        let Some(w) = wave_of(waves, s.sound) else {
            continue;
        };
        let frames = w.len() / 2;
        let mut i: i32 = 0;
        if s.wait > 0 {
            let skip = cpp::min(s.wait, i64::from(n));
            s.wait -= skip;
            i = skip as i32;
        }
        if i >= n {
            continue;
        }
        // Its direction: behind the listener a little quieter and duller (a low pass to about 3.5 kHz straight
        // behind), which tells front from back on a stereo device too. Unplaced: front and back alike.
        let mut want = [0.5f32; 4];
        let mut want_cut = 1.0f32;
        if s.placed && view.known {
            let dx = s.x - eye[0];
            let dz = s.z - eye[2];
            let rl = view_right[0].hypot(view_right[2]);
            let fl = view_forward[0].hypot(view_forward[2]);
            if dx.hypot(dz) > 1.0 && rl > 1e-3 && fl > 1e-3 {
                let side = (dx * view_right[0] + dz * view_right[2]) / rl;
                let front = (dx * view_forward[0] + dz * view_forward[2]) / fl;
                want = quad_pan(side.atan2(front));
                let behind = cpp::clamp(-front / cpp::max(1.0, side.hypot(front)), 0.0, 1.0);
                for g in want.iter_mut() {
                    *g *= 1.0 - 0.2 * behind;
                }
                want_cut = 1.0 - 0.63 * behind;
            }
        }
        want_cut *= 1.0 - 0.4 * shelter; // under cover, the thunder through the walls
        if !s.begun {
            s.begun = true;
            s.pan = want;
            s.cut = want_cut;
        }
        // How much of the file's own stereo is kept: a close crack's little (a point), the clouds' rumble more (it
        // rolls across the sky). The rest, one sound, panned (twice as loud: on a stereo device the corners fold to
        // about 0.4).
        let spread = if s.sound == STRIKE_CLOSE {
            0.2f32
        } else if s.sound == STRIKE_DISTANT {
            0.35
        } else {
            0.55
        };
        let step = 1.0f32 / (0.05f32 * RATE as f32); // 50 ms to follow the listener's turn
        let g = s.gain * (1.0 - 0.2 * shelter) / 32768.0;
        while i < n && s.at < frames {
            let k = i as usize;
            for (pan, want) in s.pan.iter_mut().zip(want) {
                *pan += cpp::clamp(want - *pan, -step, step);
            }
            s.cut += cpp::clamp(want_cut - s.cut, -step, step);
            s.low[0] += (f32::from(w[s.at * 2]) * g - s.low[0]) * s.cut;
            s.low[1] += (f32::from(w[s.at * 2 + 1]) * g - s.low[1]) * s.cut;
            let one = 0.5 * (s.low[0] + s.low[1]) * (1.0 - spread) * 2.0;
            shot[FL][k] += spread * s.low[0] + one * s.pan[0];
            shot[FR][k] += spread * s.low[1] + one * s.pan[1];
            shot[BL][k] += spread * s.low[0] * 0.7 + one * s.pan[2];
            shot[BR][k] += spread * s.low[1] * 0.7 + one * s.pan[3];
            i += 1;
            s.at += 1;
        }
    }
    // Drop the shots that are done (or have no sound), keeping the rest in order.
    let mut kept = 0;
    for j in 0..shots.len() {
        let s = shots[j];
        let gone = match wave_of(waves, s.sound) {
            None => true,
            Some(w) => s.wait <= 0 && s.at >= w.len() / 2,
        };
        if !gone {
            shots[kept] = s;
            kept += 1;
        }
    }

    // The whole: its volume (0.5 s from silent to full), the game's loud moments, a soft limit (thunder over a storm's
    // rain never clips).
    let mix_step = 1.0f32 / (0.5f32 * RATE as f32);
    // D207, the levels against the game's own (Guadalcanal at 100%, everything at full volume): the game's gunfire
    // measured about -30 dB RMS and its quiet -46 to -58, while a storm's rain and wind stood at -20 and a strike's
    // thunder 781 m off at -13.5 over them. The rain, the wind and the far rumble are taken 18 dB down (a storm about
    // -38, under the gunfire), the strikes 6 dB (the close crack well over the gunfire, every strike well over the
    // rain).
    const BED_TRIM: f32 = 0.1259; // -18 dB
    const THUNDER_TRIM: f32 = 0.5012; // -6 dB
    let duck = 10.0f32.powf(-m.duck_db / 20.0);
    let duck_shot = 10.0f32.powf(-cpp::min(m.duck_db, 3.0) / 20.0);
    let mut bed_sum = 0.0f64;
    for i in 0..count {
        m.volume += cpp::clamp(m.volume_target - m.volume, -mix_step, mix_step);
        let t = (i as i32 + 1) as f32 / n as f32;
        let vv = m.volume * m.volume * BED_TRIM;
        let v = vv * (m.last_duck + (duck - m.last_duck) * t);
        let vs = m.volume
            * m.volume
            * THUNDER_TRIM
            * (m.last_duck_shot + (duck_shot - m.last_duck_shot) * t);
        for c in [FL, FR, BL, BR] {
            let bed = add[c][i] * vv;
            bed_sum += f64::from(bed) * f64::from(bed);
            let x = add[c][i] * v + shot[c][i] * vs;
            add[c][i] = x / (1.0 + 0.15 * x.abs());
        }
    }
    m.last_duck = duck;
    m.last_duck_shot = duck_shot;
    {
        // the rain and the wind's loudness, before the turn down (RMS of the four speakers', over about 60 ms)
        let p = (bed_sum / f64::from(cpp::max(1, 4 * n))) as f32;
        m.bed_power += (p - m.bed_power) * (1.0 - (-dt / 0.06).exp());
        m.bed_db = if m.bed_power > 1e-14 {
            10.0 * m.bed_power.log10()
        } else {
            -200.0
        };
    }
    Mixed {
        samples: n,
        shots_kept: kept,
    }
}

/// A block's mix as a stereo device hears it (the 5.1 folded: the front, the back at 0.707, scaled by 0.586), 16 bit,
/// written to `lr` (2 samples a frame; `n` frames, at most [`BLOCK`] and what `lr` holds).
pub fn fold_to_stereo(add: &Block, n: usize, lr: &mut [i16]) {
    for i in 0..n.min(BLOCK).min(lr.len() / 2) {
        // As SDL's stereo fold: the front, the back at 0.707, scaled by 0.586.
        let l = 0.585_786_4f32 * (add[FL][i] + 0.707_106_8f32 * add[BL][i]);
        let r = 0.585_786_4f32 * (add[FR][i] + 0.707_106_8f32 * add[BR][i]);
        lr[i * 2] = cpp::lround(cpp::clamp(l, -1.0, 1.0) * 32767.0) as i16;
        lr[i * 2 + 1] = cpp::lround(cpp::clamp(r, -1.0, 1.0) * 32767.0) as i16;
    }
}

/// Interleaved 16-bit stereo at [`RATE`] as a WAV file's bytes.
pub fn wav_bytes(lr: &[i16]) -> Vec<u8> {
    let bytes = (lr.len() as u64).wrapping_mul(2) as u32;
    let mut f = Vec::with_capacity(44 + lr.len() * 2);
    f.extend_from_slice(b"RIFF");
    f.extend_from_slice(&36u32.wrapping_add(bytes).to_le_bytes());
    f.extend_from_slice(b"WAVEfmt ");
    f.extend_from_slice(&16u32.to_le_bytes());
    f.extend_from_slice(&1u16.to_le_bytes());
    f.extend_from_slice(&2u16.to_le_bytes());
    f.extend_from_slice(&(RATE as u32).to_le_bytes());
    f.extend_from_slice(&(RATE as u32 * 4).to_le_bytes());
    f.extend_from_slice(&4u16.to_le_bytes());
    f.extend_from_slice(&16u16.to_le_bytes());
    f.extend_from_slice(b"data");
    f.extend_from_slice(&bytes.to_le_bytes());
    for v in lr {
        f.extend_from_slice(&v.to_le_bytes());
    }
    f
}

/// Interleaved 16-bit stereo at [`RATE`] written as a WAV file (an error: it could not be written).
pub fn write_wav(path: &std::path::Path, lr: &[i16]) -> std::io::Result<()> {
    let mut f = std::fs::File::create(path)?;
    f.write_all(&wav_bytes(lr))
}

/// What the weather asks of each loop (0 to 1, before the volume).
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct LoopInputs {
    /// In a round (else every loop silent).
    pub playing: bool,
    /// 0 fair to 1 a storm.
    pub weather: f32,
    /// The storm's strength, 0 to 1.
    pub storm: f32,
    /// The match's wind, 0 to 1.
    pub wind: f32,
    /// The cloud base over the water, metres.
    pub cloud_height: f32,
    pub eye_height_known: bool,
    /// The listener's height over the water, metres.
    pub eye_height: f32,
    pub rain_here_known: bool,
    /// The rain where the listener is (under a rain cloud), 0 to 1.
    pub rain_here: f32,
    pub wind_here_known: bool,
    /// The wind where the listener is, as a share of the match's.
    pub wind_here: f32,
}

impl Default for LoopInputs {
    fn default() -> Self {
        Self {
            playing: false,
            weather: 0.0,
            storm: 0.0,
            wind: 0.0,
            cloud_height: 250.0,
            eye_height_known: false,
            eye_height: 0.0,
            rain_here_known: false,
            rain_here: 0.0,
            wind_here_known: false,
            wind_here: 1.0,
        }
    }
}

/// Each loop's target. Rain falls from 55% of the weather and is full at 95%: soft, medium and storm rain cross-fade
/// along it. The wind follows the wind: the hurricane loop from a fresh breeze, the tornado over it in a gale. The
/// distant rumble under a storm (the lightning's own range, 60 to 95%).
pub fn loop_targets(input: &LoopInputs) -> [f32; LOOPS] {
    let mut want = [0.0f32; LOOPS];
    if !input.playing {
        return want;
    }
    // D212: over the cloud base (its height over the water) the rain falls away to 15% by 200 m over it; under the
    // base, full. Thunder as before.
    let mut above = 0.0f32;
    if input.eye_height_known {
        above = smooth(
            input.cloud_height * 0.85,
            input.cloud_height + 200.0,
            input.eye_height,
        );
    }
    let mut rain = cpp::clamp((input.weather - 0.55) / 0.40, 0.0, 1.0);
    // D298: and the rain where the listener is under a rain cloud.
    if input.rain_here_known {
        rain = cpp::max(rain, input.rain_here);
    }
    if rain > 0.0 {
        want[RAIN_SOFT as usize] =
            0.85 * (1.0 - smooth(0.30, 0.60, rain)) * smooth(0.0, 0.12, rain);
        want[RAIN_MEDIUM as usize] =
            0.85 * smooth(0.20, 0.50, rain) * (1.0 - smooth(0.65, 0.95, rain));
        want[RAIN_STORM as usize] = 0.90 * smooth(0.60, 0.90, rain);
        for l in [RAIN_SOFT, RAIN_MEDIUM, RAIN_STORM] {
            want[l as usize] *= (1.0 - 0.85 * above).sqrt(); // (squared after)
        }
    }
    let tornado = smooth(0.80, 1.0, input.wind);
    // D299: the wind where the listener is (less in a rise's lee, more over a rise, and its gusts), as a share of the
    // match's; the tornado's roar stays the storm's.
    let mut wind = input.wind;
    if input.wind_here_known {
        wind = cpp::clamp(input.wind * input.wind_here, 0.0, 1.0);
    }
    want[WIND_HURRICANE as usize] = 0.70 * smooth(0.15, 0.85, wind) * (1.0 - 0.5 * tornado);
    want[WIND_TORNADO as usize] = 0.65 * tornado;
    // D207: the far rumble 6 dB over the rain and the wind (the gain is squared). D208: heard from outside it too.
    want[THUNDER_DISTANT as usize] =
        0.78 * smooth(0.60, 0.95, cpp::max(input.weather, 0.85 * input.storm));
    want
}

/// A lightning strike's thunder: its shot, how far (metres, at least 150) and the way from the listener to it.
#[repr(C)]
#[derive(Debug, Clone, Copy, Default, PartialEq)]
pub struct StrikeSound {
    pub shot: Shot,
    pub distance: f32,
    pub dx: f32,
    pub dz: f32,
}

/// A lightning strike's thunder. `x`, `z`: its offset from the middle of the 4 km square round the listener (as the
/// sky lights it); `bolt`: a bolt to the ground (else a flash in the clouds); `strength` 0 to 1. With the listener
/// known, the shot is placed where the sky flashed; without, it is unplaced and taken from the square's middle.
pub fn strike_shot(x: f32, z: f32, bolt: bool, strength: f32, view: &Listener) -> StrikeSound {
    let mut s = Shot::default();
    let mut dx = x;
    let mut dz = z;
    if view.known {
        s.placed = true;
        s.x = cpp::add_f32((view.eye[0] / 4000.0).round() * 4000.0, x);
        s.z = cpp::add_f32((view.eye[2] / 4000.0).round() * 4000.0, z);
        dx = s.x - view.eye[0];
        dz = s.z - view.eye[2];
    }
    let distance = cpp::max(150.0f32, dx.hypot(dz));
    // D225: by what it is and how far: a bolt within 350 m the close crack, a bolt further off the distant strike, a
    // flash inside the clouds their rumble.
    s.sound = if !bolt {
        STRIKE_CLOUDS
    } else if distance < 350.0 {
        STRIKE_CLOSE
    } else {
        STRIKE_DISTANT
    };
    s.wait = cpp::trunc_i64(f64::from(distance) / 343.0 * f64::from(RATE));
    // D207, D208, D225: near the players a startling crack, 3.5 at 150 m to 2.8 at 350 m (at least 1.6); a distant
    // strike 2.2 at 350 m to 0.8 at 3 km; the clouds' rumble 1.5 overhead to 0.5 at 3 km.
    let st = strength;
    s.gain = if s.sound == STRIKE_CLOSE {
        cpp::clamp(st * (3.5 - 0.7 * (distance - 150.0) / 200.0), 1.6, 3.5)
    } else if s.sound == STRIKE_DISTANT {
        cpp::clamp(st * (2.2 - 1.4 * (distance - 350.0) / 2650.0), 0.8, 2.2)
    } else {
        cpp::clamp(st * (1.5 - distance / 3000.0), 0.5, 1.5)
    };
    StrikeSound {
        shot: s,
        distance,
        dx,
        dz,
    }
}

/// The level's middle and reach (the hurricane's aim and size, D208, D213): the capture points' middle (x, z), and
/// their farthest from it plus 300 m. None when there are none.
pub fn map_area(points: &[[f64; 2]]) -> Option<(f32, f32, f32)> {
    if points.is_empty() {
        return None;
    }
    let mut x = 0.0f64;
    let mut z = 0.0f64;
    for c in points {
        x = cpp::add_f64(x, c[0]);
        z = cpp::add_f64(z, c[1]);
    }
    x /= points.len() as f64;
    z /= points.len() as f64;
    let mut reach = 0.0f64;
    for c in points {
        reach = cpp::max(reach, (c[0] - x).hypot(c[1] - z));
    }
    Some((x as f32, z as f32, (reach + 300.0) as f32))
}

/// `a < b` for two (x, z) pairs, as C++20's `std::array` has it (through `<=>`, element by element: the first pair
/// of elements that are not equal decides, and a NaN in it makes the whole unordered, so not less).
fn pair_less(a: &[f32; 2], b: &[f32; 2]) -> bool {
    for k in 0..2 {
        if a[k] < b[k] {
            return true;
        }
        if a[k] != b[k] {
            return false; // greater, or unordered
        }
    }
    false
}

/// The places two or more players stand within 120 m of each other (the strikes' targets, D208): each group's middle
/// rounded to 50 m, the groups in order, as x, z pairs (every player's game takes the same ones).
///
/// The order is that of an insertion sort on C++20's `<` for `std::array` (MSVC's `std::sort` for up to 32 groups,
/// which the C++ used): for finite positions any stable sort gives the same; with NaN positions this keeps the C++'s
/// order too.
pub fn player_groups(at: &[[f32; 2]]) -> Vec<[f32; 2]> {
    let mut groups: Vec<[f32; 2]> = Vec::new();
    let mut taken = vec![false; at.len()];
    for i in 0..at.len() {
        if taken[i] {
            continue;
        }
        let mut sx = 0.0f64;
        let mut sz = 0.0f64;
        let mut n = 0i32;
        for j in i..at.len() {
            if taken[j] || (at[j][0] - at[i][0]).hypot(at[j][1] - at[i][1]) > 120.0 {
                continue;
            }
            taken[j] = true;
            sx = cpp::add_f64(sx, f64::from(at[j][0]));
            sz = cpp::add_f64(sz, f64::from(at[j][1]));
            n += 1;
        }
        if n >= 2 {
            let n = f64::from(n);
            groups.push([
                ((sx / n / 50.0).round() * 50.0) as f32,
                ((sz / n / 50.0).round() * 50.0) as f32,
            ]);
        }
    }
    // Insertion sort, as MSVC's _Insertion_sort_unchecked.
    for mid in 1..groups.len() {
        let val = groups[mid];
        if pair_less(&val, &groups[0]) {
            groups.copy_within(0..mid, 1);
            groups[0] = val;
        } else {
            let mut hole = mid;
            while pair_less(&val, &groups[hole - 1]) {
                groups[hole] = groups[hole - 1];
                hole -= 1;
            }
            groups[hole] = val;
        }
    }
    groups
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn quad_pan_ahead_and_behind() {
        let g = quad_pan(0.0);
        assert!((g[0] - g[1]).abs() < 1e-6 && g[2] == 0.0 && g[3] == 0.0);
        let g = quad_pan(std::f32::consts::PI);
        assert!(g[0] == 0.0 && g[1] == 0.0 && (g[2] - g[3]).abs() < 1e-3);
    }

    #[test]
    fn fair_weather_is_quiet_rain_follows_the_storm() {
        let mut li = LoopInputs {
            playing: true,
            ..LoopInputs::default()
        };
        let calm = loop_targets(&li);
        assert_eq!(&calm[..3], &[0.0; 3]);
        li.weather = 1.0;
        let storm = loop_targets(&li);
        assert!(storm[RAIN_STORM as usize] > 0.89 && storm[THUNDER_DISTANT as usize] > 0.77);
        li.playing = false;
        assert_eq!(loop_targets(&li), [0.0; LOOPS]);
    }

    #[test]
    fn a_strike_waits_for_its_sound() {
        let near = strike_shot(0.0, 200.0, true, 1.0, &Listener::default());
        assert_eq!(near.shot.sound, STRIKE_CLOSE);
        assert_eq!(near.shot.wait, (200.0f64 / 343.0 * 48000.0) as i64);
        assert!(!near.shot.placed);
        let far = strike_shot(1500.0, 0.0, true, 1.0, &Listener::default());
        assert_eq!(far.shot.sound, STRIKE_DISTANT);
        let cloud = strike_shot(0.0, 0.0, false, 1.0, &Listener::default());
        assert_eq!((cloud.shot.sound, cloud.distance), (STRIKE_CLOUDS, 150.0));
    }

    #[test]
    fn groups_are_in_order() {
        let g = player_groups(&[
            [500.0, 0.0],
            [510.0, 5.0],
            [-300.0, 0.0],
            [-290.0, 0.0],
            [5000.0, 0.0],
        ]);
        assert_eq!(g, vec![[-300.0, 0.0], [500.0, 0.0]]);
        assert_eq!(map_area(&[]), None);
        assert_eq!(
            map_area(&[[0.0, 0.0], [100.0, 0.0]]),
            Some((50.0, 0.0, 350.0))
        );
    }

    #[test]
    fn a_loop_and_a_shot_mix() {
        let rain: Vec<i16> = (0..20000)
            .map(|i| ((i * 37) % 2000 - 1000) as i16)
            .collect();
        let crack = rain.clone();
        let mut waves: [Option<&[i16]>; SOUND_COUNT] = [None; SOUND_COUNT];
        waves[RAIN_SOFT as usize] = Some(&rain);
        waves[STRIKE_CLOSE as usize] = Some(&crack);
        let mut m = MixerState {
            volume_target: 1.0,
            ..MixerState::default()
        };
        m.loops[0].target = 1.0;
        let mut shots = [
            Shot {
                sound: STRIKE_CLOSE,
                wait: 300,
                ..Shot::default()
            },
            Shot {
                sound: STRIKE_DISTANT, // not decoded: dropped
                ..Shot::default()
            },
        ];
        let mut add: Block = [[0.0; BLOCK]; 6];
        let mut loud = 0.0f32;
        let mut kept = shots.len();
        for _ in 0..200 {
            let r = mix(
                &mut m,
                &mut shots[..kept],
                &waves,
                &Listener::default(),
                -40.0,
                256,
                &mut add,
            );
            assert_eq!(r.samples, 256);
            // The crack (10000 frames after 300 of wait) is kept until it is done; the undecoded one goes at once.
            assert!(r.shots_kept <= 1);
            kept = r.shots_kept;
            loud = loud.max(add[FL].iter().fold(0.0f32, |a, v| a.max(v.abs())));
            assert!(add[2].iter().all(|v| *v == 0.0));
        }
        assert_eq!(kept, 0);
        assert!(loud > 0.0 && loud < 1.0);
        assert!(m.loops[0].gain > 0.0 && m.bed_db > -200.0);
    }

    #[test]
    fn a_loop_has_no_seam() {
        let mut lr: Vec<i16> = (0..4000).map(|i| (i % 300) as i16).collect();
        let keep = make_loop(&mut lr);
        assert_eq!(keep, 3600);
        let mut short = vec![1i16; 600];
        assert_eq!(make_loop(&mut short), 600);
        assert_eq!(resample(&[0.5, -0.5, 0.5, -0.5], 24000).len(), 8);
        assert_eq!(&wav_bytes(&[1, -1])[..4], b"RIFF");
    }
}
