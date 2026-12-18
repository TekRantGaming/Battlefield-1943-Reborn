/* SPDX-License-Identifier: LicenseRef-WeatherSphere */
/* WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE. */
/*
 * The C interface of WeatherSphere's core (crates/weathersphere-ffi, a static library). Written by hand and kept in
 * step with crates/weathersphere-ffi/src/lib.rs (a test there checks that every name is declared here).
 *
 * Linking: the static library (weathersphere_ffi.lib on Windows, libweathersphere_ffi.a elsewhere) and the system
 * libraries Rust's standard library needs (Windows: ws2_32, userenv, ntdll, bcrypt, advapi32, kernel32; Linux:
 * pthread, dl, m, and gcc_s or unwind). No call unwinds into C: a panic in the core answers a safe default.
 */
#ifndef WEATHERSPHERE_H
#define WEATHERSPHERE_H

#include <stddef.h>
#include <stdint.h>
#ifndef __cplusplus
#include <stdbool.h>
#endif

/* The structs' sizes, checked where the compiler can (C11 and C++11); Rust's tests check the same numbers. */
#if defined(__cplusplus)
#define WS_STATIC_ASSERT(c, m) static_assert(c, m)
#elif defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
#define WS_STATIC_ASSERT(c, m) _Static_assert(c, m)
#else
#define WS_STATIC_ASSERT(c, m)
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* The weather state. Each value is 0 to 1 unless said otherwise. */
typedef struct WsWeatherState {
  float cloud_cover;    /* the cloud cover */
  float weather;        /* 0 fair to 1 a storm */
  float fog;            /* the distance fog */
  float ground_fog;     /* the ground fog */
  float wind;           /* 0 calm to 1 a gale */
  float cloud_height_m; /* the cloud base over the sea, metres */
} WsWeatherState;

/* The core's version, e.g. "0.1.0": a static string, never null, not to be freed. */
const char* ws_version(void);

/* WeatherSphere's NOTICE (UTF-8; LICENSE's condition: it goes, unchanged, with every copy) and its ID
 * ("WS-NOTICE-BF1943-" and 8 hex digits of its permission line's SHA-256): static strings, never null, not to be
 * freed. The library is not built without the NOTICE. */
const char* ws_notice(void);
const char* ws_notice_id(void);

/* The default weather state (a fair afternoon: cover 0.35, wind 0.3, cloud base 250 m). */
WsWeatherState ws_weather_state_default(void);

/* The wind's speed in m/s: 1 calm to 20 a gale; a setting not finite counts as calm. A null state: the default's. */
float ws_wind_speed_ms(const WsWeatherState* state);

/* ==== The weather's sound mix (crates/weathersphere-core/src/mix.rs) ====
 * Rain in three strengths cross-faded with the weather, the wind with its wind, a far rumble under a storm, and each
 * lightning strike's thunder after the time its sound takes to come (343 m/s), placed round four corner speakers by
 * its bearing; the rain and the wind muffled under cover; the whole turned down for a moment while the game is loud.
 * The caller owns the decoded sounds, the threads and the locking: it decodes each file to floats and calls
 * ws_mix_resample (and ws_mix_make_loop for a loop), asks ws_mix_loop_targets ten times a second for what each loop
 * should play and ws_mix_strike_shot for each lightning strike, and on its sound thread calls ws_mix for each block of
 * up to WS_BLOCK samples, adding the result into its 5.1 output. */

#define WS_MIX_RATE 48000 /* the mix's sample rate */
/* The sounds, by the files' names (ws_mix_sound_file): the loops first, then one per strike. */
#define WS_RAIN_SOFT 0
#define WS_RAIN_MEDIUM 1
#define WS_RAIN_STORM 2
#define WS_WIND_HURRICANE 3
#define WS_WIND_TORNADO 4
#define WS_THUNDER_DISTANT 5
#define WS_STRIKE_CLOSE 6
#define WS_STRIKE_DISTANT 7
#define WS_STRIKE_CLOUDS 8
#define WS_SOUND_COUNT 9
#define WS_LOOPS 6
/* A block's 5.1 channels (front left, front right, centre, LFE, back left, back right): the mix uses the corners. */
#define WS_FL 0
#define WS_FR 1
#define WS_BL 4
#define WS_BR 5
#define WS_BLOCK 256 /* the most samples mixed at once */

/* A decoded sound: `len` interleaved 16-bit stereo samples at 48 kHz (`lr` may be null when `len` is 0). */
typedef struct WsWave {
  const int16_t* lr;
  size_t len;
} WsWave;

typedef struct WsLoop {
  float gain;          /* now (moved toward `target` a little each sample) */
  float target;        /* what the weather asks for */
  size_t at;           /* its place, frames */
  double silent_since; /* the caller's (-1: not silent) */
  float low[2];        /* its muffling's low pass */
} WsLoop;

/* A strike's thunder, playing or waiting. */
typedef struct WsShot {
  int32_t sound;
  int64_t wait; /* frames before it starts (the thunder's way to the listener) */
  size_t at;
  float gain;
  bool placed;  /* where the sky flashed (x, z, world metres) is known: panned by where the listener faces */
  float x, z;
  bool begun;
  float pan[4]; /* its gains now in the front left, front right, back left and back right speakers */
  float cut;    /* its low pass now */
  float low[2];
} WsShot;

/* The mix's state between blocks (its shots are the caller's). The caller sets volume_target (0 to 1), shelter_target
 * (1 under cover, 0 in the open), master (its master volume) and each loop's target; ws_mix moves the rest. */
typedef struct WsMixerState {
  WsLoop loops[WS_LOOPS];
  float volume, volume_target;
  float shelter, shelter_target;
  float duck_db, usual_db, game_power, duck_hold; /* the game's loud moments (dB; usual -200: none yet) */
  float bed_power, bed_db, master;                /* the rain and the wind's loudness; the master volume */
  float last_duck, last_duck_shot;                /* the last block's turn down */
  float duck_most, duck_game;                     /* the most it was turned down since the caller reset it */
} WsMixerState;

/* The listener: where it is and faces (world metres; y up), when known. */
typedef struct WsListener {
  bool known;
  float eye[3], right[3], forward[3];
} WsListener;

/* What the weather asks of each loop. */
typedef struct WsLoopInputs {
  bool playing;       /* in a round (else every loop silent) */
  float weather;      /* 0 fair to 1 a storm */
  float storm;        /* the storm's strength, 0 to 1 */
  float wind;         /* the match's wind, 0 to 1 */
  float cloud_height; /* the cloud base over the water, metres */
  bool eye_height_known;
  float eye_height;   /* the listener's height over the water, metres */
  bool rain_here_known;
  float rain_here;    /* the rain where the listener is, 0 to 1 */
  bool wind_here_known;
  float wind_here;    /* the wind where the listener is, as a share of the match's */
} WsLoopInputs;

/* A lightning strike's thunder: its shot, how far (metres, at least 150) and the way from the listener to it. */
typedef struct WsStrikeSound {
  WsShot shot;
  float distance;
  float dx, dz;
} WsStrikeSound;

WS_STATIC_ASSERT(sizeof(WsLoop) == 32, "WsLoop's layout");
WS_STATIC_ASSERT(sizeof(WsShot) == 72, "WsShot's layout");
WS_STATIC_ASSERT(sizeof(WsMixerState) == 256, "WsMixerState's layout");
WS_STATIC_ASSERT(sizeof(WsListener) == 40, "WsListener's layout");
WS_STATIC_ASSERT(sizeof(WsLoopInputs) == 44, "WsLoopInputs' layout");
WS_STATIC_ASSERT(sizeof(WsStrikeSound) == 88, "WsStrikeSound's layout");

/* Sound `sound`'s file name ("Rain_soft.mp3", ...): a static string; null for a number that is not a sound. */
const char* ws_mix_sound_file(int32_t sound);
/* The defaults (a silent mix; a shot of gain 1; no weather, cloud base 250 m). */
WsMixerState ws_mixer_state_default(void);
WsShot ws_shot_default(void);
WsLoopInputs ws_loop_inputs_default(void);

/* Resampling a decoded file's interleaved stereo floats at its own `rate` to 48 kHz 16 bit (linear: rain and wind are
 * noise): ws_mix_resampled_frames gives the frames it makes (0 for a rate not positive), ws_mix_resample writes them
 * (`out` should hold 2 * ws_mix_resampled_frames(len / 2, rate) samples; `lr` at least two frames). */
size_t ws_mix_resampled_frames(size_t frames, int32_t rate);
void ws_mix_resample(const float* lr, size_t len, int32_t rate, int16_t* out, size_t out_len);
/* A loop's end faded into its start (equal power, over two seconds or a tenth of it): returns the samples kept (the
 * caller cuts the rest); under 64 frames of fade, `len` and nothing changed. */
size_t ws_mix_make_loop(int16_t* lr, size_t len);
/* A bearing's gains (radians from the listener's facing, to the right positive) in the four corner speakers (front
 * left, front right, back left, back right), equal power, the speakers at -30, 30, -110 and 110 degrees. */
void ws_mix_quad_pan(float bearing, float g[4]);
/* Smoothstep from a to b. */
float ws_mix_smooth(float a, float b, float x);

/* One block: the loops at their gains and the strikes due, mixed into `add` (zeroed first; only WS_FL, WS_FR, WS_BL
 * and WS_BR written), each sample ready to add into the caller's 5.1 at the same place. `shots`: `*shot_count` of
 * them; those done, or whose sound is not decoded, are dropped, the rest moved to the front in order and
 * `*shot_count` set to how many. `waves`: WS_SOUND_COUNT pointers, null for a sound not decoded. `view` null: the
 * listener not known. `game_db`: the game's own loudness in its block (dB, RMS), before its master volume. Returns
 * the samples mixed (n, at most WS_BLOCK); 0 and nothing touched for a null `m`, `waves` or `add`. */
int32_t ws_mix(WsMixerState* m, WsShot* shots, size_t* shot_count, const WsWave* const* waves, const WsListener* view,
               float game_db, int32_t n, float add[][WS_BLOCK]);
/* A block's mix as a stereo device hears it (the 5.1 folded: the front, the back at 0.707, scaled by 0.586), 16 bit:
 * `n` frames written to `lr` (2 samples a frame, at most `lr_len`). Returns the samples written. */
size_t ws_mix_fold_to_stereo(const float add[][WS_BLOCK], int32_t n, int16_t* lr, size_t lr_len);
/* Interleaved 16-bit stereo at 48 kHz written as a WAV file at `path` (UTF-8): false when it could not be written. */
bool ws_mix_write_wav(const char* path, const int16_t* lr, size_t len);

/* What the weather asks of each loop (WS_LOOPS gains, 0 to 1, before the volume) into `want`: rain from 55% of the
 * weather, full at 95%, quiet above the cloud base; the wind with the wind; the far rumble under a storm. */
void ws_mix_loop_targets(const WsLoopInputs* in, float want[WS_LOOPS]);
/* A lightning strike's thunder: `x`, `z` its offset from the middle of the 4 km square round the listener (as the sky
 * lights it); `bolt` a bolt to the ground (else a flash in the clouds); `strength` 0 to 1. With the listener known,
 * placed where the sky flashed; without (or `view` null), unplaced and taken from the square's middle. */
WsStrikeSound ws_mix_strike_shot(float x, float z, bool bolt, float strength, const WsListener* view);
/* The level's middle and reach (the hurricane's aim and size): `count` capture points (x, z pairs), their middle and
 * their farthest from it plus 300 m. False (outputs untouched) when there are none. */
bool ws_mix_map_area(const double* xz, size_t count, float* x, float* z, float* reach);
/* The places two or more of `count` players (x, z pairs) stand within 120 m of each other (the strikes' targets):
 * each group's middle rounded to 50 m, the groups in order. Returns how many (never more than count / 2) and writes
 * the first `capacity` (x, z pairs) to `groups`. */
size_t ws_mix_player_groups(const float* xz, size_t count, float* groups, size_t capacity);

/* ==== The weather's sounds as the reference data plays them (crates/weathersphere-core/src/sound_set.rs) ====
 * AtmosphereKit's measured sound set (its weather_sounds_sample.json; docs/runtime.md sections 8 and 8.1) over the
 * measured CC0 set of recordings (data/sounds/weather): beds by the rain, wind and thunder drivers on four world axes,
 * rain hits, each strike's thunder 0.15 s a km after it, the shelter's volume and low pass; no ducking. The caller owns
 * the decoded clips (48 kHz interleaved 16-bit stereo), the threads and the locking. */

#define WS_SOUND_SET_CLIPS 20
#define WS_SOUND_SET_BEDS 15

/* What the host says (ws_sound_set_inputs). The drivers 0 to 1: rain and snow the share of what falls, wind
 * (speed m/s - 0.5) / 16, thunder sqrt(strikes a minute / the most). shelter 0 open to 1 inside. right and forward:
 * the listener's (world, y up) when view_known. upwind: where the wind comes from (world x, z). volume: the player's
 * weather volume 0 to 1. audible false: the whole faded out over fade_out_s, true: in over fade_in_s (seconds). */
typedef struct WsSoundSetInputs {
  float rain, snow, wind, thunder;
  float shelter;
  bool view_known;
  float right[3], forward[3];
  float upwind[2];
  float volume;
  bool audible;
  float fade_out_s, fade_in_s;
} WsSoundSetInputs;
/* What it plays now: each bed's gain heard (before its volume and the master), the rain hits and thunders sounding,
 * the thunders on their way, the shelter, the whole's volume (the player's times the fade), the fade, the drivers. */
typedef struct WsSoundSetStats {
  float beds[WS_SOUND_SET_BEDS];
  uint32_t hits, thunders, thunders_coming;
  float shelter, volume, fade;
  float rain, wind, thunder;
} WsSoundSetStats;
WS_STATIC_ASSERT(sizeof(WsSoundSetInputs) == 72, "WsSoundSetInputs' layout");
WS_STATIC_ASSERT(sizeof(WsSoundSetStats) == 96, "WsSoundSetStats' layout");
typedef struct WsSoundSet WsSoundSet;

/* Clip `clip`'s file under the sounds' folder ("rain/LightRain_1.ogg", ...); null for a number that is not a clip. */
const char* ws_sound_set_clip_file(int32_t clip);
/* Whether clip `clip` is a bed (played round and round) rather than a one-shot. */
bool ws_sound_set_clip_loops(int32_t clip);
/* Bed `bed`'s name, for logs; null for a number that is not a bed. */
const char* ws_sound_set_bed_name(int32_t bed);
WsSoundSetInputs ws_sound_set_inputs_default(void);
/* A new silent set (free it with ws_sound_set_free); its random numbers from `seed`. */
WsSoundSet* ws_sound_set_new(uint64_t seed);
void ws_sound_set_free(WsSoundSet* s);
void ws_sound_set_inputs(WsSoundSet* s, const WsSoundSetInputs* inputs);
/* A strike `km` away; `placed`: from the world way (x, z) from the listener. Its thunder 0.15 s a km later; none past
 * 25 km. */
void ws_sound_set_thunder(WsSoundSet* s, float km, bool placed, float x, float z);
/* Drops the one-shots sounding and the thunder on its way. */
void ws_sound_set_hush(WsSoundSet* s);
WsSoundSetStats ws_sound_set_stats(const WsSoundSet* s);
/* One block: `n` samples (at most WS_BLOCK) added into `add` (5.1; the centre and LFE untouched); `clips`
 * WS_SOUND_SET_CLIPS pointers, each null while not decoded. Returns the samples mixed. */
int32_t ws_sound_set_mix(WsSoundSet* s, const WsWave* const* clips, int32_t n, float add[][WS_BLOCK]);

/* ==== The weather state's wire encoding (crates/weathersphere-core/src/codec.rs) ====
 * For the sync between a match's host and every player's game; big endian; each part added later stands last, so a
 * peer from before it sends and reads none. The caller owns the sockets and the framing it shares with other
 * messages: an ask is "BF43WRLD", version 1, flags (1: a change follows), the caller's own fields, then for a change
 * ws_encode_change's bytes; an answer is "BF43WRLR", version 1, flags (ws_answer_flags, with the caller's own bits),
 * then ws_encode_answer_body's bytes. */

#define WS_CHANGE_BYTES 47      /* what ws_encode_change writes */
#define WS_ANSWER_BODY_BYTES 70 /* what ws_encode_answer_body writes */

/* What a match's host keeps, and what an admin sets. */
typedef struct WsWeatherSettings {
  bool day_night;          /* the light, the shadows and the sky follow the clock */
  float hour;              /* the time of day, 0 to 24 */
  float day_minutes;       /* minutes a whole day and night take; 0: the time stands still */
  float cloud_cover;       /* 0 to 1 */
  float cloud_rate;        /* how fast the clouds form and change, 0 to 1 */
  float weather;           /* 0 fair to 1 a storm */
  float fog;               /* the distance fog, 0 to 1 */
  float ground_fog;        /* the ground fog, 0 to 1 */
  float ground_fog_height; /* the surface fog's depth, metres */
  float ground_fog_sparse; /* how sparse its patches are, 0 everywhere to 1 a few */
  float wind;              /* 0 calm to 1 a gale */
  float cloud_height;      /* the cloud base over the sea, metres */
  bool dynamic_storm;      /* the host builds a storm over the match and eases it */
  int32_t storm_type;      /* 0 a thunderstorm, 1 a hurricane */
} WsWeatherSettings;

/* An answer, decoded. Fields an older host does not send keep their defaults. */
typedef struct WsWorldAnswer {
  uint8_t flags;           /* the flags byte as sent */
  WsWeatherSettings now;   /* as it is now */
  bool weather_told;       /* the host says whether the weather system is on */
  bool weather_system;     /* and it is (true when not told) */
  double cloud_seconds, cloud_evolve; /* the clouds' clocks */
  int32_t tickets;         /* each team's tickets at a round's start; 0: the level's own */
  int32_t time_limit;      /* minutes a round lasts; 0: none */
  float time_left;         /* seconds left in the round; -1: no limit or no round running */
} WsWorldAnswer;

/* A change asked for, as the host reads it. */
typedef struct WsHostChange {
  int32_t day_night;
  double hour, minutes, cover, rate, weather, fog, ground_fog, wind;
  double cloud_height;          /* clamped to 100 to 1500 when sent */
  bool storm;
  int32_t storm_type;           /* clamped to 0 or 1 when sent */
  double fog_height, fog_sparse; /* clamped to 0.2 to 5 and 0 to 1 when sent */
} WsHostChange;

/* The world as the host keeps it, for an answer. */
typedef struct WsHostWorld {
  double hour, day_minutes, cover, rate, weather, fog, ground_fog, wind;
  double seconds, evolve; /* the clouds' clocks */
  double cloud_height, ground_fog_height, ground_fog_sparse;
  bool storm;
  int32_t storm_type;
  int32_t tickets, time_limit;
  float seconds_left;
} WsHostWorld;

WS_STATIC_ASSERT(sizeof(WsWeatherSettings) == 56, "WsWeatherSettings' layout");
WS_STATIC_ASSERT(sizeof(WsWorldAnswer) == 96, "WsWorldAnswer's layout");
WS_STATIC_ASSERT(sizeof(WsHostChange) == 104, "WsHostChange's layout");
WS_STATIC_ASSERT(sizeof(WsHostWorld) == 128, "WsHostWorld's layout");

/* The defaults (a fair afternoon; an answer's time left -1; a change's cloud base 250 m, fog 0.5 m and 0.7). */
WsWeatherSettings ws_weather_settings_default(void);
WsWorldAnswer ws_world_answer_default(void);
WsHostChange ws_host_change_default(void);
WsHostWorld ws_host_world_default(void);

/* Big endian floats and doubles; a value read that is not finite is taken as 0. */
void ws_put_f32(float v, uint8_t out[4]);
void ws_put_f64(double v, uint8_t out[8]);
float ws_get_f32(const uint8_t p[4]);
double ws_get_f64(const uint8_t p[8]);

/* A player's game: a change's fields (WS_CHANGE_BYTES of them) written to `out`, to append to an ask; returns the
 * bytes written. */
size_t ws_encode_change(const WsWeatherSettings* s, uint8_t out[WS_CHANGE_BYTES]);
/* A player's game: an answer (the whole message, `n` bytes) decoded: false (and `out` untouched) when it is not a
 * world answer this understands. */
bool ws_decode_world_answer(const uint8_t* buf, int32_t n, WsWorldAnswer* out);

/* A match's host: a change asked for, read from `data` (`len` bytes) at `at` (just after the day and night byte's
 * place): returns where reading stopped (SIZE_MAX once it ran past the end). Fields the asker did not send keep the
 * values `c` came with. */
size_t ws_decode_change(const uint8_t* data, size_t len, size_t at, WsHostChange* c);
/* A match's host: the answer's flag bits this module owns: 1 day and night, 32 the weather system on, 64 told. */
uint8_t ws_answer_flags(bool day_night, bool weather_system);
/* A match's host: everything after the answer's flags byte (WS_ANSWER_BODY_BYTES) written to `out`; returns the bytes
 * written. */
size_t ws_encode_answer_body(const WsHostWorld* w, uint8_t out[WS_ANSWER_BODY_BYTES]);

/* ==== Rough air in cloud on a pad's sticks (crates/weathersphere-core/src/buffet.rs) ==== */

/* A pad's two sticks, as XInput gives them (-32768 to 32767). */
typedef struct WsSticks {
  int16_t lx, ly; /* the left stick */
  int16_t rx, ry; /* the right stick */
} WsSticks;
WS_STATIC_ASSERT(sizeof(WsSticks) == 8, "WsSticks' layout");

/* The sticks with the buffeting added. `t`: seconds on a steady clock (any start); `rough`: how rough the air is, 0
 * to 1 (the cloud's density at the eye); at 0.02 or less the sticks come back as they are. The left stick: a slow
 * wander of up to a tenth of its travel and, every second or two, a bump of up to a third of it. The right stick: the
 * same kind at its own pace; on a stick at rest the nudge starts from the edge of a game's dead zone (0.265). */
WsSticks ws_buffet_sticks(WsSticks sticks, double t, float rough);

/* ==== The weather particles (backends/diligent/particles.h; the parity plan) ====
 * An emitter's numbers: the particle block's e_life, e_size, e_vel, e_force, e_shape, e_grow, e_look, e_spawn,
 * e_spawn2, e_draw, e_bubble, e_fade and e_motion entries in that order (spec/blocks/particle_constants.toml). */
typedef struct WsEmitter {
  float numbers[13][4];
} WsEmitter;
WS_STATIC_ASSERT(sizeof(WsEmitter) == 208, "WsEmitter's layout");

/* Emitter `kind` (0 roof drips, 1 their splashes, 2 a lightning bolt: its point the strike, its normal the bolt's
 * way down; 3 to 14 the weather's, D434 to D437, at full rain and snow; others all zero) at the host's points
 * first .. first + count, its sprites the array texture's `layer`. */
WsEmitter ws_particle_emitter(int32_t kind, uint32_t first, uint32_t count, float layer);
/* D434 to D437: the weather we spawn by (each 0 to 1 but the wind). */
typedef struct WsWeatherNow {
  float rain, snow, wet;  /* falling at the eye; how wet the surfaces are */
  float wind_mps;         /* the wind's speed, its gusts in */
  float quality;          /* the counts' scale: 0.2, 0.3, 0.6, 1.0, 1.1 low to highest */
} WsWeatherNow;
/* The weather's emitters, kind 3 rain streaks (a bubble round the eye that stands in the world), 4 their splash
 * crowns, 5 the droplets, 6 wet spots, 7 puddle splashes, 8 eave drips, 9 their splashes, 10 run-off streams, 11 near
 * snow, 12 far snow, 13 blowing snow, 14 sleet, 15 (D467) the openings' drips, 16 (D496) the stuck snow: the numbers for the weather now, the
 * host's spawn rate a second in *rate (0 for a bubble: it keeps its own) and the ring's size in *slots (from the
 * quality alone). Null rate or slots: not set. */
WsEmitter ws_particle_weather_emitter(int32_t kind, WsWeatherNow weather, float* rate, uint32_t* slots);
/* The gusts' factor on the wind at t seconds (measured: intensity 0.25, pace 0.5): about 0.85 to 1.2. */
float ws_particle_gust(double t, float intensity, float pace);
/* The measured drift's share of an emitter's full speed (rain 18, snow 15 m/s): (W / 10)^1.5, W = (speed - 0.5) / 1.6. */
float ws_particle_drift_share(float speed_mps);
/* A roof drip line's drips a second: 250 a metre raining, 1 % of that wet, plus `constant`, times `quality` (0.2,
 * 0.3, 0.6, 1.0, 1.1 low to highest). */
float ws_drip_rate(float length_m, float raining, float wet, float constant, float quality);
/* Its splashes a second: the drip rate times splash_points / points. */
float ws_splash_rate(float drip_rate, uint32_t splash_points, uint32_t points);
/* How many to spawn this step; *carry keeps the fraction between steps (start at 0). */
uint32_t ws_spawn_count(float rate, float dt, float* carry);
/* An emitter's ring size for `rate` a second and its longest life (s). */
uint32_t ws_particle_slots(float rate, float longest_life);

/* A cloud-to-ground strike as measured (weathersphere_core::strikes): rolls every 2.14-6.43 s on the world's clock,
 * striking when the thunder value (0-10) beats a draw from 5 to 10. The bolt, the flash's light and the thunder all
 * follow this one event. The strike's place: `distance` metres from the eye on the cloud base, along the eye's
 * heading turned by `bearing` degrees (the host latches the heading when the strike starts). */
typedef struct WsParityStrike {
  double start;             /* on the world's clock (s) */
  float flash_length;       /* s, 1.75-2.2; the bolt lives 1.1 times it */
  float distance, bearing;  /* m (1550-6500); degrees (-100-100) */
  float down[3];            /* the bolt's way down (unit, y up), within 55 degrees of straight down */
  uint32_t seed;
  float light_at_distance;  /* 0.15-1 */
  float thunder_volume;     /* 1.3 near to 0.4 far */
  float thunder_delay;      /* s: 0.15 a km */
} WsParityStrike;
WS_STATIC_ASSERT(sizeof(WsParityStrike) == 48, "WsParityStrike's layout");

/* The strikes alive at `seconds` (at most two, the newest first) into out[2]; how many. */
uint32_t ws_parity_strikes(double seconds, float thunder, WsParityStrike* out);
/* A strike's light at `seconds`, 0 to about 2: (b (1 + flicker))^3 at distance, b peaking at 0.177 of the flash.
 * The host's light is 5 times this times its scene brightness. */
float ws_parity_flash_light(const WsParityStrike* strike, double seconds);

/* ==== The renderer's CPU maths (layout plan, step 6) ====
 * Ported from Battlefield 1943 Reborn's renderer (native-x-renderer sky.cpp and storm.h), operation for operation:
 * the same floats and bytes as that C++ built with clang (x86-64, SSE4.1, no FMA). The D-numbers are its decisions.
 * The core's files: crates/weathersphere-core/src/maths.rs, noise.rs, wind.rs, storm.rs, sky.rs, lightning.rs. */

/* Smoothstep from a to b: t = clamp((x - a) / (b - a), 0, 1) as std::clamp (NaN passes through), t * t * (3 - 2 t). */
float ws_smooth(float a, float b, float x);

/* ---- The clouds' noise (noise.rs) and the wind's gust noise (wind.rs). The caller owns the buffers; a call with a
 * null buffer or one of the wrong length writes nothing and returns false. Texels are RGBA8, x fastest. */

/* The bytes a volume of size^3 texels takes (0 if too large), and a map of size^2. */
size_t ws_noise_volume_len(uint32_t size);
size_t ws_noise_map_len(uint32_t size);
/* The shape volume: R a five-octave Perlin fractal remapped by Worley cells, G, B, A Worley fractals of rising
 * frequency. The renderer's: size 128, seed 1942. */
bool ws_noise_shape_volume(uint32_t size, uint64_t seed, uint8_t* out, size_t len);
/* The detail volume: three Worley fractals in RGB, A 255. The renderer's: size 32, seed 1943. */
bool ws_noise_detail_volume(uint32_t size, uint64_t seed, uint8_t* out, size_t len);
/* The weather map: r the cover (with cells since D272; `smooth`: without), g the cloud kind, b and a the turbulence
 * (the curl of a Perlin potential, D268). The renderer's: size 512, seed 1944. */
bool ws_noise_weather_map(uint32_t size, uint64_t seed, bool smooth, uint8_t* out, size_t len);
/* The next mip level of `src` (size^3 texels) into `dst` ((size / 2)^3 texels): each the mean of 2x2x2, half up. */
bool ws_noise_halve_volume(const uint8_t* src, uint32_t size, uint8_t* dst, size_t dst_len);
/* D297: the weather map's r and g levels by the share of the map under them, into `out` (130 floats: r's 65, g's 65;
 * level k has k / 64 of the map under it). */
void ws_noise_weather_levels(const uint8_t* data, size_t len, float out[130]);
/* D297: the level of r (channel 0) or g (1) that `share_under` of the map lies under, from those levels; null
 * levels: the share itself (clamped; not a number: a half). */
float ws_noise_weather_level(const float* levels, int channel, float share_under);
/* D299: the wind's gust noise at (x, y) (value noise on the unit lattice, wrapping every 256), 0 to 1; and the shaders'
 * h21 hash it is made of. */
float ws_wind_noise(float x, float y);
float ws_wind_h21(float x, float y);

/* ---- The storm over a level (storm.rs; D208, D213, D224, D226) */

#define WS_STORM 0     /* a thunderstorm: one cell, no eye, no bands (the default) */
#define WS_HURRICANE 1 /* a calm eye, the eyewall, two spiral rain bands */
#define WS_STORM_TYPES 2
typedef struct WsStorm {
  int type;      /* WS_STORM or WS_HURRICANE */
  bool on;       /* a storm (the match's weather a quarter or more) */
  float cx, cz;  /* its centre (world metres) */
  float eye;     /* the eye's radius (0 for a thunderstorm) */
  float radius;  /* the rain shield's */
  float gain;    /* how strong it is (its stage) */
  float spin;    /* the bands' turn now (radians) */
  float outside; /* the weather outside it */
} WsStorm;
WS_STATIC_ASSERT(sizeof(WsStorm) == 36, "WsStorm's layout");
/* The storm of a match's weather (0 to 1) at `seconds` of its world clock, over a level whose middle is (mx, mz) and
 * whose reach is `reach` metres, of type `type` (an unknown type is a thunderstorm). */
WsStorm ws_storm_of(float weather, double seconds, float mx, float mz, float reach, int type);
/* D213: the clouds' change rate times this under the weather: 1 in fair weather to 3 at 100%. */
float ws_storm_rate_factor(float weather);
/* The storm's strength at (x, z), 0 to 1 (before the weather outside it); and the weather there (the larger of that
 * and the weather outside). A null storm: 0. */
float ws_storm_at(const WsStorm* s, float x, float z);
float ws_storm_weather_at(const WsStorm* s, float x, float z);

/* ---- The sky (sky.rs) */

/* sRGB to linear light and back. */
float ws_to_linear(float c);
float ws_to_srgb(float c);

/* D277: the physical sky on the CPU (the GLSL phys_sky and ps_to_sun again), in doubles. */
typedef struct WsV3 {
  double x, y, z;
} WsV3;
/* The sky's light along `rd` (unit) with the sun along `s`, the haze (phys.y), the air's depth toward a low sun
 * (phys.w), from an eye `eye_up` metres over the sea. Linear light. */
WsV3 ws_phys_sky(WsV3 rd, WsV3 s, double haze, double deep, double eye_up);
/* The sun's light let through from `p` (from the planet's middle; the ground's radius 6,360 km) along `s` to the top
 * of the air, summed in `steps`; 0 if the ground hides it. */
WsV3 ws_phys_to_sun(WsV3 p, WsV3 s, double haze, double deep, int steps);
/* The palette from the physical sky (sRGB): the sky a quarter turn round from the sun at 70, 22, 6 and 1.5 degrees
 * up, and the sun's colour through the air (its brightest part 1). */
typedef struct WsPhysPalette {
  float zenith[3], mid[3], horizon[3], fog[3], sun[3];
} WsPhysPalette;
WS_STATIC_ASSERT(sizeof(WsPhysPalette) == 60, "WsPhysPalette's layout");
/* `to_sun` 3 floats (unit); `side` null (the sky marched here) or D288's sky table column read back (128 rows of 3
 * floats, linear, up the square root of the height's sine); `sun_steps` the sun's march (D288: 64). */
WsPhysPalette ws_phys_palette(const float* to_sun, float haze, float deep, const float* side, int sun_steps);

/* The light the game's own lighting takes. */
typedef struct WsSkyLight {
  float key[3], sky[3], ground[3];
  float painted[3];    /* what the game's painted sky is multiplied by */
  float sun_elevation; /* degrees; under 0 the sun is down */
  float sun_turn;      /* degrees the sun has gone round since noon */
  float sea;           /* D295: the sea's light as the game lights it, 0 to 1; below 0: the key's luminance */
} WsSkyLight;
WS_STATIC_ASSERT(sizeof(WsSkyLight) == 60, "WsSkyLight's layout");
/* The time of day's light at `hour` (wrapped into 0 to 24) under `weather` (0 to 1). */
WsSkyLight ws_sky_light_at(double hour, float weather);
/* D295: the world's light under the clouds as drawn. */
typedef struct WsWorldTune {
  float least; /* the sun's light left under a whole overcast (0.15) */
  float from;  /* the share let through from which it comes back (0.03) */
  float to;    /* and at which it is whole again (0.30) */
} WsWorldTune;
typedef struct WsWorldLight {
  bool on;      /* any of it known */
  float key;    /* the sun's light the clouds leave the world (1 clear) */
  float cloudy; /* the share of the sky's light that is the clouds' (0 clear) */
  float sky[3]; /* the sky's light against a clear sky's */
} WsWorldLight;
WS_STATIC_ASSERT(sizeof(WsWorldTune) == 12 && sizeof(WsWorldLight) == 24, "WsWorldLight's layout");
/* From the share of the direct light let through (`sun`) and of the sky open overhead (`open`) at the sun's elevation;
 * `tune` null: the defaults; `sky` null (none read lately) or the sky's own light against a clear one's (3 floats). */
WsWorldLight ws_world_light(float sun, float open, float sun_elevation, const WsWorldTune* tune, const float* sky);
/* `out` (ws_sky_light_at(hour, weather)) under the clouds as drawn: the darker of the weather's own dimming and the
 * clouds'; with `w` null or off, `out` as it is. */
WsSkyLight ws_sky_light_under_clouds(const WsSkyLight* out, double hour, float weather, const WsWorldLight* w);
/* Follows `to` from `was` over about a second and a half (`dt` seconds since the last); `first`: `to` whole; a `to`
 * that is not finite: `was`. */
float ws_follow(float was, float to, double dt, bool first);
/* D294: the clouds' amount for a cover set (the cloud shader's cover_amount). */
float ws_cover_amount(float set);
/* D297: the cloud types' covers for a cover set: the cumulus's share, the broken deck's cover (`deck_set` 0 to 1 sets
 * it; below 0: from the set), and the cumulus's cover as drawn under the weather outside a storm (`outside`).
 * `old_types`: as before D297 (no deck). */
typedef struct WsCloudCover {
  float cumulus, deck, cover;
} WsCloudCover;
WsCloudCover ws_cloud_cover(float cover_set, float outside, float deck_set, bool old_types);
/* D654: the sky's clouds layer by layer for a weather: the heaped low cloud's share and how far the weather outside a
 * storm closes it in; the low sheet's cover, where its base is (a share of the way up the low clouds' layer) and its
 * depth (m); the middle layer's cover and kind (0 small heaps in patches, 1 a grey sheet); the high layer's (0 streaks
 * of cirrus, 1 a thin veil). `kind`: WS_CLOUDS_*; `amount`: 0 as the weather begins, nothing falling, to 1 its full
 * storm; `cover_set`: the cloud cover setting. ws_cloud_layers_toward: between two skies (`t` 0 `from`, 1 `to`). */
enum { WS_CLOUDS_FAIR = 0, WS_CLOUDS_RAIN = 1, WS_CLOUDS_HURRICANE = 2, WS_CLOUDS_SNOW = 3, WS_CLOUDS_DUST = 4 };
typedef struct WsCloudLayers {
  float cumulus, close, deck, deck_base, deck_depth, mid, mid_sheet, high, high_sheet;
} WsCloudLayers;
WS_STATIC_ASSERT(sizeof(WsCloudLayers) == 36, "WsCloudLayers's layout");
WsCloudLayers ws_cloud_layers(int32_t kind, float amount, float cover_set);
WsCloudLayers ws_cloud_layers_toward(WsCloudLayers from, WsCloudLayers to, float t);
/* D444: the distance fog's haze (the fog pass's fog_a.x, fog_a.y) for the fog's setting and the storm's mist (0 to 1):
 * its density at the sea (1/m) and how high it thins to 1/e (m). AtmosphereKit's measured response, 0.022 per metre
 * times the setting squared (a sight of some 140 m at the most), the thicker the lower; `old`: as before D444 (0.0035,
 * a sight of some 860 m at the most). */
typedef struct WsDistanceFog {
  float density, height;
} WsDistanceFog;
WS_STATIC_ASSERT(sizeof(WsDistanceFog) == 8, "WsDistanceFog's layout");
WsDistanceFog ws_distance_fog(float fog, float mist, bool old);
/* D444: the air's haze in the world (D296's air_a.y, 1/m at the sea) with the weather menu's Haze (0 to 1) over the
 * air's own `density`: up to 0.0028 more (a sight of about a kilometre); `old`: as the fog's setting feeds the sky's
 * haze (5e-4 more at the most). 0: `density`. */
float ws_air_haze(float density, float haze, bool old);

/* ---- The lightning (lightning.rs; D192, D208, D211, D212, D213, D225, D232). All from the world's clock and fixed
 * seeds: every player of a match sees the same strikes. A null WsStrikeWorld: no storm, no players' groups. */

/* Replaces the library's fix bits (all on by default). STRIKE_PLACE draws strikes from the world's origin
 * without a storm. VOICE_SHELTER applies the current shelter gain to one-shots as they play. */
#define WS_FIX_STRIKE_PLACE 1
#define WS_FIX_VOICE_SHELTER 2
void ws_set_fixes(uint32_t bits);

#define WS_BOLT_PIECES 72 /* the most pieces a bolt has */
/* One slot's flash. */
typedef struct WsSlotFlash {
  double at;         /* when it starts (the world's clock) */
  int strokes;       /* 1 to 4 */
  float amp[4];      /* each stroke's strength */
  float angle, far;  /* its bearing (x = sin, z = cos) and distance from the middle of the eye's 4 km square */
  bool bolt;         /* D192: a bolt to the ground (else a flash in the cloud) */
  uint64_t shape;    /* its shape's seed */
} WsSlotFlash;
WS_STATIC_ASSERT(sizeof(WsSlotFlash) == 48, "WsSlotFlash's layout");
/* D208: where the strikes may fall: the storm, the middle of the eye's 4 km square, the players' groups (`count` x, z
 * pairs, at most 8). */
typedef struct WsStrikeWorld {
  WsStorm storm;
  float square[2];
  float groups[16];
  int count;
} WsStrikeWorld;
WS_STATIC_ASSERT(sizeof(WsStrikeWorld) == 112, "WsStrikeWorld's layout");
/* A strike, for the game's sounds. */
typedef struct WsLightningStrike {
  double at;      /* when (the world's clock) */
  float x, z;     /* where, from the middle of the eye's 4 km square */
  int strokes;
  float strength; /* 0 to 1 */
  bool bolt;      /* D225: a bolt to the ground */
} WsLightningStrike;
WS_STATIC_ASSERT(sizeof(WsLightningStrike) == 32, "WsLightningStrike's layout");
/* The sky's flash now: its light (0: none) and where, from the middle of the eye's 4 km square. */
typedef struct WsSkyFlash {
  float light, x, z;
} WsSkyFlash;
/* A piece of a bolt: its two ends (world), its half width (metres), how bright. */
typedef struct WsBoltPiece {
  float a[3], b[3];
  float half, bright;
} WsBoltPiece;
WS_STATIC_ASSERT(sizeof(WsBoltPiece) == 32, "WsBoltPiece's layout");

/* Slot `s`'s flash (slots of `period` seconds at the storm's strength `storm`, 0 to 1) into `out`: false if it has
 * none. `by_mass` (D232): a strike in the storm comes from where its gathered cloud is. */
bool ws_flash_in_slot(int64_t s, double period, float storm, const WsStrikeWorld* world, bool by_mass,
                      WsSlotFlash* out);
/* The strikes that start after `from` and by `to` at the weather `weather` (none under 60%) into `out`, at most `max`;
 * how many. */
uint32_t ws_lightning_strikes(double from, double to, float weather, const WsStrikeWorld* world, bool by_mass,
                              WsLightningStrike* out, uint32_t max);
/* The sky's flash at `seconds` of the world's clock at the weather `weather`. */
WsSkyFlash ws_sky_flash_at(double seconds, float weather, const WsStrikeWorld* world, bool by_mass);
/* D457: ws_sky_flash_at with only the flashes kept at the snow's share `snow_share` of what falls (0 rain, 1 snow). */
WsSkyFlash ws_sky_flash_at_snow(double seconds, float weather, const WsStrikeWorld* world, bool by_mass, float snow_share);
/* D457: whether the strike or flash starting at `at` (the world's clock) is kept at the snow's share `snow_share`: all
 * up to 0.15, none from 0.85, each by its own fixed number between, so they thin out one by one. */
bool ws_lightning_kept_in_snow(double at, float snow_share);
/* How bright a flash's bolt is `dt` seconds into it (0: none now). */
float ws_bolt_light(const WsSlotFlash* f, double dt);
/* D192: the bolt of a strike `dist` metres off, its foot at `foot` (x, the sea's height, z), its top at the cloud base
 * `base` (+30 m), into `out` (at most `max`; WS_BOLT_PIECES at the most); how many. */
uint32_t ws_bolt_shape(uint64_t seed, const float* foot, float base, float dist, WsBoltPiece* out, uint32_t max);
/* D211: an in-cloud strike's channel crawling under the cloud base from `start`, into `out`; how many. */
uint32_t ws_crawler_shape(uint64_t seed, const float* start, float dist, WsBoltPiece* out, uint32_t max);
/* D521: the lightning by a storm's intensity step (-1 by the weather, 0 none, 1 to 4 Light to Full; lightning.rs
 * step_stream). A step's stream `i` (0 or 1): what its flashes are, its slots' length into `period`. */
#define WS_STREAM_OFF 0
#define WS_STREAM_DISTANT 1  /* heard only */
#define WS_STREAM_IN_CLOUD 2
#define WS_STREAM_GROUND 3
int32_t ws_step_stream(int32_t step, int32_t i, double* period);
/* Slot `s`'s flash in a step's stream `i` into `out`: false if it has none. */
bool ws_flash_in_step_slot(int32_t step, int32_t i, int64_t s, const WsStrikeWorld* world, bool by_mass, WsSlotFlash* out);
/* A step's strikes that start after `from` and by `to` into `out`, at most `max`; how many. */
uint32_t ws_step_strikes(int32_t step, double from, double to, const WsStrikeWorld* world, bool by_mass,
                         WsLightningStrike* out, uint32_t max);
/* The sky's flash at `seconds` at a step (a distant flash is only heard). */
WsSkyFlash ws_step_sky_flash_at(int32_t step, double seconds, const WsStrikeWorld* world, bool by_mass);

#ifdef __cplusplus
}
#endif

#endif /* WEATHERSPHERE_H */
