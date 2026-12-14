// SPDX-License-Identifier: LicenseRef-WeatherSphere
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.

//! The weather's sounds as the reference data plays them (`weathersphere_core::sound_set`) through the C interface:
//! an opaque set made and freed here, its inputs and stats the core's own `#[repr(C)]` structs, the clips `WsWave`s
//! borrowed for each block.

use std::ffi::c_char;

use weathersphere_core::sound_set::{self, CLIP_COUNT, Inputs, SoundSet, Stats};

use crate::guarded;
use crate::mix::WsWave;

pub type WsSoundSetInputs = Inputs;
pub type WsSoundSetStats = Stats;
/// The set (opaque to C).
pub struct WsSoundSet(SoundSet);

static CLIP_FILES_C: [&str; CLIP_COUNT] = [
    "rain/LightRain_1.ogg\0",
    "rain/LightRain_2.ogg\0",
    "rain/MediumRain_1.ogg\0",
    "rain/MediumRain_2.ogg\0",
    "rain/CloseRainLoop.ogg\0",
    "rain/RainHit_1.ogg\0",
    "rain/RainHit_2.ogg\0",
    "rain/RainHit_3.ogg\0",
    "wind/BrownianNoise_1.ogg\0",
    "wind/BrownianNoise_2.ogg\0",
    "wind/BrownianNoise_3.ogg\0",
    "wind/BrownianNoise_4.ogg\0",
    "wind/Wind_Whistling.ogg\0",
    "distant_thunder/DistantThunderLoop.ogg\0",
    "close_thunder/CloseThunder_1.ogg\0",
    "close_thunder/CloseThunder_2.ogg\0",
    "close_thunder/CloseThunder_3.ogg\0",
    "close_thunder/CloseThunder_4.ogg\0",
    "close_thunder/CloseThunder_5.ogg\0",
    "close_thunder/CloseThunder_6.ogg\0",
];
static BED_NAMES_C: [&str; sound_set::BED_COUNT] = [
    "rain_light-x\0",
    "rain_medium-x\0",
    "rain_light+x\0",
    "rain_medium+x\0",
    "rain_light-z\0",
    "rain_medium-z\0",
    "rain_light+z\0",
    "rain_medium+z\0",
    "rain_close\0",
    "wind-x\0",
    "wind+x\0",
    "wind-z\0",
    "wind+z\0",
    "wind_whistle\0",
    "distant_thunder\0",
];

/// Clip `clip`'s file under the sounds' folder ("rain/LightRain_1.ogg", ...): a static string; null for a number that
/// is not a clip.
#[unsafe(no_mangle)]
pub extern "C" fn ws_sound_set_clip_file(clip: i32) -> *const c_char {
    usize::try_from(clip)
        .ok()
        .and_then(|c| CLIP_FILES_C.get(c))
        .map_or(std::ptr::null(), |s| s.as_ptr().cast())
}
/// Whether clip `clip` is a bed (played round and round) rather than a one-shot.
#[unsafe(no_mangle)]
pub extern "C" fn ws_sound_set_clip_loops(clip: i32) -> bool {
    usize::try_from(clip).is_ok_and(|c| c < CLIP_COUNT && sound_set::clip_loops(c))
}
/// Bed `bed`'s name ("rain_light-x", ...), for logs; null for a number that is not a bed.
#[unsafe(no_mangle)]
pub extern "C" fn ws_sound_set_bed_name(bed: i32) -> *const c_char {
    usize::try_from(bed)
        .ok()
        .and_then(|c| BED_NAMES_C.get(c))
        .map_or(std::ptr::null(), |s| s.as_ptr().cast())
}
/// The default inputs (silent: not audible).
#[unsafe(no_mangle)]
pub extern "C" fn ws_sound_set_inputs_default() -> WsSoundSetInputs {
    Inputs::default()
}
/// A new silent set, its random numbers from `seed`. Free it with ws_sound_set_free.
#[unsafe(no_mangle)]
pub extern "C" fn ws_sound_set_new(seed: u64) -> *mut WsSoundSet {
    guarded(std::ptr::null_mut(), || {
        Box::into_raw(Box::new(WsSoundSet(SoundSet::new(seed))))
    })
}
/// Frees a set from ws_sound_set_new (null: nothing).
///
/// # Safety
/// `s` is null or from ws_sound_set_new, not freed before.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn ws_sound_set_free(s: *mut WsSoundSet) {
    if !s.is_null() {
        // SAFETY: from ws_sound_set_new, as promised.
        drop(unsafe { Box::from_raw(s) });
    }
}
/// Sets what the host says (taken at the next block).
///
/// # Safety
/// Each pointer is null or valid.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn ws_sound_set_inputs(s: *mut WsSoundSet, inputs: *const WsSoundSetInputs) {
    // SAFETY: null or valid, as promised.
    if let (Some(s), Some(i)) = unsafe { (s.as_mut(), inputs.as_ref()) } {
        s.0.inputs = *i;
    }
}
/// A strike `km` away; `placed`: from the world way (x, z) from the listener, else not placed. Its thunder comes 0.15 s
/// a km later; none past 25 km.
///
/// # Safety
/// `s` is null or valid.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn ws_sound_set_thunder(
    s: *mut WsSoundSet,
    km: f32,
    placed: bool,
    x: f32,
    z: f32,
) {
    // SAFETY: null or valid, as promised.
    if let Some(s) = unsafe { s.as_mut() } {
        guarded((), || {
            s.0.thunder(km, if placed { Some([x, z]) } else { None })
        });
    }
}
/// Drops the one-shots sounding and the thunder on its way.
///
/// # Safety
/// `s` is null or valid.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn ws_sound_set_hush(s: *mut WsSoundSet) {
    // SAFETY: null or valid, as promised.
    if let Some(s) = unsafe { s.as_mut() } {
        s.0.hush();
    }
}
/// What it plays now (zeros for a null set).
///
/// # Safety
/// `s` is null or valid.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn ws_sound_set_stats(s: *const WsSoundSet) -> WsSoundSetStats {
    // SAFETY: null or valid, as promised.
    unsafe { s.as_ref() }.map_or_else(Stats::default, |s| s.0.stats())
}
/// One block: `n` samples (at most WS_BLOCK) added into `add` (`float add[6][WS_BLOCK]`, 5.1; the centre and LFE
/// untouched). `clips`: WS_SOUND_SET_CLIPS pointers, each null while that clip is not decoded. Returns the samples
/// mixed; 0 and nothing touched for a null pointer.
///
/// # Safety
/// `s` null or valid; `clips` null or valid for WS_SOUND_SET_CLIPS pointers, each null or to a WsWave whose samples
/// stay alive for the call; `add` null or valid for 6 * WS_BLOCK floats.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn ws_sound_set_mix(
    s: *mut WsSoundSet,
    clips: *const *const WsWave,
    n: i32,
    add: *mut [f32; sound_set::BLOCK],
) -> i32 {
    if s.is_null() || clips.is_null() || add.is_null() || n <= 0 {
        return 0;
    }
    // SAFETY: as promised above.
    unsafe {
        let s = &mut *s;
        let add = &mut *add.cast::<[[f32; sound_set::BLOCK]; 6]>();
        let mut c: [Option<&[i16]>; CLIP_COUNT] = [None; CLIP_COUNT];
        for (k, slot) in c.iter_mut().enumerate() {
            if let Some(w) = (*clips.add(k)).as_ref() {
                if !w.lr.is_null() && w.len >= 4 {
                    *slot = Some(std::slice::from_raw_parts(w.lr, w.len & !1));
                }
            }
        }
        guarded(0, || s.0.mix(&c, n as usize, add) as i32)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn layouts_match_the_header() {
        assert_eq!(std::mem::size_of::<WsSoundSetInputs>(), 72);
        assert_eq!(std::mem::size_of::<WsSoundSetStats>(), 96);
        assert!(ws_sound_set_clip_file(20).is_null());
        assert!(
            ws_sound_set_clip_loops(0)
                && !ws_sound_set_clip_loops(5)
                && !ws_sound_set_clip_loops(19)
        );
    }
}
