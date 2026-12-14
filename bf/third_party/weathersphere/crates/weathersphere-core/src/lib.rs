// SPDX-License-Identifier: LicenseRef-WeatherSphere
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.

//! WeatherSphere's engine-agnostic core: the weather state and what is derived from it. Standard library and serde
//! only: no engine, no GPU API, no globals.
//!
//! Its modules:
//! - [`mix`]: the weather's sound mix (rain, wind, thunder placed round four speakers, muffling, the turn down while
//!   the game is loud), what each loop and strike plays, and the storm's aim;
//! - [`codec`]: the weather state's wire encoding for the sync between a match's host and the players' games;
//! - [`buffet`]: rough air in cloud on a pad's sticks;
//! - [`blocks`]: the renderer's constant blocks (generated from `spec/blocks`);
//! - [`noise`]: the clouds' noise volumes and weather map, their mips, the weather map's levels;
//! - [`storm`]: the storm over a level (its stage, place and strength at each place);
//! - [`sky`]: the physical sky on the CPU and its palette, the time of day's light for the game, the world's light under
//!   the clouds, the cover's curves;
//! - [`lightning`]: the strikes from the world's clock, the sky's flash, the bolts' and in-cloud channels' shapes;
//! - [`wind`]: the gusts' noise;
//! - [`maths`]: the small curves they share.
//!
//! `mix`, `codec` and `buffet` were the game port's C++ (`cpp/port`) until the layout plan's step 5, and `noise`,
//! `storm`, `sky`, `lightning` and `wind` the renderer's C++ until step 6. Each gives the same results bit for bit
//! (old-against-new harnesses over millions of inputs): see the README on floating point.

use serde::{Deserialize, Serialize};

pub mod blocks;
pub mod buffet;
pub mod codec;
mod cpp;
pub mod lightning;
pub mod maths;
pub mod mix;
pub mod noise;
pub mod particles;
pub mod sky;
pub mod sound_set;
pub mod storm;
pub mod strikes;
pub mod wind;

/// The core's version (the crate's, from Cargo.toml).
pub const VERSION: &str = env!("CARGO_PKG_VERSION");

/// WeatherSphere's NOTICE, as the repository has it: LICENSE's condition is that it goes, unchanged, with every copy.
/// build.rs checks it (the build stops without it or with its permission line altered).
pub const NOTICE: &str = include_str!(concat!(env!("CARGO_MANIFEST_DIR"), "/../../NOTICE"));

/// The notice's ID: WS-NOTICE-BF1943-<the first 8 hex digits of the SHA-256 of the NOTICE's "Permission:" line>.
pub const NOTICE_ID: &str = env!("WEATHERSPHERE_NOTICE_ID");

/// [`NOTICE`] and [`NOTICE_ID`] NUL-terminated, for the C interface.
#[doc(hidden)]
pub const NOTICE_NUL: &str = concat!(
    include_str!(concat!(env!("CARGO_MANIFEST_DIR"), "/../../NOTICE")),
    "\0"
);
#[doc(hidden)]
pub const NOTICE_ID_NUL: &str = concat!(env!("WEATHERSPHERE_NOTICE_ID"), "\0");

const NOTICE_MARK: &str = concat!(
    "WeatherSphere ",
    env!("WEATHERSPHERE_NOTICE_ID"),
    " (core) - see NOTICE"
);

/// The notice's marks, the crate's and each module's: kept in the library ([`notice_id`] reads them).
#[used]
pub static NOTICE_MARKS: [&str; 13] = [
    NOTICE_MARK,
    buffet::NOTICE_MARK,
    codec::NOTICE_MARK,
    lightning::NOTICE_MARK,
    maths::NOTICE_MARK,
    mix::NOTICE_MARK,
    noise::NOTICE_MARK,
    particles::NOTICE_MARK,
    sky::NOTICE_MARK,
    sound_set::NOTICE_MARK,
    storm::NOTICE_MARK,
    strikes::NOTICE_MARK,
    wind::NOTICE_MARK,
];

/// The notice's ID, the marks read on the way so a program keeps them (nothing else is done; no cost to speak of).
pub fn notice_id() -> &'static str {
    std::hint::black_box(&NOTICE_MARKS);
    NOTICE_ID
}

/// The weather state: the physical quantities everything else is derived from. Each is 0 to 1 unless its doc says
/// otherwise. The defaults are a fair afternoon, the same as the game port's `WeatherSettings`.
#[derive(Debug, Clone, Copy, PartialEq, Serialize, Deserialize)]
#[serde(default)]
pub struct WeatherState {
    /// The cloud cover.
    pub cloud_cover: f32,
    /// 0 fair to 1 a storm.
    pub weather: f32,
    /// The distance fog.
    pub fog: f32,
    /// The ground fog.
    pub ground_fog: f32,
    /// 0 calm to 1 a gale.
    pub wind: f32,
    /// The cloud base over the sea, metres.
    pub cloud_height_m: f32,
}

impl Default for WeatherState {
    fn default() -> Self {
        Self {
            cloud_cover: 0.35,
            weather: 0.0,
            fog: 0.0,
            ground_fog: 0.0,
            wind: 0.3,
            cloud_height_m: 250.0,
        }
    }
}

impl WeatherState {
    /// The wind's speed in m/s from its 0 to 1 setting: 1 m/s calm to 20 m/s a gale (a breeze at 30% about 7).
    /// A setting that is not finite counts as calm; outside 0 to 1 it is clamped. The same as the renderer's
    /// `wind_b.z` (native-x-renderer sky.cpp, `Sky::Fill`), operation for operation.
    pub fn wind_speed_ms(&self) -> f32 {
        let wind = if self.wind.is_finite() {
            self.wind.clamp(0.0, 1.0)
        } else {
            0.0
        };
        1.0 + 19.0 * wind
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn wind_speed_follows_the_setting() {
        let mut s = WeatherState::default();
        assert_eq!(s.wind_speed_ms(), 1.0 + 19.0 * 0.3_f32);
        s.wind = 0.0;
        assert_eq!(s.wind_speed_ms(), 1.0);
        s.wind = 1.0;
        assert_eq!(s.wind_speed_ms(), 20.0);
    }

    #[test]
    fn wind_speed_guards_bad_settings() {
        let at = |wind| {
            WeatherState {
                wind,
                ..WeatherState::default()
            }
            .wind_speed_ms()
        };
        assert_eq!(at(f32::NAN), 1.0);
        assert_eq!(at(f32::INFINITY), 1.0);
        assert_eq!(at(-2.0), 1.0);
        assert_eq!(at(5.0), 20.0);
    }

    #[allow(dead_code)]
    #[path = "../../notice_hash.rs"]
    mod notice_hash;

    #[test]
    fn the_notice_has_the_permission_line_and_its_id() {
        let line =
            notice_hash::permission_line(NOTICE).expect("NOTICE's copyright and permission lines");
        assert!(line.contains("Battlefield 1943 Reborn"));
        assert!(line.contains("https://github.com/TekRantGaming/Battlefield-1943-Reborn"));
        assert_eq!(notice_hash::notice_id(line).as_deref(), Some(NOTICE_ID));
        assert_eq!(NOTICE_ID, "WS-NOTICE-BF1943-1ca5ce3e");
        assert!(NOTICE.contains(&format!("Notice ID: {NOTICE_ID} ")));
        assert!(NOTICE.contains("outside Battlefield 1943 Reborn is unauthorized"));
        assert_eq!(notice_id(), NOTICE_ID);
        assert!(NOTICE_MARKS.iter().all(|m| m.contains(NOTICE_ID)));
        assert_eq!(NOTICE_NUL.strip_suffix('\0'), Some(NOTICE));
        assert_eq!(NOTICE_ID_NUL.strip_suffix('\0'), Some(NOTICE_ID));
        // An altered line is refused; the hash is FIPS 180-4's (its "abc" example).
        assert_eq!(notice_hash::notice_id(&line.replace("1943", "1942")), None);
        let abc: String = notice_hash::sha256(b"abc")
            .iter()
            .map(|b| format!("{b:02x}"))
            .collect();
        assert_eq!(
            abc,
            "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"
        );
    }

    #[test]
    fn version_is_the_crates() {
        assert_eq!(VERSION, "0.1.0");
    }
}
