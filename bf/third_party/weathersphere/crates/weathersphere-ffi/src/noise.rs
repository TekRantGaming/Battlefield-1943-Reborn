// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.

//! The clouds' noise (`weathersphere_core::noise`) and the wind's gust noise (`weathersphere_core::wind`) through the
//! C interface. The caller owns every buffer; a call whose buffer is null or of the wrong length writes nothing and
//! answers false.

use weathersphere_core::{noise, wind};

use crate::guarded;

/// # Safety
/// `ptr` is null or valid for writes of `len` bytes.
unsafe fn out_bytes<'a>(ptr: *mut u8, len: usize, want: Option<usize>) -> Option<&'a mut [u8]> {
    if ptr.is_null() || want != Some(len) {
        return None;
    }
    // SAFETY: the caller promises `ptr` is valid for writes of `len` bytes.
    Some(unsafe { std::slice::from_raw_parts_mut(ptr, len) })
}

/// The bytes a volume of `size`^3 texels of 4 bytes takes (0 if it is too large to address).
#[unsafe(no_mangle)]
pub extern "C" fn ws_noise_volume_len(size: u32) -> usize {
    noise::volume_len(size).unwrap_or(0)
}

/// The bytes a map of `size`^2 texels of 4 bytes takes.
#[unsafe(no_mangle)]
pub extern "C" fn ws_noise_map_len(size: u32) -> usize {
    noise::map_len(size).unwrap_or(0)
}

/// The shape volume (`noise::shape_volume_into`) into `out` (`len` = `ws_noise_volume_len(size)`).
///
/// # Safety
/// `out` is null or valid for writes of `len` bytes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn ws_noise_shape_volume(
    size: u32,
    seed: u64,
    out: *mut u8,
    len: usize,
) -> bool {
    // SAFETY: as the caller promises.
    let Some(out) = (unsafe { out_bytes(out, len, noise::volume_len(size)) }) else {
        return false;
    };
    guarded(false, || {
        noise::shape_volume_into(size, seed, out);
        true
    })
}

/// The detail volume (`noise::detail_volume_into`) into `out` (`len` = `ws_noise_volume_len(size)`).
///
/// # Safety
/// `out` is null or valid for writes of `len` bytes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn ws_noise_detail_volume(
    size: u32,
    seed: u64,
    out: *mut u8,
    len: usize,
) -> bool {
    // SAFETY: as the caller promises.
    let Some(out) = (unsafe { out_bytes(out, len, noise::volume_len(size)) }) else {
        return false;
    };
    guarded(false, || {
        noise::detail_volume_into(size, seed, out);
        true
    })
}

/// The weather map (`noise::weather_map_into`) into `out` (`len` = `ws_noise_map_len(size)`); `smooth`: the map
/// before D272 (no cells).
///
/// # Safety
/// `out` is null or valid for writes of `len` bytes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn ws_noise_weather_map(
    size: u32,
    seed: u64,
    smooth: bool,
    out: *mut u8,
    len: usize,
) -> bool {
    // SAFETY: as the caller promises.
    let Some(out) = (unsafe { out_bytes(out, len, noise::map_len(size)) }) else {
        return false;
    };
    guarded(false, || {
        noise::weather_map_into(size, seed, smooth, out);
        true
    })
}

/// The next mip level (`noise::halve_volume_into`) of `src` (`size`^3 texels of 4 bytes) into `dst` (`dst_len` =
/// `ws_noise_volume_len(size / 2)`).
///
/// # Safety
/// `src` is null or valid for reads of `ws_noise_volume_len(size)` bytes; `dst` null or valid for writes of `dst_len`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn ws_noise_halve_volume(
    src: *const u8,
    size: u32,
    dst: *mut u8,
    dst_len: usize,
) -> bool {
    let Some(src_len) = noise::volume_len(size) else {
        return false;
    };
    if src.is_null() {
        return false;
    }
    // SAFETY: as the caller promises.
    let Some(dst) = (unsafe { out_bytes(dst, dst_len, noise::volume_len(size / 2)) }) else {
        return false;
    };
    // SAFETY: as the caller promises.
    let src = unsafe { std::slice::from_raw_parts(src, src_len) };
    guarded(false, || {
        noise::halve_volume_into(src, size, dst);
        true
    })
}

/// D297: the weather map's levels (`noise::weather_levels`) of `data` (`len` bytes of RGBA8 texels) into `out`
/// (130 floats: r's 65 levels, then g's). Nothing is written when either is null.
///
/// # Safety
/// `data` is null or valid for reads of `len` bytes; `out` null or valid for writes of 130 floats.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn ws_noise_weather_levels(data: *const u8, len: usize, out: *mut f32) {
    if data.is_null() || out.is_null() {
        return;
    }
    // SAFETY: as the caller promises.
    let data = unsafe { std::slice::from_raw_parts(data, len) };
    let levels = guarded([[0.0f32; 65]; 2], || noise::weather_levels(data));
    // SAFETY: as the caller promises.
    let out = unsafe { std::slice::from_raw_parts_mut(out, 130) };
    out[..65].copy_from_slice(&levels[0]);
    out[65..].copy_from_slice(&levels[1]);
}

/// D297: the level of the weather map's r (`channel` 0) or g (1) that `share_under` of the map lies under
/// (`noise::weather_level`), from `levels` (130 floats as `ws_noise_weather_levels` writes them; null: the share
/// itself).
///
/// # Safety
/// `levels` is null or valid for reads of 130 floats.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn ws_noise_weather_level(
    levels: *const f32,
    channel: i32,
    share_under: f32,
) -> f32 {
    // SAFETY: as the caller promises (130 floats are two arrays of 65, f32-aligned).
    let table = unsafe { levels.cast::<noise::WeatherLevels>().as_ref() };
    guarded(share_under, || {
        noise::weather_level(table, channel, share_under)
    })
}

/// The wind's gust noise at (`x`, `y`) (`wind::noise`), 0 to 1.
#[unsafe(no_mangle)]
pub extern "C" fn ws_wind_noise(x: f32, y: f32) -> f32 {
    guarded(0.0, || wind::noise(x, y))
}

/// The shaders' `h21` hash (`wind::h21`), 0 to 1.
#[unsafe(no_mangle)]
pub extern "C" fn ws_wind_h21(x: f32, y: f32) -> f32 {
    guarded(0.0, || wind::h21(x, y))
}
