// SPDX-License-Identifier: LicenseRef-WeatherSphere
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.

//! The weather state, and its encoding for the sync between a match's host and every player's game. Ported from the
//! game port's C++ (`cpp/port/weather_state_codec`, layout plan step 5): the same bytes both ways. The parts and when
//! they came: the world (15 Nov 2026), the dynamic storm and the match's rules (19 Nov 2026), the storm's type (D224),
//! the ground fog's depth and sparseness (21 Nov 2026), the weather system's switch (D254). The caller owns the
//! sockets, the framing it shares with other messages, and its own flags.
//!
//! The wire (big endian; each part added later stands last, so a peer from before it sends and reads none):
//! - ask: "BF43WRLD", version 1, flags (1: a change follows), the player's name and a key (each a length byte and
//!   text), the caller's own fields; for a change ([`encode_change`]): day and night (a byte), then floats: hour, a
//!   day's minutes, cloud cover, cloud rate, weather, distance fog, ground fog, wind; the cloud base's height (a
//!   float, metres); the dynamic storm (a byte, 1 on); the storm's type (a byte, 0 a thunderstorm, 1 a hurricane); the
//!   ground fog's depth and how sparse it is (floats). The caller may add its own after.
//! - answer: "BF43WRLR", version 1, flags (1 day and night, 32 the weather system on, 64 the host says whether it is;
//!   the caller's own in the other bits), then ([`encode_answer_body`]) the same eight floats as they are now, the
//!   clouds' two clocks as doubles (drift seconds, forming), the cloud base's height (a float), the dynamic storm (a
//!   byte), the match's rules (tickets and the time limit in minutes, 16 bits each, 0 the level's own and none; the
//!   round's seconds left, a float, -1 none), the storm's type (a byte), and the ground fog's depth and sparseness
//!   (floats).

/// WeatherSphere's notice mark for this module (see NOTICE), kept in the library by `crate::NOTICE_MARKS`.
pub(crate) const NOTICE_MARK: &str = concat!(
    "WeatherSphere ",
    env!("WEATHERSPHERE_NOTICE_ID"),
    " (core::codec) - see NOTICE"
);

use crate::cpp;

/// Bytes [`encode_change`] appends.
pub const CHANGE_BYTES: usize = 47;
/// Bytes [`encode_answer_body`] appends.
pub const ANSWER_BODY_BYTES: usize = 70;
/// Where [`decode_change`] stopped when it ran past the end (C++'s `std::string::npos`).
pub const NPOS: usize = usize::MAX;

/// What a match's host keeps, and what an admin sets.
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct WeatherSettings {
    /// The light, the shadows and the sky follow the clock.
    pub day_night: bool,
    /// The time of day, 0 to 24.
    pub hour: f32,
    /// Minutes a whole day and night take; 0: the time stands still.
    pub day_minutes: f32,
    /// 0 to 1.
    pub cloud_cover: f32,
    /// How fast the clouds form and change, 0 to 1.
    pub cloud_rate: f32,
    /// 0 fair to 1 a storm: overcast, mist, far rain shafts, lightning.
    pub weather: f32,
    /// The distance fog, 0 to 1.
    pub fog: f32,
    /// The ground fog, 0 to 1.
    pub ground_fog: f32,
    /// The surface fog's depth, metres.
    pub ground_fog_height: f32,
    /// How sparse its patches are, 0 everywhere to 1 a few.
    pub ground_fog_sparse: f32,
    /// 0 calm to 1 a gale: how far the rain leans.
    pub wind: f32,
    /// The cloud base over the sea, metres.
    pub cloud_height: f32,
    /// The host builds a storm over the match and eases it (it sets the weather).
    pub dynamic_storm: bool,
    /// 0 a thunderstorm, 1 a hurricane.
    pub storm_type: i32,
}

impl Default for WeatherSettings {
    fn default() -> Self {
        Self {
            day_night: false,
            hour: 16.0,
            day_minutes: 0.0,
            cloud_cover: 0.35,
            cloud_rate: 0.33,
            weather: 0.0,
            fog: 0.0,
            ground_fog: 0.0,
            ground_fog_height: 0.5,
            ground_fog_sparse: 0.7,
            wind: 0.3,
            cloud_height: 250.0,
            dynamic_storm: false,
            storm_type: 0,
        }
    }
}

/// A float, big endian.
pub fn put_f32(b: &mut Vec<u8>, v: f32) {
    b.extend_from_slice(&v.to_bits().to_be_bytes());
}
/// A double, big endian.
pub fn put_f64(b: &mut Vec<u8>, v: f64) {
    b.extend_from_slice(&v.to_bits().to_be_bytes());
}
/// A big endian float; one that is not finite is taken as 0.
pub fn get_f32(p: [u8; 4]) -> f32 {
    let v = f32::from_bits(u32::from_be_bytes(p));
    if v.is_finite() { v } else { 0.0 }
}
/// A big endian double; one that is not finite is taken as 0.
pub fn get_f64(p: [u8; 8]) -> f64 {
    let v = f64::from_bits(u64::from_be_bytes(p));
    if v.is_finite() { v } else { 0.0 }
}

fn f32_at(b: &[u8], at: usize) -> f32 {
    get_f32([b[at], b[at + 1], b[at + 2], b[at + 3]])
}
fn f64_at(b: &[u8], at: usize) -> f64 {
    let mut p = [0u8; 8];
    p.copy_from_slice(&b[at..at + 8]);
    get_f64(p)
}

// ---- a player's game

/// A change's fields ([`CHANGE_BYTES`] of them), appended to an ask.
pub fn encode_change(ask: &mut Vec<u8>, s: &WeatherSettings) {
    ask.push(u8::from(s.day_night));
    for v in [
        s.hour,
        s.day_minutes,
        s.cloud_cover,
        s.cloud_rate,
        s.weather,
        s.fog,
        s.ground_fog,
        s.wind,
    ] {
        put_f32(ask, v);
    }
    put_f32(ask, s.cloud_height);
    ask.push(u8::from(s.dynamic_storm)); // 19 Nov 2026
    ask.push(cpp::clamp(s.storm_type, 0, 1) as u8); // D224
    put_f32(ask, s.ground_fog_height); // 21 Nov 2026
    put_f32(ask, s.ground_fog_sparse);
}

/// An answer, decoded. Fields an older host does not send keep their defaults.
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct WorldAnswer {
    /// The flags byte as sent (the caller reads its own bits).
    pub flags: u8,
    /// As it is now.
    pub now: WeatherSettings,
    /// The host says whether the weather system is on,
    pub weather_told: bool,
    /// and it is (true when not told).
    pub weather_system: bool,
    /// The clouds' clocks.
    pub cloud_seconds: f64,
    pub cloud_evolve: f64,
    /// Each team's tickets at a round's start; 0: the level's own.
    pub tickets: i32,
    /// Minutes a round lasts; 0: none.
    pub time_limit: i32,
    /// Seconds left in the round; -1: no limit or no round running.
    pub time_left: f32,
}

impl Default for WorldAnswer {
    fn default() -> Self {
        Self {
            flags: 0,
            now: WeatherSettings::default(),
            weather_told: false,
            weather_system: false,
            cloud_seconds: 0.0,
            cloud_evolve: 0.0,
            tickets: 0,
            time_limit: 0,
            time_left: -1.0,
        }
    }
}

/// A world answer (the whole message), or None when `buf` is not one this understands.
pub fn decode_world_answer(buf: &[u8]) -> Option<WorldAnswer> {
    let n = buf.len();
    if n < 8 + 2 + 32 + 16 || &buf[..8] != b"BF43WRLR" || buf[8] != 1 {
        return None;
    }
    let mut a = WorldAnswer {
        flags: buf[9],
        ..WorldAnswer::default()
    };
    a.now.day_night = (buf[9] & 1) != 0;
    a.weather_told = (buf[9] & 64) != 0; // D254: the weather system's switch
    a.weather_system = if a.weather_told {
        (buf[9] & 32) != 0
    } else {
        true
    };
    a.now.hour = f32_at(buf, 10);
    a.now.day_minutes = f32_at(buf, 14);
    a.now.cloud_cover = f32_at(buf, 18);
    a.now.cloud_rate = f32_at(buf, 22);
    a.now.weather = f32_at(buf, 26);
    a.now.fog = f32_at(buf, 30);
    a.now.ground_fog = f32_at(buf, 34);
    a.now.wind = f32_at(buf, 38);
    a.cloud_seconds = f64_at(buf, 42);
    a.cloud_evolve = f64_at(buf, 50);
    if n >= 62 {
        a.now.cloud_height = cpp::clamp(f32_at(buf, 58), 100.0, 3000.0);
    }
    if n >= 71 {
        // the dynamic storm, and the match's rules
        a.now.dynamic_storm = (buf[62] & 1) != 0;
        a.tickets = i32::from(buf[63]) << 8 | i32::from(buf[64]);
        a.time_limit = i32::from(buf[65]) << 8 | i32::from(buf[66]);
        a.time_left = f32_at(buf, 67);
    }
    if n >= 72 {
        a.now.storm_type = cpp::clamp(i32::from(buf[71]), 0, 1); // D224
    }
    if n >= 80 {
        // the surface fog's depth and how sparse it is
        a.now.ground_fog_height = cpp::clamp(f32_at(buf, 72), 0.2, 5.0);
        a.now.ground_fog_sparse = cpp::clamp(f32_at(buf, 76), 0.0, 1.0);
    }
    Some(a)
}

// ---- a match's host

/// A change asked for, as the host reads it. Fields the asker did not send keep the values it came with.
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct HostChange {
    pub day_night: i32,
    pub hour: f64,
    pub minutes: f64,
    pub cover: f64,
    pub rate: f64,
    pub weather: f64,
    pub fog: f64,
    pub ground_fog: f64,
    pub wind: f64,
    /// Clamped to 100 to 1500 when sent.
    pub cloud_height: f64,
    pub storm: bool,
    /// Clamped to 0 or 1 when sent.
    pub storm_type: i32,
    /// Clamped to 0.2 to 5 and 0 to 1 when sent.
    pub fog_height: f64,
    pub fog_sparse: f64,
}

impl Default for HostChange {
    fn default() -> Self {
        Self {
            day_night: 0,
            hour: 0.0,
            minutes: 0.0,
            cover: 0.0,
            rate: 0.0,
            weather: 0.0,
            fog: 0.0,
            ground_fog: 0.0,
            wind: 0.0,
            cloud_height: 250.0,
            storm: false,
            storm_type: 0,
            fog_height: 0.5,
            fog_sparse: 0.7,
        }
    }
}

/// A change asked for, read from `data` at `at` (just after the day and night byte's place): returns where reading
/// stopped ([`NPOS`] once it ran past the end). Fields the asker did not send keep the values `c` came with.
pub fn decode_change(data: &[u8], at: usize, c: &mut HostChange) -> usize {
    let mut at = at;
    let size = data.len();
    let u8_ = |at: &mut usize| -> i32 {
        if *at < size {
            let v = data[*at];
            *at += 1;
            i32::from(v)
        } else {
            *at = NPOS;
            0
        }
    };
    let f32_ = |at: &mut usize| -> f64 {
        if *at == NPOS || at.checked_add(4).is_none_or(|end| end > size) {
            *at = NPOS;
            return 0.0;
        }
        let v = f32::from_bits(u32::from_be_bytes([
            data[*at],
            data[*at + 1],
            data[*at + 2],
            data[*at + 3],
        ]));
        *at += 4;
        if v.is_finite() { f64::from(v) } else { 0.0 }
    };
    c.day_night = u8_(&mut at);
    c.hour = f32_(&mut at);
    c.minutes = f32_(&mut at);
    c.cover = f32_(&mut at);
    c.rate = f32_(&mut at);
    c.weather = f32_(&mut at);
    c.fog = f32_(&mut at);
    c.ground_fog = f32_(&mut at);
    c.wind = f32_(&mut at);
    let fits = |at: usize, k: usize| at != NPOS && at.checked_add(k).is_some_and(|end| end <= size);
    if fits(at, 4) {
        c.cloud_height = cpp::clamp(f32_(&mut at), 100.0, 1500.0);
    }
    if at != NPOS && at < size {
        c.storm = u8_(&mut at) != 0;
    }
    if at != NPOS && at < size {
        c.storm_type = cpp::clamp(u8_(&mut at), 0, 1);
    }
    if fits(at, 8) {
        c.fog_height = cpp::clamp(f32_(&mut at), 0.2, 5.0);
        c.fog_sparse = cpp::clamp(f32_(&mut at), 0.0, 1.0);
    }
    at
}

/// The world as the host keeps it, for an answer.
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct HostWorld {
    pub hour: f64,
    pub day_minutes: f64,
    pub cover: f64,
    pub rate: f64,
    pub weather: f64,
    pub fog: f64,
    pub ground_fog: f64,
    pub wind: f64,
    /// The clouds' clocks.
    pub seconds: f64,
    pub evolve: f64,
    pub cloud_height: f64,
    pub ground_fog_height: f64,
    pub ground_fog_sparse: f64,
    pub storm: bool,
    pub storm_type: i32,
    pub tickets: i32,
    pub time_limit: i32,
    pub seconds_left: f32,
}

impl Default for HostWorld {
    fn default() -> Self {
        Self {
            hour: 16.0,
            day_minutes: 0.0,
            cover: 0.35,
            rate: 0.33,
            weather: 0.0,
            fog: 0.0,
            ground_fog: 0.0,
            wind: 0.3,
            seconds: 0.0,
            evolve: 0.0,
            cloud_height: 250.0,
            ground_fog_height: 0.5,
            ground_fog_sparse: 0.7,
            storm: false,
            storm_type: 0,
            tickets: 0,
            time_limit: 0,
            seconds_left: -1.0,
        }
    }
}

/// The answer's flag bits this module owns: 1 day and night, 32 the weather system on, 64 told.
pub fn answer_flags(day_night: bool, weather_system: bool) -> u8 {
    u8::from(day_night) | (if weather_system { 32 } else { 0 }) | 64
}

/// Everything after the answer's flags byte ([`ANSWER_BODY_BYTES`] of it), appended.
pub fn encode_answer_body(reply: &mut Vec<u8>, w: &HostWorld) {
    for v in [
        w.hour,
        w.day_minutes,
        w.cover,
        w.rate,
        w.weather,
        w.fog,
        w.ground_fog,
        w.wind,
    ] {
        put_f32(reply, v as f32);
    }
    for v in [w.seconds, w.evolve] {
        put_f64(reply, v);
    }
    put_f32(reply, w.cloud_height as f32);
    reply.push(u8::from(w.storm));
    reply.extend_from_slice(&(cpp::clamp(w.tickets, 0, 65535) as u16).to_be_bytes());
    reply.extend_from_slice(&(cpp::clamp(w.time_limit, 0, 65535) as u16).to_be_bytes());
    put_f32(reply, w.seconds_left);
    reply.push(w.storm_type as u8); // D224 (its low byte, as sent since)
    put_f32(reply, w.ground_fog_height as f32);
    put_f32(reply, w.ground_fog_sparse as f32);
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_change_round_trips() {
        let s = WeatherSettings {
            day_night: true,
            hour: 21.5,
            weather: 0.8,
            storm_type: 7,
            dynamic_storm: true,
            ..WeatherSettings::default()
        };
        let mut ask = Vec::new();
        encode_change(&mut ask, &s);
        assert_eq!(ask.len(), CHANGE_BYTES);
        assert_eq!(&ask[1..5], &21.5f32.to_be_bytes());
        let mut c = HostChange::default();
        assert_eq!(decode_change(&ask, 0, &mut c), CHANGE_BYTES);
        assert_eq!(c.day_night, 1);
        assert_eq!(c.hour, 21.5);
        assert_eq!(c.weather, f64::from(0.8f32));
        assert!(c.storm);
        assert_eq!(c.storm_type, 1);
        assert_eq!(c.fog_height, f64::from(0.5f32));
    }

    #[test]
    fn a_short_change_keeps_the_rest() {
        let mut c = HostChange {
            cloud_height: 900.0,
            ..HostChange::default()
        };
        assert_eq!(decode_change(&[1, 0, 0], 0, &mut c), NPOS);
        assert_eq!(c.cloud_height, 900.0);
        assert_eq!(decode_change(&[], 5, &mut c), NPOS);
    }

    #[test]
    fn an_answer_round_trips() {
        let w = HostWorld {
            hour: 9.25,
            seconds: 1234.5,
            storm: true,
            storm_type: 1,
            tickets: 300,
            time_limit: 20,
            seconds_left: 99.0,
            ..HostWorld::default()
        };
        let mut msg = b"BF43WRLR\x01".to_vec();
        msg.push(answer_flags(true, false));
        encode_answer_body(&mut msg, &w);
        assert_eq!(msg.len(), 10 + ANSWER_BODY_BYTES);
        let a = decode_world_answer(&msg).expect("an answer");
        assert!(a.now.day_night && a.weather_told && !a.weather_system);
        assert_eq!(a.now.hour, 9.25);
        assert_eq!(a.cloud_seconds, 1234.5);
        assert_eq!((a.tickets, a.time_limit, a.time_left), (300, 20, 99.0));
        assert_eq!(a.now.storm_type, 1);
        assert!(a.now.dynamic_storm);
        assert!(decode_world_answer(&msg[..57]).is_none());
        msg[8] = 2;
        assert!(decode_world_answer(&msg).is_none());
    }

    #[test]
    fn not_finite_reads_as_zero() {
        assert_eq!(get_f32(f32::NAN.to_be_bytes()), 0.0);
        assert_eq!(get_f64(f64::INFINITY.to_be_bytes()), 0.0);
    }
}
