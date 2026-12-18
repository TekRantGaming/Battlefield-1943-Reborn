// SPDX-License-Identifier: LicenseRef-WeatherSphere
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.

//! The weather's sounds as the reference data plays them: AtmosphereKit's measured sound set (its
//! `presets/audio/weather_sounds_sample.json`, rules in its `docs/runtime.md` sections 8 and 8.1, reference
//! implementation `adapters/godot/atmosphere_kit/ak_audio.gd`) over the measured CC0 set of recordings
//! (`data/sounds/weather`, NOTICE there).
//!
//! - Four drivers, 0 to 1: rain and snow (the share of what falls), wind (`(speed - 0.5) / 16` in m/s) and thunder
//!   (`sqrt(strikes a minute / the most)`). Every half second each bed's target is its curve at its driver; its gain
//!   glides there with a time constant of half a second.
//! - Beds on fixed world axes (+x, -x, +z, -z) are placed 8 m out along them, so they turn with the listener; each leans
//!   with the wind (`1 + lean x wind x dot(axis, upwind)`). Wind beds wobble (a random gain target every period, glided
//!   to linearly), wander in pitch the same way, and have a low pass by their driver.
//! - Rain hits: a one-shot per axis every 0.2 to 1.5 s in light rain only, random gain and pitch, no immediate repeat.
//! - Thunder: each strike's sound 0.15 s a km after it, none past 25 km, its gain by distance (1.3 at 1.55 km to 0.4 at
//!   6.5 km), pitch -3 to +2 semitones, none of the last 5 variants again, at most 3 at once (a new one stops the
//!   oldest), from the strike's bearing.
//! - Shelter: the whole at 0.2 and low-passed to 600 Hz inside (linear in openness to 20 kHz), faded over 0.55 s.
//! - No ducking: the game's own loudness never turns the weather down. Instead the host fades the whole out and in at
//!   its own moments (death, the menus) with [`Inputs::audible`] and its fade times.
//!
//! The caller owns the decoded clips (48 kHz interleaved 16-bit stereo, a mono file doubled), the threads and the
//! locking: it sets [`Inputs`] when it likes, calls [`SoundSet::thunder`] for each strike, and on its sound thread
//! [`SoundSet::mix`] for each block of up to [`BLOCK`] samples, adding the result into its 5.1 output.

#![allow(clippy::needless_range_loop, clippy::excessive_precision)]

/// WeatherSphere's notice mark for this module (see NOTICE), kept in the library by `crate::NOTICE_MARKS`.
pub(crate) const NOTICE_MARK: &str = concat!(
    "WeatherSphere ",
    env!("WEATHERSPHERE_NOTICE_ID"),
    " (core::sound_set) - see NOTICE"
);

/// The mix's sample rate and its largest block.
pub const RATE: f32 = 48000.0;
pub const BLOCK: usize = 256;

/// The clips, by the files' names under `data/sounds/weather`.
pub const CLIP_COUNT: usize = 20;
pub const CLIP_FILES: [&str; CLIP_COUNT] = [
    "rain/LightRain_1.ogg",
    "rain/LightRain_2.ogg",
    "rain/MediumRain_1.ogg",
    "rain/MediumRain_2.ogg",
    "rain/CloseRainLoop.ogg",
    "rain/RainHit_1.ogg",
    "rain/RainHit_2.ogg",
    "rain/RainHit_3.ogg",
    "wind/BrownianNoise_1.ogg",
    "wind/BrownianNoise_2.ogg",
    "wind/BrownianNoise_3.ogg",
    "wind/BrownianNoise_4.ogg",
    "wind/Wind_Whistling.ogg",
    "distant_thunder/DistantThunderLoop.ogg",
    "close_thunder/CloseThunder_1.ogg",
    "close_thunder/CloseThunder_2.ogg",
    "close_thunder/CloseThunder_3.ogg",
    "close_thunder/CloseThunder_4.ogg",
    "close_thunder/CloseThunder_5.ogg",
    "close_thunder/CloseThunder_6.ogg",
];
const LIGHT_1: usize = 0;
const LIGHT_2: usize = 1;
const MEDIUM_1: usize = 2;
const MEDIUM_2: usize = 3;
const CLOSE_RAIN: usize = 4;
const HITS: [usize; 3] = [5, 6, 7];
const BROWN: [usize; 4] = [8, 9, 10, 11];
const WHISTLE: usize = 12;
const DISTANT_THUNDER: usize = 13;
const CLOSE_THUNDER: [usize; 6] = [14, 15, 16, 17, 18, 19];
/// Whether clip `c` is a bed (looped) rather than a one-shot.
pub fn clip_loops(c: usize) -> bool {
    !(HITS.contains(&c) || CLOSE_THUNDER.contains(&c))
}

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
enum Driver {
    Rain,
    Wind,
    Thunder,
}

/// A world axis (x, z), or none (heard as the file is, not placed).
type Axis = Option<[f32; 2]>;
const NX: Axis = Some([-1.0, 0.0]);
const PX: Axis = Some([1.0, 0.0]);
const NZ: Axis = Some([0.0, -1.0]);
const PZ: Axis = Some([0.0, 1.0]);

struct Bed {
    clip: usize,
    driver: Driver,
    curve: &'static [(f32, f32)],
    axis: Axis,
    start: (f32, f32),
    volume_db: f32,
    lean: f32,
    wobble: Option<(f32, f32, f32)>,
    pitch_wander: Option<(f32, f32, f32)>,
    lowpass: Option<&'static [(f32, f32)]>,
    semitones: f32,
}

// The parity set's curves.
const RAIN_LIGHT: &[(f32, f32)] = &[(0.001, 0.0), (0.5, 0.3), (0.999, 0.0)];
const RAIN_MEDIUM: &[(f32, f32)] = &[(0.3, 0.0), (1.0, 0.5)];
const RAIN_CLOSE: &[(f32, f32)] = &[(0.0, 0.0), (0.4, 0.16), (1.0, 0.16)];
const WIND: &[(f32, f32)] = &[
    (0.0, 0.0),
    (0.05, 0.0002),
    (0.1, 0.0013),
    (0.15, 0.0039),
    (0.2, 0.0088),
    (0.25, 0.0165),
    (0.3, 0.0275),
    (0.35, 0.0423),
    (0.4, 0.0615),
    (0.45, 0.0855),
    (0.5, 0.1149),
    (0.55, 0.15),
    (0.6, 0.1914),
    (0.65, 0.2395),
    (0.7, 0.2947),
    (0.75, 0.3575),
    (0.8, 0.4283),
    (0.85, 0.5075),
    (0.9, 0.5956),
    (0.95, 0.693),
    (1.0, 0.8),
];
const WIND_LOWPASS: &[(f32, f32)] = &[
    (0.7807, 3000.0),
    (0.82, 3736.9199),
    (0.86, 4555.3467),
    (0.9, 5445.2456),
    (0.95, 6662.1579),
    (1.0, 8000.0),
];
const WHISTLE_CURVE: &[(f32, f32)] = &[
    (0.6, 0.0),
    (0.65, 0.0109),
    (0.7, 0.0437),
    (0.75, 0.0984),
    (0.8, 0.175),
    (0.85, 0.2734),
    (0.9, 0.3938),
    (0.95, 0.5359),
    (1.0, 0.7),
];
const THUNDER_BED: &[(f32, f32)] = &[
    (0.0, 0.0),
    (0.05, 0.0083),
    (0.1, 0.0251),
    (0.15, 0.0481),
    (0.2, 0.0761),
    (0.25, 0.1088),
    (0.3, 0.1457),
    (0.35, 0.1864),
    (0.4, 0.2308),
    (0.45, 0.2787),
    (0.5, 0.3299),
    (0.55, 0.3842),
    (0.6, 0.4416),
    (0.65, 0.502),
    (0.7, 0.5651),
    (0.75, 0.6311),
    (0.8, 0.6998),
    (0.85, 0.771),
    (0.9, 0.8449),
    (0.95, 0.9212),
    (1.0, 1.0),
];
const HIT_CURVE: &[(f32, f32)] = &[(0.0001, 0.0), (0.05, 0.07), (0.1, 0.07), (0.3, 0.0)];

const fn rain(clip: usize, curve: &'static [(f32, f32)], axis: Axis, start: (f32, f32)) -> Bed {
    Bed {
        clip,
        driver: Driver::Rain,
        curve,
        axis,
        start,
        volume_db: -1.78,
        lean: 0.0,
        wobble: None,
        pitch_wander: None,
        lowpass: None,
        semitones: 0.0,
    }
}
const fn wind(clip: usize, axis: Axis, wobble_period: f32, pitch_period: f32) -> Bed {
    Bed {
        clip,
        driver: Driver::Wind,
        curve: WIND,
        axis,
        start: (1.0, 5.0),
        volume_db: -3.74,
        lean: 0.4,
        wobble: Some((0.7, 1.0, wobble_period)),
        pitch_wander: Some((-3.0, 3.0, pitch_period)),
        lowpass: Some(WIND_LOWPASS),
        semitones: 0.0,
    }
}
/// The parity set's beds, in its order.
const BEDS: [Bed; 15] = [
    rain(LIGHT_1, RAIN_LIGHT, NX, (0.0, 3.9)),
    rain(MEDIUM_1, RAIN_MEDIUM, NX, (0.0, 3.9)),
    rain(LIGHT_2, RAIN_LIGHT, PX, (0.0, 3.9)),
    rain(MEDIUM_2, RAIN_MEDIUM, PX, (0.0, 3.9)),
    rain(LIGHT_1, RAIN_LIGHT, NZ, (4.0, 7.9)),
    rain(MEDIUM_1, RAIN_MEDIUM, NZ, (4.0, 7.9)),
    rain(LIGHT_2, RAIN_LIGHT, PZ, (4.0, 7.9)),
    rain(MEDIUM_2, RAIN_MEDIUM, PZ, (4.0, 7.9)),
    Bed {
        clip: CLOSE_RAIN,
        driver: Driver::Rain,
        curve: RAIN_CLOSE,
        axis: None,
        start: (4.0, 7.0),
        volume_db: -9.63,
        lean: 0.0,
        wobble: None,
        pitch_wander: None,
        lowpass: None,
        semitones: 0.0,
    },
    wind(BROWN[0], NX, 1.0, 0.55),
    wind(BROWN[1], PX, 1.1, 0.75),
    wind(BROWN[2], NZ, 0.95, 0.6),
    wind(BROWN[3], PZ, 1.15, 0.72),
    Bed {
        clip: WHISTLE,
        driver: Driver::Wind,
        curve: WHISTLE_CURVE,
        axis: None,
        start: (0.0, 15.0),
        volume_db: -9.63,
        lean: 0.0,
        wobble: None,
        pitch_wander: None,
        lowpass: None,
        semitones: -2.0,
    },
    Bed {
        clip: DISTANT_THUNDER,
        driver: Driver::Thunder,
        curve: THUNDER_BED,
        axis: None,
        start: (0.0, 90.0),
        volume_db: -9.63,
        lean: 0.0,
        wobble: None,
        pitch_wander: None,
        lowpass: None,
        semitones: 0.0,
    },
];
/// How many beds there are (the order of [`Stats::beds`]).
pub const BED_COUNT: usize = 15;
/// The beds' names, for logs.
pub const BED_NAMES: [&str; BED_COUNT] = [
    "rain_light-x",
    "rain_medium-x",
    "rain_light+x",
    "rain_medium+x",
    "rain_light-z",
    "rain_medium-z",
    "rain_light+z",
    "rain_medium+z",
    "rain_close",
    "wind-x",
    "wind+x",
    "wind-z",
    "wind+z",
    "wind_whistle",
    "distant_thunder",
];
const HIT_AXES: [[f32; 2]; 4] = [[-1.0, 0.0], [1.0, 0.0], [0.0, -1.0], [0.0, 1.0]];
const MASTER_DB: f32 = 1.94;
const UPDATE_S: f32 = 0.5;
const SHELTER_VOLUME: f32 = 0.2;
const SHELTER_LOWPASS: f32 = 600.0;
const SHELTER_FADE_S: f32 = 0.55;
const THUNDER_S_PER_KM: f32 = 0.15;
const THUNDER_MAX_KM: f32 = 25.0;
const THUNDER_DB: f32 = -9.63;
const THUNDER_DISTANCE: &[(f32, f32)] = &[(1.55, 1.3), (6.5, 0.4)];
const THUNDER_NO_REPEAT: usize = 5;
const THUNDER_OVERLAP: usize = 3;

/// The piecewise-linear curve's value at `x` (held flat past its ends).
pub fn curve_gain(curve: &[(f32, f32)], x: f32) -> f32 {
    let Some(&(x0, y0)) = curve.first() else {
        return 0.0;
    };
    if x <= x0 {
        return y0;
    }
    for w in curve.windows(2) {
        let ((ax, ay), (bx, by)) = (w[0], w[1]);
        if x <= bx {
            let t = if bx == ax { 0.0 } else { (x - ax) / (bx - ax) };
            return ay + (by - ay) * t;
        }
    }
    curve[curve.len() - 1].1
}
fn db(v: f32) -> f32 {
    10f32.powf(v / 20.0)
}
fn semitones(st: f32) -> f32 {
    2f32.powf(st / 12.0)
}

/// What the host says, whenever it likes (`#[repr(C)]`).
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct Inputs {
    /// The drivers, 0 to 1 (see the module's notes).
    pub rain: f32,
    pub snow: f32,
    pub wind: f32,
    pub thunder: f32,
    /// How sheltered the listener is, 0 in the open to 1 inside (faded to over 0.55 s).
    pub shelter: f32,
    /// The listener's right and forward (world, y up), when known; else the placed sounds come from the front.
    pub view_known: bool,
    pub right: [f32; 3],
    pub forward: [f32; 3],
    /// Where the wind comes from (world x and z; need not be unit length; zero: no lean).
    pub upwind: [f32; 2],
    /// The player's weather volume, 0 to 1 (glided over 0.1 s: a slider's change is heard at once).
    pub volume: f32,
    /// False: the whole faded out over `fade_out_s` (death, the deploy screen, the menus); true: in over `fade_in_s`.
    pub audible: bool,
    pub fade_out_s: f32,
    pub fade_in_s: f32,
}
impl Default for Inputs {
    fn default() -> Self {
        Inputs {
            rain: 0.0,
            snow: 0.0,
            wind: 0.0,
            thunder: 0.0,
            shelter: 0.0,
            view_known: false,
            right: [1.0, 0.0, 0.0],
            forward: [0.0, 0.0, 1.0],
            upwind: [0.0, 0.0],
            volume: 1.0,
            audible: false,
            fade_out_s: 1.0,
            fade_in_s: 1.0,
        }
    }
}

/// What it plays now, for logs (`#[repr(C)]`).
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Default)]
pub struct Stats {
    /// Each bed's gain heard now (its curve's glide, lean, wobble and shelter, before its volume and the master).
    pub beds: [f32; BED_COUNT],
    /// The rain hits and thunders sounding, the thunders on their way.
    pub hits: u32,
    pub thunders: u32,
    pub thunders_coming: u32,
    /// The shelter now (0 to 1), the whole's volume now (the player's times the fade) and the fade alone.
    pub shelter: f32,
    pub volume: f32,
    pub fade: f32,
    /// The drivers as last taken.
    pub rain: f32,
    pub wind: f32,
    pub thunder: f32,
}

#[derive(Clone, Copy, Default)]
struct Wander {
    from: f32,
    to: f32,
    t: f32,
}

#[derive(Clone, Copy, Default)]
struct Biquad {
    z1: f32,
    z2: f32,
}
#[derive(Clone, Copy)]
struct LowPass {
    b0: f32,
    b1: f32,
    b2: f32,
    a1: f32,
    a2: f32,
}
impl LowPass {
    /// A two-pole low pass at `hz` (Q 0.7071); None at 19 kHz or over (open).
    fn at(hz: f32) -> Option<LowPass> {
        if hz >= 19000.0 {
            return None;
        }
        let w = 2.0 * std::f32::consts::PI * hz.max(20.0) / RATE;
        let (s, c) = w.sin_cos();
        let alpha = s / (2.0 * std::f32::consts::FRAC_1_SQRT_2);
        let a0 = 1.0 + alpha;
        Some(LowPass {
            b0: (1.0 - c) * 0.5 / a0,
            b1: (1.0 - c) / a0,
            b2: (1.0 - c) * 0.5 / a0,
            a1: -2.0 * c / a0,
            a2: (1.0 - alpha) / a0,
        })
    }
    fn run(&self, z: &mut Biquad, x: f32) -> f32 {
        // Transposed direct form II.
        let y = self.b0 * x + z.z1;
        z.z1 = self.b1 * x - self.a1 * y + z.z2;
        z.z2 = self.b2 * x - self.a2 * y;
        y
    }
}

#[derive(Clone, Copy, Default)]
struct BedState {
    gain: f32,
    target: f32,
    playing: bool,
    pos: f64,
    wobble: Wander,
    pitch: Wander,
    low: [Biquad; 2],
    heard: f32,
    amp: f32,
}

#[derive(Clone, Copy)]
struct Voice {
    clip: usize,
    pos: f64,
    rate: f32,
    amp: f32,
    /// Where it comes from (world x and z), or as the file is.
    from: Axis,
    thunder: bool,
    age: u64,
}

#[derive(Clone, Copy)]
struct Coming {
    t: f32,
    km: f32,
    from: Axis,
}

/// The sound set's state between blocks.
pub struct SoundSet {
    pub inputs: Inputs,
    rng: u64,
    beds: [BedState; BED_COUNT],
    drivers: [f32; 3],
    since_update: f32,
    started: bool,
    shelter_now: f32,
    shelter_low: [Biquad; 4],
    volume_now: f32,
    fade_now: f32,
    hit_t: [f32; 4],
    hit_last: [i32; 4],
    voices: Vec<Voice>,
    coming: Vec<Coming>,
    history: Vec<usize>,
    count: u64,
}

impl SoundSet {
    /// A silent set; `seed` its random numbers' start.
    pub fn new(seed: u64) -> Self {
        let mut s = SoundSet {
            inputs: Inputs::default(),
            rng: seed ^ 0x5741_5448_4552_3031,
            beds: [BedState::default(); BED_COUNT],
            drivers: [0.0; 3],
            since_update: 0.0,
            started: false,
            shelter_now: 0.0,
            shelter_low: [Biquad::default(); 4],
            volume_now: 0.0,
            fade_now: 0.0,
            hit_t: [0.0; 4],
            hit_last: [-1; 4],
            voices: Vec::new(),
            coming: Vec::new(),
            history: Vec::new(),
            count: 0,
        };
        for (b, cfg) in s.beds.iter_mut().zip(BEDS.iter()) {
            for (w, c, idle) in [
                (&mut b.wobble, cfg.wobble, 1.0f32),
                (&mut b.pitch, cfg.pitch_wander, 0.0),
            ] {
                let v = match c {
                    Some((lo, hi, _)) => {
                        s.rng = split_mix(s.rng);
                        lo + (hi - lo) * unit(s.rng)
                    }
                    None => idle,
                };
                *w = Wander {
                    from: v,
                    to: v,
                    t: 0.0,
                };
            }
        }
        s
    }

    fn rand(&mut self, lo: f32, hi: f32) -> f32 {
        self.rng = split_mix(self.rng);
        lo + (hi - lo) * unit(self.rng)
    }

    /// A strike `km` away, from the world way (x, z) from the listener (None: not placed): its thunder comes 0.15 s a
    /// km later. None past 25 km.
    pub fn thunder(&mut self, km: f32, from: Axis) {
        if !km.is_finite() || km > THUNDER_MAX_KM || self.coming.len() >= 32 {
            return;
        }
        self.coming.push(Coming {
            t: km.max(0.0) * THUNDER_S_PER_KM,
            km: km.max(0.0),
            from,
        });
    }

    /// Drops what is sounding and on its way (a new round): the beds stay as they are, faded by `audible`.
    pub fn hush(&mut self) {
        self.voices.clear();
        self.coming.clear();
    }

    /// What it plays now.
    pub fn stats(&self) -> Stats {
        let mut s = Stats::default();
        for (o, b) in s.beds.iter_mut().zip(self.beds.iter()) {
            *o = if b.playing { b.heard } else { 0.0 };
        }
        s.hits = self.voices.iter().filter(|v| !v.thunder).count() as u32;
        s.thunders = self.voices.iter().filter(|v| v.thunder).count() as u32;
        s.thunders_coming = self.coming.len() as u32;
        s.shelter = self.shelter_now;
        s.volume = self.volume_now * self.fade_now;
        s.fade = self.fade_now;
        s.rain = self.drivers[0];
        s.wind = self.drivers[1];
        s.thunder = self.drivers[2];
        s
    }

    fn pan(&self, from: [f32; 2]) -> [f32; 4] {
        pan_of(&self.inputs, from)
    }

    /// One block: `n` samples (at most [`BLOCK`]) added into `add` (5.1: front left, front right, centre, LFE, back
    /// left, back right; the centre and LFE untouched). `clips[c]` is clip `c`'s 48 kHz interleaved stereo, or None
    /// while it is not decoded (silent until it is). Returns the samples mixed.
    pub fn mix(
        &mut self,
        clips: &[Option<&[i16]>; CLIP_COUNT],
        n: usize,
        add: &mut [[f32; BLOCK]; 6],
    ) -> usize {
        let n = n.min(BLOCK);
        if n == 0 {
            return 0;
        }
        let dt = n as f32 / RATE;
        let inp = self.inputs;
        // The drivers and the beds' targets every half second.
        self.since_update += dt;
        if self.since_update >= UPDATE_S || !self.started {
            self.since_update = 0.0;
            self.started = true;
            let c = |v: f32| {
                if v.is_finite() {
                    v.clamp(0.0, 1.0)
                } else {
                    0.0
                }
            };
            self.drivers = [c(inp.rain), c(inp.wind), c(inp.thunder)];
            for (b, cfg) in self.beds.iter_mut().zip(BEDS.iter()) {
                b.target = curve_gain(cfg.curve, self.drivers[cfg.driver as usize]);
            }
        }
        // The whole's volume: the player's (glided 0.1 s) times the fade (linear over the host's times).
        let vol = if inp.volume.is_finite() {
            inp.volume.clamp(0.0, 1.0)
        } else {
            0.0
        };
        let v0 = self.volume_now * self.fade_now;
        self.volume_now += (vol - self.volume_now) * (1.0 - (-dt / 0.1f32).exp());
        let (want, fade_s) = if inp.audible {
            (1.0, inp.fade_in_s)
        } else {
            (0.0, inp.fade_out_s)
        };
        self.fade_now = if fade_s > 0.0 {
            move_toward(self.fade_now, want, dt / fade_s)
        } else {
            want
        };
        let v1 = self.volume_now * self.fade_now;
        // Shelter.
        let inside = if inp.shelter.is_finite() {
            inp.shelter.clamp(0.0, 1.0)
        } else {
            0.0
        };
        self.shelter_now = move_toward(self.shelter_now, inside, dt / SHELTER_FADE_S);
        let shelter_gain = 1.0 + (SHELTER_VOLUME - 1.0) * self.shelter_now;
        let shelter_lp =
            LowPass::at(SHELTER_LOWPASS + (20000.0 - SHELTER_LOWPASS) * (1.0 - self.shelter_now));
        let master = db(MASTER_DB);
        let glide = 1.0 - (-dt / UPDATE_S).exp();
        let up = {
            let l = (inp.upwind[0] * inp.upwind[0] + inp.upwind[1] * inp.upwind[1]).sqrt();
            if l > 0.01 {
                [inp.upwind[0] / l, inp.upwind[1] / l]
            } else {
                [0.0, 0.0]
            }
        };
        let mut out = [[0.0f32; BLOCK]; 4]; // front left, front right, back left, back right (before the shelter)
        // The beds.
        for k in 0..BED_COUNT {
            let cfg = &BEDS[k];
            let level = self.drivers[cfg.driver as usize];
            let wob = match cfg.wobble {
                Some((lo, hi, p)) => {
                    let w = self.beds[k].wobble;
                    let (w, v) = self.wander_step(w, lo, hi, p, dt);
                    self.beds[k].wobble = w;
                    v
                }
                None => 1.0,
            };
            let wander = match cfg.pitch_wander {
                Some((lo, hi, p)) => {
                    let w = self.beds[k].pitch;
                    let (w, v) = self.wander_step(w, lo, hi, p, dt);
                    self.beds[k].pitch = w;
                    v
                }
                None => 0.0,
            };
            let u = {
                self.rng = split_mix(self.rng);
                unit(self.rng)
            };
            let b = &mut self.beds[k];
            b.gain += (b.target - b.gain) * glide;
            let lean = match cfg.axis {
                Some(a) => {
                    (1.0 + cfg.lean * self.drivers[1] * (a[0] * up[0] + a[1] * up[1])).max(0.0)
                }
                None => 1.0,
            };
            let heard = b.gain * shelter_gain * lean * wob;
            b.heard = heard;
            let Some(clip) = clips[cfg.clip].filter(|c| c.len() >= 4) else {
                b.playing = false;
                continue;
            };
            let frames = clip.len() / 2;
            if heard > 0.002 {
                if !b.playing {
                    b.playing = true;
                    b.low = [Biquad::default(); 2];
                    b.amp = 0.0;
                    let len_s = frames as f32 / RATE;
                    let (lo, hi) = cfg.start;
                    let start = (lo + (hi - lo) * u) % len_s.max(0.01);
                    b.pos = (start * RATE) as f64;
                }
            } else {
                b.playing = false;
                continue;
            }
            let amp1 = heard * db(cfg.volume_db) * master;
            let amp0 = b.amp;
            b.amp = amp1;
            let rate = semitones(cfg.semitones + wander);
            let lp = cfg.lowpass.and_then(|c| LowPass::at(curve_gain(c, level)));
            let g = cfg.axis.map(|a| pan_of(&inp, a));
            for i in 0..n {
                let (mut l, mut r) = read(clip, frames, b.pos, true);
                b.pos += rate as f64;
                if b.pos >= frames as f64 {
                    b.pos -= frames as f64;
                }
                if let Some(lp) = &lp {
                    l = lp.run(&mut b.low[0], l);
                    r = lp.run(&mut b.low[1], r);
                }
                let a = amp0 + (amp1 - amp0) * (i as f32 + 1.0) / n as f32;
                match g {
                    Some(p) => {
                        let m = 0.5 * (l + r) * a;
                        for c in 0..4 {
                            out[c][i] += m * p[c];
                        }
                    }
                    None => {
                        out[0][i] += l * a;
                        out[1][i] += r * a;
                        out[2][i] += l * a * 0.7;
                        out[3][i] += r * a * 0.7;
                    }
                }
            }
        }
        // The rain hits.
        let voice_shelter = crate::lightning::fixed(crate::lightning::WS_FIX_VOICE_SHELTER);
        let start_gain = if voice_shelter { 1.0 } else { shelter_gain };
        for k in 0..4 {
            self.hit_t[k] -= dt;
            if self.hit_t[k] > 0.0 {
                continue;
            }
            self.hit_t[k] = self.rand(0.2, 1.5);
            let level = curve_gain(HIT_CURVE, self.drivers[0]);
            if level <= 0.0 {
                continue;
            }
            let mut i = (self.rand(0.0, 3.0) as usize).min(2) as i32;
            if i == self.hit_last[k] {
                i = (i + 1) % 3;
            }
            self.hit_last[k] = i;
            let amp = level * self.rand(0.3, 1.0) * start_gain * db(-1.78) * master;
            let rate = semitones(self.rand(-2.0, 2.0));
            self.count += 1;
            if self.voices.len() < 24 {
                self.voices.push(Voice {
                    clip: HITS[i as usize],
                    pos: 0.0,
                    rate,
                    amp,
                    from: Some(HIT_AXES[k]),
                    thunder: false,
                    age: self.count,
                });
            }
        }
        // The thunder on its way.
        let mut k = 0;
        while k < self.coming.len() {
            self.coming[k].t -= dt;
            if self.coming[k].t > 0.0 {
                k += 1;
                continue;
            }
            let c = self.coming.remove(k);
            let nr = THUNDER_NO_REPEAT.min(CLOSE_THUNDER.len() - 1);
            let recent: Vec<usize> = self.history.iter().rev().take(nr).copied().collect();
            let allowed: Vec<usize> = (0..CLOSE_THUNDER.len())
                .filter(|i| !recent.contains(i))
                .collect();
            let pick = if allowed.is_empty() {
                0
            } else {
                allowed[(self.rand(0.0, allowed.len() as f32) as usize).min(allowed.len() - 1)]
            };
            self.history.push(pick);
            if self.history.len() > 16 {
                self.history.remove(0);
            }
            while self.voices.iter().filter(|v| v.thunder).count() >= THUNDER_OVERLAP {
                let oldest = self
                    .voices
                    .iter()
                    .enumerate()
                    .filter(|(_, v)| v.thunder)
                    .min_by_key(|(_, v)| v.age)
                    .map(|(i, _)| i);
                match oldest {
                    Some(i) => {
                        self.voices.remove(i);
                    }
                    None => break,
                }
            }
            let amp = db(THUNDER_DB) * master * curve_gain(THUNDER_DISTANCE, c.km) * start_gain;
            let rate = semitones(self.rand(-3.0, 2.0));
            self.count += 1;
            self.voices.push(Voice {
                clip: CLOSE_THUNDER[pick],
                pos: 0.0,
                rate,
                amp,
                from: c.from,
                thunder: true,
                age: self.count,
            });
        }
        // The one-shots sounding.
        let mut k = 0;
        while k < self.voices.len() {
            let mut v = self.voices[k];
            if voice_shelter {
                v.amp *= shelter_gain;
            }
            let Some(clip) = clips[v.clip].filter(|c| c.len() >= 4) else {
                self.voices.remove(k);
                continue;
            };
            let frames = clip.len() / 2;
            let p = v.from.map(|f| self.pan(f));
            let mut pos = v.pos;
            for i in 0..n {
                if pos >= (frames - 1) as f64 {
                    break;
                }
                let (l, r) = read(clip, frames, pos, false);
                pos += v.rate as f64;
                match p {
                    Some(p) => {
                        let m = 0.5 * (l + r) * v.amp;
                        for c in 0..4 {
                            out[c][i] += m * p[c];
                        }
                    }
                    None => {
                        out[0][i] += l * v.amp;
                        out[1][i] += r * v.amp;
                        out[2][i] += l * v.amp * 0.7;
                        out[3][i] += r * v.amp * 0.7;
                    }
                }
            }
            if pos >= (frames - 1) as f64 {
                self.voices.remove(k);
            } else {
                self.voices[k].pos = pos;
                k += 1;
            }
        }
        // The shelter's low pass on the whole, the volume, into the corners.
        const CH: [usize; 4] = [0, 1, 4, 5];
        for c in 0..4 {
            for i in 0..n {
                let mut x = out[c][i];
                if let Some(lp) = &shelter_lp {
                    x = lp.run(&mut self.shelter_low[c], x);
                } else {
                    self.shelter_low[c] = Biquad::default();
                }
                let v = v0 + (v1 - v0) * (i as f32 + 1.0) / n as f32;
                add[CH[c]][i] += x * v;
            }
        }
        n
    }

    fn wander_step(
        &mut self,
        mut w: Wander,
        lo: f32,
        hi: f32,
        period: f32,
        dt: f32,
    ) -> (Wander, f32) {
        let period = period.max(0.01);
        w.t += dt;
        if w.t >= period {
            w.t %= period;
            w.from = w.to;
            w.to = self.rand(lo, hi);
        }
        (w, w.from + (w.to - w.from) * (w.t / period))
    }
}

/// The four corners' gains (front left, front right, back left, back right) for a sound from the world way `from`
/// (x, z) as the listener faces (from the front when the view is not known).
fn pan_of(i: &Inputs, from: [f32; 2]) -> [f32; 4] {
    let (r, f) = if i.view_known {
        ([i.right[0], i.right[2]], [i.forward[0], i.forward[2]])
    } else {
        ([1.0, 0.0], [0.0, 1.0])
    };
    let rl = (r[0] * r[0] + r[1] * r[1]).sqrt().max(1e-6);
    let fl = (f[0] * f[0] + f[1] * f[1]).sqrt().max(1e-6);
    let side = (from[0] * r[0] + from[1] * r[1]) / rl;
    let front = (from[0] * f[0] + from[1] * f[1]) / fl;
    crate::mix::quad_pan(side.atan2(front))
}
fn move_toward(from: f32, to: f32, step: f32) -> f32 {
    if (to - from).abs() <= step {
        to
    } else {
        from + step * (to - from).signum()
    }
}
fn split_mix(z: u64) -> u64 {
    let mut z = z.wrapping_add(0x9e37_79b9_7f4a_7c15);
    z = (z ^ (z >> 30)).wrapping_mul(0xbf58_476d_1ce4_e5b9);
    z = (z ^ (z >> 27)).wrapping_mul(0x94d0_49bb_1331_11eb);
    z ^ (z >> 31)
}
fn unit(z: u64) -> f32 {
    (z >> 40) as f32 / (1u64 << 24) as f32
}
/// The clip's stereo at fractional frame `pos` (linear between frames; a loop wraps to its start).
fn read(clip: &[i16], frames: usize, pos: f64, looped: bool) -> (f32, f32) {
    let i = pos as usize;
    let t = (pos - i as f64) as f32;
    let i0 = i.min(frames - 1);
    let i1 = if i0 + 1 < frames {
        i0 + 1
    } else if looped {
        0
    } else {
        i0
    };
    let s = 1.0 / 32768.0;
    let (l0, r0) = (clip[2 * i0] as f32 * s, clip[2 * i0 + 1] as f32 * s);
    let (l1, r1) = (clip[2 * i1] as f32 * s, clip[2 * i1 + 1] as f32 * s);
    (l0 + (l1 - l0) * t, r0 + (r1 - r0) * t)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn tone(frames: usize) -> Vec<i16> {
        (0..frames * 2)
            .map(|i| ((i / 2) as f32 * 0.05).sin().mul_add(12000.0, 0.0) as i16)
            .collect()
    }
    fn run(s: &mut SoundSet, clips: &[Option<&[i16]>; CLIP_COUNT], seconds: f32) -> f32 {
        let mut most = 0.0f32;
        for _ in 0..(seconds * RATE / BLOCK as f32) as usize {
            let mut add = [[0.0f32; BLOCK]; 6];
            s.mix(clips, BLOCK, &mut add);
            for c in [0, 1, 4, 5] {
                most = most.max(add[c].iter().fold(0.0f32, |a, v| a.max(v.abs())));
            }
            assert!(add[2].iter().chain(add[3].iter()).all(|v| *v == 0.0));
        }
        most
    }

    #[test]
    fn curves_are_the_parity_sets() {
        assert_eq!(curve_gain(RAIN_LIGHT, 0.5), 0.3);
        assert_eq!(curve_gain(RAIN_LIGHT, 1.0), 0.0);
        assert!((curve_gain(RAIN_MEDIUM, 0.65) - 0.25).abs() < 1e-6);
        assert_eq!(curve_gain(WIND, 1.0), 0.8);
        assert_eq!(curve_gain(THUNDER_DISTANCE, 1.0), 1.3);
        assert_eq!(curve_gain(THUNDER_DISTANCE, 9.0), 0.4);
        assert!((curve_gain(THUNDER_DISTANCE, 4.025) - 0.85).abs() < 1e-5);
    }

    #[test]
    fn silent_until_audible_and_the_volume_scales_all() {
        let t = tone(48000);
        let mut clips: [Option<&[i16]>; CLIP_COUNT] = [None; CLIP_COUNT];
        for c in clips.iter_mut() {
            *c = Some(&t);
        }
        let mut s = SoundSet::new(1);
        s.inputs.rain = 0.6;
        s.inputs.wind = 0.8;
        assert_eq!(run(&mut s, &clips, 2.0), 0.0); // not audible
        s.inputs.audible = true;
        s.inputs.fade_in_s = 0.0;
        let full = run(&mut s, &clips, 3.0);
        assert!(full > 0.01);
        s.inputs.volume = 0.0;
        run(&mut s, &clips, 1.0);
        assert!(run(&mut s, &clips, 0.5) < 1e-4); // the slider at 0: silent
        s.inputs.volume = 0.5;
        let half = run(&mut s, &clips, 2.0);
        assert!(half > 0.2 * full && half < 0.8 * full);
    }

    #[test]
    fn thunder_waits_its_distance_and_never_more_than_three() {
        let t = tone(48000 * 4);
        let mut clips: [Option<&[i16]>; CLIP_COUNT] = [None; CLIP_COUNT];
        for c in CLOSE_THUNDER {
            clips[c] = Some(&t);
        }
        let mut s = SoundSet::new(2);
        s.inputs.audible = true;
        s.inputs.fade_in_s = 0.0;
        s.thunder(2.0, Some([1.0, 0.0]));
        assert_eq!(run(&mut s, &clips, 0.25), 0.0); // 0.3 s on its way
        assert!(run(&mut s, &clips, 0.2) > 0.0);
        for _ in 0..5 {
            s.thunder(0.0, None);
        }
        run(&mut s, &clips, 0.05);
        assert_eq!(s.stats().thunders, 3);
        s.thunder(30.0, None);
        assert_eq!(s.stats().thunders_coming, 0);
    }

    #[test]
    fn no_variant_of_the_last_five_again() {
        let t = tone(4800);
        let mut clips: [Option<&[i16]>; CLIP_COUNT] = [None; CLIP_COUNT];
        for c in CLOSE_THUNDER {
            clips[c] = Some(&t);
        }
        let mut s = SoundSet::new(3);
        s.inputs.audible = true;
        for _ in 0..20 {
            s.thunder(0.0, None);
            run(&mut s, &clips, 0.02);
        }
        for w in s.history.windows(6) {
            for i in 0..5 {
                assert_ne!(w[i], w[5]);
            }
        }
    }

    #[test]
    fn the_deaths_fade_takes_its_time() {
        let t = tone(48000);
        let mut clips: [Option<&[i16]>; CLIP_COUNT] = [None; CLIP_COUNT];
        clips[CLOSE_RAIN] = Some(&t);
        let mut s = SoundSet::new(4);
        s.inputs.rain = 1.0;
        s.inputs.audible = true;
        s.inputs.fade_in_s = 0.0;
        run(&mut s, &clips, 3.0);
        s.inputs.audible = false;
        s.inputs.fade_out_s = 2.5;
        run(&mut s, &clips, 1.25);
        assert!((s.stats().fade - 0.5).abs() < 0.02);
        run(&mut s, &clips, 1.5);
        assert_eq!(s.stats().fade, 0.0);
    }
}
