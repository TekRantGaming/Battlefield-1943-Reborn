// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.

//! The weather's sound mix through the C interface (`weathersphere_core::mix`). The structs are the core's own
//! `#[repr(C)]` ones; a sound is a `WsWave` (its interleaved 16-bit stereo, borrowed for the call).

use std::ffi::{CStr, c_char};

use weathersphere_core::mix::{
    self, BLOCK, Block, LOOPS, Listener, Loop, LoopInputs, MixerState, SOUND_COUNT, Shot,
    StrikeSound,
};

use crate::guarded;

pub type WsLoop = Loop;
pub type WsShot = Shot;
pub type WsMixerState = MixerState;
pub type WsListener = Listener;
pub type WsLoopInputs = LoopInputs;
pub type WsStrikeSound = StrikeSound;

/// A decoded sound: `len` interleaved 16-bit stereo samples at 48 kHz (`lr` may be null when `len` is 0).
#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct WsWave {
    pub lr: *const i16,
    pub len: usize,
}

/// The sound files' names, NUL-terminated.
static SOUND_FILES_C: [&str; SOUND_COUNT] = [
    "Rain_soft.mp3\0",
    "Rain_medium.mp3\0",
    "Rain_storm.mp3\0",
    "Wind_hurricane.mp3\0",
    "Wind_tornado.mp3\0",
    "Thunder_distant.mp3\0",
    "Lightning_strike-close.mp3\0",
    "Lightning_strike-distant.mp3\0",
    "Lightning_clouds.mp3\0",
];

/// Sound `sound`'s file name ("Rain_soft.mp3", ...): a static string; null for a number that is not a sound.
#[unsafe(no_mangle)]
pub extern "C" fn ws_mix_sound_file(sound: i32) -> *const c_char {
    usize::try_from(sound)
        .ok()
        .and_then(|s| SOUND_FILES_C.get(s))
        .map_or(std::ptr::null(), |s| s.as_ptr().cast())
}

#[unsafe(no_mangle)]
pub extern "C" fn ws_mixer_state_default() -> WsMixerState {
    MixerState::default()
}
#[unsafe(no_mangle)]
pub extern "C" fn ws_shot_default() -> WsShot {
    Shot::default()
}
#[unsafe(no_mangle)]
pub extern "C" fn ws_loop_inputs_default() -> WsLoopInputs {
    LoopInputs::default()
}

/// The frames a file of `frames` stereo frames at `rate` has once resampled to 48 kHz (0 for a rate not positive).
#[unsafe(no_mangle)]
pub extern "C" fn ws_mix_resampled_frames(frames: usize, rate: i32) -> usize {
    mix::resampled_frames(frames, rate)
}

/// `len` interleaved stereo floats at `rate` resampled to 48 kHz 16-bit into `out` (`out_len` samples; it should
/// hold 2 * ws_mix_resampled_frames(len / 2, rate)).
///
/// # Safety
/// `lr` is valid for `len` reads and `out` for `out_len` writes (either may be null with its length 0).
#[unsafe(no_mangle)]
pub unsafe extern "C" fn ws_mix_resample(
    lr: *const f32,
    len: usize,
    rate: i32,
    out: *mut i16,
    out_len: usize,
) {
    if lr.is_null() || out.is_null() || len == 0 || out_len == 0 {
        return;
    }
    // SAFETY: the caller promises both buffers.
    let (lr, out) = unsafe {
        (
            std::slice::from_raw_parts(lr, len),
            std::slice::from_raw_parts_mut(out, out_len),
        )
    };
    guarded((), || mix::resample_into(lr, rate, out));
}

/// A loop's end faded into its start (`len` interleaved samples): returns the samples kept (the caller cuts the rest).
///
/// # Safety
/// `lr` is valid for `len` reads and writes (or null with `len` 0).
#[unsafe(no_mangle)]
pub unsafe extern "C" fn ws_mix_make_loop(lr: *mut i16, len: usize) -> usize {
    if lr.is_null() || len == 0 {
        return len;
    }
    // SAFETY: the caller promises the buffer.
    let lr = unsafe { std::slice::from_raw_parts_mut(lr, len) };
    guarded(len, || mix::make_loop(lr))
}

/// A bearing's gains in the four corner speakers (front left, front right, back left, back right) into `g`.
///
/// # Safety
/// `g` is null or valid for 4 floats of writes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn ws_mix_quad_pan(bearing: f32, g: *mut f32) {
    if g.is_null() {
        return;
    }
    let v = guarded([0.0; 4], || mix::quad_pan(bearing));
    // SAFETY: the caller promises 4 writable floats.
    unsafe { std::ptr::copy_nonoverlapping(v.as_ptr(), g, 4) };
}

/// Smoothstep from a to b.
#[unsafe(no_mangle)]
pub extern "C" fn ws_mix_smooth(a: f32, b: f32, x: f32) -> f32 {
    mix::smooth(a, b, x)
}

/// One block of the mix (`weathersphere_core::mix::mix`): the state `m`, the strikes' `*shot_count` shots at `shots`
/// (the ones kept moved to the front in order, `*shot_count` set to how many), `waves` (WS_SOUND_COUNT pointers, each
/// null when that sound is not decoded), the listener, the game's loudness, `n` samples (at most WS_BLOCK) into `add`
/// (`float add[6][WS_BLOCK]`). Returns the samples mixed; 0 (and nothing touched) for a null `m`, `waves` or `add`.
///
/// # Safety
/// Every pointer is null or valid: `shots` for `*shot_count` shots, `waves` for WS_SOUND_COUNT pointers each null or to
/// a valid WsWave whose samples stay alive for the call, `add` for 6 * WS_BLOCK floats.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn ws_mix(
    m: *mut WsMixerState,
    shots: *mut WsShot,
    shot_count: *mut usize,
    waves: *const *const WsWave,
    view: *const WsListener,
    game_db: f32,
    n: i32,
    add: *mut [f32; BLOCK],
) -> i32 {
    if m.is_null() || waves.is_null() || add.is_null() {
        return 0;
    }
    // SAFETY: the caller promises every pointer is null or valid, as documented.
    unsafe {
        let m = &mut *m;
        let add = &mut *add.cast::<Block>();
        let view = view.as_ref().copied().unwrap_or_default();
        let count = if shots.is_null() || shot_count.is_null() {
            0
        } else {
            *shot_count
        };
        let shots_slice: &mut [WsShot] = if count == 0 {
            &mut []
        } else {
            std::slice::from_raw_parts_mut(shots, count)
        };
        let mut w: [Option<&[i16]>; SOUND_COUNT] = [None; SOUND_COUNT];
        for (k, slot) in w.iter_mut().enumerate() {
            let p = *waves.add(k);
            if let Some(wave) = p.as_ref() {
                *slot = Some(if wave.lr.is_null() || wave.len == 0 {
                    &[]
                } else {
                    std::slice::from_raw_parts(wave.lr, wave.len)
                });
            }
        }
        let r = guarded(None, || {
            Some(mix::mix(m, shots_slice, &w, &view, game_db, n, add))
        });
        match r {
            Some(r) => {
                if !shot_count.is_null() && !shots.is_null() {
                    *shot_count = r.shots_kept;
                }
                r.samples
            }
            None => 0,
        }
    }
}

/// A block's mix as a stereo device hears it, 16 bit: `n` frames (at most WS_BLOCK) of `add` written to `lr` (2 a
/// frame, at most `lr_len`); returns the samples written.
///
/// # Safety
/// `add` is null or valid for 6 * WS_BLOCK floats; `lr` is null or valid for `lr_len` writes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn ws_mix_fold_to_stereo(
    add: *const [f32; BLOCK],
    n: i32,
    lr: *mut i16,
    lr_len: usize,
) -> usize {
    let Ok(n) = usize::try_from(n) else { return 0 };
    if add.is_null() || lr.is_null() {
        return 0;
    }
    let frames = n.min(BLOCK).min(lr_len / 2);
    // SAFETY: the caller promises both buffers.
    let (add, lr) = unsafe {
        (
            &*add.cast::<Block>(),
            std::slice::from_raw_parts_mut(lr, lr_len),
        )
    };
    guarded(0, || {
        mix::fold_to_stereo(add, frames, lr);
        frames * 2
    })
}

/// `len` interleaved 16-bit stereo samples at 48 kHz written as a WAV file at `path` (UTF-8): false when it could
/// not be written.
///
/// # Safety
/// `path` is null or a NUL-terminated string; `lr` is null (with `len` 0) or valid for `len` reads.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn ws_mix_write_wav(path: *const c_char, lr: *const i16, len: usize) -> bool {
    if path.is_null() || (lr.is_null() && len != 0) {
        return false;
    }
    // SAFETY: the caller promises a NUL-terminated string and the samples.
    let (path, lr) = unsafe {
        (
            CStr::from_ptr(path),
            if len == 0 {
                &[][..]
            } else {
                std::slice::from_raw_parts(lr, len)
            },
        )
    };
    let Ok(path) = path.to_str() else {
        return false;
    };
    guarded(false, || {
        mix::write_wav(std::path::Path::new(path), lr).is_ok()
    })
}

/// What the weather asks of each loop (WS_LOOPS gains, 0 to 1) into `want`. A null `in`: every loop silent.
///
/// # Safety
/// `input` is null or valid; `want` is null or valid for WS_LOOPS floats of writes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn ws_mix_loop_targets(input: *const WsLoopInputs, want: *mut f32) {
    if want.is_null() {
        return;
    }
    // SAFETY: the caller promises `input` is null or valid.
    let v = match unsafe { input.as_ref() } {
        Some(i) => guarded([0.0; LOOPS], || mix::loop_targets(i)),
        None => [0.0; LOOPS],
    };
    // SAFETY: the caller promises WS_LOOPS writable floats.
    unsafe { std::ptr::copy_nonoverlapping(v.as_ptr(), want, LOOPS) };
}

/// A lightning strike's thunder (`weathersphere_core::mix::strike_shot`). A null `view`: the listener not known.
///
/// # Safety
/// `view` is null or valid.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn ws_mix_strike_shot(
    x: f32,
    z: f32,
    bolt: bool,
    strength: f32,
    view: *const WsListener,
) -> WsStrikeSound {
    // SAFETY: the caller promises `view` is null or valid.
    let view = unsafe { view.as_ref() }.copied().unwrap_or_default();
    guarded(StrikeSound::default(), || {
        mix::strike_shot(x, z, bolt, strength, &view)
    })
}

/// The level's middle and reach from `count` capture points (`xz`: x, z pairs): false (outputs untouched) when there
/// are none.
///
/// # Safety
/// `xz` is null or valid for 2 * `count` reads; each output is null or valid for writes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn ws_mix_map_area(
    xz: *const f64,
    count: usize,
    x: *mut f32,
    z: *mut f32,
    reach: *mut f32,
) -> bool {
    if xz.is_null() || count == 0 {
        return false;
    }
    // SAFETY: the caller promises 2 * count doubles.
    let points = unsafe { std::slice::from_raw_parts(xz.cast::<[f64; 2]>(), count) };
    let Some((ax, az, ar)) = guarded(None, || mix::map_area(points)) else {
        return false;
    };
    // SAFETY: the caller promises each output is null or valid.
    unsafe {
        if let Some(x) = x.as_mut() {
            *x = ax;
        }
        if let Some(z) = z.as_mut() {
            *z = az;
        }
        if let Some(r) = reach.as_mut() {
            *r = ar;
        }
    }
    true
}

/// The groups of players (`count` positions, `xz`: x, z pairs) the strikes go for: returns how many there are and
/// writes the first `capacity` of them (x, z pairs) to `groups`. There are never more than `count / 2`.
///
/// # Safety
/// `xz` is null or valid for 2 * `count` reads; `groups` is null or valid for 2 * `capacity` writes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn ws_mix_player_groups(
    xz: *const f32,
    count: usize,
    groups: *mut f32,
    capacity: usize,
) -> usize {
    if xz.is_null() || count == 0 {
        return 0;
    }
    // SAFETY: the caller promises 2 * count floats.
    let at = unsafe { std::slice::from_raw_parts(xz.cast::<[f32; 2]>(), count) };
    let g = guarded(Vec::new(), || mix::player_groups(at));
    if !groups.is_null() {
        let k = g.len().min(capacity);
        // SAFETY: the caller promises 2 * capacity writable floats; k is at most capacity.
        unsafe { std::ptr::copy_nonoverlapping(g.as_ptr().cast::<f32>(), groups, k * 2) };
    }
    g.len()
}
