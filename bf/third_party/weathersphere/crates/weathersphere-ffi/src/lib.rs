// SPDX-License-Identifier: LicenseRef-WeatherSphere
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.

//! A C interface over `weathersphere-core`, built as a static library. The header is `include/weathersphere.h`,
//! written by hand and kept in step with this file: every function and struct here is declared there, in the same
//! order, with the same layout.
//!
//! Rules at the boundary: plain `#[repr(C)]` structs and values; a null pointer is answered with a safe default; no
//! panic crosses into C (each entry point runs inside `catch_unwind` and answers its default if the core panics).

use std::ffi::c_char;
use std::panic::{AssertUnwindSafe, catch_unwind};

use weathersphere_core::WeatherState;

pub mod buffet;
pub mod codec;
pub mod lightning;
pub mod mix;
pub mod noise;
pub mod particles;
pub mod sky;
pub mod sound_set;
pub mod storm;
pub mod strikes;

/// The core's version, NUL-terminated (kept in step with `weathersphere_core::VERSION` by a test).
static VERSION_C: &str = concat!(env!("CARGO_PKG_VERSION"), "\0");

/// The weather state, as C sees it (`WsWeatherState` in weathersphere.h).
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct WsWeatherState {
    pub cloud_cover: f32,
    pub weather: f32,
    pub fog: f32,
    pub ground_fog: f32,
    pub wind: f32,
    pub cloud_height_m: f32,
}

impl From<WeatherState> for WsWeatherState {
    fn from(s: WeatherState) -> Self {
        Self {
            cloud_cover: s.cloud_cover,
            weather: s.weather,
            fog: s.fog,
            ground_fog: s.ground_fog,
            wind: s.wind,
            cloud_height_m: s.cloud_height_m,
        }
    }
}

impl From<WsWeatherState> for WeatherState {
    fn from(s: WsWeatherState) -> Self {
        Self {
            cloud_cover: s.cloud_cover,
            weather: s.weather,
            fog: s.fog,
            ground_fog: s.ground_fog,
            wind: s.wind,
            cloud_height_m: s.cloud_height_m,
        }
    }
}

/// Runs `f`, answering `fallback` if it panics, so no unwind crosses into C.
pub(crate) fn guarded<T>(fallback: T, f: impl FnOnce() -> T) -> T {
    catch_unwind(AssertUnwindSafe(f)).unwrap_or(fallback)
}

/// The C interface's notice mark (see NOTICE), kept in the library by [`ws_notice_id`] and [`ws_version`].
#[used]
static NOTICE_MARK: &str = concat!(
    "WeatherSphere ",
    env!("CARGO_PKG_VERSION"),
    " (ffi) - see NOTICE - ",
    "used with permission by Battlefield 1943 Reborn"
);

/// Reads the notice's marks (the core's and this crate's) so a program keeps them; nothing else is done.
fn keep_notice_marks() -> &'static str {
    std::hint::black_box(&NOTICE_MARK);
    weathersphere_core::notice_id()
}

/// The core's version as a static NUL-terminated string ("0.1.0"). Never null; the caller does not free it.
#[unsafe(no_mangle)]
pub extern "C" fn ws_version() -> *const c_char {
    keep_notice_marks();
    VERSION_C.as_ptr().cast()
}

/// WeatherSphere's NOTICE (UTF-8), a static NUL-terminated string: it goes, unchanged, with every copy.
#[unsafe(no_mangle)]
pub extern "C" fn ws_notice() -> *const c_char {
    keep_notice_marks();
    weathersphere_core::NOTICE_NUL.as_ptr().cast()
}

/// The notice's ID ("WS-NOTICE-BF1943-" and 8 hex digits), a static NUL-terminated string.
#[unsafe(no_mangle)]
pub extern "C" fn ws_notice_id() -> *const c_char {
    keep_notice_marks();
    weathersphere_core::NOTICE_ID_NUL.as_ptr().cast()
}

/// The default weather state (a fair afternoon).
#[unsafe(no_mangle)]
pub extern "C" fn ws_weather_state_default() -> WsWeatherState {
    guarded(WsWeatherState::from(WeatherState::default()), || {
        WeatherState::default().into()
    })
}

/// The wind's speed in m/s for a state (`WeatherState::wind_speed_ms`). A null state answers the default state's.
///
/// # Safety
/// `state` is null or points to a valid `WsWeatherState`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn ws_wind_speed_ms(state: *const WsWeatherState) -> f32 {
    // SAFETY: the caller promises `state` is null or valid for reads.
    let s: WeatherState = match unsafe { state.as_ref() } {
        Some(s) => (*s).into(),
        None => WeatherState::default(),
    };
    guarded(1.0, || s.wind_speed_ms())
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::ffi::CStr;

    #[test]
    fn version_matches_the_core() {
        // SAFETY: ws_version returns a static NUL-terminated string.
        let v = unsafe { CStr::from_ptr(ws_version()) };
        assert_eq!(v.to_str().unwrap(), weathersphere_core::VERSION);
    }

    #[test]
    fn the_notice_through_the_boundary() {
        // SAFETY: both return static NUL-terminated strings.
        let notice = unsafe { CStr::from_ptr(ws_notice()) }.to_str().unwrap();
        let id = unsafe { CStr::from_ptr(ws_notice_id()) }.to_str().unwrap();
        assert_eq!(notice, weathersphere_core::NOTICE);
        assert_eq!(id, weathersphere_core::NOTICE_ID);
        assert!(id.starts_with("WS-NOTICE-BF1943-") && id.len() == 25);
        assert!(notice.contains(&format!("Notice ID: {id} ")));
        assert!(
            notice
                .lines()
                .any(|l| l.starts_with("Permission: the Battlefield 1943 Reborn project"))
        );
    }

    #[test]
    fn wind_speed_through_the_boundary() {
        let mut s = ws_weather_state_default();
        assert_eq!(
            unsafe { ws_wind_speed_ms(&s) },
            WeatherState::default().wind_speed_ms()
        );
        s.wind = 1.0;
        assert_eq!(unsafe { ws_wind_speed_ms(&s) }, 20.0);
        assert_eq!(
            unsafe { ws_wind_speed_ms(std::ptr::null()) },
            WeatherState::default().wind_speed_ms()
        );
    }

    #[test]
    fn the_structs_have_the_headers_sizes() {
        use std::mem::{align_of, size_of};
        // The same sizes are asserted in weathersphere.h (WS_STATIC_ASSERT) and the shot's every offset in
        // cpp/port/weather_mix.cpp.
        assert_eq!(size_of::<buffet::WsSticks>(), 8);
        assert_eq!(size_of::<codec::WsWeatherSettings>(), 56);
        assert_eq!(size_of::<codec::WsWorldAnswer>(), 96);
        assert_eq!(size_of::<codec::WsHostChange>(), 104);
        assert_eq!(size_of::<codec::WsHostWorld>(), 128);
        assert_eq!(size_of::<mix::WsLoop>(), 32);
        assert_eq!(size_of::<mix::WsShot>(), 72);
        assert_eq!(size_of::<mix::WsMixerState>(), 256);
        assert_eq!(size_of::<mix::WsListener>(), 40);
        assert_eq!(size_of::<mix::WsLoopInputs>(), 44);
        assert_eq!(size_of::<mix::WsStrikeSound>(), 88);
        assert_eq!(size_of::<mix::WsWave>(), 16);
        assert_eq!(align_of::<mix::WsShot>(), 8);
        assert_eq!(std::mem::offset_of!(mix::WsShot, pan), 44);
        assert_eq!(
            std::mem::offset_of!(codec::WsWorldAnswer, cloud_seconds),
            64
        );
        assert_eq!(std::mem::offset_of!(codec::WsHostWorld, seconds_left), 120);
        // Step 6 (the same in weathersphere.h).
        assert_eq!(size_of::<storm::WsStorm>(), 36);
        assert_eq!(std::mem::offset_of!(storm::WsStorm, on), 4);
        assert_eq!(std::mem::offset_of!(storm::WsStorm, cx), 8);
        assert_eq!(size_of::<sky::WsV3>(), 24);
        assert_eq!(size_of::<sky::WsPhysPalette>(), 60);
        assert_eq!(size_of::<sky::WsSkyLight>(), 60);
        assert_eq!(std::mem::offset_of!(sky::WsSkyLight, sea), 56);
        assert_eq!(size_of::<sky::WsWorldTune>(), 12);
        assert_eq!(size_of::<sky::WsWorldLight>(), 24);
        assert_eq!(std::mem::offset_of!(sky::WsWorldLight, key), 4);
        assert_eq!(size_of::<sky::WsCloudCover>(), 12);
        assert_eq!(size_of::<sky::WsCloudLayers>(), 36);
        assert_eq!(size_of::<sky::WsDistanceFog>(), 8);
        assert_eq!(size_of::<lightning::WsSlotFlash>(), 48);
        assert_eq!(std::mem::offset_of!(lightning::WsSlotFlash, bolt), 36);
        assert_eq!(std::mem::offset_of!(lightning::WsSlotFlash, shape), 40);
        assert_eq!(size_of::<lightning::WsStrikeWorld>(), 112);
        assert_eq!(std::mem::offset_of!(lightning::WsStrikeWorld, count), 108);
        assert_eq!(size_of::<lightning::WsLightningStrike>(), 32);
        assert_eq!(std::mem::offset_of!(lightning::WsLightningStrike, bolt), 24);
        assert_eq!(size_of::<lightning::WsSkyFlash>(), 12);
        assert_eq!(size_of::<lightning::WsBoltPiece>(), 32);
    }

    #[test]
    fn the_codec_through_the_boundary() {
        let s = codec::ws_weather_settings_default();
        let mut b = [0u8; 47];
        assert_eq!(unsafe { codec::ws_encode_change(&s, b.as_mut_ptr()) }, 47);
        let mut c = codec::ws_host_change_default();
        assert_eq!(
            unsafe { codec::ws_decode_change(b.as_ptr(), b.len(), 0, &mut c) },
            47
        );
        assert_eq!(c.hour, 16.0);
        assert_eq!(
            unsafe { codec::ws_decode_change(b.as_ptr(), b.len(), 0, std::ptr::null_mut()) },
            usize::MAX
        );
        let mut a = codec::ws_world_answer_default();
        assert!(!unsafe { codec::ws_decode_world_answer(b.as_ptr(), 47, &mut a) });
        assert!(!unsafe { codec::ws_decode_world_answer(std::ptr::null(), 99, &mut a) });
    }

    #[test]
    fn the_mix_through_the_boundary() {
        let mut m = mix::ws_mixer_state_default();
        m.volume_target = 1.0;
        let rain: Vec<i16> = (0..2000).map(|i| (i * 7 % 500) as i16).collect();
        let wave = mix::WsWave {
            lr: rain.as_ptr(),
            len: rain.len(),
        };
        let mut waves = [std::ptr::null::<mix::WsWave>(); 9];
        waves[0] = &wave;
        let mut shots = [mix::ws_shot_default(); 2];
        shots[0].sound = 3; // not decoded: dropped
        shots[1].sound = 0;
        shots[1].wait = 100_000;
        let mut count = 2usize;
        let mut add = [[0.0f32; 256]; 6];
        let n = unsafe {
            mix::ws_mix(
                &mut m,
                shots.as_mut_ptr(),
                &mut count,
                waves.as_ptr(),
                std::ptr::null(),
                -30.0,
                256,
                add.as_mut_ptr(),
            )
        };
        assert_eq!((n, count), (256, 1));
        assert_eq!(shots[0].wait, 100_000 - 256);
        assert!(
            unsafe {
                mix::ws_mix(
                    std::ptr::null_mut(),
                    std::ptr::null_mut(),
                    std::ptr::null_mut(),
                    waves.as_ptr(),
                    std::ptr::null(),
                    0.0,
                    256,
                    add.as_mut_ptr(),
                )
            } == 0
        );
        let name = unsafe { std::ffi::CStr::from_ptr(mix::ws_mix_sound_file(8)) };
        assert_eq!(
            name.to_str().unwrap(),
            weathersphere_core::mix::SOUND_FILES[8]
        );
        assert!(mix::ws_mix_sound_file(9).is_null());
        for k in 0..9 {
            let c = unsafe { std::ffi::CStr::from_ptr(mix::ws_mix_sound_file(k)) };
            assert_eq!(
                c.to_str().unwrap(),
                weathersphere_core::mix::SOUND_FILES[k as usize]
            );
        }
    }

    #[test]
    fn the_renderers_maths_through_the_boundary() {
        let mut v = vec![0u8; noise::ws_noise_volume_len(8)];
        assert!(unsafe { noise::ws_noise_shape_volume(8, 1942, v.as_mut_ptr(), v.len()) });
        assert_eq!(v, weathersphere_core::noise::shape_volume(8, 1942));
        assert!(!unsafe { noise::ws_noise_shape_volume(8, 1942, v.as_mut_ptr(), v.len() - 1) });
        assert!(!unsafe { noise::ws_noise_shape_volume(8, 1942, std::ptr::null_mut(), v.len()) });
        let mut half = vec![0u8; noise::ws_noise_volume_len(4)];
        assert!(unsafe {
            noise::ws_noise_halve_volume(v.as_ptr(), 8, half.as_mut_ptr(), half.len())
        });
        let mut w = vec![0u8; noise::ws_noise_map_len(16)];
        assert!(unsafe { noise::ws_noise_weather_map(16, 1944, false, w.as_mut_ptr(), w.len()) });
        let mut levels = [0.0f32; 130];
        unsafe { noise::ws_noise_weather_levels(w.as_ptr(), w.len(), levels.as_mut_ptr()) };
        assert_eq!(
            unsafe { noise::ws_noise_weather_level(levels.as_ptr(), 1, 1.0) },
            levels[129]
        );
        assert_eq!(
            unsafe { noise::ws_noise_weather_level(std::ptr::null(), 0, 0.3) },
            0.3
        );
        let s = storm::ws_storm_of(1.0, 1000.0, 0.0, 0.0, 1200.0, 0);
        assert!(s.on);
        assert!(unsafe { storm::ws_storm_at(&s, s.cx, s.cz) } > 0.5);
        assert_eq!(
            unsafe { storm::ws_storm_at(std::ptr::null(), 0.0, 0.0) },
            0.0
        );
        let light = sky::ws_sky_light_at(12.0, 0.0);
        let w_off = unsafe {
            sky::ws_world_light(
                1.0,
                1.0,
                light.sun_elevation,
                std::ptr::null(),
                std::ptr::null(),
            )
        };
        assert!(w_off.on && w_off.key == 1.0);
        assert_eq!(
            unsafe { sky::ws_sky_light_under_clouds(&light, 12.0, 0.0, std::ptr::null()) },
            light
        );
        let to_sun = [0.0f32, 0.8, 0.6];
        let p = unsafe { sky::ws_phys_palette(to_sun.as_ptr(), 1.0, 1.0, std::ptr::null(), 64) };
        assert!(p.zenith[2] > p.zenith[0]);
        let mut strikes = [weathersphere_core::lightning::Strike::default(); 16];
        let n = unsafe {
            lightning::ws_lightning_strikes(
                0.0,
                300.0,
                1.0,
                std::ptr::null(),
                false,
                strikes.as_mut_ptr(),
                16,
            )
        };
        assert!(n > 0);
        let mut pieces = [weathersphere_core::lightning::BoltPiece::default(); 72];
        let foot = [0.0f32, 0.0, 3000.0];
        let m = unsafe {
            lightning::ws_bolt_shape(7, foot.as_ptr(), 280.0, 3000.0, pieces.as_mut_ptr(), 72)
        };
        assert!(m > 32 && m <= 72);
        assert_eq!(
            unsafe {
                lightning::ws_bolt_shape(7, foot.as_ptr(), 280.0, 3000.0, pieces.as_mut_ptr(), 5)
            },
            5
        );
    }

    #[test]
    fn a_panic_answers_the_fallback() {
        assert_eq!(guarded(7, || panic!("caught at the boundary")), 7);
    }

    #[test]
    fn the_header_declares_every_entry_point() {
        let h = include_str!("../include/weathersphere.h");
        for name in [
            "ws_version",
            "ws_notice(",
            "ws_notice_id",
            "ws_weather_state_default",
            "ws_wind_speed_ms",
            "WsWeatherState",
            // the sound mix
            "WsWave",
            "WsLoop",
            "WsShot",
            "WsMixerState",
            "WsListener",
            "WsLoopInputs",
            "WsStrikeSound",
            "ws_mix_sound_file",
            "ws_mixer_state_default",
            "ws_shot_default",
            "ws_loop_inputs_default",
            "ws_mix_resampled_frames",
            "ws_mix_resample",
            "ws_mix_make_loop",
            "ws_mix_quad_pan",
            "ws_mix_smooth",
            "ws_mix(",
            "ws_mix_fold_to_stereo",
            "ws_mix_write_wav",
            "ws_mix_loop_targets",
            "ws_mix_strike_shot",
            "ws_mix_map_area",
            "ws_mix_player_groups",
            // the sync encoding
            "WsWeatherSettings",
            "WsWorldAnswer",
            "WsHostChange",
            "WsHostWorld",
            "ws_weather_settings_default",
            "ws_world_answer_default",
            "ws_host_change_default",
            "ws_host_world_default",
            "ws_put_f32",
            "ws_put_f64",
            "ws_get_f32",
            "ws_get_f64",
            "ws_encode_change",
            "ws_decode_world_answer",
            "ws_decode_change",
            "ws_answer_flags",
            "ws_encode_answer_body",
            // the buffeting
            "WsSticks",
            "ws_buffet_sticks",
            // the renderer's CPU maths (step 6)
            "ws_smooth",
            "ws_noise_volume_len",
            "ws_noise_map_len",
            "ws_noise_shape_volume",
            "ws_noise_detail_volume",
            "ws_noise_weather_map",
            "ws_noise_halve_volume",
            "ws_noise_weather_levels",
            "ws_noise_weather_level",
            "ws_wind_noise",
            "ws_wind_h21",
            "WsStorm",
            "ws_storm_of",
            "ws_storm_rate_factor",
            "ws_storm_at",
            "ws_storm_weather_at",
            "ws_to_linear",
            "ws_to_srgb",
            "WsV3",
            "ws_phys_sky",
            "ws_phys_to_sun",
            "WsPhysPalette",
            "ws_phys_palette",
            "WsSkyLight",
            "ws_sky_light_at",
            "WsWorldTune",
            "WsWorldLight",
            "ws_world_light",
            "ws_sky_light_under_clouds",
            "ws_follow",
            "ws_cover_amount",
            "WsCloudCover",
            "ws_cloud_cover",
            "WsCloudLayers",
            "ws_cloud_layers",
            "ws_cloud_layers_toward",
            "WsDistanceFog",
            "ws_distance_fog",
            "ws_air_haze",
            "WsSlotFlash",
            "WsStrikeWorld",
            "WsLightningStrike",
            "WsSkyFlash",
            "WsBoltPiece",
            "WS_FIX_STRIKE_PLACE",
            "WS_FIX_VOICE_SHELTER",
            "ws_set_fixes",
            "ws_flash_in_slot",
            "ws_lightning_strikes",
            "ws_sky_flash_at",
            "ws_sky_flash_at_snow",
            "ws_lightning_kept_in_snow",
            "ws_bolt_light",
            "ws_bolt_shape",
            "ws_crawler_shape",
        ] {
            assert!(h.contains(name), "weathersphere.h lacks {name}");
        }
        for field in [
            "cloud_cover",
            "weather",
            "fog",
            "ground_fog",
            "wind",
            "cloud_height_m",
        ] {
            assert!(
                h.contains(&format!("float {field};")),
                "weathersphere.h lacks the field {field}"
            );
        }
    }
}
