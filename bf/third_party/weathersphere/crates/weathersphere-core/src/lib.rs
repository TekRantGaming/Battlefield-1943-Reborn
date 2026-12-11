// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.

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
pub mod sky;
pub mod storm;
pub mod wind;

/// The core's version (the crate's, from Cargo.toml).
pub const VERSION: &str = env!("CARGO_PKG_VERSION");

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

    #[test]
    fn version_is_the_crates() {
        assert_eq!(VERSION, "0.1.0");
    }
}
