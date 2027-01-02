// NativeXRenderer's settings of Reborn 0.4.8.14 (7d2d6147) on our layer, written by settings.py from its src
// (task T-0244): the same names, types, defaults, categories, descriptions and limits, so that saved settings
// and the calls of Reborn's code (REXCVAR_GET of a NativeXRenderer setting) find them. NativeXRenderer is MIT,
// Copyright (c) 2026 Gustavo Garcia. Only in a build with no NativeXRenderer (compat.h): the names would clash.
// 266 settings. 49 more are left out, since nothing here would read them: LEFT_OUT in settings.py says why.
// Do not edit by hand: change settings.py and write it again.
#include <rex/cvar.h>

// christmas_hats.cpp
REXCVAR_DEFINE_BOOL(native_x_renderer_christmas_hats, false, "NativeXRenderer",
                    "D421/D427: Santa hats on the soldiers while the Christmas event is on (off by default since "
                    "the 10 Dec 2026 playtest)");
// cpu_cores.cpp
REXCVAR_DEFINE_INT32(native_x_renderer_spin_cores, 4, "NativeXRenderer",
                     "The renderer's waits spin briefly before they sleep only with at least this many processor "
                     "cores (fewer: they sleep at once, leaving the core to the game's threads)");
// device.cpp
REXCVAR_DEFINE_BOOL(native_x_renderer_xess_device, false, "NativeXRenderer",
                    "Make the Vulkan device with Intel XeSS's extensions even when XeSS is not the antialiasing "
                    "at the start, so that it can be chosen live (D804; read at startup)");
REXCVAR_DEFINE_INT32(native_x_renderer_compile_threads, 0, "NativeXRenderer",
                     "Threads compiling pipelines (D135): 0 = the hardware's threads less two, from 4 to 16; -1 = "
                     "all of them; never more than the machine's threads and its free memory take (D262). Below "
                     "normal priority so the game's own threads come first");
REXCVAR_DEFINE_INT32(native_x_renderer_compile_threads_apu, 6, "NativeXRenderer",
                     "Threads compiling pipelines at most on a power-limited APU (D257: the GPU is integrated and "
                     "the system has a battery: handhelds, laptops on their own graphics), when compile_threads "
                     "is 0; 0 = no cap (D135's count everywhere)");
REXCVAR_DEFINE_BOOL(native_x_renderer_linux_vsync_mailbox, true, "NativeXRenderer",
                    "Linux: V-Sync on is MAILBOX at the frame limit, else FIFO (true, so a hidden window never "
                    "stalls); false: FIFO, each frame shown once at the display's refresh");
REXCVAR_DEFINE_STRING(native_x_renderer_present_mode, "", "NativeXRenderer",
                      "How frames reach the screen (D106, D107): empty = MAILBOX (no tearing, no wait for the "
                      "display), else IMMEDIATE (tearing); \"vsync\" = FIFO, each frame shown once, never torn; "
                      "\"mailbox\" = MAILBOX, else FIFO; \"immediate\" = IMMEDIATE (tearing, or a variable "
                      "refresh rate display following the game), else MAILBOX. FIFO where the driver offers none "
                      "of them");
// diag.cpp
REXCVAR_DEFINE_INT32(native_x_renderer_diagnostics_level, 2, "NativeXRenderer",
                     "How much the diagnostics lines say when native_x_renderer_diagnostics is on: 1 quiet (none "
                     "of the per-event lines), 2 normal, 3 detailed (lower thresholds, 4x the lines), 4 verbose "
                     "(every event)");
REXCVAR_DEFINE_BOOL(native_x_renderer_diagnostics, false, "NativeXRenderer",
                    "Diagnostics lines in the log: pipelines that took over 50 ms to compile (with their "
                    "shaders), the HD textures remade after a change of the game's pictures (one line each time, "
                    "with why), swap chain resizes");
// dof.cpp
REXCVAR_DEFINE_STRING(native_x_renderer_ads_dof_strength, "default", "NativeXRenderer",
                      "ADS depth of field: its strength, low, default or strong (0.6, 1 or 1.6 times the blur); "
                      "taken at once");
// draw.cpp
REXCVAR_DEFINE_DOUBLE(native_x_renderer_effects_sky_light, 1.8, "NativeXRenderer",
                      "D672: with the renderer's own sky, how much brighter the effects' smoke and dust are by "
                      "day (the trails of rockets, shells, grenades and bullets, which were no brighter than that "
                      "sky and were lost against it); 1: as the game has them")
    .range(1.0, 4.0);
REXCVAR_DEFINE_STRING(native_x_renderer_alpha_to_coverage, "blend", "NativeXRenderer",
                      "Alpha to coverage on targets without MSAA (D69, D114): auto (blend on surfaces the game "
                      "draws with MSAA, dither on those it draws at 1x), blend (the color blended by its alpha, "
                      "depth written where the alpha is at least 0.5: close to the game's MSAA) or dither (the "
                      "shader's 2x2 pattern, as on the console without MSAA). Default blend since hotfix 0.4.8.1 "
                      "(Transparent edges: Smooth)");
REXCVAR_DEFINE_BOOL(native_x_renderer_sea_game_light, true, "NativeXRenderer",
                    "D245: the sea lit as the game lights it (its sun's direction, its sky's, ground's and sun's "
                    "colours, its own painted sky reflected), only as bright as the hour");
REXCVAR_DEFINE_BOOL(native_x_renderer_ground_relief, true, "NativeXRenderer",
                    "D241: the ground's relief (tyre ruts, footprints, ripples) lit by a lower sun while the day "
                    "and night's stands higher than the game's own, as bright on flat ground");
REXCVAR_DEFINE_BOOL(native_x_renderer_ground_relief_game_sun, true, "NativeXRenderer",
                    "D241: the ground's relief lit from the game's own sun (its direction too) while the day and "
                    "night's stands higher, blended in over 15 degrees above the game's height; the brightness "
                    "stays the hour's");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_ground_relief_game_sun_weight, 1.0, "NativeXRenderer",
                      "D244: with the game's sun, how far toward its direction the ground patches and tyre tracks "
                      "are lit (0 the hour's, 1 the game's)");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_ground_relief_terrain_weight, 1.0, "NativeXRenderer",
                      "D244: with the game's sun, how far toward its direction the terrain itself (its hills too) "
                      "is lit");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_ground_relief_strength, 0.5, "NativeXRenderer",
                      "D241: how far down toward the game's own sun the ground's relief is lit (0 the sky's sun, "
                      "1 the game's: the ruts as the game shows them, but the slopes turned from the sun much "
                      "darker)");
REXCVAR_DEFINE_BOOL(native_x_renderer_sun_source, true, "NativeXRenderer",
                    "D239: the sky's sun given to the game's own shadow setup (its cascades and what casts "
                    "shadows follow it) instead of turning its shadows afterwards");
// gtao.cpp
REXCVAR_DEFINE_INT32(native_ao_mode, 1, "NativeXRenderer",
                     "Ambient occlusion (GTAO, read every frame): 0 off, 1 on, 2 the occlusion only")
    .range(0, 2);
REXCVAR_DEFINE_INT32(native_ao_strength, 3, "NativeXRenderer",
                     "Ambient occlusion strength, 1 to 3 (read every frame): XeGTAO's final power 1.6, 2.2 or 3.0 "
                     "and a radius of 6, 8 or 12 near-plane distances")
    .range(1, 3);
REXCVAR_DEFINE_INT32(native_ao_samples, 2, "NativeXRenderer",
                     "GTAO sample quality (read every frame): 1 low (2 slices x 2 steps), 2 medium (3 x 3), 3 "
                     "high (9 x 3), independently of native_ao_quality's resolution")
    .range(1, 3);
REXCVAR_DEFINE_STRING(native_ao_quality, "auto", "NativeXRenderer",
                      "GTAO's resolution (read every frame): full or half (of the scene's targets at the render "
                      "scale), or auto (full below a render scale of 1.5, half from 1080p up; with a temporal "
                      "upscaler half from a render scale of 1.3)")
    .allowed({"auto", "full", "half"});
REXCVAR_DEFINE_INT32(native_ao_normal_smoothing, 2, "NativeXRenderer",
                     "GTAO normal smoothing (read every frame): 0 off, 1 low, 2 high. The normals rebuilt from "
                     "depth are flat per triangle, so low-poly models get faceted occlusion; this blurs them "
                     "across each surface (silhouettes and right-angle edges stay sharp)")
    .range(0, 2);
REXCVAR_DEFINE_BOOL(native_ao_temporal, true, "NativeXRenderer",
                    "GTAO noise smoothing (read every frame): blend each pixel's occlusion with last frame's (or "
                    "let the temporal upscaler do it). Off shows the raw, grainier occlusion");
REXCVAR_DEFINE_BOOL(native_ao_gpu_time, false, "NativeXRenderer",
                    "Time the ambient occlusion's GPU work and log the average every 600 frames");
REXCVAR_DEFINE_DOUBLE(native_ao_radius, 0.0, "NativeXRenderer",
                      "GTAO's occlusion radius in the game's world units; 0: from the camera (the strength's "
                      "radius in near-plane distances)");
REXCVAR_DEFINE_DOUBLE(native_ao_radius_scale, 1.0, "NativeXRenderer",
                      "GTAO's radius from the camera times this (tuning)");
REXCVAR_DEFINE_DOUBLE(native_ao_falloff, 0.0, "NativeXRenderer",
                      "GTAO's falloff range, 0 to 1 of the radius (0: XeGTAO's 0.615)");
REXCVAR_DEFINE_DOUBLE(native_ao_power, 0.0, "NativeXRenderer",
                      "GTAO's final power (0: from native_ao_strength)");
REXCVAR_DEFINE_BOOL(native_ao_keep_out, true, "NativeXRenderer",
                    "Keep the draws the game's profile names out of the ambient occlusion (read every frame; "
                    "D432: Battlefield 1943's grass and ferns, which the Xbox 360 drew with none). Off: darkened "
                    "as everything else");
REXCVAR_DEFINE_DOUBLE(native_ao_fade, 0.0, "NativeXRenderer",
                      "GTAO's occlusion fades out linearly to this many near-plane distances (0: none)");
// guest_textures.cpp
REXCVAR_DEFINE_BOOL(native_x_renderer_hd_textures, false, "NativeXRenderer",
                    "HD textures (D149): the game's textures drawn from the HD pack (native_x_renderer_hd_pack) "
                    "where it has them. Read when a texture loads; off is read every frame");
REXCVAR_DEFINE_STRING(native_x_renderer_hd_pack, "", "NativeXRenderer",
                      "The HD texture pack's file (\"BFHD\", tools\\hdpack\\make_pack.py), read once");
REXCVAR_DEFINE_BOOL(native_x_renderer_upscale_when_shown, true, "NativeXRenderer",
                    "Make the upscaler's sharper copies only while they are drawn (false: at every load, as "
                    "before)");
REXCVAR_DEFINE_BOOL(native_x_renderer_upscale_async, true, "NativeXRenderer",
                    "Enlarge the upscaler's sharper copies on a worker (false: on the renderer's thread in the "
                    "draw)");
// renderer.cpp
REXCVAR_DEFINE_BOOL(native_x_renderer_ads_dof, false, "NativeXRenderer",
                    "Depth of field of the renderer's own while the player aims down the sights (dof.h): the back "
                    "of the gun at the eye is blurred, less toward its front, the sights in the middle not; taken "
                    "at once");
REXCVAR_DEFINE_STRING(native_x_renderer_dof_quality, "medium", "NativeXRenderer",
                      "Depth of field: low, medium or high (24, 48 or 80 taps, gathered at half size); taken at "
                      "once");
REXCVAR_DEFINE_STRING(native_x_renderer_motion_blur, "off", "NativeXRenderer",
                      "Motion blur of the renderer's own on the main 3D view (motion_blur.h): off, low, medium or "
                      "high (6, 10 or 16 taps); taken at once");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_motion_blur_strength, 50.0, "NativeXRenderer",
                      "Motion blur: its strength, 0 to 100 (%): the exposure, of a sixtieth of a second");
REXCVAR_DEFINE_BOOL(native_x_renderer_motion_blur_objects, true, "NativeXRenderer",
                    "Motion blur: the objects that move on their own (soldiers, vehicles) blur by their own "
                    "motion too");
REXCVAR_DEFINE_BOOL(native_x_renderer_day_night, false, "NativeXRenderer",
                    "Day and night: the game's light, its shadows and the sky follow the time of day");
REXCVAR_DEFINE_BOOL(native_x_renderer_sky, false, "NativeXRenderer",
                    "The renderer's own sky in place of the game's: time of day, sun, moon, stars and volumetric "
                    "clouds");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_time_of_day, 16.0, "NativeXRenderer",
                      "The sky's time of day, 0 to 24 hours (12 noon, 0 midnight)");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_day_length, 0.0, "NativeXRenderer",
                      "Minutes a whole day takes, the time of day running on from its setting; 0: it stands still");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_cloud_cover, 0.35, "NativeXRenderer",
                      "How much of the sky the clouds take, 0 to 1");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_cloud_rate, 0.33, "NativeXRenderer",
                      "How fast the volumetric clouds form and change, 0 to 1 (1: Beachhead's full generation "
                      "speed)");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_weather, 0.0, "NativeXRenderer",
                      "The weather, 0 fair to 1 heavy overcast: more and denser cloud, a greyer sky, less sun");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_fog, 0.0, "NativeXRenderer",
                      "The distance fog, 0 to 1: a haze between the eye and what is far, thinner higher up");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_wind, 0.3, "NativeXRenderer",
                      "The wind, 0 calm to 1 a gale: how far the rain and the far rain shafts lean");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_cloud_height, 250.0, "NativeXRenderer",
                      "The clouds' base over the sea, metres (100 to 3000): low enough, the planes fly through "
                      "them (with native_x_renderer_world_own; a match's server sets its own)");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_cloud_width, 1900.0, "NativeXRenderer",
                      "How wide the clouds are: their shape's width across, metres (300 to 9000; D293)");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_cloud_depth, 1500.0, "NativeXRenderer",
                      "How deep the cloud layer is from its base to its tallest tops, metres (D293)");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_cloud_rain, -1.0, "NativeXRenderer",
                      "The rain clouds' state for their dark feet, 0 none to 1 heavy rain; below 0, from the "
                      "weather (D293)");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_cloud_deck, -1.0, "NativeXRenderer",
                      "The broken deck's cover (stratocumulus), 0 none to 1 closed; below 0, from the cloud cover "
                      "(none to 55%, closed at 95%) (D297)");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_cloud_deck_height, -1.0, "NativeXRenderer",
                      "The broken deck's base over the sea, metres; 0 or below, half way up the clouds' layer "
                      "(D297)");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_cloud_deck_depth, -1.0, "NativeXRenderer",
                      "The broken deck's depth, metres; 0 or below, 300 (D297)");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_cloud_shear, -1.0, "NativeXRenderer",
                      "How far the clouds' tops lean downwind, metres a metre up; below 0, from the wind (none to "
                      "30%, 0.45 at a gale) (D297)");
REXCVAR_DEFINE_INT32(native_x_renderer_cloud_weather, -1, "NativeXRenderer",
                     "The weather the cloud layers are for: 0 fair, 1 rain and thunderstorm, 2 hurricane, 3 snow "
                     "and blizzard, 4 dust and sandstorm; -1 from the weather here and the temperature (D654)");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_cloud_mid, -1.0, "NativeXRenderer",
                      "The middle clouds' cover (altocumulus, altostratus), 0 to 1; below 0, the weather's (D654)");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_cloud_high, -1.0, "NativeXRenderer",
                      "The high clouds' cover (cirrus, cirrostratus), 0 to 1; below 0, the weather's (D654)");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_aurora, 0.0, "NativeXRenderer",
                      "The aurora in the night sky, 0 none, 0.2 a quiet low arc, 1 surging and pulsing curtains "
                      "over the whole sky (D658, D661)");
REXCVAR_DEFINE_INT32(native_x_renderer_date, 0, "NativeXRenderer",
                     "The day of 1943 the sky is for, 1 to 365: the sun's real path and the moon's, with its "
                     "phase that night; 0 none, the sun as before and the moon always full (D662)");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_latitude, 19.3, "NativeXRenderer",
                      "The sky's latitude, degrees north (the game sets the map's own; D662)");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_rain_here, -1.0, "NativeXRenderer",
                      "The rain falling everywhere, 0 none to 1 heavy; below 0, where the rain clouds and the "
                      "storm are (D298)");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_ground_wet, -1.0, "NativeXRenderer",
                      "How wet the ground is everywhere, 0 dry to 1 soaked; below 0, from the rain that fell "
                      "there and its drying (D298)");
REXCVAR_DEFINE_BOOL(native_x_renderer_wet_gloss, true, "NativeXRenderer",
                    "Wet ground glossy: the sky, the sun and the moon reflected in the film of water where it is "
                    "wet (D433)");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_wind_local, -1.0, "NativeXRenderer",
                      "How much the wind changes from place to place and in gusts: 0 the match's wind alike "
                      "everywhere, 1 as the ground and the gusts make it, up to 4 more; below 0, 1 (D299)");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_fog_glow, -1.0, "NativeXRenderer",
                      "How strongly lights and bright sky glow in fog: 0 none, 1 all the light the fog scatters "
                      "forward; below 0, as derived (D301)");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_temperature, 15.0, "NativeXRenderer",
                      "The air's temperature, degrees C: under about 2 what falls is snow (all of it under -1), "
                      "and snow lying melts over 0 and in the sun near it (D302)");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_snow_cover, -1.0, "NativeXRenderer",
                      "The snow on the ground everywhere, 0 none to 1 deep; below 0, from the snow that fell and "
                      "its melting (D302)");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_overcast_light, -1.0, "NativeXRenderer",
                      "How overcast the world's light is, 0 clear to 1 a whole overcast; below 0, from the sky as "
                      "drawn (D295)");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_air_haze, -1.0, "NativeXRenderer",
                      "How hazy the air in the world is, in the sky's own measure (1 a clear day's, 6 the fog at "
                      "its most); below 0, from the fog setting and the weather as the sky has it (D296)");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_haze, 0.0, "NativeXRenderer",
                      "The haze in the air, 0 none to 1 thick (a sight of about a kilometre): far things soften "
                      "and pale into the sky's colour by their distance (D444); not synced to the match");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_haze_blur, 0.0, "NativeXRenderer",
                      "The distant blur, 0 none to 1: far detail softened as the haze hides it (D444)");
REXCVAR_DEFINE_INT32(native_x_renderer_storm_type, 0, "NativeXRenderer",
                     "Developer: the storm's type with native_x_renderer_world_own (D224): 0 a thunderstorm, 1 a "
                     "hurricane (a match's server sets its own)");
REXCVAR_DEFINE_BOOL(native_x_renderer_fluid_storm, true, "NativeXRenderer",
                    "The storm made of the sky's own clouds by a particle fluid (D229): its air pulls them in and "
                    "turns them round as the weather rises, convection from scattered cells organising into bands "
                    "(a hurricane's on Hurricane Michael's radar); off, the storm's own drawn shape");
REXCVAR_DEFINE_BOOL(native_x_renderer_cloud_shadows, true, "NativeXRenderer",
                    "The clouds cast their shadows on the ground by day (D214)");
REXCVAR_DEFINE_BOOL(native_x_renderer_lightning, true, "NativeXRenderer",
                    "Lightning: a storm's flashes in the clouds, on the fog and on the ground");
REXCVAR_DEFINE_BOOL(native_x_renderer_cloud_history_depth, true, "NativeXRenderer",
                    "D651: the clouds of the frames before are looked up where each cloud was, by its distance, "
                    "the eye's way and the drift (off: by direction alone, so near clouds smear as the eye moves)");
REXCVAR_DEFINE_BOOL(native_x_renderer_lightning_shared, true, "NativeXRenderer",
                    "D649: with no storm on, a lightning strike is at one place in the world for every player "
                    "(off: placed from the middle of the 4 km square each player is in)");
REXCVAR_DEFINE_BOOL(native_x_renderer_thunder_shelter, true, "NativeXRenderer",
                    "D649: thunder and the rain's single hits follow the shelter you are in as they sound (off: "
                    "the shelter at the moment they began)");
REXCVAR_DEFINE_INT32(native_x_renderer_lightning_step, -1, "NativeXRenderer",
                     "D521: the lightning by a storm's intensity, set by the match's climate: -1 by the weather, "
                     "0 none, 1 distant thunder only, 2 in the clouds only, 3 bolts too, 4 more bolts");
REXCVAR_DEFINE_BOOL(native_x_renderer_reflections, false, "NativeXRenderer",
                    "Reflections of the renderer's own on the sea (screen space; the game's day sky cube map left "
                    "out of its shaders, D190)");
REXCVAR_DEFINE_BOOL(native_x_renderer_horizon_haze, true, "NativeXRenderer",
                    "Haze over the far world and the sea carried on to the horizon in the sky's colour, with no "
                    "fog set too (D238)");
REXCVAR_DEFINE_BOOL(native_x_renderer_sea_sky, true, "NativeXRenderer",
                    "The sea reflects the hour's sky (the renderer's), not the game's day sky cube map, also "
                    "without native_x_renderer_reflections (D240)");
REXCVAR_DEFINE_INT32(native_x_renderer_reflection_mode, -1, "NativeXRenderer",
                     "The sea's reflection (D252, D253): 0 Original (the game's), 1 or 2 Enhanced (SSR; planar, "
                     "the world drawn again mirrored, only with NXR_PLANAR_REFLECTION=1 since 0.4.8.4); -1 as "
                     "native_x_renderer_reflections says");
REXCVAR_DEFINE_BOOL(native_x_renderer_glass_reflections, false, "NativeXRenderer",
                    "Experimental (D191): the window glass's reflections of the renderer's own in place of the "
                    "game's day sky cube map; with native_x_renderer_reflections");
REXCVAR_DEFINE_BOOL(native_x_renderer_storm_sway, true, "NativeXRenderer",
                    "A strong storm's blurred edges in the open (D189, D194) and a close strike's shove (D222); "
                    "the shake itself is native_x_renderer_wind_shake's (D515)");
REXCVAR_DEFINE_BOOL(native_x_renderer_wind_shake, false, "NativeXRenderer",
                    "D515: the wind's camera shake as the reference data measured it (the owner: \"the camera "
                    "shake from atmospherekit is intended to also replace our old camera shake during storm\"): "
                    "from wind 8 of 10 up in any storm, a slow sway under 2 Hz (pitch 0.25, yaw 0.22, roll 0.09 "
                    "degrees RMS at wind 10), less under a roof; only on foot in first person (no tank, no "
                    "third-person camera). Off: none (D193's jitter is gone)");
REXCVAR_DEFINE_BOOL(native_x_renderer_lens_textured, false, "NativeXRenderer",
                    "D451: the rain's drops and runs on the lens drawn from the CC0 lens textures (bent weakly in "
                    "the middle, strongly at the edges; drops form and dry one by one; the sights stay clear). "
                    "Off: the drawn beads of D189 to D305, the default (D462: the owner chose them)");
REXCVAR_DEFINE_BOOL(native_x_renderer_lens_frost, true, "NativeXRenderer",
                    "D452: frost on the lens in snow, growing in from the edges (8 s to form, 12 to clear, none "
                    "under cover), the view bent and greyed through it; the middle stays clear. Off: none");
REXCVAR_DEFINE_BOOL(native_x_renderer_lens_frost_spec, true, "NativeXRenderer",
                    "D464: the lens frost's growth front and colour from AtmosphereKit's measured screen frost "
                    "(sharpness 12, colour 0.525/0.569/0.594). Off: D455's softer front and whiter ice");
REXCVAR_DEFINE_BOOL(native_x_renderer_lens_frost_measured, true, "NativeXRenderer",
                    "D505: the lens frost drawn as AtmosphereKit's measured screen frost (its edge mask over the "
                    "view, the scatter's front, the view through it at 0.85, tinted 0.525/0.569/0.594 at 0.175), "
                    "not D455's layer lit by the view round it (which showed the ground through the hands and the "
                    "weapon). Off: D455's");
REXCVAR_DEFINE_BOOL(native_x_renderer_lens_frost_bend, false, "NativeXRenderer",
                    "D505: with the measured frost, the view bent through the frost's normal as measured (0.2 at "
                    "0.85). Off (the owner's no-ripple rule, D455): softened over the same reach instead");
REXCVAR_DEFINE_BOOL(native_x_renderer_storm_edge_soft, true, "NativeXRenderer",
                    "D460: the storm's blurred corners (D189, D194) a soft blur, not two rings of sharp copies. "
                    "Off: D194's");
REXCVAR_DEFINE_BOOL(native_x_renderer_weapon_wet_plain, false, "NativeXRenderer",
                    "D458: the first person weapon wet (darker, shining) without the walls' even field of round "
                    "beads. Off (the default since D477): D217's beads on it, D477's improved");
REXCVAR_DEFINE_BOOL(native_x_renderer_wet_item_sizes, true, "NativeXRenderer",
                    "D474: each weapon's and vehicle's bead size factor from wet_bake.cpp's table (keyed by its "
                    "first mesh), so a bead reads as the same drop on all of them. Off: every item at 1 (D470's "
                    "sizes); read as each item is first baked");
REXCVAR_DEFINE_BOOL(native_x_renderer_wet_beads_3d, true, "NativeXRenderer",
                    "D473: with D470's mesh-space wetness, each bead a raised dome of glass lit from the sky's "
                    "side (glint, sky reflection, gathered light, dark lower rim, bent metal under it, its shadow "
                    "below) and the runs raised trails with a bead at their head, in the colour and the normal "
                    "map. Off: D470's flat beads and film");
REXCVAR_DEFINE_BOOL(native_x_renderer_wet_beads_metric, true, "NativeXRenderer",
                    "D477: D217's beads and runs on the weapon and the vehicles in metres (a 1.4 cm cell on every "
                    "part and model, by D470's bake, D474's sizes), the runs down the world's way down, more and "
                    "faster as it rains harder, their places varied. Off: D217's in the textures' own UVs. "
                    "(D470's model, when on, takes its place)");
REXCVAR_DEFINE_BOOL(native_x_renderer_wet_surface_model, false, "NativeXRenderer",
                    "D470: the held weapon's and the vehicles' wetness the walls' beads and runs (D453, D436) in "
                    "the mesh's own space: beads on what faces up or sideways, runs down the world's way down "
                    "across the mesh, the hands wet only (frost, dust and settling snow to plug in as layers "
                    "later). Off: D458's plain wet weapon and D217's vehicles");
REXCVAR_DEFINE_BOOL(native_x_renderer_lens_sparse, true, "NativeXRenderer",
                    "D458: the rain's drops on the lens few and larger (the drops' texture at twice the size, at "
                    "most a fifth of its drops at once), not an even field of small beads; refraction only inside "
                    "a drop. Off: D451's");
REXCVAR_DEFINE_BOOL(native_x_renderer_lens_frost_layer, true, "NativeXRenderer",
                    "D455: the lens's frost a frosted layer over the screen's edges (white crystals lit by the "
                    "view, a little softening, nothing bent or rippled), only in heavy snow and more in wind, the "
                    "middle clear. Off: D452's (the view bent by the frost, from light snow on)");
REXCVAR_DEFINE_BOOL(native_x_renderer_window_rain, true, "NativeXRenderer",
                    "D453: rain's beads on wet walls, windows and the sides of things (the CC0 drops' texture on "
                    "each face's plane, forming and drying one by one, darker below and catching the light "
                    "above), as rain falls on them, within 30 m. Off: as D436");
REXCVAR_DEFINE_BOOL(native_x_renderer_physical_sky, true, "NativeXRenderer",
                    "The sky's colours from the air's own scattering of the sun's light, and the clouds', fog's "
                    "and sea's from it (D277); off: the painted sky");
REXCVAR_DEFINE_BOOL(native_x_renderer_cloud_buffet, true, "NativeXRenderer",
                    "Rough air in cloud: in a plane inside a cloud the view is buffeted and the stick nudged "
                    "(D269)");
REXCVAR_DEFINE_BOOL(native_x_renderer_rain_lens, true, "NativeXRenderer",
                    "Rain on the lens: while you stand in the rain, drops gather on the view and run down it");
REXCVAR_DEFINE_BOOL(native_x_renderer_wetness, true, "NativeXRenderer",
                    "Wetness: what you hold gets wet in the rain and in the sea, with beads of water, and dries "
                    "again");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_ground_fog, 0.0, "NativeXRenderer",
                      "The ground fog, 0 to 1: a low layer over the sea and the shore in drifting patches");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_ground_fog_height, 0.5, "NativeXRenderer",
                      "How deep the ground fog is, metres (0.2 to 5; 0.5 is shin high)");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_ground_fog_sparse, 0.7, "NativeXRenderer",
                      "How sparse the ground fog is, 0 everywhere to 1 a few small patches");
REXCVAR_DEFINE_BOOL(native_x_renderer_cloud_particles, false, "NativeXRenderer",
                    "Developer: the clouds' mass as particles (their tracers carried by the wind and drawn into a "
                    "storm; the clouds' march reads their count in place of its weather map)");
REXCVAR_DEFINE_BOOL(native_x_renderer_fog_push, true, "NativeXRenderer",
                    "The ground fog is pushed about by what moves through it, by blasts, shots, the wind and the "
                    "rain, and comes back");
REXCVAR_DEFINE_BOOL(native_x_renderer_world_own, false, "NativeXRenderer",
                    "Developer: the player's own time, weather and fog settings even in a match whose server "
                    "keeps them");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_sun_azimuth, -1.0, "NativeXRenderer",
                      "Where the sky's sun stands at noon, degrees around the world's up axis; under 0: from the "
                      "game's own sun, so that the sky's sun stands where the game's shadows say at their hour");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_sky_exposure, 3.0, "NativeXRenderer",
                      "The sky's brightness in the view's own light units");
REXCVAR_DEFINE_BOOL(native_x_renderer_sky_light, true, "NativeXRenderer",
                    "With the renderer's own sky, the game's daylight on the ground follows its time of day");
REXCVAR_DEFINE_BOOL(native_x_renderer_sky_sun_moves, true, "NativeXRenderer",
                    "With the sky's light on the ground, the light's direction and the game's shadows turn with "
                    "the sky's sun and moon");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_night_rooms, 1.0, "NativeXRenderer",
                      "D222: how much of the night's light in the buildings' rooms (NightRooms) is drawn, 0 none "
                      "to 2 twice the tuned lift");
REXCVAR_DEFINE_BOOL(native_x_renderer_night_rooms_debug, false, "NativeXRenderer",
                    "Developer: D222's rooms tinted green where their light is drawn, red where a wall's outside "
                    "face is left out");
REXCVAR_DEFINE_INT32(native_x_renderer_sky_debug, 0, "NativeXRenderer",
                     "Developer: 1 paints the pixels the sky takes in one flat colour; 4 the fog's distances in "
                     "bands, 5 its heights over the sea; 7 to 10 the sea's reflection (D204)");
REXCVAR_DEFINE_INT32(native_x_renderer_msaa, 1, "NativeXRenderer",
                     "Multisampling of the game's view (its targets of the output's size): 1 (none), 2 or 4 "
                     "samples");
REXCVAR_DEFINE_BOOL(native_x_renderer, false, "NativeXRenderer",
                    "Draw the game with NativeXRenderer instead of the SDK's Xenos emulation (read at startup). "
                    "Off in the library; a game that is ready turns it on in its own configuration (POTCAWE: "
                    "D56). If it cannot start, the Xenos path draws");
REXCVAR_DEFINE_STRING(native_x_renderer_antialiasing, "smaa", "NativeXRenderer",
                      "Antialiasing (taken at once when it changes, D804): smaa or fxaa on the finished scene, "
                      "before the HUD (needs the game's profile to name the scene's resolve); dlaa, NVIDIA DLSS "
                      "at the render resolution before the game's post-processing (needs the game's hooks to mark "
                      "its views; SMAA where DLSS is not available); or off. Experimental, not finished (D53): "
                      "dlss_quality, dlss_balanced, dlss_performance or dlss_ultra_performance, the 3D view drawn "
                      "at a lower resolution and upscaled by DLSS; fsr_native, AMD FSR 3.1 at the render "
                      "resolution, and fsr_quality, fsr_balanced, fsr_performance or fsr_ultra_performance, "
                      "upscaled by FSR 3.1 (D116)");
REXCVAR_DEFINE_BOOL(native_x_renderer_frame_generation, false, "NativeXRenderer",
                    "AMD FSR 3.1 frame generation (read at startup, D123): a frame between each two of the "
                    "game's, presented before the game's. Needs DLSS or FSR 3.1 (their 3D view and motion "
                    "vectors) and a game running at half the display's refresh rate; with V-Sync the two are "
                    "shown a refresh apart");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_night_glow, 1.0, "NativeXRenderer",
                      "Night's lights (D163): how strongly the effects keep their own light (muzzle flashes, "
                      "tracers, fire, explosions; 0 none)");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_night_lamps, 1.0, "NativeXRenderer",
                      "Night's lights (D163): how strongly the level's lamps light their surroundings and glow (0 "
                      "none)");
REXCVAR_DEFINE_INT32(native_x_renderer_read_back_frames_in_flight, 1, "NativeXRenderer",
                     "While the game's read backs come (D430's undergrowth masks, one in the last 120 frames): "
                     "the GPU kept at most this many frames behind, instead of 2 (read at startup, D630). The "
                     "game waits for each read back's fence, and the frames queued ahead of it made that wait 1.5 "
                     "to 2 frames long (the ROG Ally's 80 to 110 ms frames). 0: off");
REXCVAR_DEFINE_BOOL(native_x_renderer_night_tiles_exact, true, "NativeXRenderer",
                    "Hotfix 0.4.8.11: the night pass gives each light the screen tiles of its sphere's own box, "
                    "wherever the sphere is in front of the eye, and its glow in the air the tiles of its reach's "
                    "(false: its cube's for both, only beyond 1.73 ranges, as before; the picture is the same, "
                    "the pass slower near many lights)");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_xmas_lights, 1.0, "NativeXRenderer",
                      "The Christmas event's tinsel bulbs light their surroundings in their own colours at any "
                      "hour (D539): how strongly (0 none, their glass still glows)");
REXCVAR_DEFINE_INT32(native_x_renderer_sun_rays, 1, "NativeXRenderer",
                     "The sun's rays, and at night the moon's, round what stands before it, trees, buildings, "
                     "clouds, the weapon (D279): 0 off, 1 on (the default since 12 Dec 2026); taken at once");
REXCVAR_DEFINE_BOOL(native_x_renderer_lamp_bloom, true, "NativeXRenderer",
                    "Night's lights (D183): a soft bloom round a lit lamp's glass");
REXCVAR_DEFINE_BOOL(native_x_renderer_sun_flare, true, "NativeXRenderer",
                    "The sun's lens flare (D282): a faint veil, ring and ghosts across the view while the sun's "
                    "disc shows; none behind a cloud, a palm or the weapon");
REXCVAR_DEFINE_BOOL(native_x_renderer_weather_particles, true, "NativeXRenderer",
                    "The weather's GPU particles (WeatherSphere's particle pass, the parity plan): the "
                    "lightning's bolts and, where a level has them, the drips off its roofs");
REXCVAR_DEFINE_BOOL(native_x_renderer_parity_lightning, true, "NativeXRenderer",
                    "The lightning as measured (the parity plan, the user 12 Dec 2026: it replaces the old): its "
                    "strikes, their flash and thunder from WeatherSphere's core strikes, its bolt a particle. "
                    "Off: the old lightning (lightning.rs's slots and the fog pass's bolt)");
REXCVAR_DEFINE_BOOL(native_x_renderer_bolt_cloud_base, true, "NativeXRenderer",
                    "D439: the measured bolt hangs from the clouds' base over the sea, as the sky draws it (on "
                    "Wake Island 465 m, its sea at 215). Off: from the cloud height's number as a height in the "
                    "world, as before (250 m there: a little over the airfield, the bolt mostly in the ground)");
REXCVAR_DEFINE_BOOL(native_x_renderer_particle_rain, true, "NativeXRenderer",
                    "D434: the near rain as GPU particles, streaks in a bubble round the eye that stands in the "
                    "world (the player runs through it), dying on the ground and under cover; it replaces the fog "
                    "pass's near streaks and kick-up (off: those as before)");
REXCVAR_DEFINE_BOOL(native_x_renderer_particle_splashes, true, "NativeXRenderer",
                    "D435: where the particle rain lands, splash crowns, droplets and wet spots, and splashes on "
                    "the puddles (with native_x_renderer_particle_rain)");
REXCVAR_DEFINE_BOOL(native_x_renderer_particle_drips, true, "NativeXRenderer",
                    "D436: drips off the eaves round the eye (a roof's edge in the rain's blocker map), their "
                    "splashes and run-off streams where the water leaves a roof");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_grass, true, "NativeXRenderer",
                    "D428: the grass and the terrain's grass white as the snow builds up where you are, back to "
                    "green as it melts (off: the game's own grass in snow)");
REXCVAR_DEFINE_BOOL(native_x_renderer_smooth_ground, true, "NativeXRenderer",
                    "D442: the wet ground, the puddles and the lying snow from the ground's maps read smoothly "
                    "(the heightmap's facing and hollows by a cubic B-spline, the snow's map and the puddles' "
                    "noise too; the cover under roofs and trees softened over some 45 cm, its edge pushed by "
                    "noise): no straight edges or corners from the maps' texels. Off: as before");
REXCVAR_DEFINE_BOOL(native_x_renderer_splash_dense, true, "NativeXRenderer",
                    "D446: a splash for every raindrop that lands (the streaks' 30000 a second over 25 m, some 15 "
                    "a square metre a second in heavy rain), crowns and droplets out to 20 m, lit white by the "
                    "sky. Off: as D435 and D443 (the impact probes' 600 a second within 10 m)");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_roads_smooth, true, "NativeXRenderer",
                    "D456: the roads under snow read from a smooth blur of the roads' mask (its mips by a "
                    "B-spline), their edge's breakup gentle and at the world's scale: a clean soft band, no wavy "
                    "or melted edges. Off: D450's twelve looks in a turned disc");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_no_lightning, true, "NativeXRenderer",
                    "D457: no lightning in snow: the strikes, the sky's flash and the thunder thin out as what "
                    "falls turns to snow (all up to 15% snow, none from 85%). Off: lightning by the storm alone, "
                    "as before");
REXCVAR_DEFINE_BOOL(native_x_renderer_reactive_mask, true, "NativeXRenderer",
                    "D825: the temporal upscalers given a reactive mask: where the game's blended draws (smoke, dust, "
                    "fire, explosions, muzzle flashes) changed the view, they take this frame's colour over their "
                    "history, so those effects do not leave ghosts (read every frame)");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_reactive_scale, 2.0, "NativeXRenderer",
                      "D825: the reactive mask's value per unit of colour change (the largest channel's, 0 to 1), at "
                      "most 0.9 (read every frame)")
    .range(0.0, 16.0);
REXCVAR_DEFINE_BOOL(native_x_renderer_dlss_bias_mask, true, "NativeXRenderer",
                    "D825: DLSS given the reactive mask as its bias-current-colour mask "
                    "(native_x_renderer_reactive_mask on; read every frame)");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_reactive_sea, 0.5, "NativeXRenderer",
                      "D837: the sea's own value in the reactive mask (its waves move with no motion of their own; 0 "
                      "none, at most 0.9); needs the sea's reflection (its mask)")
    .range(0.0, 0.9);
REXCVAR_DEFINE_BOOL(native_x_renderer_reactive_weather, true, "NativeXRenderer",
                    "D835: the weather's particles (the near rain and snow) added to the reactive mask, so the "
                    "upscalers do not fade them into their history; off, as before (read every frame)");
REXCVAR_DEFINE_BOOL(native_x_renderer_motion_blur_world_depth, true, "NativeXRenderer",
                    "D828: the motion blur reads the world's depth from before the first person weapon's draws "
                    "cleared the view's (on foot the world blurred as if at the far plane, and nothing within "
                    "about 21 m blurred). Off: the view's depth as it is (read every frame)");
REXCVAR_DEFINE_BOOL(native_x_renderer_particle_world_depth, true, "NativeXRenderer",
                    "D489: the weather's particles (streaks, drips, crowns, droplets, spots, jets, flakes, the "
                    "bolt) hidden by the world's depth as it was before the first person weapon's draws cleared "
                    "it: they are drawn at the frame's end, when on foot the view's depth held only the weapon, "
                    "so they showed through walls. Off: the view's depth alone");
REXCVAR_DEFINE_BOOL(native_x_renderer_particles_under_weapon, false, "NativeXRenderer",
                    "D506 (no effect seen in its runs: off): no weather particle over the first person weapon and "
                    "arms (the owner: \"Snow particles also look like they might not be rendering on the right "
                    "layer, or are rendering behind things they shouldn't be\"): where the view's depth at the "
                    "frame's end is nearer than the world's (the weapon, within 3 m) none is drawn, as in the "
                    "reference data, whose foreground is drawn over every effect. Off: a flake nearer than the "
                    "gun's own depth is drawn over it");
REXCVAR_DEFINE_BOOL(native_x_renderer_rain_width_measured, true, "NativeXRenderer",
                    "D490: the near rain's streaks at the measured drop's width (4 mm), kept seen at a distance "
                    "by the pixel floor that fades them; not 2.5 times as wide (thick white bars near the eye). "
                    "Off: 2.5 times");
REXCVAR_DEFINE_BOOL(native_x_renderer_rain_kit_volume, false, "NativeXRenderer",
                    "D491 (to compare; the owner picks): the rain spawned as the kit's rain_fall: its streaks in "
                    "a 25 m cylinder 15 m high from 2 m under the eye, shifted 0.9 x half its radius toward the "
                    "view, 1.5 to 2.5 s, 7 m/s +-15%, alpha 0.5, wrapped round it, 30000 a second at full rain; "
                    "the splashes its impact probes': 600 a second at full rain within 10 m (a crown, three "
                    "droplets and a wet spot each). Off: WeatherSphere's box of 22 m, +12 to -5 m, and a crown "
                    "under every drop within 20 m");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_measured, true, "NativeXRenderer",
                    "D492: the falling snow as measured in the game (captures 33149, 68405, 70857): flakes 1.5 to "
                    "3.6 cm at their own width, stretched along their way (light 2 to 15 cm, a blizzard 5 to 38); "
                    "light snow 2 m/s at 45 degrees, a blizzard about 6.6 m/s at 22 to 32 (the drift's full speed "
                    "6 m/s, the fall 1.4 to 3 m/s); alpha 0.26 to 0.19, rising some 2.7 times from 2 m to 25 m; a "
                    "dense cluster round the eye (10 a cubic metre within a few metres), about 1 farther; lit by "
                    "the fog's colour x 3.51 and the scene behind raised to 5.5 c^4, no sun. Off: WeatherSphere's");
REXCVAR_DEFINE_BOOL(native_x_renderer_splash_kit, true, "NativeXRenderer",
                    "D488: the rain's impact layers as the kit's impact_splash measures them, apart in space and "
                    "time: the crown 3 to 12 cm, 0.1 to 0.2 s, alpha 0.4 fading over its life, 1 cm up; the "
                    "droplets their own particles, three a landing, thrown up at 1.2 to 2 m/s against 9.81 m/s^2 "
                    "(some 10 cm out and up), 0.75 to 1.8 cm, alpha 0.5 held to 70% of life; the wet spot alpha "
                    "0.45, 4 mm up; no puddle jet a raindrop (the kit's puddle splash is a body's or a foot's). "
                    "Off: D454 to D465's");
REXCVAR_DEFINE_BOOL(native_x_renderer_splash_presence, true, "NativeXRenderer",
                    "D465: the rain's crisp splashes a quarter larger, their rim fuller and brighter, so they "
                    "read on a dark wet deck from standing height; the measured lives and the clear body kept. "
                    "Off: D463's");
REXCVAR_DEFINE_BOOL(native_x_renderer_eave_drips_seen, true, "NativeXRenderer",
                    "D466: the drips off eaves, roof edges, the carrier's deck and its island's ledges seen: "
                    "found within 12 m in twice the looks, starting under the edge, landing on the sea where they "
                    "fall over it, drawn wider and more opaque, lit by the sky. Off: D436's (faint, rarely found)");
REXCVAR_DEFINE_BOOL(native_x_renderer_opening_drips, true, "NativeXRenderer",
                    "D467: drips off the top edges of openings with no overhang over them (glassless or broken "
                    "windows, bunker slits, doorway tops, holes in damaged walls), found in the view's depth "
                    "within 15 m. Off: none");
REXCVAR_DEFINE_BOOL(native_x_renderer_runoff_keep_out, true, "NativeXRenderer",
                    "D475: no run-off on fences, trees, palms and the undergrowth (the profile's surface weather "
                    "mask's alpha): none of the walls' film or beads (D436, D453) and no drips from their edges "
                    "(D466, D471); their wet darkening and gloss as before. Off: as before");
REXCVAR_DEFINE_BOOL(native_x_renderer_opening_runoff, true, "NativeXRenderer",
                    "D467: a little more run-off down a wet wall under such an opening (the fog pass, within 25 "
                    "m). Off: D436's run-off alone");
REXCVAR_DEFINE_BOOL(native_x_renderer_bolt_world, true, "NativeXRenderer",
                    "D472: the lightning's bolt in the world: turned to the eye about its own world axis at each "
                    "of its ends, hidden by the scene at each pixel (its foot in the ground, a hill in front), "
                    "dimmed by the fog by its distance. Off: as before (one side for the whole card, hidden by "
                    "its top's distance)");
REXCVAR_DEFINE_BOOL(native_x_renderer_particle_clear_unbent, true, "NativeXRenderer",
                    "D487: the clear-water sprites (rain, drips, crowns, droplets, puddle jets) with no bending: "
                    "no sample of the scene's copy, a low body a little darker than the sky, a subtle rim of the "
                    "sky's light and a small glint. Off: D480's bending through the scene's copy");
REXCVAR_DEFINE_BOOL(native_x_renderer_particle_clear_splashes, true, "NativeXRenderer",
                    "D484: the splash crowns (and their own droplets), the eaves' splashes and the puddles' jets "
                    "drawn as clear water as the rain is (D480, with it): the view behind bent through them, a "
                    "thin rim of the sky, a small glint. The wet spots stay a darkening. Off: lit white splashes, "
                    "as before");
REXCVAR_DEFINE_BOOL(native_x_renderer_crown_upright, true, "NativeXRenderer",
                    "D483: a splash crown stands on the surface it hit: its up the world's up, turned to the eye "
                    "only about it (never along the view's up), mirrored at random, never turned; faded when seen "
                    "from steeply above. Off: a quad facing the eye, as before");
REXCVAR_DEFINE_BOOL(native_x_renderer_wet_unlit_models, true, "NativeXRenderer",
                    "D486: the models the profile lists with no lamps (the landing boat, the planes) known as "
                    "vehicles: the rain's beads on their skin, no puddles on them, none on their controls or in a "
                    "cockpit by the eye. Off: as before, drawn as the world");
REXCVAR_DEFINE_BOOL(native_x_renderer_wet_controls_clear, true, "NativeXRenderer",
                    "D482: no beads or runs on a vehicle's controls (the steering wheel, a stick, the dashboard "
                    "and gauges, a cockpit's inside), chosen by the model's parts the profile lists, never by the "
                    "eye's distance: only the wet's darkening there. Off: beads there too");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_brighter, false, "NativeXRenderer",
                    "D499: full snow cover reads as clean snow under an overcast: lit at least by the sky's light "
                    "over its hemisphere, its cap rising with the sky's light (never glowing at night); the kit's "
                    "5 m tiles read twice, turned, with no repeating dots; the ground's grain through a thin "
                    "layer gentler. Off: as D494");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_off_vehicles, true, "NativeXRenderer",
                    "D504: no lying snow on the vehicles (the tanks', jeeps' and landing boat's bodies, marked in "
                    "the surface weather's mask while snow lies): the cover map's 0.5 m texels drew blocky white "
                    "patches on a tank's hull and tracks. Vehicle snow of its own is not built yet. Off: as before");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_even, true, "NativeXRenderer",
                    "D500: full snow cover clean and as bright as its sky: lit by the sky's hemisphere seen "
                    "through the snowfall's veil overhead (a white under an even sky), nothing of the ground's "
                    "texture under it in its light or colour (no dots or blotches); the cover the kit's alone "
                    "(the hollows and the lee only thicken it). Off: as D494 (with D499 if that is on)");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_blowing, false, "NativeXRenderer",
                    "D502: WeatherSphere's blowing snow, clumps streaked sideways within 1.2 m of the ground in a "
                    "strong wind (the owner: \"let's definitely turn off those horizontal particles blowing "
                    "across the ground though. AtmosphereKit's measurements already state those don't exist\"). "
                    "Off: none, as in the original");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_lit_part, true, "NativeXRenderer",
                    "D510: with the measured snowfall look (D502), each flake also gets the measured shader's lit "
                    "part (base colour 1 lit by the sky's light), so flakes show over the ground, walls and "
                    "vehicles, not only against the sky. Off: D502's emissive terms alone");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_tops_soft, true, "NativeXRenderer",
                    "D508: the snow lying on the tops of what stands (fence rails, sandbag walls, a tank's "
                    "tracks) found softly: the blocker map's four texels round the point blended, its lookup "
                    "pushed by the world's noise, so no white 0.5 m blocks and stairs on the far fences. Off: the "
                    "nearest texel's top");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_deck_light, true, "NativeXRenderer",
                    "D642: no snow build-up on the aircraft carriers' decks, a light broken speckle of it only "
                    "(the owner: \"keep snow build-up off of the carrier deck, and just give it a light "
                    "splattering instead\"). Off: the build-up there too");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_edges_soft, true, "NativeXRenderer",
                    "D646: the lying snow's edge on a coarse model (a rock's large flat faces) soft and broken: "
                    "how much a face looks up is blended with its neighbours' within 0.45 m. Off: cut along the "
                    "faces' edges");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_open_above, true, "NativeXRenderer",
                    "D647: snow builds up only on a face with nothing directly over it (the owner: \"any build-up "
                    "only happens on an upward face that doesn't directly have another face or mesh above it\"): "
                    "what stands 0.35 to 1.5 m over a model in the blocker map, and on models and by vehicles "
                    "what the view shows from 8 cm to 1 m over it. Off: only what is 0.9 m over it or more");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_steady_tops, true, "NativeXRenderer",
                    "D641: what stands in the snow's blocker map is known by its mesh and place, not its shaders: "
                    "a muzzle flash's or an explosion's light swaps those, and the snow on a carrier's deck or a "
                    "bridge went with every shot. Off: as before");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_no_vehicle_lee, true, "NativeXRenderer",
                    "D507: while it snows the vehicles' bodies (the jeeps', tanks' and landing boat's) are left "
                    "out of the snow's blocker map (the owner: \"The snow particles look like they are drawing "
                    "behind the ground tracks\"): no bare lee of tracked ground behind a parked tank with no "
                    "flakes falling over it, as in the reference data, whose weather occlusion holds the static "
                    "world only. Off: as before");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_look_measured, true, "NativeXRenderer",
                    "D502: the falling snow's look as the reference data draws it (the owner: \"The snow fall "
                    "particles look transparent, bright, and large\"): each flake's opacity Snow Sprite Alpha 0.5 "
                    "x its alpha (0.108 near to 0.292 at 20-30 m) x its soft mask, lit by the original's dark "
                    "Ambient Fog Color x 3.51 (not the rendered fog's grey) plus 5.5 c^4 of the scene behind. "
                    "Off: D492's");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_count_measured, false, "NativeXRenderer",
                    "D511: the falling snow's flakes as many and as long as the reference data draws them (the "
                    "owner: \"Snow still looks see-through transparent and bright\"): its counts on the screen by "
                    "distance (about 36 a cubic metre within 4 m, 13 to 15 at 6 to 8 m, 0.4 past 10 m to 30 m), "
                    "the same count from the medium snow up, each flake its width plus 0.020 s of its speed long, "
                    "and under a pixel wide fainter by its share of it (not its square root). Off: D492's two "
                    "even boxes");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_dust, 0.0, "NativeXRenderer",
                      "D548: the dust in the air, 0 to 1 (set by the match's climate: a dust or sandstorm "
                      "preset's); only the wind fog's and the flakes' fog colour read it yet (the dust's measured "
                      "reddish against the snow's)");
REXCVAR_DEFINE_BOOL(native_x_renderer_wind_fog, false, "NativeXRenderer",
                    "D503: the original's wind fog (Post_Process_Wind_Fog) as its own effect on the ground fog's "
                    "fluid: a view-ray volume within 8 m of the eye of the fluid's billows carried by the wind, "
                    "its density by the weather's largest term, added to the scene before the particles in the "
                    "original's Ambient Fog Color x 1.3; none under cover or in a room. D302's blowing snow gives "
                    "way to it. Unverified: off for now");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_march, false, "NativeXRenderer",
                    "D501: the lying snow's 3D by the original's shading trick: the view marched through the "
                    "snow's trail field (12 cm deep, interaction 0.8, the original's step formula and an "
                    "interpolated hit), the trodden snow's rough normal and the rims from the field's slope; "
                    "nothing marched on untouched snow. In progress: nothing stamps the field yet but "
                    "NXR_TRAIL_TEST; off for now");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_shelter_soft, true, "NativeXRenderer",
                    "D498: the snow's shelter map (D495) read softly: its texels blended and looked up through "
                    "the world's noise (no 0.5 m stairs at its edges), and a place it says is under cover now "
                    "left to the fog pass's own look at the cover (no bare square on an airfield's pad). Off: its "
                    "nearest texel, as D495 had it");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_kit_textures, true, "NativeXRenderer",
                    "D494: the lying snow from AtmosphereKit's CC0 snow textures: the kit's cover edge (its "
                    "scatter and surface noise), its snow normal and wind-swept drifts lighting the snow, the "
                    "ground's grain through a thin layer. Off: the D438 cover as before");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_stuck, true, "NativeXRenderer",
                    "D496: snowflakes stick where they land for a moment (the measured stuck snow: 2.25 to 3.75 "
                    "cm, grey 0.8 to 1.0, alpha at most 0.59, 1.5 s), lying flat on what faces up within 10 m. "
                    "Off: none");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_shelter, true, "NativeXRenderer",
                    "D495: the snow's shelter map: under a roof since destroyed (or a vehicle since moved) the "
                    "snow builds up again from nothing, and a little blows in under cover from the windward side. "
                    "Off: as before");
REXCVAR_DEFINE_BOOL(native_x_renderer_wet_darken_only_cloth, true, "NativeXRenderer",
                    "D485: the sandbags (the profile's porous, cloth things) only darken when wet: no puddle on "
                    "their flat tops, no sheen, rings, film or beads. Off: as the other surfaces");
REXCVAR_DEFINE_BOOL(native_x_renderer_puddle_ground_only, true, "NativeXRenderer",
                    "D481: puddles (their water, reflection, ripples and the drops' rings) only on the ground, "
                    "never on vehicles: the vehicles' draws (the wet copy's list) marked in the surface weather "
                    "mask's alpha, where no puddle forms. Off: as before");
REXCVAR_DEFINE_BOOL(native_x_renderer_particle_clear_water, true, "NativeXRenderer",
                    "D480: the rain's streaks, the eaves' and openings' drips, the run-off streams and the "
                    "splashes' droplets drawn as clear water: the view behind them bent through each drop, a thin "
                    "bright rim of the sky and a small glint; the drips back to the measured 1.5 sizes wide and "
                    "fainter. One copy of the view a frame while it rains. Off: lit sprites, as before");
REXCVAR_DEFINE_BOOL(native_x_renderer_kit_only, true, "NativeXRenderer",
                    "D479: one implementation per effect at a time: where an AtmosphereKit-based effect draws, "
                    "the older one it replaced does not (the fog pass's older rain rings on the sea under the "
                    "kit's rings). Off: as before");
REXCVAR_DEFINE_BOOL(native_x_renderer_sprite_cells, true, "NativeXRenderer",
                    "D478: each weather sprite samples only its own cell of its sheet (half a texel in, its mip "
                    "held to 8 texels a cell), and a wet spot only darkens (not mixed to the fog's grey). Off: as "
                    "before");
REXCVAR_DEFINE_BOOL(native_x_renderer_eave_edge, true, "NativeXRenderer",
                    "D476: with D471, an eave's drip from the edge the view shows (searched across the blocker "
                    "map's texel along the step's way out), 5 cm out past it in the open air, under its lip: "
                    "never over the top it drips from. Off: D471's lip under the texel's edge");
REXCVAR_DEFINE_BOOL(native_x_renderer_eave_lips, true, "NativeXRenderer",
                    "D471: an eave's drips from its lip, the lowest edge of what juts out with open air under it, "
                    "as the view shows it; none off a tall side (its water is the walls' film). Off: from the top "
                    "of any edge the blocker map finds");
REXCVAR_DEFINE_BOOL(native_x_renderer_particle_streaks_projected, true, "NativeXRenderer",
                    "D469: the rain's, the drips' and the droplets' streaks drawn between their two ends as the "
                    "view shows them, a round drop when seen end on (looking down on falling water). Off: a quad "
                    "along the velocity in the world");
REXCVAR_DEFINE_BOOL(native_x_renderer_particle_depth_hits, true, "NativeXRenderer",
                    "D468: the rain's drops and the snow's flakes near the eye (30 m) end where they cross what "
                    "the view shows (roofs, walls, vehicles, trunks, poles), the drips where they fall into a "
                    "sill or a deck; the blocker map still covers what is off the view. Off: the blocker map alone");
REXCVAR_DEFINE_BOOL(native_x_renderer_splash_soft, true, "NativeXRenderer",
                    "D463: the splashes at the measured pace and opacity (crowns 0.1 to 0.2 s, droplets 0.12 to "
                    "0.16 s, alpha 0.26 to 0.55), soft water, not sparks. Off: D454's quicker ones");
REXCVAR_DEFINE_BOOL(native_x_renderer_splash_one_event, true, "NativeXRenderer",
                    "D459: each landing one event: the crown throws its own two to four droplets round it, at its "
                    "foot and moment, at its scale. Off: the droplets from their own emitter, in their own places");
REXCVAR_DEFINE_BOOL(native_x_renderer_splash_crisp, true, "NativeXRenderer",
                    "D454: rain splashes as clear water, small and crisp: crowns and droplets 0.4 of their "
                    "measured size (1.2 to 4.8 cm, 3 to 7 mm) for about 0.1 s, the droplets thin streaks a few cm "
                    "up and back within 8 m, puddle splashes 1.5 to 3.5 cm, see-through with a light-catching "
                    "rim, lit by the scene (dim at night). Off: D446's soft 3 to 19 cm crowns and 1 to 2 cm "
                    "droplets");
REXCVAR_DEFINE_BOOL(native_x_renderer_soft_cover, true, "NativeXRenderer",
                    "D445: the cover's edges soft by tens of centimetres: a wall's wetness from the air in front "
                    "of it along the face (no rectangles on walls), the snow's sheltered strips by fences and "
                    "under roofs uneven and some 30 to 60 cm wide. Off: as D442");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_grass_neutral, true, "NativeXRenderer",
                    "D447: the game's own green on the white grass (the undergrowth's colour map, the terrain's "
                    "grass layer's tint) taken off in step with the snow, so partly white grass is not lime. Off: "
                    "as D428");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_grass_match, true, "NativeXRenderer",
                    "D448: the white grass no brighter than the lying snow under the same light (at dusk it "
                    "glowed next to it). Off: as D428");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_grass_blades, true, "NativeXRenderer",
                    "D526: D447 and D448 on the white grass's blades however far off (they were taken for the "
                    "ground under them past a few metres, and drew neon lime and brighter than the snow). Off: as "
                    "D448");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_grass_tint, true, "NativeXRenderer",
                    "D533: the grass drawn white takes the game's own tint (the undergrowth's colour map, lime) "
                    "toward snow white (D428's albedo) in its own draw as the snow builds up, so it is white, not "
                    "white times lime. Off: as D527");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_grass_lift, true, "NativeXRenderer",
                    "D534: D448 two ways: the white grass darker than the lying snow under the same light lifted "
                    "toward it, what is brighter held at it, the texture's light and shade kept. Off: as D448 "
                    "(only eased down)");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_undergrowth_white, true, "NativeXRenderer",
                    "D542: the undergrowth's atlas of grass tufts, weeds and ferns (UG_Set_01) drawn white as the "
                    "grass (D428, with D533's tint swap) while it snows (the owner: \"Grass looks neon green, not "
                    "painted white\", \"Yes, grass next\"): with D449's dusting on it was a foliage plant, so the "
                    "close tufts kept their own tan beside the white snow. Off: as D449 (dusted, not white)");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_in_world, true, "NativeXRenderer",
                    "D668: the lying snow held by the world, not by what the view shows (the owner: \"The snow "
                    "should exist in-world, not as a screen-space effect, which makes carrier decks and road "
                    "paths glitch in and out\"): the roads from a map of the level seen from above, and what it "
                    "lies on from a blocker map that keeps what is out of view. Off: as before");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_grass_speckle, true, "NativeXRenderer",
                    "D669: the grass in its own colour, speckled with snow as the palms are (the owner: \"Let's "
                    "undo the solid white boxing and instead just speckle the grass with snow the same way we did "
                    "the palm trees\"). Off: drawn white (D428, D533, D542)");
REXCVAR_DEFINE_BOOL(native_x_renderer_christmas_storm, true, "NativeXRenderer",
                    "D545: the Christmas event's weather the host's dynamic storm (the blizzard wandering Storm - "
                    "Light to Medium by default; the owner: \"Christmas event snow weather have dynamic storm "
                    "enabled following our new dynamic storm rules\"), the hour, cold and lying snow still the "
                    "event's. Off, or a host sending no falling snow: the event's own overcast (cover 0.75, "
                    "weather 0.3)");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_ground_haze_white, false, "NativeXRenderer",
                    "D543 (a variant; the owner: \"for D535, if we whitened it instead of grey, would the scene "
                    "look brighter?\"): D535's yellow to lime ground under the snow taken toward the lying snow's "
                    "own lit colour (D428's albedo), by the snow's cover there, in place of grey. Off: D535's grey");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_ground_haze, true, "NativeXRenderer",
                    "D535: where the snow lies thin (by rocks, on slopes) the bare ground's yellow to lime (the "
                    "terrain's grass layer drawn white through its colour map) goes grey, no brighter than the "
                    "lying snow. Off: D447's ground test alone (lime on ground facing up)");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_one_look, true, "NativeXRenderer",
                    "D538: the falling snow one look everywhere (the owner: \"snow particles still look different "
                    "against the sky vs in front of terrain and objects\"): with the measured look (D502) each "
                    "flake the measured 1.5 to 4 times the luminance of what is behind it, white, its width plus "
                    "0.020 s of its speed long, and the fog pass's own flakes left out beside the particles. Off: "
                    "D502 and D510's terms (bright against the sky, faint over the ground), D492's stretch, the "
                    "fog pass's far flakes");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_flake_measured, true, "NativeXRenderer",
                    "D546: each flake's solid core (D540) the measured 1.33 times the luminance behind it, no "
                    "floor (the owner: \"The snowfall is a little too bright still\", \"use the measured value "
                    "then\"). Off: D540's 1.5 to 4 times, at least the sky's light");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_dense, true, "NativeXRenderer",
                    "D540: with D538, the falling snow as dense as the reference data counts it (D511's counts by "
                    "distance, times native_x_renderer_snow_count_scale) and each flake solid (the owner: \"Yes, "
                    "match density, but the snow particles still look transparent\"): its core opaque, its edge "
                    "soft, white at least as the sky's light makes it; faint only as far as it is under a pixel. "
                    "Off: D538 alone");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_snow_count_scale, 0.5, "NativeXRenderer",
                      "D540: the share of D511's measured flake counts drawn, every distance band alike (0.5: run "
                      "xmas_snowdense, the view's gain +2.2 to +2.9% against the measured +1.5%; 1: +9 to +20%)");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_to_ground, true, "NativeXRenderer",
                    "D541: with D540, the falling snow's boxes reach down to the ground under the eye (the owner: "
                    "\"Yes, extend it\"), not 3 m (near) and 5 m (far) under it, as dense there: from a raised "
                    "view the lower ground and what stands on it had no flakes in front of them. At most each "
                    "box's own reach down (9.6 m near, 30 m far: past those no flake is drawn). Off: D540's boxes");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_ground_own, true, "NativeXRenderer",
                    "D536: the terrain's grass layers keep their own texture in snow (not D428's white copy): the "
                    "terrain multiplies them by its colour map (lime), so the white glowed yellow wherever the "
                    "lying snow was thin. The lying snow alone whitens the ground. Off: as D428 (white)");
REXCVAR_DEFINE_BOOL(native_x_renderer_surface_mask_near, true, "NativeXRenderer",
                    "D527: the surface weather's mask drawn where its draws are at or a hair nearer than the "
                    "scene's depth (8 of its least steps), not equal alone: far off the grass's and foliage's "
                    "edges were missed and kept the game's lime. Off: equal, as D447");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_foliage, true, "NativeXRenderer",
                    "D449: snow on the upper parts of foliage: a speckled dusting on the leaves and fronds that "
                    "face up (palms, bushes, ferns, grass), growing and melting with the lying snow; the ferns "
                    "and bushes no longer drawn all white. Off: as D428");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_roads, true, "NativeXRenderer",
                    "D450: roads under snow: mostly clear (a thin broken dusting, slush, wet), a band of dirty "
                    "pushed snow along both edges, then white snow. Off: snow over the roads as over the ground");
REXCVAR_DEFINE_BOOL(native_x_renderer_rain_rings, true, "NativeXRenderer",
                    "D435: the rain's rings on wet ground that faces up, out of the puddles too (AtmosphereKit's "
                    "wet_overlay, the CC0 ripple flipbook; the fog pass)");
REXCVAR_DEFINE_BOOL(native_x_renderer_particle_sleet, true, "NativeXRenderer",
                    "D437: sleet (AtmosphereKit's sleet_fall) as GPU particles in the rain's bubble, where what "
                    "falls is part rain and part snow");
REXCVAR_DEFINE_BOOL(native_x_renderer_wall_runoff, true, "NativeXRenderer",
                    "D436: wet walls and steep surfaces streaked by water running down them (the fog pass)");
REXCVAR_DEFINE_BOOL(native_x_renderer_particle_snow, true, "NativeXRenderer",
                    "D437: the near snow as GPU particles, near and far flakes in a bubble round the eye that "
                    "stands in the world and snow blown along the ground in a strong wind; it replaces the fog "
                    "pass's near flakes (off: those as before)");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_buildup, true, "NativeXRenderer",
                    "D438: the snow building up on the ground, roofs and what stands there while it snows, on "
                    "smooth facings (the heightmap's, the blocker map's), soft-edged, with frost at its edges, "
                    "melting to wet after (off: the lying snow as before)");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_particle_quality, 1.0, "NativeXRenderer",
                      "D434 to D437: the weather particles' counts and rates (1 as measured; 0.2, 0.3, 0.6 lower "
                      "qualities)");
REXCVAR_DEFINE_BOOL(native_x_renderer_lens_flare, true, "NativeXRenderer",
                    "Night's lights (D183): a subtle lens flare, halo and haze from the brightest lamps in view");
REXCVAR_DEFINE_BOOL(native_x_renderer_cloud_checkerboard, false, "NativeXRenderer",
                    "The sky's clouds: half their texels marched each frame, the rest filled in from their "
                    "neighbours and the last frames (about half the clouds' cost; a little softer in motion)");
REXCVAR_DEFINE_BOOL(native_x_renderer_gpu_sections, false, "NativeXRenderer",
                    "The GPU time of the renderer's own passes (sky, fog, AO, the night pass, ...), logged every "
                    "600 frames (tests: a few duration queries a frame)");
REXCVAR_DEFINE_INT32(native_x_renderer_gpu_sections_every, 1, "NativeXRenderer",
                     "The GPU section times taken in one frame of this many (1 to 64; the logged times are per "
                     "frame)");
REXCVAR_DEFINE_BOOL(native_x_renderer_night_lamp_visibility_pass, true, "NativeXRenderer",
                    "Night's lights: each lamp's visibility (for its bloom and lens flare) found once a frame in "
                    "a small pass, not again for every pixel (false: the old per pixel way, for comparisons)");
REXCVAR_DEFINE_INT32(native_x_renderer_night_debug, 0, "NativeXRenderer",
                     "Night (D163), tests: 1 shows each pixel's place in the world (5 m checks), 2 the lights "
                     "alone");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_hitch_ms, 0.0, "NativeXRenderer",
                      "A frame whose interval between presents is above this many ms is logged with what the "
                      "renderer did in it: shaders and pipelines created, draws skipped or waiting for them, "
                      "texture loads, uploads, the wait for the GPU (0: off)");
REXCVAR_DEFINE_BOOL(native_x_renderer_fill_screen, true, "NativeXRenderer",
                    "Fill an output that is not 16:9, with a render scale per axis, when the game's hooks widen "
                    "its cameras (read at startup); false: the 16:9 image with bars");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_aspect, 0.0, "NativeXRenderer",
                      "With native_x_renderer_fill_screen, the image's aspect ratio (read at startup, D104): 0 = "
                      "the output's, which it fills; another (2.3889 for 21:9, 3.5556 for 32:9) renders the game "
                      "at that ratio, with bars where the output is narrower or wider");
REXCVAR_DEFINE_STRING(native_x_renderer_hud_layout, "edges", "NativeXRenderer",
                      "With Profile::box_2d_after_composite on a wider output: edges = the HUD's left and right "
                      "thirds at the screen's edges, the rest in the middle; centered = all of it in a 16:9 box "
                      "in the middle");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_hud_scale, 100.0, "NativeXRenderer",
                      "With Profile::box_2d_after_composite: the HUD's size in percent of the game's (50 to 100), "
                      "each part scaled about the screen's corner, edge or centre it hangs on; read while the "
                      "game runs");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_minimap_scale, 100.0, "NativeXRenderer",
                      "The HUD's bottom left group (Battlefield 1943's minimap) in percent of the game's size "
                      "(75, 100 or 125), apart from native_x_renderer_hud_scale; read while the game runs");
REXCVAR_DEFINE_BOOL(native_x_renderer_hide_hud, false, "NativeXRenderer",
                    "No HUD over a frame with a 3D view: the draws after the composite are skipped "
                    "(Profile::box_2d_after_composite; menus and frames without a 3D view are drawn as ever). For "
                    "screenshots and the benchmark's free camera (bench_freecam.cpp turns it on)");
REXCVAR_DEFINE_BOOL(native_x_renderer_raise_priority, false, "NativeXRenderer",
                    "The renderer's thread and the guest GPU's command processor thread one step above normal "
                    "priority (read at startup, D136): the game waits on both, and its own threads spin while "
                    "they wait. Off by default: no gain shown in Battlefield 1943's tests, which were too noisy "
                    "to tell");
REXCVAR_DEFINE_STRING(native_x_renderer_scaling, "bilinear", "NativeXRenderer",
                      "How the image is scaled into the window when the internal resolution is lower (read at "
                      "startup, D115): bilinear; fsr, AMD FidelityFX Super Resolution 1; nis, NVIDIA Image Scaling");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_sharpness, -1.0, "NativeXRenderer",
                      "Sharpening when presenting, 0 to 1 (read at startup, D115): with bilinear AMD CAS, with "
                      "fsr FSR 1's RCAS, with nis NIS's own; 0 none; negative, the filter's default (bilinear "
                      "none, fsr RCAS at 0.2 stops, nis 0.5)");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_upscaler_sharpness, 0.0, "NativeXRenderer",
                      "With AMD FSR 4 or FSR 3.1 as the antialiasing (fsr4_*, fsr_*): AMD's own sharpening pass "
                      "after the upscale, 0 (off) to 1; read while the game runs");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_resolution_scale, 0.0, "NativeXRenderer",
                      "Render scale, host pixels per guest pixel (read at startup). 0: from the screen, the "
                      "largest at which the game's image fits the monitor or the window (at least 1)");
REXCVAR_DEFINE_BOOL(native_x_renderer_check_temporal, true, "NativeXRenderer",
                    "At the start, ask AMD's FSR and Intel's XeSS libraries whether this GPU runs them, for a "
                    "menu's temporal upscaler choices (TemporalSupport). Off: neither library is loaded, and none "
                    "is reported (a game that offers no temporal upscaler: D171)");
REXCVAR_DEFINE_BOOL(native_x_renderer_check_nis, false, "NativeXRenderer",
                    "Ask the GPU at startup whether NVIDIA Image Scaling runs on it when another scaling is "
                    "chosen (D158): the answer for the game's menus (NisSupport), which offer NIS only where it "
                    "runs");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_upscale_ratio, 0.0, "NativeXRenderer",
                      "With the render scale from the screen (native_x_renderer_resolution_scale 0): that scale "
                      "divided by this, at least 1, for a spatial upscaler to bring up to the screen (read at "
                      "startup, D157): AMD's 1.5 Quality, 1.7 Balanced, 2 Performance. Under 1 draws larger than "
                      "the screen (0.667: one and a half times, supersampling). 0 or 1: the screen's own");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_shadow_scale, 0.0, "NativeXRenderer",
                      "The shadow maps' scale, host pixels per guest pixel on both axes (read at startup, D92): "
                      "the depth passes with no color target that are not of the game's output size are drawn at "
                      "least at this scale (2: twice the game's resolution, 4: four times). 0, or below the "
                      "render scale: the render scale, as everything else");
REXCVAR_DEFINE_INT32(native_x_renderer_resolved_memory_mb, 384, "NativeXRenderer",
                     "Resolved textures unused for a minute that still hold the game's resolve are kept while all "
                     "the resolved textures take at most this many MB, as the console's memory keeps a resolve "
                     "until something writes there; above it the least recently used are freed (D96). 0: freed "
                     "after a minute unused, as before D96");
// screen_comfort.cpp
REXCVAR_DEFINE_STRING(native_x_renderer_reduce_flashes, "off", "NativeXRenderer",
                      "Reduce flashing lights (D1201): off, reduced or minimal. Tones down lightning, muzzle "
                      "flashes, explosions and their light, and limits how fast any part of the picture may get "
                      "brighter");
// shadows.cpp
REXCVAR_DEFINE_STRING(native_x_renderer_soft_shadows, "off", "NativeXRenderer",
                      "The sun's shadows (D197): off (the game's own edge, one texel of its shadow map wide), "
                      "soft (a penumbra that widens with the distance to what casts it) or softer; taken at once. "
                      "Off by default (TekRantGaming, 20 Nov 2026)");
REXCVAR_DEFINE_BOOL(native_x_renderer_soft_shadows_alpha_tested, true, "NativeXRenderer",
                    "D258: the soft shadows also on draws with the game's alpha test (leaves, branches, nets). "
                    "Off (the default on macOS): those keep the game's own edge, which in their shade does not "
                    "show, and costs a fraction: their layers are each shaded in full, and the soft filter was "
                    "most of the GPU time they took");
// sky.cpp
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_rates_measured, true, "NativeXRenderer",
                    "D493: the snow cover's rates as measured in the game (1 Hz logs): it builds up linearly at "
                    "0.0075 a second in full snowfall (bare to full in about 133 s) and melts in rain at 0.011 a "
                    "second (about 91 s). Off: D302's (600 s to build; melting by the degrees and the sun alone)");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_lean_measured, true, "NativeXRenderer",
                    "D497: the snow's cover seen along its measured lean (AtmosphereKit's drift, 6.5 m/s sideways "
                    "at full wind over 3.6 m/s down: 1.8 m a metre at most, growing as (wind / 16.5 m/s)^1.5). "
                    "Off: D304's (the wind's speed over 6 m/s, at most 4 m a metre)");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_water_level, -100000.0, "NativeXRenderer",
                      "The level's water height (its water mesh's, set by the game when a level loads): the sea's "
                      "height the sky takes (D242). Below -10000: not known");
REXCVAR_DEFINE_BOOL(native_x_renderer_sea_of_arran, false, "NativeXRenderer",
                    "The level is the Isle of Arran (set by the game when a level loads): the sea that goes on past the "
                    "game's own has another colour there than Wake Island's, which lies as high");
// ssgi.cpp
REXCVAR_DEFINE_INT32(native_gi_mode, 1, "NativeXRenderer",
                     "Global illumination (screen space, one bounce of light from the lit scene; read every "
                     "frame): 0 off, 1 on, 2 the bounce light only")
    .range(0, 2);
REXCVAR_DEFINE_INT32(native_gi_quality, 2, "NativeXRenderer",
                     "Global illumination quality (read every frame): 1 low (1 slice x 5 steps, 3 m), 2 medium (2 "
                     "x 6, 5 m), 3 high (4 x 10, 8 m, full resolution up to a render scale of 1.5, 1.3 with a "
                     "temporal upscaler)")
    .range(1, 3);
REXCVAR_DEFINE_INT32(native_gi_distance, 2, "NativeXRenderer",
                     "Global illumination distance (read every frame): 1 near (16 m), 2 medium (32 m), 3 far (64 "
                     "m), 4 full (no limit); the last quarter fades out")
    .range(1, 4);
REXCVAR_DEFINE_DOUBLE(native_gi_intensity, 1.0, "NativeXRenderer",
                      "Global illumination strength, 0 to 8 (read every frame): 1 normal, 4 strong");
REXCVAR_DEFINE_STRING(native_gi_resolution, "auto", "NativeXRenderer",
                      "Global illumination's working resolution (read every frame): full or half (of the scene's "
                      "targets at the render scale), or auto (the quality's: half for low and medium)")
    .allowed({"auto", "full", "half"});
REXCVAR_DEFINE_BOOL(native_gi_temporal, true, "NativeXRenderer",
                    "Global illumination noise smoothing (read every frame): blend each pixel's light with last "
                    "frame's where the camera saw the same surface (or let the temporal upscaler do it)");
REXCVAR_DEFINE_BOOL(native_gi_gpu_time, false, "NativeXRenderer",
                    "Time the global illumination's GPU work and log the average every 600 frames");
REXCVAR_DEFINE_DOUBLE(native_gi_radius, 0.0, "NativeXRenderer",
                      "Global illumination's gather radius in world units (metres); 0: the quality's 3, 5 or 8");
REXCVAR_DEFINE_DOUBLE(native_gi_thickness, 0.0, "NativeXRenderer",
                      "How deep a surface seen on the screen is taken to be, world units; 0: a fifth of the "
                      "radius, 0.25 to 1");
REXCVAR_DEFINE_DOUBLE(native_gi_albedo, 0.75, "NativeXRenderer",
                      "The brightest surface colour the global illumination assumes, 0.05 to 1 (a picture value)");
REXCVAR_DEFINE_DOUBLE(native_gi_occlusion, 0.0, "NativeXRenderer",
                      "With the ambient occlusion off: how much of the flat ambient light the global illumination "
                      "takes away where the surroundings hide the sky, 0 to 1 (0: it only adds light)");
REXCVAR_DEFINE_INT32(native_gi_debug, 0, "NativeXRenderer",
                     "Global illumination debug view: 0 the picture, 1 the bounce light, 2 the change on grey, 3 "
                     "the visibility")
    .range(0, 3);
REXCVAR_DEFINE_DOUBLE(native_gi_ambient, 0.25, "NativeXRenderer",
                      "The scene's flat ambient light as a grey picture value, 0.01 to 1, for the global "
                      "illumination's albedo and sunlight estimates (King Kong read it from its shaders; 0.25 is "
                      "its default)");
REXCVAR_DEFINE_DOUBLE(native_gi_gamma, 2.2, "NativeXRenderer",
                      "The scene colour's gamma for the global illumination, 1 to 3 (it works in linear light)");
REXCVAR_DEFINE_DOUBLE(native_gi_sunlit, 0.65, "NativeXRenderer",
                      "Extra light sent by surfaces brighter than the ambient lit ceiling (taken as sunlit), 0 to "
                      "2; 0: the plain lit colour");
