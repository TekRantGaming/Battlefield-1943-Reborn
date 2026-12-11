// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.

//! The weather state's wire encoding through the C interface (`weathersphere_core::codec`). The structs are the
//! core's own `#[repr(C)]` ones.

use weathersphere_core::codec::{self, HostChange, HostWorld, WeatherSettings, WorldAnswer};

use crate::guarded;

pub type WsWeatherSettings = WeatherSettings;
pub type WsWorldAnswer = WorldAnswer;
pub type WsHostChange = HostChange;
pub type WsHostWorld = HostWorld;

/// The defaults (a fair afternoon), as C sees them.
#[unsafe(no_mangle)]
pub extern "C" fn ws_weather_settings_default() -> WsWeatherSettings {
    WeatherSettings::default()
}
#[unsafe(no_mangle)]
pub extern "C" fn ws_world_answer_default() -> WsWorldAnswer {
    WorldAnswer::default()
}
#[unsafe(no_mangle)]
pub extern "C" fn ws_host_change_default() -> WsHostChange {
    HostChange::default()
}
#[unsafe(no_mangle)]
pub extern "C" fn ws_host_world_default() -> WsHostWorld {
    HostWorld::default()
}

/// `v` as 4 big endian bytes into `out` (nothing for a null `out`).
///
/// # Safety
/// `out` is null or valid for 4 bytes of writes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn ws_put_f32(v: f32, out: *mut u8) {
    if !out.is_null() {
        // SAFETY: the caller promises 4 writable bytes.
        unsafe { std::ptr::copy_nonoverlapping(v.to_bits().to_be_bytes().as_ptr(), out, 4) };
    }
}

/// `v` as 8 big endian bytes into `out` (nothing for a null `out`).
///
/// # Safety
/// `out` is null or valid for 8 bytes of writes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn ws_put_f64(v: f64, out: *mut u8) {
    if !out.is_null() {
        // SAFETY: the caller promises 8 writable bytes.
        unsafe { std::ptr::copy_nonoverlapping(v.to_bits().to_be_bytes().as_ptr(), out, 8) };
    }
}

/// A big endian float at `p`; not finite (or a null `p`): 0.
///
/// # Safety
/// `p` is null or valid for 4 bytes of reads.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn ws_get_f32(p: *const u8) -> f32 {
    if p.is_null() {
        return 0.0;
    }
    // SAFETY: the caller promises 4 readable bytes.
    codec::get_f32(unsafe { p.cast::<[u8; 4]>().read_unaligned() })
}

/// A big endian double at `p`; not finite (or a null `p`): 0.
///
/// # Safety
/// `p` is null or valid for 8 bytes of reads.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn ws_get_f64(p: *const u8) -> f64 {
    if p.is_null() {
        return 0.0;
    }
    // SAFETY: the caller promises 8 readable bytes.
    codec::get_f64(unsafe { p.cast::<[u8; 8]>().read_unaligned() })
}

/// A change's fields (WS_CHANGE_BYTES) written to `out`; returns the bytes written (0 for a null pointer).
///
/// # Safety
/// `s` is null or valid; `out` is null or valid for WS_CHANGE_BYTES bytes of writes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn ws_encode_change(s: *const WsWeatherSettings, out: *mut u8) -> usize {
    // SAFETY: the caller promises `s` is null or valid.
    let Some(s) = (unsafe { s.as_ref() }) else {
        return 0;
    };
    if out.is_null() {
        return 0;
    }
    let bytes = guarded(Vec::new(), || {
        let mut b = Vec::with_capacity(codec::CHANGE_BYTES);
        codec::encode_change(&mut b, s);
        b
    });
    // SAFETY: the caller promises WS_CHANGE_BYTES writable bytes; `bytes` is at most that.
    unsafe {
        std::ptr::copy_nonoverlapping(bytes.as_ptr(), out, bytes.len().min(codec::CHANGE_BYTES))
    };
    bytes.len()
}

/// A world answer (the whole message, `n` bytes) decoded into `out`: false (and `out` untouched) when it is not one
/// this understands.
///
/// # Safety
/// `buf` is null or valid for `n` bytes of reads; `out` is null or valid for writes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn ws_decode_world_answer(
    buf: *const u8,
    n: i32,
    out: *mut WsWorldAnswer,
) -> bool {
    let Ok(len) = usize::try_from(n) else {
        return false;
    };
    if buf.is_null() || out.is_null() {
        return false;
    }
    // SAFETY: the caller promises `n` readable bytes at `buf`.
    let data = unsafe { std::slice::from_raw_parts(buf, len) };
    match guarded(None, || codec::decode_world_answer(data)) {
        Some(a) => {
            // SAFETY: the caller promises `out` is valid for writes.
            unsafe { out.write(a) };
            true
        }
        None => false,
    }
}

/// A change asked for, read from `data` (`len` bytes) at `at`: returns where reading stopped (SIZE_MAX once it ran
/// past the end). Fields the asker did not send keep the values `c` came with. A null `c`: SIZE_MAX.
///
/// # Safety
/// `data` is null (with `len` 0) or valid for `len` bytes of reads; `c` is null or valid for reads and writes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn ws_decode_change(
    data: *const u8,
    len: usize,
    at: usize,
    c: *mut WsHostChange,
) -> usize {
    // SAFETY: the caller promises `c` is null or valid.
    let Some(c) = (unsafe { c.as_mut() }) else {
        return codec::NPOS;
    };
    let data = if data.is_null() || len == 0 {
        &[][..]
    } else {
        // SAFETY: the caller promises `len` readable bytes at `data`.
        unsafe { std::slice::from_raw_parts(data, len) }
    };
    let mut copy = *c;
    let at = guarded(codec::NPOS, || codec::decode_change(data, at, &mut copy));
    *c = copy;
    at
}

/// The answer's flag bits this module owns: 1 day and night, 32 the weather system on, 64 told.
#[unsafe(no_mangle)]
pub extern "C" fn ws_answer_flags(day_night: bool, weather_system: bool) -> u8 {
    codec::answer_flags(day_night, weather_system)
}

/// Everything after an answer's flags byte (WS_ANSWER_BODY_BYTES) written to `out`; returns the bytes written (0 for a
/// null pointer).
///
/// # Safety
/// `w` is null or valid; `out` is null or valid for WS_ANSWER_BODY_BYTES bytes of writes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn ws_encode_answer_body(w: *const WsHostWorld, out: *mut u8) -> usize {
    // SAFETY: the caller promises `w` is null or valid.
    let Some(w) = (unsafe { w.as_ref() }) else {
        return 0;
    };
    if out.is_null() {
        return 0;
    }
    let bytes = guarded(Vec::new(), || {
        let mut b = Vec::with_capacity(codec::ANSWER_BODY_BYTES);
        codec::encode_answer_body(&mut b, w);
        b
    });
    // SAFETY: the caller promises WS_ANSWER_BODY_BYTES writable bytes; `bytes` is at most that.
    unsafe {
        std::ptr::copy_nonoverlapping(
            bytes.as_ptr(),
            out,
            bytes.len().min(codec::ANSWER_BODY_BYTES),
        )
    };
    bytes.len()
}
