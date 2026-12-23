// NativeXRenderer - the renderer.
//
// With --native_x_renderer=true (read once, at startup), NativeXRenderer draws the game instead of the SDK's
// Xenos emulation:
//   - the SDK's command processor keeps executing the game's command buffer for synchronization only
//     (the SDK's recomp change 27: fences, interrupts, swaps, queries with fake sample counts), and
//     draws nothing on the host (SDK v0.11+: the Xenos driver "bfnative", rex/gpu/bfnative_hooks.h);
//   - the game's window has no presenter of the SDK's, and NativeXRenderer presents there through its own
//     DiligentCore (Vulkan) swap chain. The SDK's ImGui overlays (its dialogs) are drawn over the frame
//     there (overlay.h, D75).
//
// Every D3D call is captured on the game's render thread, after the original ran, in the game's order, from
// the call's arguments and the state tracker (state.h), into a command (commands.h); the renderer's own thread
// runs the commands (D71): render targets, clears, resolves and presenting here, draws in draw.cpp. With
// native_x_renderer_thread off, each command runs right away on the game's thread.

#include "GraphicsAccessories.hpp"
#include "renderer.h"

#include "aa.h"
#include "diag.h"
#include "cpu_cores.h"
#include "gtao.h"
#include "terrain.h"
#include "night.h"
#include "scope.h"
#include "ssgi.h"
#include "dof.h"
#include "sun_rays.h"
#include "fluid.h"
#include "particles.h"  // the weather's GPU particles (WeatherSphere's backend; the parity plan)
#include "weathersphere.h"
#include "ground_fog.h"
#include "cloud_mass.h"
#include "sky.h"
#include "weapon_export.h"
#include "wet_bake.h"
#include "weapon_skin.h"
#include "motion_blur.h"
#include "screen_comfort.h"  // D1201, D1211
#include "upscaler.h"
#include "capture.h"
#include "gpu_span.h"
#include "fsr.h"
#include "xess.h"
#include "framegen.h"
#include "overlay_motion.h"
#include "blit.h"
#include "christmas.h"
#include "christmas_ice.h"  // D602
#include "ground_decal.h"  // the sand drawing (SetGroundDecal)
#include "christmas_look.h"
#include "christmas_models.h"
#include "xmas_boss.h"
#include "ground_rings.h"  // D322: the return zones painted on the ground
#include "commands.h"
#include "device.h"
#include "draw.h"
#include "guest_memory.h"
#include "gamma.h"
#include "glsl.h"
#include "overlay.h"
#include "queries.h"
#include "scaling.h"
#include "internal.h"
#include "state.h"
#include "targets.h"

#include <rex/cvar.h>
#include <rex/graphics/pipeline/texture/util.h>
#include <rex/graphics/register_file.h>
#include <rex/logging.h>
#include <rex/ppc/context.h>
#include <rex/system/interfaces/graphics.h>
#include <rex/system/kernel_state.h>
#include <rex/thread.h>
#include <rex/ui/window.h>
#if !defined(_WIN32)
#include <SDL3/SDL.h>
#if defined(__APPLE__)
#include <SDL3/SDL_metal.h>
#endif
#endif

#include "Query.h"
#include "RenderDeviceVk.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <optional>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <map>
#include <mutex>
#include <deque>
#include <condition_variable>
#include <set>
#include <span>
#include <cctype>
#include <string>

#include <xxhash.h>

#if defined(_M_X64)
#include <intrin.h>
#elif defined(__x86_64__)
#include <x86intrin.h>
#endif

REXCVAR_DEFINE_INT32(native_x_renderer_replay_threads, 3, "NativeXRenderer",
                     "Threads that read recorded command buffer runs in parallel; 0 reads them on the game's thread");
REXCVAR_DEFINE_BOOL(native_x_renderer_replay_recorded_targets, false, "NativeXRenderer",
                    "Draws replayed from recorded command buffers render into the targets the recording device had "
                    "bound (D129) instead of the running device's (D131); for diagnosis");
REXCVAR_DEFINE_BOOL(native_x_renderer_ads_dof, false, "NativeXRenderer",
                    "Depth of field of the renderer's own while the player aims down the sights (dof.h): the back "
                    "of the gun at the eye is blurred, less toward its front, the sights in the middle not; taken at once");
REXCVAR_DEFINE_STRING(native_x_renderer_dof_quality, "medium", "NativeXRenderer",
                      "Depth of field: low, medium or high (24, 48 or 80 taps, gathered at half size); taken at once");
REXCVAR_DEFINE_STRING(native_x_renderer_motion_blur, "off", "NativeXRenderer",
                      "Motion blur of the renderer's own on the main 3D view (motion_blur.h): off, low, medium or high "
                      "(6, 10 or 16 taps); taken at once");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_motion_blur_strength, 50.0, "NativeXRenderer",
                      "Motion blur: its strength, 0 to 100 (%): the exposure, of a sixtieth of a second");
REXCVAR_DEFINE_BOOL(native_x_renderer_motion_blur_objects, true, "NativeXRenderer",
                    "Motion blur: the objects that move on their own (soldiers, vehicles) blur by their own motion too");
// The sky of its own (sky.h): stage 1 of the day and night work, 14 Nov 2026.
// "an option in the graphics settings for players to choose if they want the volumetric clouds on, or if they want
// to use the original sky ... can we have the original sky be affected by the lighting changes for day and night"
// (14 Nov 2026): the day and night is one setting (the light, the shadows and whichever sky follow the time of day),
// the sky another (native_x_renderer_sky: the renderer's own with volumetric clouds, or the game's painted one,
// which is then tinted by the hour).
REXCVAR_DEFINE_BOOL(native_x_renderer_day_night, false, "NativeXRenderer",
                    "Day and night: the game's light, its shadows and the sky follow the time of day");
REXCVAR_DEFINE_BOOL(native_x_renderer_sky, false, "NativeXRenderer",
                    "The renderer's own sky in place of the game's: time of day, sun, moon, stars and volumetric clouds");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_time_of_day, 16.0, "NativeXRenderer",
                      "The sky's time of day, 0 to 24 hours (12 noon, 0 midnight)");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_day_length, 0.0, "NativeXRenderer",
                      "Minutes a whole day takes, the time of day running on from its setting; 0: it stands still");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_cloud_cover, 0.35, "NativeXRenderer", "How much of the sky the clouds take, 0 to 1");
// "We just don't want the clouds accumulating and dissipating at an unrealistic speed" (14 Nov 2026): the rate is a
// setting, against Beachhead's full cloud generation speed.
REXCVAR_DEFINE_DOUBLE(native_x_renderer_cloud_rate, 0.33, "NativeXRenderer",
                      "How fast the volumetric clouds form and change, 0 to 1 (1: Beachhead's full generation speed)");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_weather, 0.0, "NativeXRenderer",
                      "The weather, 0 fair to 1 heavy overcast: more and denser cloud, a greyer sky, less sun");
// "let's do the ground fog, distance fog, rain shafts, storm mist, and lightning in clouds" (14 Nov 2026): sky.h's Fog.
// The rain shafts, the storm's mist and the lightning come with the weather.
REXCVAR_DEFINE_DOUBLE(native_x_renderer_fog, 0.0, "NativeXRenderer",
                      "The distance fog, 0 to 1: a haze between the eye and what is far, thinner higher up");
// "Rain should also tilt/angle when wind is higher % (which should also be part of the weather sliders)" (14 Nov 2026).
REXCVAR_DEFINE_DOUBLE(native_x_renderer_wind, 0.3, "NativeXRenderer",
                      "The wind, 0 calm to 1 a gale: how far the rain and the far rain shafts lean");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_cloud_height, 250.0, "NativeXRenderer",
                      "The clouds' base over the sea, metres (100 to 3000): low enough, the planes fly through them "
                      "(with native_x_renderer_world_own; a match's server sets its own)");
// D293: big, low cumulus (the user, 3 Dec 2026: "I'd like to have the clouds big and low"): the clouds' size apart from
// their base's height (before, the whole layer was scaled by it).
REXCVAR_DEFINE_DOUBLE(native_x_renderer_cloud_width, native_x_renderer::kCloudWidthDefault, "NativeXRenderer",
                      "How wide the clouds are: their shape's width across, metres (300 to 9000; D293)");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_cloud_depth, native_x_renderer::kCloudDepthDefault, "NativeXRenderer",
                      "How deep the cloud layer is from its base to its tallest tops, metres (D293)");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_cloud_rain, -1.0, "NativeXRenderer",
                      "The rain clouds' state for their dark feet, 0 none to 1 heavy rain; below 0, from the weather (D293)");
// D297: the cloud types (the upgrade list's sixth step): a broken deck of its own over and among the cumulus, and the
// wind's shear. Not synced to the match (each player's own until the weather's state carries them).
REXCVAR_DEFINE_DOUBLE(native_x_renderer_cloud_deck, -1.0, "NativeXRenderer",
                      "The broken deck's cover (stratocumulus), 0 none to 1 closed; below 0, from the cloud cover "
                      "(none to 55%, closed at 95%) (D297)");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_cloud_deck_height, -1.0, "NativeXRenderer",
                      "The broken deck's base over the sea, metres; 0 or below, half way up the clouds' layer (D297)");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_cloud_deck_depth, -1.0, "NativeXRenderer",
                      "The broken deck's depth, metres; 0 or below, 300 (D297)");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_cloud_shear, -1.0, "NativeXRenderer",
                      "How far the clouds' tops lean downwind, metres a metre up; below 0, from the wind (none to 30%, "
                      "0.45 at a gale) (D297)");
// D654: the cloud layers by the weather, up to the cirrus. The weather is the match's (world_sync.cpp sets it).
REXCVAR_DEFINE_INT32(native_x_renderer_cloud_weather, -1, "NativeXRenderer",
                     "The weather the cloud layers are for: 0 fair, 1 rain and thunderstorm, 2 hurricane, 3 snow and "
                     "blizzard, 4 dust and sandstorm; -1 from the weather here and the temperature (D654)");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_cloud_mid, -1.0, "NativeXRenderer",
                      "The middle clouds' cover (altocumulus, altostratus), 0 to 1; below 0, the weather's (D654)");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_cloud_high, -1.0, "NativeXRenderer",
                      "The high clouds' cover (cirrus, cirrostratus), 0 to 1; below 0, the weather's (D654)");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_aurora, 0.0, "NativeXRenderer",
                      "The aurora in the night sky, 0 none, 0.2 a quiet low arc, 1 surging and pulsing curtains over the "
                      "whole sky (D658, D661)");
REXCVAR_DEFINE_INT32(native_x_renderer_date, 0, "NativeXRenderer",
                     "The day of 1943 the sky is for, 1 to 365: the sun's real path and the moon's, with its phase that "
                     "night; 0 none, the sun as before and the moon always full (D662)");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_latitude, 19.3, "NativeXRenderer",
                      "The sky's latitude, degrees north (the game sets the map's own; D662)");
// D298: the rain where the rain cloud is and the ground's wetness from it (the sky's rain map). Not synced to the match.
REXCVAR_DEFINE_DOUBLE(native_x_renderer_rain_here, -1.0, "NativeXRenderer",
                      "The rain falling everywhere, 0 none to 1 heavy; below 0, where the rain clouds and the storm are (D298)");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_ground_wet, -1.0, "NativeXRenderer",
                      "How wet the ground is everywhere, 0 dry to 1 soaked; below 0, from the rain that fell there and "
                      "its drying (D298)");
// D433: the wet ground's gloss (the sky's fog pass: a film of water's near-mirror sheen, the sky and the sun's and the
// moon's glints in it, where the ground is wet). Off: the wet ground as before, darker only.
REXCVAR_DEFINE_BOOL(native_x_renderer_wet_gloss, true, "NativeXRenderer",
                    "Wet ground glossy: the sky, the sun and the moon reflected in the film of water where it is wet (D433)");
// D299: the wind from place to place round the eye (the sky's wind field: the ground's shelter, rises and slopes, and
// its gusts). Not synced to the match (nothing in the game's play reads it).
REXCVAR_DEFINE_DOUBLE(native_x_renderer_wind_local, -1.0, "NativeXRenderer",
                      "How much the wind changes from place to place and in gusts: 0 the match's wind alike everywhere, 1 as "
                      "the ground and the gusts make it, up to 4 more; below 0, 1 (D299)");
// D301: the fog's glow (lights and bright sky blooming into fog, mist, heavy rain and the ground fog), as much as the
// fog in the view makes it. Not synced (each player's own picture).
REXCVAR_DEFINE_DOUBLE(native_x_renderer_fog_glow, -1.0, "NativeXRenderer",
                      "How strongly lights and bright sky glow in fog: 0 none, 1 all the light the fog scatters forward; "
                      "below 0, as derived (D301)");
// D302: snow. The temperature, a state of the weather of its own (what falls is snow in the cold; snow lying melts in
// the warm), and the snow cover everywhere. NEITHER synced to the match yet (each player's own picture: the presets
// and the server's sync are another session's).
REXCVAR_DEFINE_DOUBLE(native_x_renderer_temperature, 15.0, "NativeXRenderer",
                      "The air's temperature, degrees C: under about 2 what falls is snow (all of it under -1), and snow "
                      "lying melts over 0 and in the sun near it (D302)");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_snow_cover, -1.0, "NativeXRenderer",
                      "The snow on the ground everywhere, 0 none to 1 deep; below 0, from the snow that fell and its "
                      "melting (D302)");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_overcast_light, -1.0, "NativeXRenderer",
                      "How overcast the world's light is, 0 clear to 1 a whole overcast; below 0, from the sky as drawn (D295)");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_air_haze, -1.0, "NativeXRenderer",
                      "How hazy the air in the world is, in the sky's own measure (1 a clear day's, 6 the fog at its "
                      "most); below 0, from the fog setting and the weather as the sky has it (D296)");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_haze, 0.0, "NativeXRenderer",
                      "The haze in the air, 0 none to 1 thick (a sight of about a kilometre): far things soften and pale "
                      "into the sky's colour by their distance (D444); not synced to the match");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_haze_blur, 0.0, "NativeXRenderer",
                      "The distant blur, 0 none to 1: far detail softened as the haze hides it (D444)");
REXCVAR_DEFINE_INT32(native_x_renderer_storm_type, 0, "NativeXRenderer",
                     "Developer: the storm's type with native_x_renderer_world_own (D224): 0 a thunderstorm, 1 a "
                     "hurricane (a match's server sets its own)");
REXCVAR_DEFINE_BOOL(native_x_renderer_fluid_storm, true, "NativeXRenderer",
                    "The storm made of the sky's own clouds by a particle fluid (D229): its air pulls them in and turns "
                    "them round as the weather rises, convection from scattered cells organising into bands (a "
                    "hurricane's on Hurricane Michael's radar); off, the storm's own drawn shape");
REXCVAR_DEFINE_BOOL(native_x_renderer_cloud_shadows, true, "NativeXRenderer",
                    "The clouds cast their shadows on the ground by day (D214)");
REXCVAR_DEFINE_BOOL(native_x_renderer_lightning, true, "NativeXRenderer",
                    "Lightning: a storm's flashes in the clouds, on the fog and on the ground");
REXCVAR_DEFINE_BOOL(native_x_renderer_cloud_history_depth, true, "NativeXRenderer",
                    "D651: the clouds of the frames before are looked up where each cloud was, by its distance, the eye's "
                    "way and the drift (off: by direction alone, so near clouds smear as the eye moves)");
REXCVAR_DEFINE_BOOL(native_x_renderer_lightning_shared, true, "NativeXRenderer",
                    "D649: with no storm on, a lightning strike is at one place in the world for every player (off: "
                    "placed from the middle of the 4 km square each player is in)");
REXCVAR_DEFINE_BOOL(native_x_renderer_thunder_shelter, true, "NativeXRenderer",
                    "D649: thunder and the rain's single hits follow the shelter you are in as they sound (off: the "
                    "shelter at the moment they began)");
REXCVAR_DEFINE_INT32(native_x_renderer_lightning_step, -1, "NativeXRenderer",
                     "D521: the lightning by a storm's intensity, set by the match's climate: -1 by the weather, 0 "
                     "none, 1 distant thunder only, 2 in the clouds only, 3 bolts too, 4 more bolts");
REXCVAR_DEFINE_BOOL(native_x_renderer_reflections, false, "NativeXRenderer",
                    "Reflections of the renderer's own on the sea (screen space; the game's day sky cube map left out "
                    "of its shaders, D190)");
REXCVAR_DEFINE_BOOL(native_x_renderer_horizon_haze, true, "NativeXRenderer",
                    "Haze over the far world and the sea carried on to the horizon in the sky's colour, with no fog set "
                    "too (D238)");
REXCVAR_DEFINE_BOOL(native_x_renderer_sea_sky, true, "NativeXRenderer",
                    "The sea reflects the hour's sky (the renderer's), not the game's day sky cube map, also without "
                    "native_x_renderer_reflections (D240)");
REXCVAR_DEFINE_INT32(native_x_renderer_reflection_mode, -1, "NativeXRenderer",
                     "The sea's reflection (D252, D253): 0 Original (the game's), 1 or 2 Enhanced (SSR; planar, the world "
                     "drawn again mirrored, only with NXR_PLANAR_REFLECTION=1 since 0.4.8.4); -1 as native_x_renderer_reflections says");
REXCVAR_DEFINE_INT32(native_x_renderer_planar_every, 2, "NativeXRenderer",
                     "The planar reflection drawn every this many frames (1 to 4; the last one shown between; D252)");
REXCVAR_DEFINE_BOOL(native_x_renderer_planar_cull, true, "NativeXRenderer",
                    "The planar reflection leaves out small models whose mirror image is out of sight (D252)");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_planar_scale, 0.5, "NativeXRenderer",
                      "The planar reflection's size over the view's (0.25 to 1; D252)");
REXCVAR_DEFINE_BOOL(native_x_renderer_glass_reflections, false, "NativeXRenderer",
                    "Experimental (D191): the window glass's reflections of the renderer's own in place of the game's "
                    "day sky cube map; with native_x_renderer_reflections");
REXCVAR_DEFINE_BOOL(native_x_renderer_storm_sway, true, "NativeXRenderer",
                    "A strong storm's blurred edges in the open (D189, D194) and a close strike's shove (D222); the "
                    "shake itself is native_x_renderer_wind_shake's (D515)");
REXCVAR_DEFINE_BOOL(native_x_renderer_wind_shake, false, "NativeXRenderer",
                    "D515: the wind's camera shake as the reference data measured it (the owner: \"the camera shake from "
                    "atmospherekit is intended to also replace our old camera shake during storm\"): from wind 8 of 10 "
                    "up in any storm, a slow sway under 2 Hz (pitch 0.25, yaw 0.22, roll 0.09 degrees RMS at wind 10), "
                    "less under a roof; only on foot in first person (no tank, no third-person camera). Off: none "
                    "(D193's jitter is gone)");
REXCVAR_DEFINE_BOOL(native_x_renderer_lens_textured, false, "NativeXRenderer",  // (D462: off by default)
                    "D451: the rain's drops and runs on the lens drawn from the CC0 lens textures (bent weakly in the "
                    "middle, strongly at the edges; drops form and dry one by one; the sights stay clear). Off: the "
                    "drawn beads of D189 to D305, the default (D462: the owner chose them)");
REXCVAR_DEFINE_BOOL(native_x_renderer_lens_frost, true, "NativeXRenderer",
                    "D452: frost on the lens in snow, growing in from the edges (8 s to form, 12 to clear, none under "
                    "cover), the view bent and greyed through it; the middle stays clear. Off: none");
REXCVAR_DEFINE_BOOL(native_x_renderer_lens_frost_spec, true, "NativeXRenderer",
                    "D464: the lens frost's growth front and colour from AtmosphereKit's measured screen frost (sharpness "
                    "12, colour 0.525/0.569/0.594). Off: D455's softer front and whiter ice");
REXCVAR_DEFINE_BOOL(native_x_renderer_lens_frost_measured, true, "NativeXRenderer",
                    "D505: the lens frost drawn as AtmosphereKit's measured screen frost (its edge mask over the view, "
                    "the scatter's front, the view through it at 0.85, tinted 0.525/0.569/0.594 at 0.175), not D455's "
                    "layer lit by the view round it (which showed the ground through the hands and the weapon). Off: "
                    "D455's");
REXCVAR_DEFINE_BOOL(native_x_renderer_lens_frost_bend, false, "NativeXRenderer",
                    "D505: with the measured frost, the view bent through the frost's normal as measured (0.2 at 0.85). "
                    "Off (the owner's no-ripple rule, D455): softened over the same reach instead");
REXCVAR_DEFINE_BOOL(native_x_renderer_storm_edge_soft, true, "NativeXRenderer",
                    "D460: the storm's blurred corners (D189, D194) a soft blur, not two rings of sharp copies. Off: "
                    "D194's");
REXCVAR_DEFINE_BOOL(native_x_renderer_weapon_wet_plain, false, "NativeXRenderer",
                    "D458: the first person weapon wet (darker, shining) without the walls' even field of round beads. "
                    "Off (the default since D477): D217's beads on it, D477's improved");
REXCVAR_DEFINE_BOOL(native_x_renderer_wet_item_sizes, true, "NativeXRenderer",
                    "D474: each weapon's and vehicle's bead size factor from wet_bake.cpp's table (keyed by its first "
                    "mesh), so a bead reads as the same drop on all of them. Off: every item at 1 (D470's sizes); read "
                    "as each item is first baked");
REXCVAR_DEFINE_BOOL(native_x_renderer_wet_beads_3d, true, "NativeXRenderer",
                    "D473: with D470's mesh-space wetness, each bead a raised dome of glass lit from the sky's side "
                    "(glint, sky reflection, gathered light, dark lower rim, bent metal under it, its shadow below) and "
                    "the runs raised trails with a bead at their head, in the colour and the normal map. Off: D470's "
                    "flat beads and film");
REXCVAR_DEFINE_BOOL(native_x_renderer_wet_beads_metric, true, "NativeXRenderer",
                    "D477: D217's beads and runs on the weapon and the vehicles in metres (a 1.4 cm cell on every part "
                    "and model, by D470's bake, D474's sizes), the runs down the world's way down, more and faster as "
                    "it rains harder, their places varied. Off: D217's in the textures' own UVs. (D470's model, when "
                    "on, takes its place)");
REXCVAR_DEFINE_BOOL(native_x_renderer_wet_surface_model, false, "NativeXRenderer",
                    "D470: the held weapon's and the vehicles' wetness the walls' beads and runs (D453, D436) in the "
                    "mesh's own space: beads on what faces up or sideways, runs down the world's way down across the "
                    "mesh, the hands wet only (frost, dust and settling snow to plug in as layers later). Off: D458's "
                    "plain wet weapon and D217's vehicles");
REXCVAR_DEFINE_BOOL(native_x_renderer_lens_sparse, true, "NativeXRenderer",
                    "D458: the rain's drops on the lens few and larger (the drops' texture at twice the size, at most a "
                    "fifth of its drops at once), not an even field of small beads; refraction only inside a drop. "
                    "Off: D451's");
REXCVAR_DEFINE_BOOL(native_x_renderer_lens_frost_layer, true, "NativeXRenderer",
                    "D455: the lens's frost a frosted layer over the screen's edges (white crystals lit by the view, a "
                    "little softening, nothing bent or rippled), only in heavy snow and more in wind, the middle clear. "
                    "Off: D452's (the view bent by the frost, from light snow on)");
REXCVAR_DEFINE_BOOL(native_x_renderer_window_rain, true, "NativeXRenderer",
                    "D453: rain's beads on wet walls, windows and the sides of things (the CC0 drops' texture on each "
                    "face's plane, forming and drying one by one, darker below and catching the light above), as rain "
                    "falls on them, within 30 m. Off: as D436");
REXCVAR_DEFINE_BOOL(native_x_renderer_physical_sky, true, "NativeXRenderer",
                    "The sky's colours from the air's own scattering of the sun's light, and the clouds', fog's and "
                    "sea's from it (D277); off: the painted sky");
REXCVAR_DEFINE_BOOL(native_x_renderer_cloud_buffet, true, "NativeXRenderer",
                    "Rough air in cloud: in a plane inside a cloud the view is buffeted and the stick nudged (D269)");
REXCVAR_DEFINE_BOOL(native_x_renderer_rain_lens, true, "NativeXRenderer",
                    "Rain on the lens: while you stand in the rain, drops gather on the view and run down it");
REXCVAR_DEFINE_BOOL(native_x_renderer_wetness, true, "NativeXRenderer",
                    "Wetness: what you hold gets wet in the rain and in the sea, with beads of water, and dries again");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_ground_fog, 0.0, "NativeXRenderer",
                      "The ground fog, 0 to 1: a low layer over the sea and the shore in drifting patches");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_ground_fog_height, 0.5, "NativeXRenderer",
                      "How deep the ground fog is, metres (0.2 to 5; 0.5 is shin high)");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_ground_fog_sparse, 0.7, "NativeXRenderer",
                      "How sparse the ground fog is, 0 everywhere to 1 a few small patches");
REXCVAR_DEFINE_BOOL(native_x_renderer_cloud_particles, false, "NativeXRenderer",
                    "Developer: the clouds' mass as particles (their tracers carried by the wind and drawn into a storm; "
                    "the clouds' march reads their count in place of its weather map)");
REXCVAR_DEFINE_BOOL(native_x_renderer_fog_push, true, "NativeXRenderer",
                    "The ground fog is pushed about by what moves through it, by blasts, shots, the wind and the rain, "
                    "and comes back");
REXCVAR_DEFINE_BOOL(native_x_renderer_world_own, false, "NativeXRenderer",
                    "Developer: the player's own time, weather and fog settings even in a match whose server keeps them");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_sun_azimuth, -1.0, "NativeXRenderer",
                      "Where the sky's sun stands at noon, degrees around the world's up axis; under 0: from the game's "
                      "own sun, so that the sky's sun stands where the game's shadows say at their hour");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_sky_exposure, 3.0, "NativeXRenderer",
                      "The sky's brightness in the view's own light units");
REXCVAR_DEFINE_BOOL(native_x_renderer_sky_light, true, "NativeXRenderer",
                    "With the renderer's own sky, the game's daylight on the ground follows its time of day");
REXCVAR_DEFINE_BOOL(native_x_renderer_sky_sun_moves, true, "NativeXRenderer",
                    "With the sky's light on the ground, the light's direction and the game's shadows turn with the "
                    "sky's sun and moon");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_night_rooms, 1.0, "NativeXRenderer",
                      "D222: how much of the night's light in the buildings' rooms (NightRooms) is drawn, 0 none to 2 "
                      "twice the tuned lift");
REXCVAR_DEFINE_BOOL(native_x_renderer_night_rooms_debug, false, "NativeXRenderer",
                    "Developer: D222's rooms tinted green where their light is drawn, red where a wall's outside face "
                    "is left out");
REXCVAR_DEFINE_INT32(native_x_renderer_sky_debug, 0, "NativeXRenderer",
                     "Developer: 1 paints the pixels the sky takes in one flat colour; 4 the fog's distances in "
                     "bands, 5 its heights over the sea; 7 to 10 the sea's reflection (D204)");
REXCVAR_DEFINE_INT32(native_x_renderer_msaa, 1, "NativeXRenderer",
                     "Multisampling of the game's view (its targets of the output's size): 1 (none), 2 or 4 samples");
REXCVAR_DEFINE_BOOL(native_x_renderer, false, "NativeXRenderer",
                    "Draw the game with NativeXRenderer instead of the SDK's Xenos emulation (read at startup). Off "
                    "in the library; a game that is ready turns it on in its own configuration (POTCAWE: D56). "
                    "If it cannot start, the Xenos path draws");
REXCVAR_DEFINE_STRING(native_x_renderer_antialiasing, "smaa", "NativeXRenderer",
                      "Antialiasing (taken at once when it changes, D804): smaa or fxaa on the finished scene, before "
                      "the HUD (needs the "
                      "game's profile to name the scene's resolve); dlaa, NVIDIA DLSS at the render resolution before "
                      "the game's post-processing (needs the game's hooks to mark its views; SMAA where DLSS is not "
                      "available); or off. Experimental, not finished (D53): dlss_quality, dlss_balanced, "
                      "dlss_performance or dlss_ultra_performance, the 3D view drawn at a lower resolution and "
                      "upscaled by DLSS; fsr_native, AMD FSR 3.1 at the render resolution, and fsr_quality, "
                      "fsr_balanced, fsr_performance or fsr_ultra_performance, upscaled by FSR 3.1 (D116)");
REXCVAR_DEFINE_BOOL(native_x_renderer_object_motion, true, "NativeXRenderer",
                    "DLSS (DLAA and the DLSS modes): motion vectors of their own for the objects that move on "
                    "their own, characters and animated props (read at startup); false: the camera's motion only");
REXCVAR_DEFINE_BOOL(native_x_renderer_camera_vote, false, "NativeXRenderer",
                    "DLSS and FSR 3.1: the camera's motion found by a vote of the main view's draws (their "
                    "world-view-projection this frame and the last, D118) instead of the matrix the game's view hook "
                    "gives (read at startup); the log compares the two where the game has the hook");
REXCVAR_DEFINE_STRING(native_x_renderer_views, "", "NativeXRenderer",
                      "DLSS and FSR 3.1: where the main 3D view starts and ends (read at startup): hooks (the game's "
                      "BeginView / EndViewGeometry, D47), auto (found from the draws, up to the profile's "
                      "upscale_resolve_caller, with the camera vote: D119), or empty for the profile's choice");
REXCVAR_DEFINE_BOOL(native_x_renderer_frame_generation, false, "NativeXRenderer",
                    "AMD FSR 3.1 frame generation (read at startup, D123): a frame between each two of the game's, "
                    "presented before the game's. Needs DLSS or FSR 3.1 (their 3D view and motion vectors) and a game "
                    "running at half the display's refresh rate; with V-Sync the two are shown a refresh apart");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_night_glow, 1.0, "NativeXRenderer",
                      "Night's lights (D163): how strongly the effects keep their own light (muzzle flashes, tracers, fire, "
                      "explosions; 0 none)");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_night_lamps, 1.0, "NativeXRenderer",
                      "Night's lights (D163): how strongly the level's lamps light their surroundings and glow (0 none)");
REXCVAR_DEFINE_INT32(native_x_renderer_read_back_frames_in_flight, 1, "NativeXRenderer",
                     "While the game's read backs come (D430's undergrowth masks, one in the last 120 frames): the GPU "
                     "kept at most this many frames behind, instead of 2 (read at startup, D630). The game waits for "
                     "each read back's fence, and the frames queued ahead of it made that wait 1.5 to 2 frames long "
                     "(the ROG Ally's 80 to 110 ms frames). 0: off");
REXCVAR_DEFINE_BOOL(native_x_renderer_read_back_queued, true, "NativeXRenderer",
                    "Hotfix 0.4.8.11: the game's undergrowth masks (D430) read back without the renderer's thread waiting "
                    "for the GPU (false: waiting, as before: a hitch of one to three frames each in a GPU-bound storm)");
REXCVAR_DEFINE_BOOL(native_x_renderer_night_tiles_exact, true, "NativeXRenderer",
                    "Hotfix 0.4.8.11: the night pass gives each light the screen tiles of its sphere's own box, wherever "
                    "the sphere is in front of the eye, and its glow in the air the tiles of its reach's (false: its "
                    "cube's for both, only beyond 1.73 ranges, as before; the picture is the same, the pass slower near "
                    "many lights)");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_xmas_lights, 1.0, "NativeXRenderer",
                      "The Christmas event's tinsel bulbs light their surroundings in their own colours at any hour "
                      "(D539): how strongly (0 none, their glass still glows)");
REXCVAR_DEFINE_INT32(native_x_renderer_sun_rays, 1, "NativeXRenderer",
                     "The sun's rays, and at night the moon's, round what stands before it, trees, buildings, clouds, the "
                     "weapon (D279): 0 off, 1 on (the default since 12 Dec 2026); taken at once");
REXCVAR_DEFINE_BOOL(native_x_renderer_lamp_bloom, true, "NativeXRenderer",
                    "Night's lights (D183): a soft bloom round a lit lamp's glass");
REXCVAR_DEFINE_BOOL(native_x_renderer_sun_flare, true, "NativeXRenderer",
                    "The sun's lens flare (D282): a faint veil, ring and ghosts across the view while the sun's disc "
                    "shows; none behind a cloud, a palm or the weapon");
REXCVAR_DEFINE_BOOL(native_x_renderer_weather_particles, true, "NativeXRenderer",
                    "The weather's GPU particles (WeatherSphere's particle pass, the parity plan): the lightning's bolts "
                    "and, where a level has them, the drips off its roofs");
REXCVAR_DEFINE_BOOL(native_x_renderer_parity_lightning, true, "NativeXRenderer",
                    "The lightning as measured (the parity plan, the user 12 Dec 2026: it replaces the old): its "
                    "strikes, their flash and thunder from WeatherSphere's core strikes, its bolt a particle. Off: the "
                    "old lightning (lightning.rs's slots and the fog pass's bolt)");
REXCVAR_DEFINE_BOOL(native_x_renderer_bolt_cloud_base, true, "NativeXRenderer",
                    "D439: the measured bolt hangs from the clouds' base over the sea, as the sky draws it (on Wake "
                    "Island 465 m, its sea at 215). Off: from the cloud height's number as a height in the world, as "
                    "before (250 m there: a little over the airfield, the bolt mostly in the ground)");
REXCVAR_DEFINE_BOOL(native_x_renderer_particle_rain, true, "NativeXRenderer",
                    "D434: the near rain as GPU particles, streaks in a bubble round the eye that stands in the world (the "
                    "player runs through it), dying on the ground and under cover; it replaces the fog pass's near streaks "
                    "and kick-up (off: those as before)");
REXCVAR_DEFINE_BOOL(native_x_renderer_particle_splashes, true, "NativeXRenderer",
                    "D435: where the particle rain lands, splash crowns, droplets and wet spots, and splashes on the puddles "
                    "(with native_x_renderer_particle_rain)");
REXCVAR_DEFINE_BOOL(native_x_renderer_particle_drips, true, "NativeXRenderer",
                    "D436: drips off the eaves round the eye (a roof's edge in the rain's blocker map), their splashes and "
                    "run-off streams where the water leaves a roof");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_grass, true, "NativeXRenderer",
                    "D428: the grass and the terrain's grass white as the snow builds up where you are, back to green as "
                    "it melts (off: the game's own grass in snow)");
REXCVAR_DEFINE_BOOL(native_x_renderer_smooth_ground, true, "NativeXRenderer",
                    "D442: the wet ground, the puddles and the lying snow from the ground's maps read smoothly (the "
                    "heightmap's facing and hollows by a cubic B-spline, the snow's map and the puddles' noise too; "
                    "the cover under roofs and trees softened over some 45 cm, its edge pushed by noise): no straight "
                    "edges or corners from the maps' texels. Off: as before");
REXCVAR_DEFINE_BOOL(native_x_renderer_splash_dense, true, "NativeXRenderer",
                    "D446: a splash for every raindrop that lands (the streaks' 30000 a second over 25 m, some 15 a "
                    "square metre a second in heavy rain), crowns and droplets out to 20 m, lit white by the sky. Off: "
                    "as D435 and D443 (the impact probes' 600 a second within 10 m)");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_roads_smooth, true, "NativeXRenderer",
                    "D456: the roads under snow read from a smooth blur of the roads' mask (its mips by a B-spline), "
                    "their edge's breakup gentle and at the world's scale: a clean soft band, no wavy or melted "
                    "edges. Off: D450's twelve looks in a turned disc");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_no_lightning, true, "NativeXRenderer",
                    "D457: no lightning in snow: the strikes, the sky's flash and the thunder thin out as what falls "
                    "turns to snow (all up to 15% snow, none from 85%). Off: lightning by the storm alone, as before");
REXCVAR_DEFINE_BOOL(native_x_renderer_reactive_mask, true, "NativeXRenderer",
                    "D825: the temporal upscalers given a reactive mask: where the game's blended draws (smoke, dust, "
                    "fire, explosions, muzzle flashes) changed the view after its opaque draws, they take this frame's "
                    "colour over their history, so those effects do not leave ghosts. FSR 3.1 takes it as its reactive "
                    "mask, DLSS as its bias-current-colour mask (native_x_renderer_dlss_bias_mask). Read every frame");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_reactive_scale, 2.0, "NativeXRenderer",
                      "D825: the reactive mask's value per unit of colour change (the largest channel's, 0 to 1), at "
                      "most 0.9. Read every frame")
    .range(0.0, 16.0);
REXCVAR_DEFINE_BOOL(native_x_renderer_dlss_bias_mask, true, "NativeXRenderer",
                    "D825: DLSS given the reactive mask as its bias-current-colour mask (native_x_renderer_reactive_mask "
                    "on). Read every frame");
REXCVAR_DEFINE_BOOL(native_x_renderer_upscaler_world_depth, true, "NativeXRenderer",
                    "D824: the temporal upscalers (DLSS, FSR 3.1, XeSS, TAA) given the world's depth from before the "
                    "first person weapon's draws cleared the view's: with the view's alone, on foot, the world had no "
                    "depth for them (no parallax in the motion vectors, no moving object's own motion). Off: the "
                    "view's depth as it is (read every frame)");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_reactive_weapon, 1.0, "NativeXRenderer",
                      "D830: nearer than this (metres) the reactive mask is 0: the first-person weapon, whose colour is "
                      "drawn after the opaque end (0: off; read every frame)")
    .range(0.0, 4.0);
REXCVAR_DEFINE_BOOL(native_x_renderer_reactive_after_decals, true, "NativeXRenderer",
                    "D829: the reactive mask's opaque colour kept just before the game's sky dome, after the view's "
                    "decals (tyre tracks): off, at the opaque end as D825 (read every frame)");
REXCVAR_DEFINE_BOOL(native_x_renderer_reactive_before_effects, true, "NativeXRenderer",
                    "D834: the reactive mask is what changed since the frame's first effect draw (the game's particles), "
                    "the sky included, and 0 in a frame without one; off, since the sky dome as D829 (read every frame)");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_reactive_sea, 0.5, "NativeXRenderer",
                      "D837: with a temporal upscaler and the reactive mask, the sea's own value in it (its waves "
                      "move with no motion of their own; 0 none, at most 0.9); needs the sea's reflection (its mask)");
REXCVAR_DEFINE_BOOL(native_x_renderer_reactive_weather, true, "NativeXRenderer",
                    "D835: the weather's particles (the near rain and snow) added to the reactive mask, so the "
                    "upscalers do not fade them into their history; off, as before (read every frame)");
REXCVAR_DEFINE_BOOL(native_x_renderer_motion_blur_world_depth, true, "NativeXRenderer",
                    "D828: the motion blur reads the world's depth from before the first person weapon's draws cleared "
                    "the view's (on foot the world blurred as if at the far plane, and nothing within about 21 m "
                    "blurred). Off: the view's depth as it is (read every frame)");
REXCVAR_DEFINE_BOOL(native_x_renderer_particle_world_depth, true, "NativeXRenderer",
                    "D489: the weather's particles (streaks, drips, crowns, droplets, spots, jets, flakes, the bolt) "
                    "hidden by the world's depth as it was before the first person weapon's draws cleared it: they are "
                    "drawn at the frame's end, when on foot the view's depth held only the weapon, so they showed "
                    "through walls. Off: the view's depth alone");
REXCVAR_DEFINE_BOOL(native_x_renderer_particles_under_weapon, false, "NativeXRenderer",
                    "D506 (no effect seen in its runs: off): no weather particle over the first person weapon and "
                    "arms (the owner: \"Snow particles also look like they might not be rendering on the right "
                    "layer, or are rendering behind things they shouldn't be\"): where the view's depth at the "
                    "frame's end is nearer than the world's (the weapon, within 3 m) none is drawn, as in the "
                    "reference data, whose foreground is drawn over every effect. Off: a flake nearer than the gun's "
                    "own depth is drawn over it");
REXCVAR_DEFINE_BOOL(native_x_renderer_rain_width_measured, true, "NativeXRenderer",
                    "D490: the near rain's streaks at the measured drop's width (4 mm), kept seen at a distance by the "
                    "pixel floor that fades them; not 2.5 times as wide (thick white bars near the eye). Off: 2.5 times");
REXCVAR_DEFINE_BOOL(native_x_renderer_rain_kit_volume, false, "NativeXRenderer",
                    "D491 (to compare; the owner picks): the rain spawned as the kit's rain_fall: its streaks in a 25 m "
                    "cylinder 15 m high from 2 m under the eye, shifted 0.9 x half its radius toward the view, 1.5 to "
                    "2.5 s, 7 m/s +-15%, alpha 0.5, wrapped round it, 30000 a second at full rain; the splashes its "
                    "impact probes': 600 a second at full rain within 10 m (a crown, three droplets and a wet spot "
                    "each). Off: WeatherSphere's box of 22 m, +12 to -5 m, and a crown under every drop within 20 m");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_measured, true, "NativeXRenderer",
                    "D492: the falling snow as measured in the game (captures 33149, 68405, 70857): flakes 1.5 to 3.6 "
                    "cm at their own width, stretched along their way (light 2 to 15 cm, a blizzard 5 to 38); light "
                    "snow 2 m/s at 45 degrees, a blizzard about 6.6 m/s at 22 to 32 (the drift's full speed 6 m/s, the "
                    "fall 1.4 to 3 m/s); alpha 0.26 to 0.19, rising some 2.7 times from 2 m to 25 m; a dense cluster "
                    "round the eye (10 a cubic metre within a few metres), about 1 farther; lit by the fog's colour x "
                    "3.51 and the scene behind raised to 5.5 c^4, no sun. Off: WeatherSphere's");
REXCVAR_DEFINE_BOOL(native_x_renderer_splash_kit, true, "NativeXRenderer",
                    "D488: the rain's impact layers as the kit's impact_splash measures them, apart in space and time: "
                    "the crown 3 to 12 cm, 0.1 to 0.2 s, alpha 0.4 fading over its life, 1 cm up; the droplets their "
                    "own particles, three a landing, thrown up at 1.2 to 2 m/s against 9.81 m/s^2 (some 10 cm out and "
                    "up), 0.75 to 1.8 cm, alpha 0.5 held to 70% of life; the wet spot alpha 0.45, 4 mm up; no puddle "
                    "jet a raindrop (the kit's puddle splash is a body's or a foot's). Off: D454 to D465's");
REXCVAR_DEFINE_BOOL(native_x_renderer_splash_presence, true, "NativeXRenderer",
                    "D465: the rain's crisp splashes a quarter larger, their rim fuller and brighter, so they read on a "
                    "dark wet deck from standing height; the measured lives and the clear body kept. Off: D463's");
REXCVAR_DEFINE_BOOL(native_x_renderer_eave_drips_seen, true, "NativeXRenderer",
                    "D466: the drips off eaves, roof edges, the carrier's deck and its island's ledges seen: found "
                    "within 12 m in twice the looks, starting under the edge, landing on the sea where they fall over "
                    "it, drawn wider and more opaque, lit by the sky. Off: D436's (faint, rarely found)");
REXCVAR_DEFINE_BOOL(native_x_renderer_opening_drips, true, "NativeXRenderer",
                    "D467: drips off the top edges of openings with no overhang over them (glassless or broken windows, "
                    "bunker slits, doorway tops, holes in damaged walls), found in the view's depth within 15 m. Off: "
                    "none");
REXCVAR_DEFINE_BOOL(native_x_renderer_runoff_keep_out, true, "NativeXRenderer",
                    "D475: no run-off on fences, trees, palms and the undergrowth (the profile's surface weather mask's "
                    "alpha): none of the walls' film or beads (D436, D453) and no drips from their edges (D466, D471); "
                    "their wet darkening and gloss as before. Off: as before");
REXCVAR_DEFINE_BOOL(native_x_renderer_opening_runoff, true, "NativeXRenderer",
                    "D467: a little more run-off down a wet wall under such an opening (the fog pass, within 25 m). "
                    "Off: D436's run-off alone");
REXCVAR_DEFINE_BOOL(native_x_renderer_bolt_world, true, "NativeXRenderer",
                    "D472: the lightning's bolt in the world: turned to the eye about its own world axis at each of its "
                    "ends, hidden by the scene at each pixel (its foot in the ground, a hill in front), dimmed by the "
                    "fog by its distance. Off: as before (one side for the whole card, hidden by its top's distance)");
REXCVAR_DEFINE_BOOL(native_x_renderer_particle_clear_unbent, true, "NativeXRenderer",
                    "D487: the clear-water sprites (rain, drips, crowns, droplets, puddle jets) with no bending: no "
                    "sample of the scene's copy, a low body a little darker than the sky, a subtle rim of the sky's "
                    "light and a small glint. Off: D480's bending through the scene's copy");
REXCVAR_DEFINE_BOOL(native_x_renderer_particle_clear_splashes, true, "NativeXRenderer",
                    "D484: the splash crowns (and their own droplets), the eaves' splashes and the puddles' jets drawn as "
                    "clear water as the rain is (D480, with it): the view behind bent through them, a thin rim of the "
                    "sky, a small glint. The wet spots stay a darkening. Off: lit white splashes, as before");
REXCVAR_DEFINE_BOOL(native_x_renderer_crown_upright, true, "NativeXRenderer",
                    "D483: a splash crown stands on the surface it hit: its up the world's up, turned to the eye only "
                    "about it (never along the view's up), mirrored at random, never turned; faded when seen from "
                    "steeply above. Off: a quad facing the eye, as before");
REXCVAR_DEFINE_BOOL(native_x_renderer_wet_unlit_models, true, "NativeXRenderer",
                    "D486: the models the profile lists with no lamps (the landing boat, the planes) known as vehicles: "
                    "the rain's beads on their skin, no puddles on them, none on their controls or in a cockpit by the "
                    "eye. Off: as before, drawn as the world");
REXCVAR_DEFINE_BOOL(native_x_renderer_wet_controls_clear, true, "NativeXRenderer",
                    "D482: no beads or runs on a vehicle's controls (the steering wheel, a stick, the dashboard and "
                    "gauges, a cockpit's inside), chosen by the model's parts the profile lists, never by the eye's "
                    "distance: only the wet's darkening there. Off: beads there too");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_brighter, false, "NativeXRenderer",
                    "D499: full snow cover reads as clean snow under an overcast: lit at least by the sky's light over "
                    "its hemisphere, its cap rising with the sky's light (never glowing at night); the kit's 5 m tiles "
                    "read twice, turned, with no repeating dots; the ground's grain through a thin layer gentler. Off: as D494");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_off_vehicles, true, "NativeXRenderer",
                    "D504: no lying snow on the vehicles (the tanks', jeeps' and landing boat's bodies, marked in the "
                    "surface weather's mask while snow lies): the cover map's 0.5 m texels drew blocky white patches on "
                    "a tank's hull and tracks. Vehicle snow of its own is not built yet. Off: as before");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_even, true, "NativeXRenderer",
                    "D500: full snow cover clean and as bright as its sky: lit by the sky's hemisphere seen through the "
                    "snowfall's veil overhead (a white under an even sky), nothing of the ground's texture under it in its "
                    "light or colour (no dots or blotches); the cover the kit's alone (the hollows and the lee only thicken "
                    "it). Off: as D494 (with D499 if that is on)");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_blowing, false, "NativeXRenderer",
                    "D502: WeatherSphere's blowing snow, clumps streaked sideways within 1.2 m of the ground in a strong "
                    "wind (the owner: \"let's definitely turn off those horizontal particles blowing across the ground "
                    "though. AtmosphereKit's measurements already state those don't exist\"). Off: none, as in the original");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_lit_part, true, "NativeXRenderer",
                    "D510: with the measured snowfall look (D502), each flake also gets the measured shader's lit part "
                    "(base colour 1 lit by the sky's light), so flakes show over the ground, walls and vehicles, not only "
                    "against the sky. Off: D502's emissive terms alone");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_tops_soft, true, "NativeXRenderer",
                    "D508: the snow lying on the tops of what stands (fence rails, sandbag walls, a tank's tracks) found "
                    "softly: the blocker map's four texels round the point blended, its lookup pushed by the world's "
                    "noise, so no white 0.5 m blocks and stairs on the far fences. Off: the nearest texel's top");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_deck_light, true, "NativeXRenderer",
                    "D642: no snow build-up on the aircraft carriers' decks, a light broken speckle of it only (the owner: "
                    "\"keep snow build-up off of the carrier deck, and just give it a light splattering instead\"). Off: "
                    "the build-up there too");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_edges_soft, true, "NativeXRenderer",
                    "D646: the lying snow's edge on a coarse model (a rock's large flat faces) soft and broken: how much a "
                    "face looks up is blended with its neighbours' within 0.45 m. Off: cut along the faces' edges");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_open_above, true, "NativeXRenderer",
                    "D647: snow builds up only on a face with nothing directly over it (the owner: \"any build-up only "
                    "happens on an upward face that doesn't directly have another face or mesh above it\"): what stands "
                    "0.35 to 1.5 m over a model in the blocker map, and on models and by vehicles what the view shows "
                    "from 8 cm to 1 m over it. Off: only what is 0.9 m over it or more");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_steady_tops, true, "NativeXRenderer",
                    "D641: what stands in the snow's blocker map is known by its mesh and place, not its shaders: a muzzle "
                    "flash's or an explosion's light swaps those, and the snow on a carrier's deck or a bridge went with "
                    "every shot. Off: as before");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_no_vehicle_lee, true, "NativeXRenderer",
                    "D507: while it snows the vehicles' bodies (the jeeps', tanks' and landing boat's) are left out of "
                    "the snow's blocker map (the owner: \"The snow particles look like they are drawing behind the "
                    "ground tracks\"): no bare lee of tracked ground behind a parked tank with no flakes falling over "
                    "it, as in the reference data, whose weather occlusion holds the static world only. Off: as "
                    "before");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_look_measured, true, "NativeXRenderer",
                    "D502: the falling snow's look as the reference data draws it (the owner: \"The snow fall particles look "
                    "transparent, bright, and large\"): each flake's "
                    "opacity Snow Sprite Alpha 0.5 x its alpha (0.108 near to 0.292 at 20-30 m) x its soft mask, lit by "
                    "the original's dark Ambient Fog Color x 3.51 (not the rendered fog's grey) plus 5.5 c^4 of the scene "
                    "behind. Off: D492's");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_count_measured, false, "NativeXRenderer",
                    "D511: the falling snow's flakes as many and as long as the reference data draws them (the owner: "
                    "\"Snow still looks see-through transparent and bright\"): its counts on the screen by distance (about "
                    "36 a cubic metre within 4 m, 13 to 15 at 6 to 8 m, 0.4 past 10 m to 30 m), the same count from the "
                    "medium snow up, each flake its width plus 0.020 s of its speed long, and under a pixel wide fainter by "
                    "its share of it (not its square root). Off: D492's two even boxes");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_dust, 0.0, "NativeXRenderer",
                      "D548: the dust in the air, 0 to 1 (set by the match's climate: a dust or sandstorm preset's); "
                      "only the wind fog's and the flakes' fog colour read it yet (the dust's measured reddish against "
                      "the snow's)");
REXCVAR_DEFINE_BOOL(native_x_renderer_wind_fog, false, "NativeXRenderer",
                    "D503: the original's wind fog (Post_Process_Wind_Fog) as its own effect on the ground fog's fluid: "
                    "a view-ray volume within 8 m of the eye of the fluid's billows carried by the wind, its density by "
                    "the weather's largest term, added to the scene before the particles in the original's Ambient Fog "
                    "Color x 1.3; none under cover or in a room. D302's blowing snow gives way to it. Unverified: off for now");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_march, false, "NativeXRenderer",
                    "D501: the lying snow's 3D by the original's shading trick: the view marched through the snow's trail "
                    "field (12 cm deep, interaction 0.8, the original's step formula and an interpolated hit), the "
                    "trodden snow's rough normal and the rims from the field's slope; nothing marched on untouched snow. "
                    "In progress: nothing stamps the field yet but NXR_TRAIL_TEST; off for now");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_shelter_soft, true, "NativeXRenderer",
                    "D498: the snow's shelter map (D495) read softly: its texels blended and looked up through the world's "
                    "noise (no 0.5 m stairs at its edges), and a place it says is under cover now left to the fog pass's "
                    "own look at the cover (no bare square on an airfield's pad). Off: its nearest texel, as D495 had it");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_kit_textures, true, "NativeXRenderer",
                    "D494: the lying snow from AtmosphereKit's CC0 snow textures: the kit's cover edge (its scatter and "
                    "surface noise), its snow normal and wind-swept drifts lighting the snow, the ground's grain through a "
                    "thin layer. Off: the D438 cover as before");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_stuck, true, "NativeXRenderer",
                    "D496: snowflakes stick where they land for a moment (the measured stuck snow: 2.25 to 3.75 cm, grey "
                    "0.8 to 1.0, alpha at most 0.59, 1.5 s), lying flat on what faces up within 10 m. Off: none");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_shelter, true, "NativeXRenderer",
                    "D495: the snow's shelter map: under a roof since destroyed (or a vehicle since moved) the snow builds "
                    "up again from nothing, and a little blows in under cover from the windward side. Off: as before");
REXCVAR_DEFINE_BOOL(native_x_renderer_wet_darken_only_cloth, true, "NativeXRenderer",
                    "D485: the sandbags (the profile's porous, cloth things) only darken when wet: no puddle on their "
                    "flat tops, no sheen, rings, film or beads. Off: as the other surfaces");
REXCVAR_DEFINE_BOOL(native_x_renderer_puddle_ground_only, true, "NativeXRenderer",
                    "D481: puddles (their water, reflection, ripples and the drops' rings) only on the ground, never on "
                    "vehicles: the vehicles' draws (the wet copy's list) marked in the surface weather mask's alpha, "
                    "where no puddle forms. Off: as before");
REXCVAR_DEFINE_BOOL(native_x_renderer_particle_clear_water, true, "NativeXRenderer",
                    "D480: the rain's streaks, the eaves' and openings' drips, the run-off streams and the splashes' "
                    "droplets drawn as clear water: the view behind them bent through each drop, a thin bright rim of "
                    "the sky and a small glint; the drips back to the measured 1.5 sizes wide and fainter. One copy of "
                    "the view a frame while it rains. Off: lit sprites, as before");
REXCVAR_DEFINE_BOOL(native_x_renderer_kit_only, true, "NativeXRenderer",
                    "D479: one implementation per effect at a time: where an AtmosphereKit-based effect draws, the older "
                    "one it replaced does not (the fog pass's older rain rings on the sea under the kit's rings). Off: "
                    "as before");
REXCVAR_DEFINE_BOOL(native_x_renderer_sprite_cells, true, "NativeXRenderer",
                    "D478: each weather sprite samples only its own cell of its sheet (half a texel in, its mip held "
                    "to 8 texels a cell), and a wet spot only darkens (not mixed to the fog's grey). Off: as before");
REXCVAR_DEFINE_BOOL(native_x_renderer_eave_edge, true, "NativeXRenderer",
                    "D476: with D471, an eave's drip from the edge the view shows (searched across the blocker map's "
                    "texel along the step's way out), 5 cm out past it in the open air, under its lip: never over the "
                    "top it drips from. Off: D471's lip under the texel's edge");
REXCVAR_DEFINE_BOOL(native_x_renderer_eave_lips, true, "NativeXRenderer",
                    "D471: an eave's drips from its lip, the lowest edge of what juts out with open air under it, as "
                    "the view shows it; none off a tall side (its water is the walls' film). Off: from the top of any "
                    "edge the blocker map finds");
REXCVAR_DEFINE_BOOL(native_x_renderer_particle_streaks_projected, true, "NativeXRenderer",
                    "D469: the rain's, the drips' and the droplets' streaks drawn between their two ends as the view "
                    "shows them, a round drop when seen end on (looking down on falling water). Off: a quad along the "
                    "velocity in the world");
REXCVAR_DEFINE_BOOL(native_x_renderer_particle_depth_hits, true, "NativeXRenderer",
                    "D468: the rain's drops and the snow's flakes near the eye (30 m) end where they cross what the view "
                    "shows (roofs, walls, vehicles, trunks, poles), the drips where they fall into a sill or a deck; the "
                    "blocker map still covers what is off the view. Off: the blocker map alone");
REXCVAR_DEFINE_BOOL(native_x_renderer_splash_soft, true, "NativeXRenderer",
                    "D463: the splashes at the measured pace and opacity (crowns 0.1 to 0.2 s, droplets 0.12 to 0.16 s, "
                    "alpha 0.26 to 0.55), soft water, not sparks. Off: D454's quicker ones");
REXCVAR_DEFINE_BOOL(native_x_renderer_splash_one_event, true, "NativeXRenderer",
                    "D459: each landing one event: the crown throws its own two to four droplets round it, at its "
                    "foot and moment, at its scale. Off: the droplets from their own emitter, in their own places");
REXCVAR_DEFINE_BOOL(native_x_renderer_splash_crisp, true, "NativeXRenderer",
                    "D454: rain splashes as clear water, small and crisp: crowns and droplets 0.4 of their measured "
                    "size (1.2 to 4.8 cm, 3 to 7 mm) for about 0.1 s, the droplets thin streaks a few cm up and back "
                    "within 8 m, puddle splashes 1.5 to 3.5 cm, "
                    "see-through with a light-catching rim, lit by the scene (dim at night). Off: D446's soft 3 to 19 "
                    "cm crowns and 1 to 2 cm droplets");
REXCVAR_DEFINE_BOOL(native_x_renderer_soft_cover, true, "NativeXRenderer",
                    "D445: the cover's edges soft by tens of centimetres: a wall's wetness from the air in front of it "
                    "along the face (no rectangles on walls), the snow's sheltered strips by fences and under roofs "
                    "uneven and some 30 to 60 cm wide. Off: as D442");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_grass_neutral, true, "NativeXRenderer",
                    "D447: the game's own green on the white grass (the undergrowth's colour map, the terrain's grass "
                    "layer's tint) taken off in step with the snow, so partly white grass is not lime. Off: as D428");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_grass_match, true, "NativeXRenderer",
                    "D448: the white grass no brighter than the lying snow under the same light (at dusk it glowed "
                    "next to it). Off: as D428");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_grass_blades, true, "NativeXRenderer",
                    "D526: D447 and D448 on the white grass's blades however far off (they were taken for the ground "
                    "under them past a few metres, and drew neon lime and brighter than the snow). Off: as D448");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_grass_tint, true, "NativeXRenderer",
                    "D533: the grass drawn white takes the game's own tint (the undergrowth's colour map, lime) toward "
                    "snow white (D428's albedo) in its own draw as the snow builds up, so it is white, not white times "
                    "lime. Off: as D527");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_grass_lift, true, "NativeXRenderer",
                    "D534: D448 two ways: the white grass darker than the lying snow under the same light lifted toward "
                    "it, what is brighter held at it, the texture's light and shade kept. Off: as D448 (only eased "
                    "down)");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_undergrowth_white, true, "NativeXRenderer",
                    "D542: the undergrowth's atlas of grass tufts, weeds and ferns (UG_Set_01) drawn white as the grass "
                    "(D428, with D533's tint swap) while it snows (the owner: \"Grass looks neon green, not painted "
                    "white\", \"Yes, grass next\"): with D449's dusting on it was a foliage plant, so the close tufts "
                    "kept their own tan beside the white snow. Off: as D449 (dusted, not white)");
REXCVAR_DEFINE_BOOL(native_x_renderer_christmas_snow_bursts, false, "NativeXRenderer",
                    "D667: the Christmas event's explosions, smoke, dust and muzzle flashes white as snow (D419). Off (the "
                    "owner: \"just keep the explosions and muzzle effects normal\"): the game's own");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_in_world, true, "NativeXRenderer",
                    "D668: the lying snow held by the world, not by what the view shows (the owner: \"The snow should "
                    "exist in-world, not as a screen-space effect, which makes carrier decks and road paths glitch in "
                    "and out\"): the roads from a map of the level seen from above, and what it lies on from a blocker "
                    "map that keeps what is out of view. Off: as before");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_grass_speckle, true, "NativeXRenderer",
                    "D669: the grass in its own colour, speckled with snow as the palms are (the owner: \"Let's undo the "
                    "solid white boxing and instead just speckle the grass with snow the same way we did the palm "
                    "trees\"). Off: drawn white (D428, D533, D542)");
REXCVAR_DEFINE_BOOL(native_x_renderer_christmas_storm, true, "NativeXRenderer",
                    "D545: the Christmas event's weather the host's dynamic storm (the blizzard wandering Storm - Light "
                    "to Medium by default; the owner: \"Christmas event snow weather have dynamic storm enabled "
                    "following our new dynamic storm rules\"), the hour, cold and lying snow still the event's. Off, or a "
                    "host sending no falling snow: the event's own overcast (cover 0.75, weather 0.3)");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_ground_haze_white, false, "NativeXRenderer",
                    "D543 (a variant; the owner: \"for D535, if we whitened it instead of grey, would the scene look "
                    "brighter?\"): D535's yellow to lime ground under the snow taken toward the lying snow's own lit "
                    "colour (D428's albedo), by the snow's cover there, in place of grey. Off: D535's grey");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_ground_haze, true, "NativeXRenderer",
                    "D535: where the snow lies thin (by rocks, on slopes) the bare ground's yellow to lime (the terrain's "
                    "grass layer drawn white through its colour map) goes grey, no brighter than the lying snow. Off: "
                    "D447's ground test alone (lime on ground facing up)");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_one_look, true, "NativeXRenderer",
                    "D538: the falling snow one look everywhere (the owner: \"snow particles still look different "
                    "against the sky vs in front of terrain and objects\"): with the measured look (D502) each flake "
                    "the measured 1.5 to 4 times the luminance of what is behind it, white, its width plus 0.020 s of its "
                    "speed long, and the fog pass's own flakes left out beside the particles. Off: D502 and D510's terms "
                    "(bright against the sky, faint over the ground), D492's stretch, the fog pass's far flakes");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_flake_measured, true, "NativeXRenderer",
                    "D546: each flake's solid core (D540) the measured 1.33 times the luminance behind it, no floor (the "
                    "owner: \"The snowfall is a little too bright still\", \"use the measured value then\"). Off: "
                    "D540's 1.5 to 4 times, at least the sky's light");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_dense, true, "NativeXRenderer",
                    "D540: with D538, the falling snow as dense as the reference data counts it (D511's counts by "
                    "distance, times native_x_renderer_snow_count_scale) and each flake solid (the owner: \"Yes, match "
                    "density, but the snow particles still look transparent\"): its core opaque, its edge soft, white at "
                    "least as the sky's light makes it; faint only as far as it is under a pixel. Off: D538 alone");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_snow_count_scale, 0.5, "NativeXRenderer",
                      "D540: the share of D511's measured flake counts drawn, every distance band alike (0.5: run xmas_snowdense, the view's gain +2.2 to +2.9% against the measured +1.5%; 1: +9 to +20%)");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_to_ground, true, "NativeXRenderer",
                    "D541: with D540, the falling snow's boxes reach down to the ground under the eye (the owner: "
                    "\"Yes, extend it\"), not 3 m (near) and 5 m (far) under it, as dense there: from a raised view the "
                    "lower ground and what stands on it had no flakes in front of them. At most each box's own reach "
                    "down (9.6 m near, 30 m far: past those no flake is drawn). Off: D540's boxes");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_ground_own, true, "NativeXRenderer",
                    "D536: the terrain's grass layers keep their own texture in snow (not D428's white copy): the "
                    "terrain multiplies them by its colour map (lime), so the white glowed yellow wherever the lying "
                    "snow was thin. The lying snow alone whitens the ground. Off: as D428 (white)");
REXCVAR_DEFINE_BOOL(native_x_renderer_surface_mask_near, true, "NativeXRenderer",
                    "D527: the surface weather's mask drawn where its draws are at or a hair nearer than the scene's "
                    "depth (8 of its least steps), not equal alone: far off the grass's and foliage's edges were "
                    "missed and kept the game's lime. Off: equal, as D447");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_foliage, true, "NativeXRenderer",
                    "D449: snow on the upper parts of foliage: a speckled dusting on the leaves and fronds that face up "
                    "(palms, bushes, ferns, grass), growing and melting with the lying snow; the ferns and bushes no "
                    "longer drawn all white. Off: as D428");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_roads, true, "NativeXRenderer",
                    "D450: roads under snow: mostly clear (a thin broken dusting, slush, wet), a band of dirty pushed "
                    "snow along both edges, then white snow. Off: snow over the roads as over the ground");
REXCVAR_DEFINE_BOOL(native_x_renderer_rain_rings, true, "NativeXRenderer",
                    "D435: the rain's rings on wet ground that faces up, out of the puddles too (AtmosphereKit's "
                    "wet_overlay, the CC0 ripple flipbook; the fog pass)");
REXCVAR_DEFINE_BOOL(native_x_renderer_particle_sleet, true, "NativeXRenderer",
                    "D437: sleet (AtmosphereKit's sleet_fall) as GPU particles in the rain's bubble, where what falls is "
                    "part rain and part snow");
REXCVAR_DEFINE_BOOL(native_x_renderer_wall_runoff, true, "NativeXRenderer",
                    "D436: wet walls and steep surfaces streaked by water running down them (the fog pass)");
REXCVAR_DEFINE_BOOL(native_x_renderer_particle_snow, true, "NativeXRenderer",
                    "D437: the near snow as GPU particles, near and far flakes in a bubble round the eye that stands in the "
                    "world and snow blown along the ground in a strong wind; it replaces the fog pass's near flakes (off: "
                    "those as before)");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_buildup, true, "NativeXRenderer",
                    "D438: the snow building up on the ground, roofs and what stands there while it snows, on smooth "
                    "facings (the heightmap's, the blocker map's), soft-edged, with frost at its edges, melting to wet "
                    "after (off: the lying snow as before)");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_particle_quality, 1.0, "NativeXRenderer",
                    "D434 to D437: the weather particles' counts and rates (1 as measured; 0.2, 0.3, 0.6 lower qualities)");
REXCVAR_DEFINE_BOOL(native_x_renderer_lens_flare, true, "NativeXRenderer",
                    "Night's lights (D183): a subtle lens flare, halo and haze from the brightest lamps in view");
REXCVAR_DEFINE_BOOL(native_x_renderer_cloud_checkerboard, false, "NativeXRenderer",
                    "The sky's clouds: half their texels marched each frame, the rest filled in from their neighbours "
                    "and the last frames (about half the clouds' cost; a little softer in motion)");
REXCVAR_DEFINE_BOOL(native_x_renderer_gpu_sections, false, "NativeXRenderer",
                    "The GPU time of the renderer's own passes (sky, fog, AO, the night pass, ...), logged every "
                    "600 frames (tests: a few duration queries a frame)");
// perf-0486 (30 Nov 2026): Settings > Diagnostics > Rendering turns the section timers on for every player at Normal;
// about 27 duration queries a frame. Timing one frame in N gives the same averages.
REXCVAR_DEFINE_INT32(native_x_renderer_gpu_sections_every, 1, "NativeXRenderer",
                     "The GPU section times taken in one frame of this many (1 to 64; the logged times are per frame)");
REXCVAR_DEFINE_BOOL(native_x_renderer_night_lamp_visibility_pass, true, "NativeXRenderer",
                    "Night's lights: each lamp's visibility (for its bloom and lens flare) found once a frame in a small "
                    "pass, not again for every pixel (false: the old per pixel way, for comparisons)");
REXCVAR_DEFINE_INT32(native_x_renderer_night_debug, 0, "NativeXRenderer",
                     "Night (D163), tests: 1 shows each pixel's place in the world (5 m checks), 2 the lights alone");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_hitch_ms, 0.0, "NativeXRenderer",
                      "A frame whose interval between presents is above this many ms is logged with what the "
                      "renderer did in it: shaders and pipelines created, draws skipped or waiting for them, texture "
                      "loads, uploads, the wait for the GPU (0: off)");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_pipeline_wait_budget_ms, 2.0, "NativeXRenderer",
                      "D128: draws into offscreen targets older than a few frames wait for their pipelines at most "
                      "this many ms a frame in all, then are skipped (the target keeps its last frame); a new "
                      "target's draws still wait up to 3 s (D101)");
REXCVAR_DEFINE_BOOL(native_x_renderer_pipeline_storage, true, "NativeXRenderer",
                    "Keep the shaders and pipelines used between runs, and prepare them at startup (read at startup)");
REXCVAR_DEFINE_BOOL(native_x_renderer_param_gen_texel_centre, true, "NativeXRenderer",
                    "With the game's profile asking for it (D164): pixel shaders that read their pixel position get the "
                    "host pixel's centre less one guest pixel (read at startup); false: the SDK's floor(position) / "
                    "scale");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_scene_pipeline_wait_ms, 4.0, "NativeXRenderer",
                      "D266: a draw into the game's view whose pipeline is not ready waits for it, at most this many "
                      "ms a frame in all (with D128's), then is skipped as before; 0: skipped at once (before D266)");
REXCVAR_DEFINE_BOOL(native_x_renderer_wait_offscreen_pipelines, true, "NativeXRenderer",
                    "A draw into a target not of the game's output size (post-processing, masks, shadows) waits for "
                    "its shaders and pipeline instead of being skipped (D101); false: skipped, as the scene's draws");
REXCVAR_DEFINE_BOOL(native_x_renderer_fill_screen, true, "NativeXRenderer",
                    "Fill an output that is not 16:9, with a render scale per axis, when the game's hooks widen its "
                    "cameras (read at startup); false: the 16:9 image with bars");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_aspect, 0.0, "NativeXRenderer",
                      "With native_x_renderer_fill_screen, the image's aspect ratio (read at startup, D104): 0 = the "
                      "output's, which it fills; another (2.3889 for 21:9, 3.5556 for 32:9) renders the game at that "
                      "ratio, with bars where the output is narrower or wider");
REXCVAR_DEFINE_STRING(native_x_renderer_hud_layout, "edges", "NativeXRenderer",
                      "With Profile::box_2d_after_composite on a wider output: edges = the HUD's left and right thirds "
                      "at the screen's edges, the rest in the middle; centered = all of it in a 16:9 box in the middle");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_hud_scale, 100.0, "NativeXRenderer",
                      "With Profile::box_2d_after_composite: the HUD's size in percent of the game's (50 to 100), each "
                      "part scaled about the screen's corner, edge or centre it hangs on; read while the game runs");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_minimap_scale, 100.0, "NativeXRenderer",
                      "The HUD's bottom left group (Battlefield 1943's minimap) in percent of the game's size (75, 100 "
                      "or 125), apart from native_x_renderer_hud_scale; read while the game runs");
REXCVAR_DEFINE_BOOL(native_x_renderer_hide_hud, false, "NativeXRenderer",
                    "No HUD over a frame with a 3D view: the draws after the composite are skipped "
                    "(Profile::box_2d_after_composite; menus and frames without a 3D view are drawn as ever). For "
                    "screenshots and the benchmark's free camera (bench_freecam.cpp turns it on)");
REXCVAR_DEFINE_BOOL(native_x_renderer_debug_hud, false, "NativeXRenderer",
                    "Log the 2D layer's draws after the composite every 10 s (Profile::box_2d_after_composite)");
REXCVAR_DEFINE_BOOL(native_x_renderer_raise_priority, false, "NativeXRenderer",
                    "The renderer's thread and the guest GPU's command processor thread one step above normal "
                    "priority (read at startup, D136): the game waits on both, and its own threads spin while they "
                    "wait. Off by default: no gain shown in Battlefield 1943's tests, which were too noisy to tell");
REXCVAR_DEFINE_BOOL(native_x_renderer_thread, true, "NativeXRenderer",
                    "Run the renderer on a thread of its own (read at startup, D71): the game's render thread only "
                    "captures what each D3D call needs, and the renderer's thread draws, through DiligentCore and the "
                    "driver. Off: all of it on the game's render thread, inside its D3D calls");
REXCVAR_DEFINE_BOOL(native_x_renderer_record_thread, true, "NativeXRenderer",
                    "With native_x_renderer_thread: the draws' DiligentCore calls made on a second thread, the "
                    "recorder's, while the renderer's thread prepares the next draws (read at startup)");
REXCVAR_DEFINE_INT32(native_x_renderer_record_thread_cores, 4, "NativeXRenderer",
                     "The recorder's thread (native_x_renderer_record_thread) only with at least this many processor "
                     "cores (read at startup): on fewer it competes with the game's own threads (Battlefield 1943 "
                     "Reborn, 15 Nov 2026, two cores at 90 FPS: 1% low 34 FPS with it, 78 without)");
REXCVAR_DEFINE_BOOL(native_x_renderer_present_with_swaps, false, "NativeXRenderer",
                    "Show each frame when the command processor executes the game's swap for it, as the SDK's "
                    "presenters do, instead of when the game calls Present (read at startup, D86): the game's CPU "
                    "runs a frame ahead, and its delays (Kameo's Bink videos) then do not reach the screen. Needs "
                    "the renderer's own thread (native_x_renderer_thread)");
REXCVAR_DEFINE_STRING(native_x_renderer_scaling, "bilinear", "NativeXRenderer",
                      "How the image is scaled into the window when the internal resolution is lower (read at "
                      "startup, D115): bilinear; fsr, AMD FidelityFX Super Resolution 1; nis, NVIDIA Image Scaling");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_sharpness, -1.0, "NativeXRenderer",
                      "Sharpening when presenting, 0 to 1 (read at startup, D115): with bilinear AMD CAS, with fsr "
                      "FSR 1's RCAS, with nis NIS's own; 0 none; negative, the filter's default (bilinear none, fsr "
                      "RCAS at 0.2 stops, nis 0.5)");
REXCVAR_DEFINE_STRING(native_x_renderer_dlss_preset, "", "NativeXRenderer",
                      "D832: DLSS's model for every mode, NGX's render preset letter (J, K: transformer; L, M: "
                      "transformer, lighter, NVIDIA's for Ultra Performance and Performance; E: the older CNN). Empty: "
                      "NGX's default for the mode (K for Quality). Read while the game runs");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_upscaler_mip_bias, -1.0, "NativeXRenderer",
                      "D836: added to the texture mip bias of the view drawn below the output's size for a temporal "
                      "upscaler (log2 of the render over the output size): NVIDIA's DLSS guide and AMD's FSR 3.1 guide "
                      "both give -1.0; 0 as before; read while the game runs");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_upscaler_sharpness, 0.0, "NativeXRenderer",
                      "With AMD FSR 4 or FSR 3.1 as the antialiasing (fsr4_*, fsr_*): AMD's own sharpening pass after "
                      "the upscale, 0 (off) to 1; read while the game runs");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_resolution_scale, 0.0, "NativeXRenderer",
                      "Render scale, host pixels per guest pixel (read at startup). 0: from the screen, the largest "
                      "at which the game's image fits the monitor or the window (at least 1)");
REXCVAR_DEFINE_BOOL(native_x_renderer_check_temporal, true, "NativeXRenderer",
                    "At the start, ask AMD's FSR and Intel's XeSS libraries whether this GPU runs them, for a menu's "
                    "temporal upscaler choices (TemporalSupport). Off: neither library is loaded, and none is "
                    "reported (a game that offers no temporal upscaler: D171)");
REXCVAR_DEFINE_BOOL(native_x_renderer_check_nis, false, "NativeXRenderer",
                    "Ask the GPU at startup whether NVIDIA Image Scaling runs on it when another scaling is chosen "
                    "(D158): the answer for the game's menus (NisSupport), which offer NIS only where it runs");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_upscale_ratio, 0.0, "NativeXRenderer",
                      "With the render scale from the screen (native_x_renderer_resolution_scale 0): that scale "
                      "divided by this, at least 1, for a spatial upscaler to bring up to the screen (read at startup, "
                      "D157): AMD's 1.5 Quality, 1.7 Balanced, 2 Performance. Under 1 draws larger than the screen "
                      "(0.667: one and a half times, supersampling). 0 or 1: the screen's own");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_shadow_scale, 0.0, "NativeXRenderer",
                      "The shadow maps' scale, host pixels per guest pixel on both axes (read at startup, D92): the "
                      "depth passes with no color target that are not of the game's output size are drawn at least "
                      "at this scale (2: twice the game's resolution, 4: four times). 0, or below the render scale: "
                      "the render scale, as everything else");
REXCVAR_DEFINE_INT32(native_x_renderer_resolved_memory_mb, 384, "NativeXRenderer",
                     "Resolved textures unused for a minute that still hold the game's resolve are kept while all the "
                     "resolved textures take at most this many MB, as the console's memory keeps a resolve until "
                     "something writes there; above it the least recently used are freed (D96). 0: freed after a "
                     "minute unused, as before D96");
REXCVAR_DEFINE_INT32(native_x_renderer_upload_ahead, 256, "NativeXRenderer",
                     "Uploads ahead (D98): the vertex and index data of up to this many draws queued behind a draw are "
                     "uploaded with its own, up to the frame's end, so that their copies end the render pass once; 0: "
                     "each draw uploads its own");

namespace native_x_renderer::renderer {
namespace {

using namespace internal;
using namespace Diligent;

// D832: native_x_renderer_dlss_preset's letter as NGX's render preset (NVSDK_NGX_DLSS_Hint_Render_Preset: E 5, F 6, J 10
// to M 13); anything else 0, NGX's default for the mode. (G to I, N and O revert to the default in NGX: left out.)
uint32_t DlssPreset() {
  const std::string v = REXCVAR_GET(native_x_renderer_dlss_preset);
  if (v.size() != 1) return 0;
  const char c = char(std::toupper(static_cast<unsigned char>(v[0])));
  return c == 'E' || c == 'F' || (c >= 'J' && c <= 'M') ? uint32_t(c - 'A' + 1) : 0;
}

constexpr uint32_t kRbCopyDestInfo = 0x231B;
constexpr uint32_t kRbDepthClear = 0x231D;

const Profile* g_profile = nullptr;
std::unique_ptr<Device> g_device;
// The title detached and the window's swap chain released (OnTitleDetached): the game's calls draw nothing more.
std::atomic<bool> g_window_released{false};
std::atomic<Device*> g_device_for_queries{nullptr};  // QueryVideoMemory, from any thread (set once)
RenderTargets g_targets;
// The order of the writes to host targets: each draw or clear stamps the targets it writes (D95).
uint64_t g_target_writes = 0;
ResolvedTextures g_resolved;
Blitter g_blit;
// The SDK's dialogs over the presented frame (D75). Never destroyed: the runtime's ImGuiDrawer keeps a pointer.
Overlay& g_overlay = *new Overlay;
rex::ui::Window* g_window = nullptr;
DisplayGamma g_gamma;  // the guest's display gamma ramp, applied when presenting (D36)
ScreenComfort g_comfort;  // reduce flashing lights and colour vision, after the gamma ramp (D1201, D1211)
Scaling g_scaling;     // the image scaled into the window by FSR 1 or NIS, and sharpened (D115)
// D158: whether NIS runs on this GPU (-1 not asked, 0 no, 1 yes), and the GPU's name, for the game's menus.
std::atomic<int> g_nis_support{-1};
// 14 Nov 2026 (TekRantGaming: only the upscalers this GPU's vendor supports are offered): which temporal upscalers run
// here, asked at the start (bits: 1 FSR 4, 2 FSR 3.1, 4 XeSS, 8 DLSS; -1 until asked).
std::atomic<int> g_temporal_support{-1};
std::string g_gpu_name;
Antialiasing g_aa;     // on the finished scene (D41)
// 13 Nov 2026: the setting read again once a frame, so Off, FXAA, SMAA and CMAA 2 change while the game runs (not to
// or from DLSS or FSR: those draw the 3D view differently from the start).
std::string g_aa_name;
bool g_aa_live = false;
Night g_night;         // the finished scene as a moonlit night (D162)
// The weapon skin's overlay of this frame, to go over the picture after the night pass (weapon_skin.h).
WeaponSkinBloomInputs g_skin_overlay;
uint64_t g_skin_overlay_frame = ~0ull;
Scope g_scope;         // the picture in picture sniper scope (D168)
bool g_scope_pending = false;  // the scene's copy was made: the scope follows the game's composite (after the night)
bool g_scope_mask_seen = false;  // the scope's pass was drawn in this frame (the research log's)
bool g_scope_watch = false;  // the game reports its view (the picture in picture on, in a match): as of the last present
uint64_t g_scope_unzoomed = 0;  // the game's scoped picture seen without a sniper scope's zoom (the periodic log)
// A sniper scope's zoom (the half angles' tangents, now over the camera's own): the Springfield's 0.22 (run v41scope5);
// a sight's is about 0.6 to 0.8.
constexpr float kScopeZoom = 0.6f;
// NXR_SCOPE_RESEARCH=1: the draws after the scene of one frame with the scope up (its 40th composite; =N: the Nth, from
// 2) and of one without (the 90th after the scope first came down, so one in the match), logged (the research of which
// draws are the game's mask: DrawPath::SetScopeFrame). The 40th is still in the scope's raise, which the game draws
// black (run v41scope12).
int ScopeResearch(bool scoped) {
  static const char* env = std::getenv("NXR_SCOPE_RESEARCH");
  if (!env) return 0;
  static const int at = std::atoi(env) >= 2 ? std::atoi(env) : 40;
  static int scoped_frames = 0, plain_frames = 0;
  if (scoped) return ++scoped_frames == at || scoped_frames == at + 1 ? 2 : 0;
  return scoped_frames > 0 && (++plain_frames == 90 || plain_frames == 91) ? 1 : 0;
}
bool g_scope_research_frame = false;  // this frame's draws are logged: its present is too
bool g_scope_research_present = false;  // the logged frame's present: what it shows
int g_scope_draw_probes = 0;            // the logged frame's draws into the output read back after each
// NXR_SCOPE_RESEARCH: four pixels of a texture read back (ScopeProbe), to see where the scope's pass went.
ITexture* g_scope_probe_texture = nullptr;
void ScopeProbe(const char* when, ITexture* texture);
// D162: the main view's depth (its shader view) kept at the view's end for the night's haze, the view's share of it,
// and the frame it is from.
Diligent::RefCntAutoPtr<Diligent::ITextureView> g_night_depth;
float g_night_depth_uv[2] = {1.0f, 1.0f};
uint64_t g_night_depth_frame = ~0ull;
bool g_night_pending = false;  // the scene's copy was made: the night follows the game's composite
// D162: the world's depth from before the first person weapon (the profile's AO depth copy), and its frame.
Diligent::RefCntAutoPtr<Diligent::ITexture> g_night_world;
Diligent::RefCntAutoPtr<Diligent::ITexture> g_glass_mask;  // D191: the window glass's depth, for its reflection
Diligent::RefCntAutoPtr<Diligent::ITexture> g_sea_mask;  // D190: where the sea is drawn, for its reflection
// D252: the planar reflection, the world drawn again mirrored in the sea (its colour, its depth: 0 where nothing is).
Diligent::RefCntAutoPtr<Diligent::ITexture> g_planar_color, g_planar_depth;
bool g_planar_mode = false;         // Reflections: Planar this frame
uint64_t g_planar_drawn_frame = 0;  // the frame it was last drawn (shown on the frames between)
uint64_t g_night_world_frame = ~0ull;
uint64_t g_reactive_kept_frame = ~0ull;  // D825: the frame the colour at the opaque end was kept in
bool g_lens_after_upscale = false;  // D826: the lens waits for the temporal upscale (UpscaleScene)
float g_night_world_uv[2] = {1.0f, 1.0f};  // the view's share of it
// D163: the effects' layer (the game's half size pass of its emissive particles, copied with its mips), its frame.
Diligent::RefCntAutoPtr<Diligent::ITexture> g_night_glow;
// D179: the effects' layer as it was before the effects were drawn into it (a copy of its whole texture, taken at
// the first draw into it after the game's sky dome's), whose layer it is, and the two views of them at the
// layer's size the difference is made from.
Diligent::RefCntAutoPtr<Diligent::ITexture> g_night_glow_before, g_night_glow_a, g_night_glow_b;
uint64_t g_night_glow_before_frame = ~0ull;
const HostTarget* g_night_glow_before_of = nullptr;
const HostTarget* g_night_glow_dome_into = nullptr;  // the sky dome's draws went into this target, this frame
uint64_t g_night_glow_frame = ~0ull;
uint64_t g_night_glow_frames = 0;  // frames with one since the last log line
// D163: the camera from the terrain's draws (world to clip, the terrain's viewport and NDC transform), its frame, and
// the main view's size on the host (its depth target's pixels).
struct NightCamera {
  float wvp[4][4] = {};
  Diligent::Viewport viewport;
  float ndc_scale[3] = {}, ndc_offset[3] = {};
  float view_width = 0, view_height = 0;
  uint64_t frame = ~0ull;
} g_night_camera;
// D279: the camera of the view whose opaque draws ended last (NoteViewCamera), for the sun's rays: the night's is the
// frame's first terrain view's, which is not always the one the scene's end belongs to. `notes`: how many this frame.
NightCamera g_view_camera;
uint32_t g_view_camera_notes = 0;
// D163: the level's lamps the game gave (NightLamps), and the frame's choice of them.
std::mutex g_night_lamps_mutex;
std::vector<NightLamp> g_night_lamps;
std::atomic<bool> g_night_lamps_present{false};
// D528: the level's lamps' version (NightLamps, under the lock), the render thread's copy, and for each lamp on a
// breakable object the frames its standing part and its base were last drawn at the object, the frames its standing
// part has been missing while its base was drawn, and its light (0 to 1: going out over a quarter of a second, back over
// an eighth).
uint64_t g_night_lamps_version = 0;
std::vector<NightLamp> g_night_lamps_render;
uint64_t g_night_lamps_render_version = 0;
std::vector<uint64_t> g_lamp_intact_seen, g_lamp_base_seen;
std::vector<uint32_t> g_lamp_missing;
std::vector<float> g_lamp_weight;
constexpr uint32_t kLampMissing = 20;
// D163: the models with lamps (NightModels, under the lamps' lock, and its version), the render thread's copy and their
// index counts for the draw path, and this frame's draws of them (index count, world-view-projection).
std::vector<NightModelLamps> g_night_models;
uint64_t g_night_models_version = 0;
// D222: the rooms of the level's buildings (NightRooms, under the lamps' lock, and its version), and the fog pass's
// copy of them. The render thread's: the rooms as last copied, the index counts of their buildings' standing parts
// (sorted, for the draw path), and the frame each room's standing part was last drawn at its building.
std::vector<NightRoom> g_night_rooms;
uint64_t g_night_rooms_version = 0;
std::vector<NightRoom> g_night_rooms_frame;
std::vector<NightRoom> g_night_rooms_render;
uint64_t g_night_rooms_render_version = 0;
std::vector<uint32_t> g_room_intact_counts;
std::vector<float> g_xmas_hut_places;  // D422: the buildings with rooms' places (x y z each, each building once)
std::vector<uint64_t> g_room_seen;
std::vector<float> g_room_weight;  // D222: each room's light coming in or going (0 to 1; in an eighth a frame, out a thirtieth)
// D222: the frames each room's standing part has been missing while its place was in view (kRoomMissing or more: not
// standing; a room not yet seen starts there).
std::vector<uint32_t> g_room_missing;
constexpr uint32_t kRoomMissing = 180;
uint64_t g_room_frame = 0;
uint32_t g_room_matches = 0;  // since the last log line
// NXR_ROOMS_PARTS=1 (tests, 0.4.8.6 rain2): every part drawn at a room's building (index count -> the frame last seen),
// logged every 600 frames for the rooms within 40 m of the eye (ApplyFog).
bool RoomsPartsDiag() {
  static const bool on = [] {
    const char* v = std::getenv("NXR_ROOMS_PARTS");
    return v && *v == '1';
  }();
  return on;
}
std::vector<std::map<uint32_t, uint64_t>> g_room_parts;
void NoteIntactPart(uint32_t index_count, const float* places, uint32_t n) {
  if (RoomsPartsDiag()) {
    if (g_room_parts.size() != g_night_rooms_render.size()) g_room_parts.assign(g_night_rooms_render.size(), {});
    for (size_t i = 0; i < g_night_rooms_render.size(); ++i) {
      const NightRoom& r = g_night_rooms_render[i];
      for (uint32_t k = 0; k < n; ++k) {
        const float dx = places[k * 3] - r.building[0], dy = places[k * 3 + 1] - r.building[1], dz = places[k * 3 + 2] - r.building[2];
        if (dx * dx + dy * dy + dz * dz < 0.75f * 0.75f) g_room_parts[i][index_count] = g_room_frame;
      }
    }
  }
  for (size_t i = 0; i < g_night_rooms_render.size(); ++i) {
    const NightRoom& r = g_night_rooms_render[i];
    if (r.intact[0] != index_count && r.intact[1] != index_count) continue;
    for (uint32_t k = 0; k < n; ++k) {
      const float dx = places[k * 3] - r.building[0], dy = places[k * 3 + 1] - r.building[1], dz = places[k * 3 + 2] - r.building[2];
      if (dx * dx + dy * dy + dz * dz < 0.75f * 0.75f) {
        g_room_seen[i] = g_room_frame;
        ++g_room_matches;
        break;
      }
    }
  }
  // D528: the lamps' standing parts and bases, drawn at their objects.
  for (size_t i = 0; i < g_night_lamps_render.size() && i < g_lamp_intact_seen.size(); ++i) {
    const NightLamp& l = g_night_lamps_render[i];
    const bool intact = l.intact[0] == index_count || l.intact[1] == index_count;
    const bool base = l.base[0] == index_count || l.base[1] == index_count;
    if (!intact && !base) continue;
    for (uint32_t k = 0; k < n; ++k) {
      const float dx = places[k * 3] - l.object[0], dy = places[k * 3 + 1] - l.object[1], dz = places[k * 3 + 2] - l.object[2];
      if (dx * dx + dy * dy + dz * dz < 0.75f * 0.75f) {
        if (intact) g_lamp_intact_seen[i] = g_room_frame;
        if (base) g_lamp_base_seen[i] = g_room_frame;
        break;
      }
    }
  }
}
std::vector<NightModelLamps> g_night_models_render;
std::vector<uint32_t> g_night_model_counts;
std::vector<WetModelClear> g_wet_model_clears;  // D482: with each pair of g_night_model_counts, its controls
uint64_t g_night_models_render_version = 0;
struct NightModelDraw {
  uint32_t index_count;
  Mat4d m;
};
std::vector<NightModelDraw> g_night_model_draws;
std::atomic<bool> g_night_vehicle_seated{false};  // D178: the player sits in a vehicle (NightVehicleSeated)
// D208: the level's middle (SetMapArea), where the hurricane comes to; (0, 0) until a level's points are known.
std::atomic<float> g_map_x{0.0f}, g_map_z{0.0f}, g_map_reach{1200.0f};  // (D213: its reach, 1200 m until known)
std::atomic<bool> g_map_known{false};
// D228: the storm's radar pattern (SetStormPattern, tools/storm_bake.py), kept until the render thread makes its
// texture (a 2D array, a layer a frame, R8).
std::mutex g_storm_pattern_mutex;
std::vector<uint8_t> g_storm_pattern_bytes;
StormPattern g_storm_pattern_meta;  // (its `frames` not kept: the bytes above)
bool g_storm_pattern_new = false;
RefCntAutoPtr<ITexture> g_storm_pattern_texture;
// The pattern's texture, made on the render thread when a new pattern came (null: none yet).
ITexture* StormPatternTexture() {
  std::lock_guard lock(g_storm_pattern_mutex);
  if (g_storm_pattern_new && g_device) {
    g_storm_pattern_new = false;
    const StormPattern& m = g_storm_pattern_meta;
    TextureDesc d;
    d.Name = "NativeXRenderer storm pattern";
    d.Type = RESOURCE_DIM_TEX_2D_ARRAY;
    d.Width = m.width, d.Height = m.height, d.ArraySize = m.count;
    d.Format = TEX_FORMAT_R8_UNORM;
    d.Usage = USAGE_IMMUTABLE;
    d.BindFlags = BIND_SHADER_RESOURCE;
    std::vector<TextureSubResData> layers(m.count);
    for (uint32_t k = 0; k < m.count; ++k)
      layers[k].pData = g_storm_pattern_bytes.data() + size_t(k) * m.width * m.height, layers[k].Stride = m.width;
    TextureData data(layers.data(), m.count);
    g_storm_pattern_texture.Release();
    g_device->device()->CreateTexture(d, &data, &g_storm_pattern_texture);
    REXLOG_INFO("[native_x_renderer] storm pattern (D228): {} frames of {}x{}, the eye {:.1f} px in radius, {:.3f} km a "
                "pixel, {:.1f} minutes apart: {}",
                m.count, m.width, m.height, m.eye_px, m.km_per_px, m.minutes,
                g_storm_pattern_texture ? "made" : "not made");
  }
  return g_storm_pattern_texture;
}
uint64_t g_night_models_placed = 0;  // models placed with their lamps since the last log line
void ReportNightModelDraw(uint32_t index_count, const Mat4d& m) {
  if (g_night_model_draws.size() < 48) g_night_model_draws.push_back({index_count, m});
}
std::vector<NightLight> g_night_frame_lights;
std::vector<NightSprite> g_night_frame_sprites;
// D175: the night's lights at the sky's day and night (16 Nov 2026, TekRantGaming: the night maps gone, the day and night
// cycle of pull request 32 in their place, the lights kept). How dark the cycle's hour is for them: 0 by day, rising as
// the sun nears the horizon, 1 once it is 6 degrees down (set with the outdoor light, read on every draw: no lock).
std::atomic<float> g_cycle_dark{0.0f};
// The night's lights' strength: the cycle's darkness.
float NightLightsAmount() { return g_cycle_dark.load(std::memory_order_relaxed); }
// The night pass runs (its depths, the effects' layer, the lamps' camera): while the cycle is dark enough for them.
bool NightPassOn() { return NightLightsAmount() > 0.01f; }
// D539: the Christmas bulbs' light, at any hour while the event is on.
bool XmasLightsOn() {
  return ChristmasOn() && REXCVAR_GET(native_x_renderer_xmas_lights) > 0.0 && REXCVAR_GET(native_x_renderer_night_lamps) > 0.0;
}
// The night pass's lights run: by night, or for the Christmas bulbs by day too (the lamps' camera, the depths it reads).
// D639: the Christmas event's look as before D639 (its far curtains, the bulbs' lens flare by day): NXR_XMAS_LOOK_OLD=1,
// or BF_XMAS_LOOK_AB=1 by turns of 600 frames (tests).
uint64_t AbPhase();
bool XmasLookOld() {
  static const int mode = [] {
    if (const char* v = std::getenv("NXR_XMAS_LOOK_OLD"); v && *v == '1') return 1;
    if (const char* v = std::getenv("BF_XMAS_LOOK_AB"); v && *v == '1') return 2;
    return 0;
  }();
  return mode == 1 || (mode == 2 && g_device && AbPhase() == 1);
}
bool NightLightsPass() { return NightPassOn() || XmasLightsOn(); }
// D539: how much of their light the level's and the models' lamps give in this frame's pass: all of it, except when the
// pass runs at its full strength for the Christmas bulbs, then the cycle's darkness (0 by day: none).
float g_level_lamps_share = 1.0f;
// D279: the sun's rays are asked for (they need the camera and the world's depth, as the night does).
// (D282: the sun's lens flare is drawn by the same pass, and needs what the rays need.)
bool SunRaysOn() { return REXCVAR_GET(native_x_renderer_sun_rays) > 0 || REXCVAR_GET(native_x_renderer_sun_flare); }

// NXR_AB_OFF=<part>[,<part>...] with NXR_AB_PERIOD=<frames> (default 60; a diagnosis aid, 0.4.8.6 horizon-0486): the
// parts named (ao, gi, over, fog, night) left out in every other period of that many presented frames, so one run
// compares a frame with the part and without it (a frame dump's present number tells which: (present / period) odd is
// without). For faults whose rate changes from match to match.
bool AbOff(const char* part) {
  static const std::pair<std::string, uint64_t> config = [] {
    const char* v = std::getenv("NXR_AB_OFF");
    const char* n = std::getenv("NXR_AB_PERIOD");
    return std::make_pair(std::string(v ? v : ""), uint64_t(n && *n ? std::max(1, std::atoi(n)) : 60));
  }();
  if (config.first.empty() || !g_device) return false;
  const std::string list = "," + config.first + ",";
  if (list.find("," + std::string(part) + ",") == std::string::npos) return false;
  return (g_device->frames_presented() / config.second) % 2 == 1;
}
bool NightLightsWanted();
bool BuildNightCamera(NightFrame& f, float to_u, float to_v, const NightSettings& s);
Gtao g_gtao;           // ambient occlusion at the end of the main view's opaque draws (D132)
bool g_gtao_on = false;
RefCntAutoPtr<ITexture> g_ao_keep_out;  // D432: the keep-out mask (R8, the scene targets' size)
RefCntAutoPtr<ITexture> g_surface_mask;  // D447 to D450: the surface weather's mask (RGBA8, the scene targets' size)
bool SurfaceMaskWanted() {
  return REXCVAR_GET(native_x_renderer_snow_grass_neutral) || REXCVAR_GET(native_x_renderer_snow_grass_match) ||
         REXCVAR_GET(native_x_renderer_snow_foliage) || REXCVAR_GET(native_x_renderer_snow_roads);
}
bool g_gtao_done = false;  // the opaque effects ran in this frame's view
Ssgi g_ssgi;           // global illumination at the same moment, after the AO (D133)
bool g_ssgi_on = false;
XmasBossDraw g_xmas_boss;  // the Christmas boss mode's tree monster and its things (xmas_boss.h)
ChristmasIce g_ice;  // D602: Wake Island Frozen's ice (christmas_ice.h)
GroundDecalPass g_ground_decal;  // a drawing in the ground (ground_decal.h): 1943 Reborn's sand drawing
ChristmasDecorations g_christmas;  // D316: the Christmas event's snowmen and trees (christmas.h)
GroundRings g_ground_rings;  // D322: the rings painted on the ground (ground_rings.h), after the Christmas pieces
bool g_opaque_moment = false;  // the AO's moment exists (the main view found from the draws)
// The ground's height asked at a point (terrain.h: the camera tour's, the turned shadows' pivot, D205), at the AO's
// moment; made at its first use.
TerrainProbe g_terrain_probe;
int g_terrain_probe_state = 0;  // 0 not made, 1 made, -1 could not be
TerrainFrame g_terrain;  // this frame's terrain draws, for it
TerrainFrame g_fog_terrain;  // D231: the last terrain seen (its heightmap kept), for the ground fog's ground
TerrainFrame g_planar_terrain;  // D252: this frame's terrain's depth partitions, for the planar reflection
uint64_t g_planar_terrain_frame = 0;  // D668: the frame it is of
bool g_scene_antialiased = false;  // this frame's scene copy antialiased already (Profile::scene_resolve_once, D94)
Upscaler g_upscaler;   // NVIDIA DLSS (Phase 5, D46)
// Motion blur (motion_blur.h, 0.4.2): made at its first use; the view's camera vote kept for it (the ambient
// occlusion or the upscaler takes it first), and the time of its last frame.
DepthOfField g_dof;
SunRays g_sun_rays;  // D279
WeatherParticles g_weather_particles;  // the parity plan
int g_weather_particles_state = 0;     // 0 not made, 1 made, -1 could not be
// D434, D437: what the weather's particles drew last frame (1 the near rain, 2 the near snow): the fog pass leaves
// its own near streaks and flakes out where they did (kFogPS's flags 2048, 4096).
std::atomic<int> g_weather_drawn{0};
int g_sun_rays_state = 0;  // 0 not made, 1 made, -1 could not be
int g_dof_state = 0;  // 0 not made, 1 made, -1 could not be
// The sky of its own (sky.h): made at its first use; the moment its time began to run.
Sky g_own_sky;
int g_sky_state = 0;  // 0 not made, 1 made, -1 could not be
std::chrono::steady_clock::time_point g_sky_start{};
bool SkyLoaded() {
  if (g_sky_state < 0 || !g_device) return false;
  if (g_sky_state == 0) {
    g_sky_state = g_own_sky.Load(g_device->device()) ? 1 : -1;
    g_sky_start = std::chrono::steady_clock::now();
  }
  return g_sky_state == 1;
}
// NXR_SKY_OFF=1 (a developer's, D229): the renderer's sky off whatever the setting (a server's join turns it on).
bool SkyForcedOff() {
  static const bool off = [] {
    const char* v = std::getenv("NXR_SKY_OFF");
    return v && *v == '1';
  }();
  return off;
}
bool SkyOn() { return REXCVAR_GET(native_x_renderer_sky) && !SkyForcedOff() && SkyLoaded(); }
// The clouds' march passes over the rays the scene hides (sky.cpp's kCloudPS). BF_CLOUD_AB=1 (tests): on and off by
// turns, 600 frames each (a stats line's span), so both ways are timed in one run.
bool AbEveryFrame() {
  static const bool on = [] {
    const char* v = std::getenv("BF_AB_EVERY_FRAME");
    return v && *v == '1';
  }();
  return on;
}
uint64_t AbPhase() {
  if (!g_device) return 0;
  return AbEveryFrame() ? g_device->frames_presented() % 2 : (g_device->frames_presented() / 600) % 2;
}
// native_x_renderer_cloud_checkerboard: half the cloud texels marched each frame (about half the march's GPU time; in
// motion the clouds a little softer for a frame or two). BF_CLOUD_CB_AB=1 (tests): on and off by turns, 600 frames each.
// NXR_CLOUD_OLD=1 (a developer's, D229): the clouds' march held on the old way, before the Night Ops performance
// pass's changes (the shape, the column's depth and the bands' noises for every sample; hidden rays marched).
bool CloudOld() {
  static const bool old = [] {
    const char* v = std::getenv("NXR_CLOUD_OLD");
    return v && *v == '1';
  }();
  return old;
}
// BF_CLOUD_REF_AB=1 (tests, D622): the clouds' march by the reference shader (BF_CLOUD_CHECK_REF) and by this one, by turns.
bool CloudFullNow() {  // BF_CLOUD_VARIANT_AB=1 (tests, D624): the whole clouds' march in AbPhase's other turns
  static const bool ab = [] {
    const char* v = std::getenv("BF_CLOUD_VARIANT_AB");
    return v && *v == '1';
  }();
  return ab && g_device && AbPhase() == 1;
}
bool CloudRefNow() {
  static const bool ab = [] {
    const char* v = std::getenv("BF_CLOUD_REF_AB");
    return v && *v == '1';
  }();
  return ab && g_device && AbPhase() == 1;
}
bool CloudCheckerNow() {
  static const bool ab = [] {
    const char* v = std::getenv("BF_CLOUD_CB_AB");
    return v && *v == '1';
  }();
  if (ab) return g_device && AbPhase() == 0;
  return REXCVAR_GET(native_x_renderer_cloud_checkerboard);
}
// BF_CLOUD_DENSITY_AB=1 (tests): the clouds' shape looked up for every sample (the old way) and only where it may
// show (the new) by turns, 600 frames each.
bool CloudDensityOldNow() {
  if (CloudOld()) return true;
  static const bool ab = [] {
    const char* v = std::getenv("BF_CLOUD_DENSITY_AB");
    return v && *v == '1';
  }();
  return ab && g_device && AbPhase() == 1;
}
// BF_CLOUD_REACH_AB=1 (tests): the clouds' column depth looked up for every sample (the old way) and only where the
// sample can be in the column (the new) by turns (with BF_AB_EVERY_FRAME every frame).
bool CloudReachOldNow() {
  if (CloudOld()) return true;
  static const bool ab = [] {
    const char* v = std::getenv("BF_CLOUD_REACH_AB");
    return v && *v == '1';
  }();
  return ab && g_device && AbPhase() == 1;
}
// BF_CLOUD_BANDS_AB=1 (tests): the clouds' bands' noises worked out for every sample (the old way) or only where there
// are bands (the new) by turns.
bool CloudBandsOldNow() {
  if (CloudOld()) return true;
  static const bool ab = [] {
    const char* v = std::getenv("BF_CLOUD_BANDS_AB");
    return v && *v == '1';
  }();
  return ab && g_device && AbPhase() == 1;
}
bool CloudSkipNow() {
  static const bool ab = [] {
    const char* v = std::getenv("BF_CLOUD_AB");
    return v && *v == '1';
  }();
  if (CloudOld()) return false;
  return !ab || !g_device || AbPhase() == 0;
}
// The fog (sky.h's Fog), with either sky: whether the world now has any (ExecuteDraw keeps it), the camera and the
// settings of this frame's view kept from the end of its opaque draws, and the game's sky dome seen being drawn
// (the fog is laid right after it: the game's water is drawn by then, its smoke and fire are not yet).
bool g_fog_wanted = false;
Sky::Inputs g_fog_in;
bool g_fog_ready = false, g_fog_dome = false;
uint64_t g_fog_ready_frame = ~0ull;  // the frame the fog was made ready in (FogBeforeDepthClear)
bool g_lens_due = false;
// A view that shows no terrain (the camera looks up: "Sky box does this when the camera looks up to the sky ... it
// glitches out", 14 Nov 2026: the game's own sky is not drawn with the renderer's on, and without the terrain's
// camera the renderer's was not either, so the sky was the bare background). The sky is then drawn late, once the
// game's sky dome's draws have come by: the view's direction from the dome's matrix, the rest (the eye's place, the
// view's size) as the last view with terrain had it.
Sky::Inputs g_last_sky_in;
bool g_last_sky_valid = false, g_sky_late = false;
void ApplyLateSky();  // the fog ran in this frame's view: the rain on the lens may follow once
void TrackSkyEye(float eye[3], bool fresh);
// The view's camera for ListenerView (the weather's sounds): its eye, and its matrix's rows to the picture's x and to
// its depth (`a` rows 0 and 2: the right and the forward in the world, scaled).
void NoteListener(const float eye[3], const double a[3][3]) {
  const float right[3] = {float(a[0][0]), float(a[0][1]), float(a[0][2])};
  const float forward[3] = {float(a[2][0]), float(a[2][1]), float(a[2][2])};
  NoteListenerView(eye, right, forward);
}
bool FogOn() { return g_fog_wanted && SkyLoaded(); }
void ApplyFog();
MotionBlur g_motion_blur;
int g_motion_blur_state = 0;  // 0 not made, 1 made, -1 could not be
Mat4d g_blur_vote;
bool g_blur_voted = false;
std::chrono::steady_clock::time_point g_blur_last{};
int MotionBlurTaps() {
  const std::string mode = REXCVAR_GET(native_x_renderer_motion_blur);
  return mode == "low" ? 6 : mode == "medium" ? 10 : mode == "high" ? 16 : 0;
}
// Frame generation (D123): AMD's, and whether it is on; this frame's view inputs, taken at its end and prepared at
// Present, after the 2D layer's motion (D124) is drawn over them; whether the view ended this frame; the 2D layer's
// motion and its vertices' positions (a draw's).
FrameGeneration g_framegen;
bool g_frame_generation = false;
Upscaler::FrameInputs g_frame_inputs;
bool g_frame_inputs_valid = false;
bool g_view_ended = false;
OverlayMotion g_overlay_motion;
std::vector<float> g_overlay_positions;
OcclusionQueries g_queries;  // the guest's occlusion queries (D32)
bool g_queries_on = false;
RenderScale g_scale;  // host pixels per guest pixel (D37), per axis when filling the output (D43)
double g_aspect_factor = 1.0;  // g_scale.x / g_scale.y: how much wider the image is than the game's
bool g_aspect_box = false;     // the draws are a 2D layer kept at the game's aspect ratio (D43)
// Profile::box_2d_after_composite: 0 before the scene's copy, 1 after it (the composite next), 2 after the composite.
int g_hud_phase = 0;
bool g_scene_copied_this_frame = false, g_scene_copied_last_frame = true;
// DLSS or FSR 3.1 (D47, D49, D116): on when native_x_renderer_antialiasing is dlaa, a DLSS mode, fsr_native or an FSR
// mode, and the provider is available. Between BeginView with a matrix and EndViewGeometry the draws into targets of
// the game's output size are the main 3D view's: jittered, and their color and depth targets kept for the upscaler.
// With an upscaling mode those targets are the reduced ones (targets.h), at g_reduced_scale; EndViewGeometry brings
// them to the render scale.
bool g_temporal = false;
bool g_object_motion = false;  // D48, with DLSS or FSR 3.1
bool g_camera_vote = false;    // D118: the camera's reprojection from a vote of the main view's draws
// D119: the main 3D view found from the draws (no view hooks): from its first depth-writing draw of the output size
// with a perspective matrix to the profile's upscale_resolve_caller; then none again until the next Present.
bool g_auto_views = false;
bool g_auto_view_done = false;
// Whether the last frame's view reached the upscale point: only then is this frame's jittered (as King Kong's
// renderer does), so that a 3D scene that never gets there (GH Metallica's loading screen) is not shaken.
bool g_auto_upscaled_last_frame = false;
// The vote's results since the last stats line: applications with a vote, their offers and the top candidate's votes,
// and the difference from the view hook's reprojection where both were there (output pixels).
struct {
  uint32_t applications = 0, voted = 0, compared = 0;
  double offers = 0.0, votes = 0.0, difference = 0.0, max_difference = 0.0;
} g_vote_stats;
bool g_reduced = false;        // D49: the main 3D view at a lower scale
RenderScale g_reduced_scale;
// D121: with the views found from the draws, the view's first draw is known only once drawn, after its targets were
// chosen and cleared: the targets of the output size are the reduced ones from the frame's start when the last
// frame's view reached the upscale point (King Kong Recompiled's way), up to that point; a frame that does not reach
// it has them brought back at Present.
bool g_auto_reduced = false;
// D92: the shadow maps' scale, higher than the render scale when native_x_renderer_shadow_scale asks for it.
RenderScale g_shadow_scale;
bool g_shadow_scaled = false;
bool g_scene_view = false;
std::array<float, 16> g_scene_view_projection{};
bool g_msaa_trace = false;  // one frame's copies and draws logged (now and then)
uint32_t g_msaa_trace_ms = 0, g_msaa_trace_single = 0;  // draws' views since the last logged copy
uint64_t g_msaa_downs = 0, g_msaa_ups = 0;  // host MSAA: the copies between a target's twin and its one-sample texture
HostTarget* g_scene_color = nullptr;
HostTarget* g_scene_depth = nullptr;
GuestSurface g_scene_color_surface;
// The reduced targets drawn or cleared in this view (D49), with their surfaces.
std::vector<std::pair<GuestSurface, HostTarget*>> g_reduced_used;
std::filesystem::path g_cache_root;  // the runtime's cache directory (D42)
std::unique_ptr<DrawPath> g_draw;  // created on the first draw (it needs the tracker's register file)
// Where the sky's sun stands at noon, degrees around the world's up axis: the setting, or under 0 from the game's own
// sun (the direction its shaders get, DrawPath::GameLightDir): the afternoon hour at which the sky's sun is as high
// as the game's (Wake Island's is 35 degrees up: 16:00), and the azimuth that puts it there at that hour, so that
// at that hour the sky, the light and the game's own shadows agree.
float SkyNoonAzimuth() {
  if (SkyDated()) return 0.0f;  // D662: SkyLight::sun_turn then holds the sun's whole azimuth
  const float set = float(REXCVAR_GET(native_x_renderer_sun_azimuth));
  if (set >= 0.0f) return set;
  float dir[3];
  if (g_draw && g_draw->GameLightDir(dir)) {
    const double len = std::sqrt(double(dir[0]) * dir[0] + double(dir[1]) * dir[1] + double(dir[2]) * dir[2]);
    if (len > 1e-3 && dir[1] > 0.0f) {
      const double pi = 3.14159265358979;
      const double up = std::min(std::asin(dir[1] / len) * 180.0 / pi, 70.0);
      const double hour = 6.0 + 12.0 * (1.0 - std::asin(up / 70.0) / pi);
      const double az = std::atan2(double(dir[0]), double(dir[2])) * 180.0 / pi + 15.0 * (hour - 12.0);
      static bool said = false;
      if (!said) {
        said = true;
        REXLOG_INFO("[native_x_renderer] sky: the game's sun is {:.1f} degrees up: the sky's hour for it {:.2f}, its "
                    "noon azimuth {:.1f}", up, hour, std::fmod(az + 720.0, 360.0));
      }
      return float(std::fmod(az + 720.0, 360.0));
    }
  }
  return 135.0f;
}
// The game's own hour: where its sun stands (16:00 until that is known).
double SkyGameHour() {
  float dir[3];
  if (g_draw && g_draw->GameLightDir(dir)) {
    const double len = std::sqrt(double(dir[0]) * dir[0] + double(dir[1]) * dir[1] + double(dir[2]) * dir[2]);
    if (len > 1e-3 && dir[1] > 0.0f) {
      const double pi = 3.14159265358979;
      return 6.0 + 12.0 * (1.0 - std::asin(std::min(std::asin(dir[1] / len) * 180.0 / pi, 70.0) / 70.0) / pi);
    }
  }
  return 16.0;
}
// The world now (the public WorldState with its clocks run on to this moment): a match's server's (SetWorldState),
// or the player's own settings. Without the day and night the hour is the game's own, so that a sky of the
// renderer's own agrees with the game's light.
std::mutex g_world_mutex;
WorldState g_world_set;
std::chrono::steady_clock::time_point g_world_set_at{};
// D221: a new round or level (SnapWorld): until this moment (the steady clock's ticks) the world is taken as set, not
// eased; and a count of the jumps so taken, by which the sky dries what the last round's rain left (Sky::Inputs).
std::atomic<int64_t> g_world_snap_until{0};
std::atomic<uint32_t> g_world_snaps{0};
// D640: a count of the clears of what the weather left on the ground (ClearGroundWeather): each wipes the rain map's
// wetness and lying snow (Sky::Inputs::ground_clears).
std::atomic<uint32_t> g_ground_clears{0};
// D636: the storm of the world as drawn: the match's weather's (storm::Of), none where the weather set has no storm
// (WorldState::storm_none: the Christmas event's own weather), its weather outside kept (what the eye's weather is).
// NXR_XMAS_STORM_OLD=1 (tests): the storm made from the weather as before.
static storm::Storm WorldStorm(const WorldState& w) {
  storm::Storm s = storm::Of(w.storm, w.cloud_seconds, g_map_x.load(std::memory_order_relaxed),
                             g_map_z.load(std::memory_order_relaxed), g_map_reach.load(std::memory_order_relaxed),
                             w.storm_type);
  static const bool old = [] {
    const char* v = std::getenv("NXR_XMAS_STORM_OLD");
    return v && *v == '1';
  }();
  if (w.storm_none && !old) {
    s.on = false, s.gain = 0.0f;
    static std::atomic<bool> said{false};
    if (!said.exchange(true))
      REXLOG_INFO("[native_x_renderer] storm (D636): the weather set has no storm: none made off the map (the weather "
                  "outside it {:.0f}%)", s.outside * 100.0f);
  }
  return s;
}
WorldState World() {
  static const auto start = std::chrono::steady_clock::now();
  static auto last = start;
  static double own_evolve = 0.0, own_hours = 0.0;
  const auto now = std::chrono::steady_clock::now();
  const double dt = std::chrono::duration<double>(now - last).count();
  last = now;
  WorldState w;
  std::chrono::steady_clock::time_point at;
  {
    std::lock_guard lock(g_world_mutex);
    w = g_world_set, at = g_world_set_at;
  }
  if (w.valid && REXCVAR_GET(native_x_renderer_world_own)) w = WorldState{};
  if (w.valid) {
    const double since = std::chrono::duration<double>(now - at).count();
    if (w.day_night && w.day_minutes > 0.0) w.hour += since / (w.day_minutes * 60.0) * 24.0;
    w.cloud_seconds += since;
    w.cloud_evolve += since * w.cloud_rate;
    // The clocks drawn with only ever run forward ("When the lightning strikes, it looks like it reverses the rain and
    // then restarts it", 14 Nov 2026): each answer of the server's sets its clocks anew, a little before or after
    // where this game had run them on to, and a step back played the rain backward and a flash again. They run at
    // up to a fifth faster or slower toward the server's; only when more than five seconds off are they set.
    static double shown_seconds = 0.0, shown_evolve = 0.0;
    static bool shown = false;
    if (!shown || std::abs(w.cloud_seconds - shown_seconds) > 5.0 || std::abs(w.cloud_evolve - shown_evolve) > 5.0) {
      static const bool trace = [] {  // NXR_RAIN_TRACE=1 (tests, sky.cpp TraceRain): each time the clocks are set
        const char* v = std::getenv("NXR_RAIN_TRACE");
        return v && *v == '1';
      }();
      if (trace && shown)
        REXLOG_INFO("[native_x_renderer] rain trace: the world's clocks set anew: the drift clock {:+.3f} s, the "
                    "forming clock {:+.3f} (weather {:.2f}, rate {:.2f})", w.cloud_seconds - shown_seconds,
                    w.cloud_evolve - shown_evolve, w.weather, w.cloud_rate);
      shown = true, shown_seconds = w.cloud_seconds, shown_evolve = w.cloud_evolve;
    } else {
      shown_seconds += dt * (1.0 + std::clamp((w.cloud_seconds - shown_seconds) * 0.5, -0.2, 0.2));
      shown_evolve += dt * w.cloud_rate * storm::RateFactor(w.weather) *  // (D213: the host's rate under the storm)
                      (1.0 + std::clamp((w.cloud_evolve - shown_evolve) * 0.5, -0.2, 0.2));
    }
    w.cloud_seconds = shown_seconds, w.cloud_evolve = shown_evolve;
  } else {
    // No server's world: the player's own choice of day and night, and the world as it is by itself (16:00, the
    // time standing still, fair weather). The weather and the clock are the server's to set ("take them out of the
    // graphics settings. Players use what the server sets", 15 Nov 2026): their settings are read only with
    // native_x_renderer_world_own (the tests), so a value saved while they were in the menu does nothing now.
    w = WorldState{};
    w.day_night = REXCVAR_GET(native_x_renderer_day_night);
    const bool own = REXCVAR_GET(native_x_renderer_world_own);
    if (own) {
      w.day_minutes = REXCVAR_GET(native_x_renderer_day_length);
      w.cloud_cover = float(REXCVAR_GET(native_x_renderer_cloud_cover));
      w.cloud_rate = float(std::clamp(REXCVAR_GET(native_x_renderer_cloud_rate), 0.0, 4.0));
      w.weather = float(REXCVAR_GET(native_x_renderer_weather));
      w.fog = float(REXCVAR_GET(native_x_renderer_fog));
      w.ground_fog = float(REXCVAR_GET(native_x_renderer_ground_fog));
      w.ground_fog_height = float(REXCVAR_GET(native_x_renderer_ground_fog_height));  // D231
      w.ground_fog_sparse = float(REXCVAR_GET(native_x_renderer_ground_fog_sparse));
      w.wind = float(REXCVAR_GET(native_x_renderer_wind));
      w.cloud_height = float(REXCVAR_GET(native_x_renderer_cloud_height));
      w.storm_type = REXCVAR_GET(native_x_renderer_storm_type);  // D224
    }
    own_evolve += dt * w.cloud_rate * storm::RateFactor(w.weather);  // D213
    if (w.day_night && w.day_minutes > 0.0) own_hours += dt / (w.day_minutes * 60.0) * 24.0;
    w.hour = (own ? REXCVAR_GET(native_x_renderer_time_of_day) : 16.0) + own_hours;
    w.cloud_seconds = std::chrono::duration<double>(now - start).count();
    w.cloud_evolve = own_evolve;
  }
  ChristmasWorld(w);  // D317: the Christmas event's preset (christmas.h), while it is on
  if (!w.day_night) w.hour = SkyGameHour();
  w.hour = std::fmod(std::fmod(w.hour, 24.0) + 24.0, 24.0);
  // D211: the weather eased to what is set (the user, 19 Nov 2026: "The cloud weather change should happen smoothly,
  // not immediate and jumpy like it currently does"): each of the weather, the cloud cover, the fogs, the wind and the
  // cloud base moves toward its set value with a time constant of 8 s, the shares at most 4% a second (5% the wind,
  // 25 m a second the base): a whole change of the weather takes about 25 s. Taken at once on the first look, when the
  // world's source changes (joining, leaving) and after five seconds without a look. D221: and while a new round or
  // level is coming in (SnapWorld): the last round's storm is not eased away on the next one.
  {
    static std::mutex ease_mutex;
    static bool have = false, was_valid = false;
    static WorldState shown;
    static auto eased_at = now;
    std::lock_guard lock(ease_mutex);
    const double edt = std::chrono::duration<double>(now - eased_at).count();
    eased_at = now;
    const bool snap = now.time_since_epoch().count() < g_world_snap_until.load(std::memory_order_relaxed);
    if (snap && have && w.valid == was_valid &&
        (std::abs(shown.weather - w.weather) > 0.005f || std::abs(shown.cloud_cover - w.cloud_cover) > 0.005f ||
         std::abs(shown.fog - w.fog) > 0.005f || std::abs(shown.ground_fog - w.ground_fog) > 0.005f)) {
      g_world_snaps.fetch_add(1, std::memory_order_relaxed);
      REXLOG_INFO("[native_x_renderer] world (D221): a new round's taken at once: weather {:.0f}% to {:.0f}%, clouds "
                  "{:.0f}% to {:.0f}%, fog {:.0f}% to {:.0f}%",
                  shown.weather * 100.0f, w.weather * 100.0f, shown.cloud_cover * 100.0f, w.cloud_cover * 100.0f,
                  shown.fog * 100.0f, w.fog * 100.0f);
    }
    if (!have || w.valid != was_valid || edt > 5.0 || snap) {
      shown = w, have = true, was_valid = w.valid;
    } else {
      const float k = float(1.0 - std::exp(-std::max(edt, 0.0) / 8.0));
      auto ease = [&](float& s, float target, float most) {
        const float lim = most * float(edt);
        s += std::clamp((target - s) * k, -lim, lim);
      };
      ease(shown.weather, w.weather, 0.04f);
      ease(shown.cloud_cover, w.cloud_cover, 0.04f);
      ease(shown.fog, w.fog, 0.04f);
      ease(shown.ground_fog, w.ground_fog, 0.04f);
      ease(shown.ground_fog_height, w.ground_fog_height, 0.5f);  // D231
      ease(shown.ground_fog_sparse, w.ground_fog_sparse, 0.1f);
      ease(shown.wind, w.wind, 0.05f);
      ease(shown.cloud_height, w.cloud_height, 25.0f);
    }
    w.weather = shown.weather, w.cloud_cover = shown.cloud_cover, w.fog = shown.fog, w.ground_fog = shown.ground_fog;
    w.wind = shown.wind, w.cloud_height = shown.cloud_height, w.ground_fog_height = shown.ground_fog_height;
    w.ground_fog_sparse = shown.ground_fog_sparse;
  }
  // D208: the match's weather is the hurricane's stage (storm.h); the weather here is the storm's where the camera is
  // (the weather outside it while no camera is known yet). The lightning's strikes are told where they may fall.
  w.storm = w.weather;
  {
    const storm::Storm s = WorldStorm(w);
    float eye[3], right[3], forward[3];
    double age = 1e9;
    if (ListenerView(eye, right, forward, &age) && age < 5.0) {
      w.weather = storm::WeatherAt(s, eye[0], eye[2]);
      SetStrikeWorld(s, std::round(eye[0] / 4000.0f) * 4000.0f, std::round(eye[2] / 4000.0f) * 4000.0f);
      static std::atomic<int64_t> said{0};
      const int64_t now_s = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
      if (s.on && now_s - said.load(std::memory_order_relaxed) >= 10) {
        said.store(now_s, std::memory_order_relaxed);
        REXLOG_INFO("[native_x_renderer] storm (D208, D224): the match's weather {:.0f}%, a {} centred at {:.0f}, {:.0f} "
                    "({:.0f} m from the camera; the level's middle {:.0f}, {:.0f}{}), its eye {:.0f} m, its rain shield {:.0f} m, "
                    "strength {:.2f}; the weather here {:.0f}%",
                    w.storm * 100.0f, storm::StormTypeName(s.type), s.cx, s.cz, std::hypot(eye[0] - s.cx, eye[2] - s.cz),
                    g_map_x.load(), g_map_z.load(),
                    g_map_known.load() ? "" : ", not known", s.eye, s.radius, s.gain, w.weather * 100.0f);
      }
    } else if (s.on) {
      w.weather = s.outside;
    }
  }
  return w;
}

// D229: the storm made of the sky's own clouds (the fluid weather plan's step 3; the user, 20 Nov 2026: "when a storm
// forms, it forms FROM the clouds, pulling them in"). A 2D FluidSim in the storm's own frame (its rain shield 1,000
// units, whatever its size in the world: it grows and moves without the sim starting again), stepped 30 times a second
// while there is a storm and the renderer's sky: the air pulled to the low, driven round it (anticlockwise seen from
// above: +x east, +z north, the game's noon sun on Guadalcanal at +z) and turned by Coriolis, with an updraft at the eye
// once it opens. Its flow map (FluidSim::Clouds) says where that air has carried the sky's clouds from, in two phases
// that start again by turns every `kFlowPeriod` seconds, each faded out before it does, so the clouds coming in are
// pulled round into the storm, their own shapes and cover, never stretched past a phase's span (sky.cpp reads the
// weather map and the shape noise there). Over that, the storm's convection: scattered cells blended by the
// organisation (rising with the stage) into the storm's pattern (Hurricane Michael's radar, D228, turned with its spin;
// its radius to a power so the radar's eye is the storm's and its outer bands fall inside the rain shield), carried by
// the air too. (Sky's storm_c, storm_cloud, storm_conv.) NXR_STORM_FLUID_LOG=1: the particles' state every 10 s.
// D229: with NXR_DEVICE_FAULT=1, the renderer's passes as labelled groups in the command buffers (VK_EXT_debug_utils),
// for AMD's Radeon GPU Detective's crash reports: which pass was in flight when the GPU faulted.
bool FaultLabels() {
  static const bool on = [] {
    const char* v = std::getenv("NXR_DEVICE_FAULT");
    return v && *v == '1';
  }();
  return on;
}
struct StormClouds {
  FluidSim sim;
  bool tried = false, seeded = false, reset = false;
  double owed = 0.0, turn = 0.0, cells = 0.0, pattern_clock = 0.0, flow_clock = 0.0;
  uint64_t steps = 0;
  std::chrono::steady_clock::time_point last{};
  float c[4] = {};
  bool on = false;
};
StormClouds g_storm_clouds;
// D232: the clouds' mass as particles (cloud_mass.h), a developer's first slice.
CloudMass g_cloud_mass;
void CloudMassInputs(Sky::Inputs& in) {
  in.cloud_mass = nullptr, in.cloud_mass_size = 0.0f;
  if (!REXCVAR_GET(native_x_renderer_cloud_particles) || !g_cloud_mass.Ready() || !g_cloud_mass.View()) return;
  in.cloud_mass = g_cloud_mass.View();
  in.cloud_mass_origin[0] = g_cloud_mass.origin()[0], in.cloud_mass_origin[1] = g_cloud_mass.origin()[1];
  in.cloud_mass_size = CloudMass::kSize;
}
void StepCloudMass(IDeviceContext* context);
void WakeInputs(Sky::Inputs& in);  // D234
ITexture* StormPatternTexture();
void StepStormClouds(IDeviceContext* context) {
  StormClouds& sc = g_storm_clouds;
  const WorldState w = World();
  const storm::Storm s = WorldStorm(w);
  sc.on = s.on && SkyOn() && REXCVAR_GET(native_x_renderer_fluid_storm);
  if (!sc.on) {
    sc.c[0] = 0.0f;
    sc.seeded = false;  // the next storm starts afresh
    return;
  }
  if (!sc.tried) {
    sc.tried = true;
    FluidSim::Config config;
    config.particles = 16384;
    config.tracers = 64;  // (none emitted: the cloud field is the storm's clouds)
    config.spacing = 18.0f;
    for (int k : {0, 2}) {
      config.domain_min[k] = config.splat_min[k] = -1400.0f;
      config.domain_max[k] = 1400.0f;
      config.splat_size[k] = 2800.0f;
    }
    config.splat_dims[0] = config.splat_dims[2] = 4;
    config.cloud_dims[0] = config.cloud_dims[1] = 256;
    config.grid_dims[0] = config.grid_dims[1] = 128;
    sc.sim.Initialize(g_device->device(), config, "storm");
  }
  if (!sc.sim.Ready()) {
    sc.c[0] = 0.0f;
    return;
  }
  // The sky's weather map and where it is (as the clouds were last drawn): none yet, nothing to carry.
  ITextureView* weather = nullptr;
  float drift[2] = {}, scale = 1.0f;
  if (!g_own_sky.CloudMap(&weather, drift, &scale)) {
    sc.c[0] = 0.0f;
    return;
  }
  const auto now = std::chrono::steady_clock::now();
  if (!sc.seeded) {
    const float centre[3] = {};
    sc.sim.Seed(context, centre, 0.0f);
    sc.seeded = true, sc.reset = true, sc.owed = 1.0 / 30.0, sc.last = now, sc.flow_clock = 0.0;
  }
  // At most three steps owed (as the ground fog's): after a hitch the storm drops the time rather than catching up
  // with up to 15 steps in one frame and making the hitch longer.
  sc.owed = std::min(sc.owed + std::chrono::duration<double>(now - sc.last).count(), 3.0 / 60.0);
  sc.last = now;
  const bool hurricane = s.type == storm::kHurricane;
  const float stage = storm::Smooth(0.25f, 1.0f, w.storm);
  const float eye_open = hurricane ? storm::Smooth(0.65f, 0.9f, stage) : 0.0f;
  FluidSim::Forces f;
  f.pull = 0.25f, f.reach = 1500.0f, f.drag = 0.1f;
  f.swirl = hurricane ? 0.9f * std::pow(stage, 1.5f) : 0.15f;  // (a terminal speed of swirl / drag at the edge, more within)
  f.coriolis = hurricane ? 0.002f * stage : 0.0005f;
  f.vorticity = 1.5f, f.viscosity = 0.03f;
  f.sink = hurricane ? 1000.0f * (s.eye / std::max(s.radius, 1.0f)) * 0.8f * eye_open : 0.0f, f.source = 1350.0f;
  f.tracer_life = 120.0f, f.splat_weight = 0.35f;
  f.pattern_radius = 1000.0f;
  static const float flow_speed = [] {  // (NXR_STORM_FLOW_SPEED: a developer's, for tuning)
    const char* v = std::getenv("NXR_STORM_FLOW_SPEED");
    return v && *v ? float(std::atof(v)) : 1.0f;
  }();
  f.flow_speed = flow_speed;
  // The weather map it carries: the domain's unit the shield's 1/1000 in the world, the sky's units the world's over
  // its scale (sky.cpp kCloudShared's weather_scale 40,000).
  sc.sim.SetCloudSource(weather);
  {  // D234: the storm's cloud grows out of the sky's own (their shape volume, their cover)
    ITextureView* shape = nullptr;
    float coverage = 0.5f, evolve = 0.0f;
    if (g_own_sky.CloudShape(&shape, &coverage, &evolve)) {
      sc.sim.SetCloudShape(shape);
      f.cloud_coverage = coverage, f.shape_y = evolve;
    } else {
      sc.sim.SetCloudShape(nullptr);
    }
    f.eye = 1000.0f * s.eye / std::max(s.radius, 1.0f), f.eye_open = eye_open;
  }
  const float sky_scale = std::max(scale, 1e-3f);
  f.cloud_origin[0] = s.cx / sky_scale, f.cloud_origin[1] = s.cz / sky_scale;
  f.cloud_scale = s.radius / 1000.0f / sky_scale;
  f.cloud_drift[0] = drift[0], f.cloud_drift[1] = drift[1];
  f.weather_scale = 40000.0f;
  f.convection = hurricane ? 0.4f + 0.6f * stage : 0.5f + 0.4f * stage;
  f.convection_rate = 1.0f / 12.0f;  // (D234: how fast the clouds grow into the storm's)
  f.organisation = hurricane ? storm::Smooth(0.3f, 0.85f, stage) : 0.12f;
  // The pattern's eye (its radius in its texture, 8.4 of 128 pixels) where the storm's eye is, its edge at the rain
  // shield's: the radius to the power that takes one to the other.
  f.pattern_zoom = hurricane ? 1.0f : 0.5f;
  {
    const float eye = std::clamp(s.eye / std::max(s.radius, 1.0f), 0.05f, 0.5f);
    f.pattern_power = hurricane ? std::clamp(std::log(8.4f / 128.0f) / std::log(eye), 1.0f, 3.0f) : 1.0f;
  }
  constexpr float kStep = 1.0f / 60.0f;  // (60 Hz: the user, 21 Nov 2026: "The simulation should be stepped at 60 Hz")
  ITexture* pattern = StormPatternTexture();
  sc.sim.SetPattern(pattern ? pattern->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE) : nullptr);
  const uint32_t frames = pattern ? pattern->GetDesc().ArraySize : 1;
  if (FaultLabels()) context->BeginDebugGroup("NativeXRenderer storm fluid"), g_device->FaultMarker(context, 60, true, "storm fluid");
  while (sc.owed >= kStep) {
    sc.owed -= kStep;
    // The pattern turns with the storm (a turn in about 4 minutes at full strength) and its frames play there and back,
    // ten times as fast as the radar's (its 55 minutes in 5.5).
    sc.turn += kStep * (hurricane ? 0.026 * stage : 0.004);
    sc.cells += kStep;
    sc.pattern_clock += kStep * 10.0 / (5.0 * 60.0);
    const double span = std::max(double(frames) - 1.0, 1.0);
    const double pp = std::fmod(sc.pattern_clock, 2.0 * span);
    const double at = pp <= span ? pp : 2.0 * span - pp;
    f.pattern_layer_a = float(std::floor(at));
    f.pattern_layer_b = float(std::min(std::floor(at) + 1.0, span));
    f.pattern_blend = float(at - std::floor(at));
    f.pattern_turn = -float(std::fmod(sc.turn, 6.283185307));
    f.cells_time = float(std::fmod(sc.cells, 10000.0));
    f.cloud_reset = sc.reset;
    sc.reset = false;
    // The flow map's phases: a starts again as its clock turns over, b half a period on.
    constexpr double kFlowPeriod = 90.0;
    const double before = sc.flow_clock / kFlowPeriod;
    sc.flow_clock += kStep;
    const double after = sc.flow_clock / kFlowPeriod;
    f.restart_a = std::floor(after) != std::floor(before);
    f.restart_b = std::floor(after + 0.5) != std::floor(before + 0.5);
    f.share_b = float(std::abs(2.0 * std::fmod(after, 1.0) - 1.0));
    sc.sim.Step(context, kStep, f, nullptr, 0, 0);
    static const bool log_state = [] {
      const char* v = std::getenv("NXR_STORM_FLUID_LOG");
      return v && *v == '1';
    }();
    if (log_state && ++sc.steps % 300 == 0) sc.sim.LogState(context);
  }
  if (FaultLabels()) g_device->FaultMarker(context, 60, false, "storm fluid"), context->EndDebugGroup();
  // Phase a's share: none as it starts again, all half a period on.
  const double phase = std::fmod(sc.flow_clock / 90.0, 1.0);
  const float share_a = float(1.0 - std::abs(2.0 * phase - 1.0));
  sc.c[0] = 1.0f, sc.c[1] = share_a, sc.c[2] = 2.8f, sc.c[3] = eye_open;
}

// D208: the sky's view of the hurricane: the weather outside it and its two vectors for the clouds (storm::kGlsl).
void StormInputs(const WorldState& world, Sky::Inputs& in) {
  const storm::Storm s = WorldStorm(world);
  in.match_weather = world.storm;
  in.world_snaps = g_world_snaps.load(std::memory_order_relaxed);  // D221
  in.ground_clears = g_ground_clears.load(std::memory_order_relaxed);  // D640
  in.weather_outside = s.outside;
  in.storm_a[0] = s.cx, in.storm_a[1] = s.cz, in.storm_a[2] = s.eye, in.storm_a[3] = s.radius;
  in.storm_b[0] = s.gain, in.storm_b[1] = s.spin, in.storm_b[2] = s.on ? 1.0f + float(s.type) : 0.0f;  // (D224: its type)
  // D229: the storm's clouds from the fluid.
  for (int k = 0; k < 4; ++k) in.storm_c[k] = g_storm_clouds.on ? g_storm_clouds.c[k] : 0.0f;
  in.map_area[0] = g_map_x.load(std::memory_order_relaxed), in.map_area[1] = g_map_z.load(std::memory_order_relaxed);
  in.map_area[2] = g_map_reach.load(std::memory_order_relaxed);
  const bool fluid = g_storm_clouds.on && g_storm_clouds.c[0] > 0.5f && g_storm_clouds.sim.Ready();
  in.storm_cloud = fluid ? g_storm_clouds.sim.Clouds() : nullptr;
  in.storm_conv = fluid ? g_storm_clouds.sim.Convection() : nullptr;
  // D211: the volutus (the roll cloud along the storm's gust front) while the storm comes in, gone once it is over the
  // level.
  in.storm_b[3] = storm::Smooth(0.33f, 0.5f, world.storm) * (1.0f - storm::Smooth(0.85f, 0.97f, world.storm));
}

void ScopeProbe(const char* when, ITexture* texture) {
  if (!texture || !g_device) return;
  const TextureDesc& desc = texture->GetDesc();
  TextureDesc staging;
  staging.Name = "NativeXRenderer scope probe";
  staging.Type = RESOURCE_DIM_TEX_2D;
  staging.Width = 1, staging.Height = 1;
  staging.Format = desc.Format;
  staging.Usage = USAGE_STAGING;
  staging.CPUAccessFlags = CPU_ACCESS_READ;
  std::string text;
  // A corner (the game's black ring); on the reticle's level line inside the lens; inside the game's round view but
  // outside the lens, off the lines; inside the lens, off the lines. Each within the texture: a copy from outside it
  // lost the Vulkan device (run v41scope13, the luminance chain's 3 x 3 texture).
  const uint32_t w = desc.Width, h = desc.Height;
  if (!w || !h) return;
  for (auto at : {std::pair<uint32_t, uint32_t>{8, 8}, {w / 2 + h / 5, h / 2}, {w / 2 + h * 38 / 100, h / 2 + h / 10},
                  {w / 2 + h / 10, h / 2 + h / 10}}) {
    at.first = std::min(at.first, w - 1), at.second = std::min(at.second, h - 1);
    RefCntAutoPtr<ITexture> probe;
    g_device->device()->CreateTexture(staging, nullptr, &probe);
    if (!probe) return;
    Box box(at.first, at.first + 1, at.second, at.second + 1);
    CopyTextureAttribs copy(texture, RESOURCE_STATE_TRANSITION_MODE_TRANSITION, probe, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    copy.pSrcBox = &box;
    g_device->context()->CopyTexture(copy);
    g_device->context()->WaitForIdle();
    MappedTextureSubresource mapped;
    g_device->context()->MapTextureSubresource(probe, 0, 0, MAP_READ, MAP_FLAG_NONE, nullptr, mapped);
    if (mapped.pData) {
      const uint8_t* px = static_cast<const uint8_t*>(mapped.pData);
      text += fmt::format(" ({}, {}): {:02X} {:02X} {:02X} {:02X}", at.first, at.second, px[0], px[1], px[2], px[3]);
    }
    g_device->context()->UnmapTextureSubresource(probe, 0, 0);
  }
  REXLOG_INFO("[native_x_renderer] scope research, {}: {} ({}x{} format {}):{}", when, fmt::ptr(texture), desc.Width,
              desc.Height, int(desc.Format), text);
}
bool g_draw_failed = false;
bool g_tiling = false;  // between BeginTiling and EndTiling
// The size of a tiled pass's image, from BeginTiling's tile rectangles: the GPU draws the pass once per tile
// into a surface of one tile's size, NativeXRenderer once into targets of every tile's (D60).
uint32_t g_tiled_width = 0, g_tiled_height = 0;
uint32_t g_frames_presented = 0;
// Frames the game has ended (OnFrameEnd, its thread): with g_frames_presented, how far the renderer's thread is behind.
std::atomic<uint32_t> g_frames_captured{0};
// D1702: g_frames_presented for other threads (the game's frame pacing: FramesAheadOfRenderer).
std::atomic<uint32_t> g_frames_presented_shared{0};
// D1702: frames whose present has returned (after the device's wait for the GPU to be at most kMaxFramesInFlight
// frames behind), or that were ended hidden: with g_frames_captured, how far the game is ahead of the GPU's queue.
std::atomic<uint32_t> g_frames_shown_shared{0};

// The renderer's thread (D71): the commands the game's thread captures, run in order.
CommandQueue g_queue;
// Presenting with the guest's swaps (D86): on; the swaps the command processor has executed (its observer, on
// its thread); the oldest swap a composed frame waits for (0: none); the last tag given at capture (the game's
// thread). The game's CPU runs a frame ahead of the command processor: a frame's swap executes after the next
// frame's Present has run, so up to two composed frames wait, each in an image of its own (three, one being
// composed), copied into the swap chain's back buffer when shown.
rex::system::IGraphicsSystem* g_graphics = nullptr;
bool g_present_with_swaps = false;
// Uploads ahead (D98): the draws to look ahead (native_x_renderer_upload_ahead, read once a frame), the registers
// the ranges come from as they will be at each queued command (the fetch constants and the index buffer's; the
// queued records applied to a copy, the rest of which is not read), the ranges gathered, and the command up to which
// the data has been requested.
int32_t g_upload_ahead = 0;
std::unique_ptr<rex::graphics::RegisterFile> g_ahead_registers;
std::vector<std::pair<uint32_t, uint32_t>> g_ahead_ranges;
uint64_t g_ahead_until = 0;
std::atomic<uint64_t> g_swaps_executed{0}, g_pending_swap{0};
uint64_t g_last_swap_tag = 0;
struct PendingFrame {
  uint64_t tag;
  uint32_t image;
  std::chrono::steady_clock::time_point since;
};
constexpr uint32_t kMaxPendingFrames = 2;
std::array<PendingFrame, kMaxPendingFrames> g_pending_frames{};
uint32_t g_pending_count = 0;
struct FrameImage {
  Diligent::RefCntAutoPtr<Diligent::ITexture> texture;
  Diligent::ITextureView *rtv = nullptr, *srv = nullptr;
};
std::array<FrameImage, kMaxPendingFrames + 1> g_frame_images;
uint32_t g_next_frame_image = 0;
// Frame generation (D123): the game's frame, composed; where the picture is in the window (PresentFrontBuffer's
// letterbox); the interval between the game's frames (for the log).
FrameImage g_frame_generation_image;
// The scene before the HUD (the profile's scene resolve, copied when it is resolved this frame) and its picture,
// composed as the frame is: FidelityFX takes the HUD from where the frame differs from it, and does not move it.
Diligent::RefCntAutoPtr<Diligent::ITexture> g_hudless_copy;
bool g_hudless_this_frame = false;
FrameImage g_hudless_image;
int32_t g_present_area[4] = {};
double g_game_frame_ms = 16.7;
std::chrono::steady_clock::time_point g_last_game_frame{};
// A composed frame not shown within this long (the command processor stopped) is shown.
constexpr auto kSwapTimeout = std::chrono::milliseconds(100);
// Capturing a command: the game's render thread, or a game's hook (BeginView...) if it ran on another thread.
std::mutex g_capture_mutex;
// The renderer's copy of the GPU registers, on its thread: what the draw path reads. The tracker's records
// are applied to it (D73).
std::unique_ptr<rex::graphics::RegisterFile> g_registers;
uint32_t g_captured = 0;  // commands captured since the last frame end, on the game's thread

// The arguments of the outermost call in progress (the renderer acts when it returns).
struct Arguments {
  Call call{};
  std::array<uint32_t, 8> r{};  // r3..r10
  double f1 = 0;
  uint32_t lr = 0;  // the return address in the caller
  uint32_t outer_lr = 0;  // its caller's (D65), for a Resolve when the profile checks it
};
Arguments g_call;
uint32_t g_front_buffer = 0;  // the texture object Present was given this frame

// Per frame, for the log.
struct FrameStats {
  uint32_t clears = 0, resolves = 0, skipped_resolves = 0;
  uint32_t mirror_writes = 0;  // D140: resolves also written to the guest memory mirror
} g_stats;

// D1701 (perf-ally-1218, 18 Dec 2026): the GPU's time a frame and the renderer's own work a frame, the medians of the
// last frames, for a game's frame pacing (RecentFrameCosts): both are busy times, so a pacer holding frames to them
// never measures its own holds. Written on the renderer's thread, read on any.
class RecentMedian {
 public:
  void Add(double ms) {
    values_[next_++ % kCount] = float(ms);
    std::array<float, kCount> sorted = values_;
    const size_t n = std::min<size_t>(next_, kCount);
    std::nth_element(sorted.begin(), sorted.begin() + n / 2, sorted.begin() + n);
    median_.store(sorted[n / 2], std::memory_order_relaxed);
    stamp_.store(std::chrono::steady_clock::now().time_since_epoch().count(), std::memory_order_release);
  }
  // The median, or false when none was added in the last half second.
  bool Get(float* ms) const {
    const int64_t at = stamp_.load(std::memory_order_acquire);
    if (!at || std::chrono::steady_clock::now().time_since_epoch().count() - at >
                   std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::milliseconds(500)).count())
      return false;
    *ms = median_.load(std::memory_order_relaxed);
    return true;
  }

 private:
  static constexpr size_t kCount = 9;
  std::array<float, kCount> values_{};
  size_t next_ = 0;
  std::atomic<float> median_{0.0f};
  std::atomic<int64_t> stamp_{0};
};
RecentMedian g_recent_gpu_ms, g_recent_renderer_ms;

// GPU time per frame: a duration query around each frame's commands (from one Present to the next), read
// as soon as it is finished (D1701; before, when the query was reused, kQueries frames later). A query not
// finished when it is wanted again is counted as late: the GPU is more than kQueries frames behind the CPU.
class FrameTimer {
 public:
  void Initialize(IRenderDevice* device) {
    if (device->GetDeviceInfo().Features.DurationQueries != DEVICE_FEATURE_STATE_ENABLED) return;
    for (auto& query : queries_) {
      QueryDesc desc;
      desc.Name = "NativeXRenderer frame time";
      desc.Type = QUERY_TYPE_DURATION;
      device->CreateQuery(desc, &query);
      if (!query) return;
    }
    enabled_ = true;
  }
  void Begin(IDeviceContext* context) {
    if (!enabled_) return;
    // D1701: every finished frame read now, oldest first (before, each was read when its query was wanted again, 32
    // frames later): the same sums, and the GPU's recent time a frame (RecentFrameCosts) within a few frames. The GPU
    // finishes the frames in order, so the first not finished ends the reading.
    for (uint32_t j = 0; j < kQueries; ++j) {
      const uint32_t i = (index_ + j) % kQueries;
      if (pending_[i] && !Read(i)) break;
    }
    if (pending_[index_]) {  // its query wanted again and still not finished
      ++late_;
      pending_[index_] = false;
    }
    context->BeginQuery(queries_[index_]);
    active_ = true;
  }
  void End(IDeviceContext* context) {
    if (!active_) return;
    context->EndQuery(queries_[index_]);
    frame_of_[index_] = last_frame_;
    pending_[index_] = true;
    index_ = (index_ + 1) % kQueries;
    active_ = false;
  }
  // The guest frame last ended (for the long frame log) and the length worth logging (0: none).
  void SetFrame(uint32_t frame, double long_ms) { last_frame_ = frame, long_ms_ = long_ms; }
  struct Result {
    double average_ms = 0, max_ms = 0;  // 0 if no frame was measured
    uint32_t frames = 0, late = 0;
  };
  // Since the last call.
  Result Take() {
    Result result{frames_ ? total_ms_ / frames_ : 0.0, max_ms_, frames_, late_};
    total_ms_ = max_ms_ = 0;
    frames_ = late_ = 0;
    return result;
  }

 private:
  // A finished frame's time read into the sums (false: not finished yet).
  bool Read(uint32_t i) {
    QueryDataDuration data;
    if (!queries_[i]->GetData(&data, sizeof(data), true)) return false;
    pending_[i] = false;
    if (!data.Frequency) {
      ++late_;
      return true;
    }
    const double ms = double(data.Duration) * 1000.0 / double(data.Frequency);
    total_ms_ += ms;
    max_ms_ = std::max(max_ms_, ms);
    ++frames_;
    g_recent_gpu_ms.Add(ms);
    // native_x_renderer_hitch_ms: a frame whose GPU work alone took that long, by the guest frame it followed
    // (to tell a GPU bound hitch from a wait elsewhere in the present).
    if (long_ms_ > 0 && ms > long_ms_)
      REXLOG_INFO("[native_x_renderer] GPU long frame: after frame {}: {:.1f} ms of GPU work", frame_of_[i], ms);
    return true;
  }
  static constexpr uint32_t kQueries = 32;
  std::array<RefCntAutoPtr<IQuery>, kQueries> queries_;
  std::array<bool, kQueries> pending_{};
  std::array<uint32_t, kQueries> frame_of_{};
  uint32_t index_ = 0, last_frame_ = 0;
  double long_ms_ = 0;
  bool enabled_ = false, active_ = false;
  double total_ms_ = 0, max_ms_ = 0;
  uint32_t frames_ = 0, late_ = 0;
} g_timer;

// The A/B test switches' phase (0 or 1): by turns of 600 frames, or with BF_AB_EVERY_FRAME=1 every other frame, so
// that both ways meet the same view, the same moment of the storm and the same load (600 frame windows lined up with
// the camera tour's spots and put the two ways in different places: run perf_fair_*, 20 Nov 2026). The GPU sections
// then keep each phase's time apart.

// The GPU time of the renderer's own passes, each by name (native_x_renderer_gpu_sections, off by default: a few
// duration queries a frame): a ring of 4 queries a section, read when a query comes round again (4 uses on), so
// nothing waits for the GPU. (16 a section, with the sky's and the AO's parts, took the Vulkan pool's 256 duration
// queries and the next allocation failed: a crash, run perf_cbU_ab.) Logged every 600 frames as milliseconds a frame, to tell what a frame's GPU time is
// spent on (the Night Ops performance pass, 20 Nov 2026).
class SectionTimers {
 public:
  enum Id { kSky, kCloudsOver, kFog, kLens, kWet, kGroundProbe, kGtao, kSsgi, kAa, kUpscale, kMotionBlur, kDof,
            kSkyMarch, kSkyResolve, kSkyDraw, kGiDepth, kAoDepth, kGiGather, kGiBlur, kAoMain, kGiCopy, kGiComposite, kAoRest, kSkin, kSkinBloom, kMainView, kWholeFrame,
            kSkyCube, kCloudLight, kBlocker, kChristmas, kXmasPalms, kXmasModels, kXmasRecolour, kXmasBoss, kXmasBossFx, kXmasIce,
            kParticles, kSurfaceMask, kFogRef, kSkyMarchRef, kCloudShadow, kCount };
  static constexpr const char* kNames[kCount] = {"sky",  "clouds over", "fog and rain", "lens", "wet copies", "ground probe",
                                                 "GTAO", "SSGI",        "AA",           "upscaler", "motion blur",
                                                 "DOF",  "(sky: the clouds' march", "the clouds' blend", "the sky drawn)",
                                                 "(SSGI's depth and normals)", "(GTAO's depth and normals)",
                                                 "(SSGI's light and gather)", "(SSGI's history and blur)",
                                                 "(GTAO's occlusion and blur)", "(SSGI's colour copy)",
                                                 "(SSGI's composite)", "(GTAO's history and apply)",
                                                 "weapon skin", "weapon skin bloom",
                                                 // 27 Nov 2026: the game's own 3D view (its draws, from its view's
                                                 // start to its geometry's end) and the whole frame (the frame end to
                                                 // the next present): what the game's own drawing costs the GPU.
                                                 "the game's 3D view", "the whole frame",
                                                 "(sky: the sky-light cube)",  // D291 (SkySectionBegin's 11)
                                                 "(sky: the clouds' light cache)",  // D292 (SkySectionBegin's 12)
                                                 "(rain: the blocker map)",  // D304
                                                 "Christmas decorations",  // D316
                                                 "Christmas palm lights",  // D416
                                                 "Christmas models",  // D417
                                                 "Christmas recolours",  // D420
                                                 "Christmas boss",  // D426 (the tree, its things, its storm)
                                                 "Christmas boss effects",  // D426 (its see-through ones, after the sea)
                                                 "Wake Island Frozen's ice",  // D602
                                                 "weather particles",  // D434 (the parity plan's pass)
                                                 "surface weather mask",  // D447 to D450
                                                 // D622 (tests, BF_FOG_REF_AB / BF_CLOUD_REF_AB): the turns drawn by the
                                                 // reference shaders, timed apart from this build's.
                                                 "fog and rain (reference)", "(sky: the clouds' march, reference)",
                                                 "(sky: the clouds' shadow map)"};  // D625 (SkySectionBegin's 14: inside the march's)
  void Begin(IRenderDevice* device, IDeviceContext* context, Id id) {
    if (FaultLabels() && context && !labelled_[id]) {
      context->BeginDebugGroup(kNames[id]);
      if (g_device) g_device->FaultMarker(context, int(id), true, kNames[id]);
      labelled_[id] = true;
    }
    if (!REXCVAR_GET(native_x_renderer_gpu_sections) || !device || !context) return;
    if (const uint64_t every = uint64_t(std::clamp(REXCVAR_GET(native_x_renderer_gpu_sections_every), 1, 64));
        every > 1 && diag::FrameNow() % every != 0)
      return;
    Section& sec = sections_[id];
    if (!sec.tried) {
      sec.tried = true;
      if (device->GetDeviceInfo().Features.DurationQueries != DEVICE_FEATURE_STATE_ENABLED) return;
      for (auto& q : sec.queries) {
        QueryDesc d;
        d.Name = "NativeXRenderer section time";
        d.Type = QUERY_TYPE_DURATION;
        device->CreateQuery(d, &q);
        if (!q) return;
      }
      sec.on = true;
    }
    if (!sec.on || sec.active) return;
    if (sec.pending[sec.index]) {
      QueryDataDuration data;
      if (sec.queries[sec.index]->GetData(&data, sizeof(data), true) && data.Frequency) {
        const int ph = sec.phase[sec.index];
        diag::NoteGpuSection(sec.frame[sec.index], int(id), kNames[id], double(data.Duration) * 1000.0 / double(data.Frequency));
        sec.total_ms += double(data.Duration) * 1000.0 / double(data.Frequency), ++sec.uses;
        sec.phase_ms[ph] += double(data.Duration) * 1000.0 / double(data.Frequency), ++sec.phase_uses[ph];
      }
      sec.pending[sec.index] = false;
    }
    sec.phase[sec.index] = int(AbPhase() & 1);
    sec.frame[sec.index] = diag::FrameNow();
    context->BeginQuery(sec.queries[sec.index]);
    sec.active = true;
  }
  void End(IDeviceContext* context, Id id) {
    if (labelled_[id] && context) {
      if (g_device) g_device->FaultMarker(context, int(id), false, kNames[id]);
      context->EndDebugGroup();
      labelled_[id] = false;
    }
    Section& sec = sections_[id];
    if (!sec.active) return;
    context->EndQuery(sec.queries[sec.index]);
    sec.pending[sec.index] = true;
    sec.index = (sec.index + 1) % kQueries;
    sec.active = false;
  }
  // "sky 1.20 (600), fog and rain 3.40 (600)": each timed section's milliseconds a frame over `frames`, and its uses.
  std::string Take(uint64_t frames) {
    std::string out;
    for (int i = 0; i < kCount; ++i) {
      Section& sec = sections_[i];
      if (!sec.uses) continue;
      // Timed in one frame of `every`: per frame over the frames timed.
      const double timed = double(frames) / double(std::clamp(REXCVAR_GET(native_x_renderer_gpu_sections_every), 1, 64));
      out += fmt::format("{}{} {:.3f} ({})", out.empty() ? "" : ", ", kNames[i],
                         timed > 0 ? sec.total_ms / timed : 0.0, sec.uses);
      // With BF_AB_EVERY_FRAME: each phase's milliseconds a use (A: phase 0, B: phase 1).
      if (AbEveryFrame())
        out += fmt::format(" [A {:.3f} B {:.3f}]", sec.phase_uses[0] ? sec.phase_ms[0] / double(sec.phase_uses[0]) : 0.0,
                           sec.phase_uses[1] ? sec.phase_ms[1] / double(sec.phase_uses[1]) : 0.0);
      sec.total_ms = 0.0, sec.uses = 0;
      sec.phase_ms[0] = sec.phase_ms[1] = 0.0, sec.phase_uses[0] = sec.phase_uses[1] = 0;
    }
    return out;
  }

 private:
  static constexpr uint32_t kQueries = 4;
  struct Section {
    RefCntAutoPtr<IQuery> queries[kQueries];
    bool pending[kQueries] = {};
    uint32_t index = 0;
    bool tried = false, on = false, active = false;
    double total_ms = 0.0;
    uint64_t uses = 0;
    int phase[kQueries] = {};  // each query's A/B phase (AbPhase)
    uint64_t frame[kQueries] = {};  // each query's frame (diag.h: the black box's GPU parts)
    double phase_ms[2] = {};
    uint64_t phase_uses[2] = {};
  };
  Section sections_[kCount];
  bool labelled_[kCount] = {};
} g_sections;
// Parts of passes timed from their own files (SkySectionBegin / End: 0 the clouds' march, 1 their blend, 2 the sky
// drawn; 3 SSGI's depth and normals, 4 GTAO's; 5 SSGI's light and gather, 6 its history and blur; 7 GTAO's occlusion
// and blur; 8 SSGI's colour copy, 9 its composite; 10 GTAO's history and apply).
}  // namespace
// BF_AO_DISCARD_AB=1 (tests): GTAO's apply and SSGI's composite write every pixel (the old way) or leave the ones they
// do not change (the new), by turns.
bool AoDiscardOldNow() {
  static const bool ab = [] {
    const char* v = std::getenv("BF_AO_DISCARD_AB");
    return v && *v == '1';
  }();
  return ab && g_device && AbPhase() == 1;
}
// (D291: 11 the sky-light cube; D292: 12 the clouds' light cache.)
static SectionTimers::Id SkySection(int part) {
  return part == 11 ? SectionTimers::kSkyCube : part == 12 ? SectionTimers::kCloudLight : part == 13 ? SectionTimers::kSkyMarchRef
         : part == 14 ? SectionTimers::kCloudShadow
         : SectionTimers::Id(SectionTimers::kSkyMarch + part);
}
void SkySectionBegin(int part) {
  if (g_device && part >= 0 && part < 15) g_sections.Begin(g_device->device(), g_device->context(), SkySection(part));
}
void SkySectionEnd(int part) {
  if (g_device && part >= 0 && part < 15) g_sections.End(g_device->context(), SkySection(part));
}
namespace {
// A GPU section around `work` (a call returning what it returns).
template <typename F>
auto Timed(SectionTimers::Id id, F&& work) {
  g_sections.Begin(g_device ? g_device->device() : nullptr, g_device ? g_device->context() : nullptr, id);
  auto result = work();
  if (g_device) g_sections.End(g_device->context(), id);
  return result;
}
// The frame's GPU time by part (D803): timestamps at these marks, the average between each two in the log.
GpuMarks g_marks;
bool g_marks_always = false;  // D815: NXR_GPU_FRAME_TIMES or NXR_GPU_MARKS (tests), else only with a temporal upscaler
enum : uint32_t {
  kMarkFrame = 0,     // the frame's first command (after the last present)
  kMarkView = 1,      // the main 3D view's first draw done: before it the shadow maps, reflections, the sky's views
  kMarkViewEnd = 2,   // the view's end (UpscaleScene): its draws, the ambient occlusion
  kMarkUpscaled = 3,  // the temporal upscaler done (motion vectors, depth copy, the provider, the copy out)
  kMarkEffects = 4,   // motion blur and the reduced targets brought back
  kMarkPost = 5,      // the present's start: the game's post-processing, the HUD and the antialiasing
  kMarkPresent = 6,   // the picture composed into the swap chain's image (gamma, scaling, the overlay)
};

// Frame pacing on the CPU side, for the log: time spent in the renderer (on the render thread, inside the
// game's D3D calls), time waiting for the GPU (Device::Present), interval between presents.
struct Pacing {
  using Clock = std::chrono::steady_clock;
  double renderer_ms = 0, wait_ms = 0, max_wait_ms = 0, interval_ms = 0, max_interval_ms = 0;
  uint32_t frames = 0;
  // The last present's interval and wait for the GPU (native_x_renderer_hitch_ms).
  double last_interval_ms = 0, last_wait_ms = 0;
  // Since the last hitch check: the swap chain's Present (submitting the frame, presenting, acquiring the next image;
  // the GPU wait not included) and, of it, the submit alone (NXR_PRESENT_SPLIT=1 only: the frame submitted first).
  double swap_ms = 0, submit_ms = 0;
  Clock::time_point last_present{};
  // With native_x_renderer_present_with_swaps (D86): frames shown at their swap; shown earlier because two
  // newer frames were waiting, or because the swap did not come in time; not shown (a newer one's swap had
  // executed too).
  uint32_t at_swap = 0, before_swap = 0, timed_out = 0, skipped = 0;

  static double Ms(Clock::duration d) { return std::chrono::duration<double, std::milli>(d).count(); }
} g_pacing;

// Host objects created since the last log line: shader analyses and pipelines on the render thread,
// translations on worker threads (D34).
struct Creation {
  CreationTime analyses, translations, pipelines;
  uint64_t translating_draws = 0;  // skipped while a shader was translated (D34)
  uint64_t compiling_draws = 0;    // skipped while their pipeline compiled (D28)
  // Draws into offscreen targets that waited for their shaders and pipeline instead (D101), and how long.
  uint64_t waited_draws = 0;
  double waited_ms = 0.0, max_waited_ms = 0.0;
} g_creation;

// Buffer copies (each ends the render pass) and guest memory uploads per frame, since the last log line.
struct Uploads {
  uint64_t frames = 0, copies = 0, max_copies = 0, uploaded_bytes = 0, unchanged_bytes = 0;
  uint64_t unwatched_hashed_bytes = 0, unwatched_pages = 0;  // D97
  uint64_t unwatched_copy_bytes = 0;                         // D110
  uint64_t ahead_batches = 0, ahead_draws = 0;               // D98
} g_uploads;

// Object motion (D48) since the last log line: main view draws matched with the last frame's, those that
// moved, and their motion draws.
struct MotionCounts {
  uint64_t matched = 0, moved = 0, drawn = 0, max_drawn = 0, camera = 0;
  uint64_t candidates = 0, summarized = 0, match_ns = 0, draw_ns = 0, longest_key = 0;
  uint64_t wait_ns = 0, keep_ns = 0;  // D820
  uint64_t crowded = 0;  // D812
  uint64_t queued = 0, queued_crowded = 0, queue_bytes = 0;  // D1004
  uint64_t small_change = 0;  // D813
  uint64_t no_matrix = 0, other_registers = 0, not_camera = 0;  // D806
} g_motion;

// The renderer's time by phase since the last frame's hitch check (native_x_renderer_hitch_ms): which part of a
// long frame was long.
struct PhaseTimes {
  double draws = 0, clears = 0, effects = 0, resolves = 0, present = 0;
} g_phase, g_phase_sum;  // g_phase_sum: since the last periodic log (D808)
uint32_t g_phase_frames = 0;

#if defined(__x86_64__) || defined(_M_X64)
uint64_t Ticks() { return __rdtsc(); }
double TicksMs(uint64_t ticks) {
  static const double ms_per_tick = [] {
    const auto start = Pacing::Clock::now();
    const uint64_t first = __rdtsc();
    while (Pacing::Clock::now() - start < std::chrono::milliseconds(5)) {
    }
    return Pacing::Ms(Pacing::Clock::now() - start) / double(__rdtsc() - first);
  }();
  return double(ticks) * ms_per_tick;
}
#elif defined(__aarch64__)
// arm64 (Apple Silicon): the generic timer's virtual count, readable from user mode like the TSC, at the fixed
// frequency in CNTFRQ_EL0 (24 MHz on Apple Silicon): no calibration loop needed.
uint64_t Ticks() {
  uint64_t v;
  asm volatile("mrs %0, cntvct_el0" : "=r"(v));
  return v;
}
double TicksMs(uint64_t ticks) {
  static const double ms_per_tick = [] {
    uint64_t f;
    asm volatile("mrs %0, cntfrq_el0" : "=r"(f));
    return 1000.0 / double(f);
  }();
  return double(ticks) * ms_per_tick;
}
#else
uint64_t Ticks() { return uint64_t(Pacing::Clock::now().time_since_epoch().count()); }
double TicksMs(uint64_t ticks) { return Pacing::Ms(Pacing::Clock::duration(ticks)); }
#endif

// D820: one inside another (the upscale, D119, and ambient occlusion are called from a resolve) counts once: its time is
// its own phase's, not also the outer one's, and the renderer's total takes the outermost only (it counted the upscale
// twice in both: the Ally's FSR runs seemed 2.6 ms a frame heavier on the render thread than they were).
class RendererTime {
 public:
  explicit RendererTime(double* phase = nullptr) : start_(Ticks()), phase_(phase), outer_(current_) { current_ = this; }
  ~RendererTime() {
    const double ms = TicksMs(Ticks() - start_);
    current_ = outer_;
    if (phase_) *phase_ += ms - inner_ms_;
    if (outer_) {
      outer_->inner_ms_ += phase_ ? ms : inner_ms_;  // (a timer without a phase leaves its time to the outer one's)
    } else {
      g_pacing.renderer_ms += ms;
    }
  }

 private:
  static inline thread_local RendererTime* current_ = nullptr;
  uint64_t start_;
  double* phase_;
  RendererTime* outer_;
  double inner_ms_ = 0.0;
};

// A surface the device has bound (render targets 0-3, 4 the depth), as its object says: read on the game's
// thread when a call is captured.
GuestSurface ReadBoundSurface(const uint8_t* base, uint32_t device, uint32_t index) {
  const DeviceLayout& d = g_profile->device;
  const ObjectLayout& o = g_profile->objects;
  return index < 4 ? ReadSurface(base, Load32(base, device + d.render_targets + 4 * index), false, o)
                   : ReadSurface(base, Load32(base, device + d.depth_stencil), true, o);
}

// A bound surface as NativeXRenderer draws it: in a tiled pass, at the size of every tile (D60).
GuestSurface Tiled(GuestSurface s) {
  if (g_tiling && s) {
    s.width = std::max(s.width, g_tiled_width);
    s.height = std::max(s.height, g_tiled_height);
  }
  return s;
}

float GuestFloat(const uint8_t* base, uint32_t address) { return LoadFloat(base, address); }

// <cache root>/native_x_renderer/<title id>: the stored shaders and pipelines of this game (D42).
std::filesystem::path StoragePath(uint32_t title_id) {
  if (g_cache_root.empty() || !REXCVAR_GET(native_x_renderer_pipeline_storage)) return {};
  return g_cache_root / "native_x_renderer" / fmt::format("{:08X}", title_id);
}

// The host target a draw, a clear or a resolve uses for a guest surface: in the main 3D view, while DLSS
// draws it at a lower scale, the reduced one for the targets of the game's output size (D49); with a shadow scale,
// the shadow map's for a depth surface bound with no color surface (a draw's or a clear's binding) that is not of
// the game's output size, and from then on for that surface, except in a draw with a color surface, which gets the
// target at the render scale, of the same scale as the color's (D92). A clear of a shadow map gets its target
// whatever is bound: the XDK's ClearF clears depth through an aliased color surface (POTCAWE's).
enum class Binding { kUnknown, kDepthOnly, kWithColor };

}  // namespace
}  // namespace native_x_renderer::renderer
namespace native_x_renderer {
void DumpNextDraws(int count);  // draw.cpp
bool MainCameraEyeNow(double eye[3]);  // native_x_renderer.cpp: SetMainCameraEye within a quarter second (D605)
void NoteDepthClear();  // draw.cpp (D551: the held flag's diagnosis)
bool ObjectMotionBlurPaused();  // native_x_renderer.cpp: SetObjectMotionBlurPaused within a quarter second
}
namespace native_x_renderer::renderer {
namespace {
// Host MSAA (13 Nov 2026, "Let's build MSAA 2x and 4x"; targets.h's HostTarget). The game draws without multisampling
// and D31/D60 left the console's out; this is the renderer's own, for geometry thinner than a pixel (a distant mast,
// power lines), which no antialiasing of the finished picture can put back. The targets of the output's size get a
// multisampled twin; the draws go into the twins (DrawPath, through HostMsaaDrawView), and whatever else reads or
// writes a target takes its one-sample texture, after MsaaRead or MsaaWrite here. Not with a reduced view (D49).
uint32_t MsaaSetting() {
  const int32_t v = REXCVAR_GET(native_x_renderer_msaa);
#if defined(__APPLE__)
  // D260: none on Apple GPUs. Metal's shader compiler runs out of memory on the shadow receivers' pixel shaders compiled
  // for MSAA (2x as 4x), and their draws go missing.
  static bool said = false;
  if (v > 1 && !said) {
    said = true;
    REXLOG_WARN("[native_x_renderer] MSAA {}x is not available on this GPU (D260): drawn without", v);
  }
  return 1;
#else
  return g_reduced ? 1 : v >= 4 ? 4 : v >= 2 ? 2 : 1;
#endif
}

// The one-sample texture brought up to date from the twin: the colour's samples averaged, the depth's first taken.
void MsaaDown(HostTarget* t) {
  if (!t || !t->msaa_view || !t->single_stale) return;
  t->single_stale = false;
  const Blitter::Rect all{0, 0, t->width, t->height};
  Blitter::Options options;
  options.samples = t->msaa_samples;
  g_blit.Copy(g_device->context(), t->msaa_srv,
              t->depth ? Blitter::Source::kDepthMsaaToDepth : Blitter::Source::kColorMsaa, all, t->view, all, options);
  ++g_msaa_downs;
  if (g_msaa_trace) {
    REXLOG_INFO("[native_x_renderer] MSAA trace: down, {} format {} (after {} multisampled views, {} one-sample)",
                t->depth ? "depth" : "color", int(t->format), g_msaa_trace_ms, g_msaa_trace_single);
    g_msaa_trace_ms = g_msaa_trace_single = 0;
  }
  if (g_draw) g_draw->TargetsChanged();
}

// The twin brought up to date from the one-sample texture: every sample of a pixel alike.
void MsaaUp(HostTarget* t) {
  if (!t || !t->msaa_view || !t->msaa_stale) return;
  t->msaa_stale = false;
  const Blitter::Rect all{0, 0, t->width, t->height};
  if (t->msaa_delta && t->msaa_before) {
    // The change made to the one-sample texture, added to each sample (HostTarget::msaa_before).
    Blitter::Options options;
    options.before = t->msaa_before->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
    g_blit.Copy(g_device->context(), t->srv, Blitter::Source::kColorDelta, all, t->msaa_view, all, options);
  } else {
    g_blit.Copy(g_device->context(), t->srv, t->depth ? Blitter::Source::kDepthToDepth : Blitter::Source::kColor, all,
                t->msaa_view, all);
  }
  t->msaa_delta = false;
  ++g_msaa_ups;
  if (g_msaa_trace) {
    REXLOG_INFO("[native_x_renderer] MSAA trace: up, {} format {} (after {} multisampled views, {} one-sample)",
                t->depth ? "depth" : "color", int(t->format), g_msaa_trace_ms, g_msaa_trace_single);
    g_msaa_trace_ms = g_msaa_trace_single = 0;
  }
  if (t->depth) {
    static bool logged = false;
    if (!logged) {
      logged = true;
      REXLOG_INFO("[native_x_renderer] MSAA: a depth target's multisampled twin was filled from its one-sample "
                  "texture (the stencil is not carried)");
    }
  }
  if (g_draw) g_draw->TargetsChanged();
}

// Before the one-sample texture is read, and before it is written.
void MsaaRead(HostTarget* t, int line = __builtin_LINE()) {
  if (g_msaa_trace && t && t->msaa_view && t->single_stale) REXLOG_INFO("[native_x_renderer] MSAA trace: read of {} {} from line {}", t->depth ? "depth" : "color", fmt::ptr(t), line);
  MsaaDown(t);
}
void MsaaWrite(HostTarget* t, int line = __builtin_LINE()) {
  if (!t || !t->msaa_view) return;
  if (g_msaa_trace)
    REXLOG_INFO("[native_x_renderer] MSAA trace: write of {} {} from line {}", t->depth ? "depth" : "color", fmt::ptr(t), line);
  MsaaDown(t);
  // The first write since the twin and the texture were alike, of a float colour target: the texture kept as it is,
  // for the twin to take the change alone (HostTarget::msaa_before).
  if (!t->msaa_stale && !t->depth &&
      GetTextureFormatAttribs(t->format).ComponentType == COMPONENT_TYPE_FLOAT) {
    if (!t->msaa_before) {
      TextureDesc desc = t->texture->GetDesc();
      desc.Name = "NativeXRenderer target before a write (MSAA)";
      desc.BindFlags = BIND_SHADER_RESOURCE;
      g_device->device()->CreateTexture(desc, nullptr, &t->msaa_before);
    }
    if (t->msaa_before) {
      CopyTextureAttribs copy(t->texture, RESOURCE_STATE_TRANSITION_MODE_TRANSITION, t->msaa_before,
                              RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
      g_device->context()->CopyTexture(copy);
      t->msaa_delta = true;
      if (g_draw) g_draw->TargetsChanged();
    }
  }
  t->msaa_stale = true;
}

// A target's twin made, remade or dropped as the setting asks.
void EnsureMsaa(HostTarget* t) {
  if (!t || !t->texture) return;
  const bool eligible = !t->reduced && !t->shadow && t->samples == 1 && t->guest_width == g_profile->output_width &&
                        t->guest_height == g_profile->output_height;
  const uint32_t want = eligible ? MsaaSetting() : 1;
  if (want == t->msaa_samples || (want == 1 && !t->msaa_samples)) return;
  if (t->msaa_view) {
    MsaaDown(t);
    t->msaa_texture.Release();
    t->msaa_before.Release();
    t->msaa_view = t->msaa_srv = nullptr;
    if (g_draw) g_draw->TargetsChanged();
  }
  t->msaa_samples = want;
  t->msaa_stale = t->single_stale = t->msaa_delta = false;
  if (want <= 1) return;
  IRenderDevice* device = g_device->device();
  if (!(device->GetTextureFormatInfoExt(t->format).SampleCounts & SAMPLE_COUNT(want))) {
    REXLOG_WARN("[native_x_renderer] MSAA: {} samples are not supported for a {} target's format ({}); drawn without",
                want, t->depth ? "depth" : "color", int(t->format));
    return;
  }
  TextureDesc desc = t->texture->GetDesc();
  const std::string name = std::string(desc.Name ? desc.Name : "NativeXRenderer target") + " MSAA";
  desc.Name = name.c_str();
  desc.SampleCount = want;
  desc.MipLevels = 1;
  device->CreateTexture(desc, nullptr, &t->msaa_texture);
  if (!t->msaa_texture) {
    REXLOG_ERROR("[native_x_renderer] MSAA: could not create {}", name);
    return;
  }
  t->msaa_view = t->msaa_texture->GetDefaultView(t->depth ? TEXTURE_VIEW_DEPTH_STENCIL : TEXTURE_VIEW_RENDER_TARGET);
  t->msaa_srv = t->msaa_texture->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
  if (!t->msaa_view || !t->msaa_srv) {
    t->msaa_texture.Release();
    t->msaa_view = t->msaa_srv = nullptr;
    return;
  }
  t->msaa_stale = true;  // what the target holds is in its one-sample texture
  REXLOG_INFO("[native_x_renderer] MSAA: {} ({}x{}, {} samples)", name, desc.Width, desc.Height, want);
}

ITextureView* MsaaDrawView(HostTarget* t, bool multisampled, bool writes) {
  if (!t->msaa_view) return t->view;
  ++(multisampled ? g_msaa_trace_ms : g_msaa_trace_single);
  if (multisampled) {
    MsaaUp(t);
    if (writes) t->single_stale = true;
    return t->msaa_view;
  }
  MsaaDown(t);
  if (writes) t->msaa_stale = true;
  if (g_msaa_trace) REXLOG_INFO("[native_x_renderer] MSAA trace: a one-sample draw into {} {}", t->depth ? "depth" : "color", fmt::ptr(t));
  return t->view;
}

Binding BindingOf(const Command& c) {
  bool color = c.surfaces[0] || c.surfaces[1] || c.surfaces[2] || c.surfaces[3];
  return color ? Binding::kWithColor : Binding::kDepthOnly;
}

HostTarget* TargetFor(const GuestSurface& surface, Binding binding = Binding::kUnknown) {
  bool output_size =
      surface && surface.width == g_profile->output_width && surface.height == g_profile->output_height;
  bool reduced = g_reduced && (g_scene_view || g_auto_reduced) && output_size;
  bool shadow = false;
  if (g_shadow_scaled && surface && surface.depth && !output_size && binding != Binding::kWithColor) {
    shadow = g_targets.IsShadow(surface);
    if (!shadow && binding == Binding::kDepthOnly) {
      g_targets.MarkShadow(surface);
      shadow = true;
      REXLOG_INFO("[native_x_renderer] shadow map: the {}x{} depth surface at EDRAM base {} (pitch {}), drawn with no "
                  "color target, at the shadow scale {:.4f} (D92)",
                  surface.width, surface.height, surface.edram_base(), surface.pitch(), g_shadow_scale.x);
    }
  }
  using Kind = RenderTargets::Kind;
  HostTarget* target = g_targets.Get(surface, reduced ? Kind::kReduced : shadow ? Kind::kShadow : Kind::kRender);
  EnsureMsaa(target);
  auto same = [&](const auto& used) { return used.second == target; };
  if (reduced && target && std::none_of(g_reduced_used.begin(), g_reduced_used.end(), same)) {
    g_reduced_used.emplace_back(surface, target);
  }
  return target;
}

// The reduced targets of the view that ended, at the render scale for what follows (D49): the color DLSS
// upscaled (`upscaled`) is there already; the others are scaled, color filtered and depth nearest.
void PromoteReduced(const HostTarget* upscaled) {
  if (g_reduced_used.empty()) return;
  IDeviceContext* context = g_device->context();
  for (const auto& [surface, reduced] : g_reduced_used) {
    if (reduced == upscaled) continue;
    HostTarget* full = g_targets.Get(surface);
    if (!full || reduced->samples > 1) continue;
    Blitter::Rect from{0, 0, reduced->width, reduced->height}, to{0, 0, full->width, full->height};
    MsaaWrite(full);
    g_blit.Copy(context, reduced->srv, reduced->depth ? Blitter::Source::kDepthToDepth : Blitter::Source::kColorScaled,
                from, full->view, to);
    full->written = ++g_target_writes;
  }
  g_reduced_used.clear();
  if (g_draw) g_draw->TargetsChanged();
}

// Called by a draw whose own requests copied, ending the render pass (D98): the draws queued behind it, up to the
// frame's end, have their vertex and index ranges requested now, at once, their copies recorded with the draw's. The
// game's thread has written their data before queueing them, and does not reuse it before the command processor's
// next signal, which waits for this thread; each draw still requests its own ranges when it runs, finding them
// uploaded. A resolve in between needs no stop: it writes the mirror on the GPU after these copies, and the pages a
// resolve made valid are not uploaded again. A draw that copies nothing costs nothing here: in games that upload
// little (GRAW, POTCAWE) a window at every draw, of the 2 or 3 draws queued behind it, cost more than it saved.
// D829: the reactive mask's opaque colour kept again just before the game's sky dome (DrawPath::SetBeforeSkyDome):
// after the view's decals (the tyre tracks on the roads), which are drawn after the opaque end and which the mask took
// for blended effects (the roads were reactive: no history there). The keep at the opaque end stays for a frame without
// the game's dome (the renderer's own sky).
void KeepOpaqueBeforeSky() {
  if (!g_temporal || !REXCVAR_GET(native_x_renderer_reactive_mask) ||
      !REXCVAR_GET(native_x_renderer_reactive_after_decals) ||
      REXCVAR_GET(native_x_renderer_reactive_before_effects) ||  // D834's copy replaces this one
      !g_scene_view || !g_scene_color ||
      !g_scene_color->texture)
    return;
  g_reactive_kept_frame = g_device->frames_presented();
  MsaaRead(g_scene_color);
  g_upscaler.KeepOpaque(g_device->context(), g_scene_color->texture);
}

void UploadAhead() {
  if (g_upload_ahead <= 0 || !g_queue.threaded() || !g_draw) return;
  uint64_t index = g_queue.running_index();
  if (index + 1 < g_ahead_until) return;  // the next draws are in this window already
  const Command* next = g_queue.Peek(1);
  if (!next) return;
  if (!g_ahead_registers) g_ahead_registers = std::make_unique<rex::graphics::RegisterFile>();
  uint32_t* ahead_values = g_ahead_registers->values;
  const uint32_t* values = g_registers->values;
  constexpr uint32_t kFetch = rex::graphics::XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0, kFetchCount = 32 * 6;
  std::memcpy(ahead_values + kFetch, values + kFetch, kFetchCount * sizeof(uint32_t));
  ahead_values[rex::graphics::XE_GPU_REG_VGT_DRAW_INITIATOR] = values[rex::graphics::XE_GPU_REG_VGT_DRAW_INITIATOR];
  ahead_values[rex::graphics::XE_GPU_REG_VGT_DMA_BASE] = values[rex::graphics::XE_GPU_REG_VGT_DMA_BASE];
  g_ahead_ranges.clear();
  uint32_t draws = 0, ahead = 1;
  for (; next && draws < uint32_t(g_upload_ahead); next = g_queue.Peek(++ahead)) {
    if (next->type == Command::Type::kPresent || next->type == Command::Type::kFrameEnd) break;
    ApplyRecord(next->registers.data(), next->registers.size(), ahead_values);
    if (next->type == Command::Type::kDraw && next->programs[0]) {
      g_draw->AddDrawRanges(*next->programs[0], *g_ahead_registers, g_ahead_ranges);
      ++draws;
    }
  }
  g_ahead_until = index + ahead;
  g_draw->UploadAhead(g_ahead_ranges, draws);
}

Blitter::Rect HostRect(const RenderScale& scale, const Blitter::Rect& r);

// D113: a draw into a k_8_8_8_8 color surface at a depth surface's EDRAM base wrote 32-bit words where the depth
// surface's are, which on the console it then holds as its depth: Guitar Hero 5 restores the last frame's depth so,
// its depth resolve read as k_8_8_8_8 (D64) and drawn into such a color surface, each pixel from the other half of
// its EDRAM tile (a depth surface's tiles have their 40-sample halves swapped). Before the depth target is drawn
// with or resolved, the depth of a color target drawn there since its last write is copied into it: when that
// draw read a depth resolve's words, the resolve's own depth, pixel for pixel (the game's offset of 40 pixels is
// a fraction of a host pixel at most scales, and taking the words back would shift half the columns by a pixel);
// else the words, with the halves of each tile swapped back.
void CarryColorIntoDepth(const GuestSurface& surface, HostTarget* depth) {
  using Kind = RenderTargets::Kind;
  Kind kind = depth->reduced ? Kind::kReduced : depth->shadow ? Kind::kShadow : Kind::kRender;
  HostTarget* color = g_targets.FindColorOverDepth(surface, kind, depth->written);
  if (!color) return;
  Blitter::Rect r{0, 0, std::min(color->guest_width, depth->guest_width),
                  std::min(color->guest_height, depth->guest_height)};
  MsaaRead(color);
  MsaaWrite(depth);
  ResolvedTexture* words = color->words_from ? g_resolved.FindNewest(color->words_from) : nullptr;
  bool resolved = words && words->last_resolve == color->words_from_resolve && words->srv && !words->shadow;
  if (resolved) {
    r.width = std::min(r.width, words->guest_width);
    r.height = std::min(r.height, words->guest_height);
    g_blit.Copy(g_device->context(), words->srv, Blitter::Source::kDepthToDepth, HostRect(words->scale, r),
                depth->view, HostRect(depth->scale, r));
  } else {
    Blitter::Options options;
    options.depth_float24 = depth->depth_float24;
    options.tile_scale_x = color->scale.x;
    g_blit.Copy(g_device->context(), color->srv, Blitter::Source::kPackedToDepth, HostRect(color->scale, r),
                depth->view, HostRect(depth->scale, r), options);
  }
  depth->written = ++g_target_writes;
  if (g_draw) g_draw->TargetsChanged();
  static bool logged[2] = {};
  if (!logged[resolved]) {
    logged[resolved] = true;
    REXLOG_INFO("[native_x_renderer] the {}x{} depth at EDRAM base {} takes the words a {}x{} k_8_8_8_8 color target "
                "drawn at the same base wrote: {} (D113)",
                depth->guest_width, depth->guest_height, surface.edram_base(), color->guest_width,
                color->guest_height,
                resolved ? "the depth of the resolve those words were read from"
                         : "the words' depth, tile halves swapped");
  }
}

void LogHudStats() {
  static auto at = std::chrono::steady_clock::now();
  if (!g_draw || !REXCVAR_GET(native_x_renderer_debug_hud) ||
      std::chrono::steady_clock::now() - at < std::chrono::seconds(10))
    return;
  at = std::chrono::steady_clock::now();
  REXLOG_INFO("[native_x_renderer] HUD draws after the composite: {}", g_draw->TakeHudLog());
}

void ExecuteDraw(const Command& c) {
  RendererTime time(&g_phase.draws);
  if (!g_draw) {
    if (g_draw_failed) return;
    auto* kernel = rex::system::kernel_state();
    auto draw = std::make_unique<DrawPath>();
    // D164, before the stored pipelines are read (Initialize), which take it too.
    draw->SetParamGenTexelCentre(g_profile->param_gen_texel_centre &&
                                 REXCVAR_GET(native_x_renderer_param_gen_texel_centre));
    draw->SetSoftShadowFetchConstant(g_profile->soft_shadow_fetch_constant);  // D197
    draw->SetAoKeepOutShaders(g_profile->ao_keep_out_vertex_shaders,
                              std::size(g_profile->ao_keep_out_vertex_shaders));  // D432
    draw->SetSnowBareModels(g_profile->snow_bare_models, std::size(g_profile->snow_bare_models));  // D647
    draw->SetSnowLightModels(g_profile->snow_light_models, std::size(g_profile->snow_light_models));  // D642
    draw->SetSurfaceMaskShaders(g_profile->surface_mask_shaders, std::size(g_profile->surface_mask_shaders));  // D447
    draw->SetGrassTintShaders(g_profile->grass_tint_shaders, std::size(g_profile->grass_tint_shaders));  // D533
    if (!kernel || !kernel->memory() ||
        !draw->Initialize(*g_device, *g_registers, *kernel->memory(), g_resolved, g_scale,
                          StoragePath(kernel->title_id()))) {
      REXLOG_ERROR("[native_x_renderer] could not set up the draw path; draws are skipped");
      g_draw_failed = true;
      SetStoredPipelinesFinished();
      return;
    }
    g_draw = std::move(draw);
    g_draw->SetBlitter(&g_blit);  // D155
    g_draw->SetUploadAhead(UploadAhead);
    g_draw->SetBeforeSkyDome(KeepOpaqueBeforeSky);  // D829
    g_draw->SetTextureSizeConstants(g_profile->texture_size_constants, g_profile->texture_size_constant_count);
  }
  // The first person weapon's wetness (DrawPath::WetRequest): how wet it is now, and the wet copies of its textures
  // that the last draws asked for, made here between draws.
  {
    static const int tint = [] {  // NXR_WET_TINT=<the pixel shader's texture number>: a developer's check
      const char* v = std::getenv("NXR_WET_TINT");
      return v && *v ? std::atoi(v) : -1;
    }();
    const bool on = (REXCVAR_GET(native_x_renderer_wetness) || tint >= 0) && g_sky_state == 1;
    g_own_sky.whole_colour_ = tint == 98;
    g_own_sky.SetWeaponWetPlain(REXCVAR_GET(native_x_renderer_weapon_wet_plain));  // D458
    // D470 (off by default since D477), else D477: both from the mesh's bake.
    const bool surface_model =
        (REXCVAR_GET(native_x_renderer_wet_surface_model) || REXCVAR_GET(native_x_renderer_wet_beads_metric)) && tint < 0;
    g_draw->SetWetSurfaceModel(surface_model);
    static const auto wet_start = std::chrono::steady_clock::now();
    // perf-1219 (D2104): the drops' clock read once a frame (it was read at every draw; the draws of a frame share it).
    static uint64_t wet_frame = ~0ull;
    static double wet_seconds = 0.0;
    if (wet_frame != g_device->frames_presented()) {
      wet_frame = g_device->frames_presented();
      wet_seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - wet_start).count();
    }
    g_draw->SetWeaponWet(on ? g_own_sky.weapon_wet_count() : 0.0f, on ? g_own_sky.weapon_wet_show() : 0.0f, on ? tint : -1,
                         wet_seconds);
    // NXR_WET_STATS=1 (D2203, a measuring aid): the wet copies made, by class, every 600 frames.
    static const bool wet_stats = [] {
      const char* v = std::getenv("NXR_WET_STATS");
      return v && *v == '1';
    }();
    static uint64_t wet_made[3] = {}, wet_texels[3] = {}, wet_frames = 0, wet_reliefs = 0;
    static std::vector<DrawPath::WetRequest> wanted;
    if (on && g_draw->TakeWetRequests(wanted)) {
      RendererTime time(&g_phase.effects);
      // D2203: what the copies' class (the same at any time or not) depends on besides the texture (asked here, where
      // copies are made, not at every draw; a change has every copy found and made again).
      g_draw->SetWetClassKey((surface_model ? 1 : 0) | (REXCVAR_GET(native_x_renderer_wet_surface_model) ? 2 : 0) |
                             (REXCVAR_GET(native_x_renderer_wet_beads_3d) ? 4 : 0) |
                             (REXCVAR_GET(native_x_renderer_weapon_wet_plain) ? 8 : 0) | (tint >= 0 ? 16 : 0) |
                             (g_own_sky.whole_colour_ ? 32 : 0));
      for (DrawPath::WetRequest& w : wanted) {
        RefCntAutoPtr<ITextureView> copy = w.copy;
        if (!copy) {
          TextureDesc d = w.original->GetTexture()->GetDesc();
          d.Name = "NativeXRenderer wet copy";
          // (Over the player's weapon skin, a float copy as the skin's is: its arcs keep their glow under the drops.)
          d.Format = d.Format == TEX_FORMAT_RGBA16_FLOAT ? TEX_FORMAT_RGBA16_FLOAT : TEX_FORMAT_RGBA8_UNORM;
          if (w.vehicle) d.Width *= 2, d.Height *= 2;  // D217: raindrop-sized drops on a vehicle's texture
          d.MipLevels = 0;  // all of them
          d.Usage = USAGE_DEFAULT;
          d.BindFlags = BIND_SHADER_RESOURCE | BIND_RENDER_TARGET;
          d.MiscFlags = MISC_TEXTURE_FLAG_GENERATE_MIPS;
          d.CPUAccessFlags = CPU_ACCESS_NONE;
          RefCntAutoPtr<ITexture> texture;
          g_device->device()->CreateTexture(d, nullptr, &texture);
          if (!texture) continue;
          copy = texture->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
          static bool said = false;
          if (!said) {
            said = true;
            REXLOG_INFO("[native_x_renderer] wetness: the first wet copy, {}x{} (wet {:.2f}, showing {:.2f})", d.Width,
                        d.Height, g_draw->wet_count(), g_draw->wet_show());
          }
        }
        // Read as a plain 2D texture (the game's are arrays of one layer).
        TextureViewDesc plain;
        plain.ViewType = TEXTURE_VIEW_SHADER_RESOURCE;
        plain.TextureDim = RESOURCE_DIM_TEX_2D;
        RefCntAutoPtr<ITextureView> from;
        w.original->GetTexture()->CreateView(plain, &from);
        // D470: the mesh's frame baked into this texture's space, when there is one yet (beads only until then).
        Sky::WetSurface surface;
        if (surface_model) {
          ITextureView *a = nullptr, *b = nullptr;
          if (WetBakeGet(g_device->device(), w.original, &a, &b, surface.down, &surface.uv_per_metre, surface.eye))
            surface.a = a, surface.b = b;
          // D482: a vehicle's controls (the texels its bake marks, by the model's parts) kept clear of beads.
          surface.eye[3] = REXCVAR_GET(native_x_renderer_wet_controls_clear) && w.vehicle ? 1.0f : 0.0f;
          surface.weapon = !w.vehicle;
          surface.layers[0] = g_draw->wet_count();
          surface.mode = !REXCVAR_GET(native_x_renderer_wet_surface_model) ? 3
                         : REXCVAR_GET(native_x_renderer_wet_beads_3d)    ? 2
                                                                           : 1;  // D477, D473, D470
        }
        // D2203: the relief, once read back (asked once per texture load; read two frames on, when the GPU is past it).
        DrawPath::WetRelief* relief = w.relief.get();
        if (relief && relief->state == 1 && g_device->frames_completed() >= relief->frame + 2) {
          MappedTextureSubresource mapped;
          g_device->context()->MapTextureSubresource(relief->staging, 0, 0, MAP_READ, MAP_FLAG_DO_NOT_WAIT, nullptr, mapped);
          if (mapped.pData) {
            std::memcpy(relief->rgb, mapped.pData, sizeof(relief->rgb));
            relief->state = 2;
          } else {
            relief->state = 3;
          }
          g_device->context()->UnmapTextureSubresource(relief->staging, 0, 0);
          relief->staging.Release();
        }
        int timeless = 0;
        if (from && Timed(SectionTimers::kWet, [&] {
              return g_own_sky.WetCopy(g_device->context(), from, copy->GetTexture(), g_draw->wet_count(),
                                       g_draw->wet_show(), g_draw->wet_tint() >= 0, g_draw->wet_seconds(), w.skin,
                                       w.vehicle, w.relief_only, surface_model ? &surface : nullptr,
                                       relief && relief->state == 2 ? relief->rgb : nullptr, &timeless);
            })) {
          if (timeless < 0) {
            if (relief && relief->state == 0 && g_own_sky.WetRelief(g_device->context(), from, relief->staging)) {
              relief->state = 1, relief->frame = g_device->frames_presented();
              ++wet_reliefs;
            } else if (!relief || relief->state == 3) {
              timeless = 0;  // (no relief to be had: as before, made 60 times a second)
            }
          }
          g_draw->SetWetCopy(w.original, copy, timeless);
          if (wet_stats) {
            const int c = timeless < 0 ? 2 : timeless;
            const TextureDesc& cd = copy->GetTexture()->GetDesc();
            ++wet_made[c], wet_texels[c] += uint64_t(cd.Width) * cd.Height;
          }
        } else {
          static bool said_failed = false;
          if (!said_failed) {
            said_failed = true;
            REXLOG_INFO("[native_x_renderer] wetness: a wet copy could not be made ({})", from ? "the pass" : "no view");
          }
        }
      }
      g_draw->TargetsChanged();
    }
    if (wet_stats && g_device->frames_presented() >= wet_frames + 600) {
      wet_frames = g_device->frames_presented();
      REXLOG_INFO("[native_x_renderer] wet copies (D2203) in the last 600 frames: {} moving ({:.1f} Mtexels), {} the same "
                  "at any time ({:.1f} Mtexels), {} not known yet ({:.1f} Mtexels); {} reliefs read",
                  wet_made[0], double(wet_texels[0]) / 1e6, wet_made[1], double(wet_texels[1]) / 1e6, wet_made[2],
                  double(wet_texels[2]) / 1e6, wet_reliefs);
      std::fill(std::begin(wet_made), std::end(wet_made), 0), std::fill(std::begin(wet_texels), std::end(wet_texels), 0);
      wet_reliefs = 0;
    }
  }
  // The player's own weapon skin (weapon_skin.h): its copies made between draws, as the wet copies are.
  // (Once a frame, at its first draw: the gun's draws that frame use the copies made then.)
  static uint64_t skin_frame = ~0ull;
  if (skin_frame != g_device->frames_presented() && WeaponSkinNow()) {
    skin_frame = g_device->frames_presented();
    bool drew = false;
    Timed(SectionTimers::kSkin, [&] {
      drew = WeaponSkinMake(g_device->device(), g_device->context(), g_device->frames_presented(),
                            g_draw->wet_count() * g_draw->wet_show());
      return drew;
    });
    if (drew) g_draw->TargetsChanged();
  }
  // D428: the grass's white, followed once a frame from the sky's "snowing on the map" (none when the fog pass has not
  // said for 3 s).
  static uint64_t snow_grass_frame = ~0ull;
  if (snow_grass_frame != g_device->frames_presented()) {
    snow_grass_frame = g_device->frames_presented();
    SetSnowFoliageDust(REXCVAR_GET(native_x_renderer_snow_foliage));  // D449
    SetChristmasStorm(REXCVAR_GET(native_x_renderer_christmas_storm));  // D545
    SetChristmasSnowBursts(REXCVAR_GET(native_x_renderer_christmas_snow_bursts));  // D667
    const bool speckle = REXCVAR_GET(native_x_renderer_snow_grass_speckle) && REXCVAR_GET(native_x_renderer_snow_foliage);
    SetSnowGrassSpeckle(speckle);  // D669
    SetSnowUndergrowthWhite(REXCVAR_GET(native_x_renderer_snow_undergrowth_white));  // D542
    SetSnowGroundWhite(!REXCVAR_GET(native_x_renderer_snow_ground_own));  // D536
    SnowGrassStep(REXCVAR_GET(native_x_renderer_snow_grass) ? g_own_sky.SnowGrassTarget() : 0.0f,
                  std::chrono::steady_clock::now() - g_own_sky.SnowGrassAt() < std::chrono::seconds(3));
    // D533: the grass's tint (the undergrowth's colour map) swapped in its draws, in step with D428's white: toward
    // D428's snow albedo (a slightly blue white, 0.76 to 0.84) halved, as the grass's shader doubles the colour map
    // (cm x 2, scaled about it by the grass texture's alpha: its own light and shade). D448 still caps what is
    // brighter than the lying snow. Dust: no dust cover builds up in the renderer yet; when one does, its build-up and
    // the dust's colour (halved likewise) go in this row the same way (the larger build-up wins).
    if (g_draw) {
      const float white = REXCVAR_GET(native_x_renderer_snow_grass_tint) && !speckle ? SnowGrassWhite() : 0.0f;
      const float row[4] = {0.76f * 0.5f, 0.79f * 0.5f, 0.84f * 0.5f, white};
      g_draw->SetGrassTint(row, REXCVAR_GET(native_x_renderer_snow_foliage));
    }
  }
  // D420: the Christmas event's recoloured copies of the game's textures, made between draws as the skin's are.
  static uint64_t xmas_recolour_frame = ~0ull;
  if (xmas_recolour_frame != g_device->frames_presented() && ChristmasRecolourWaiting()) {
    xmas_recolour_frame = g_device->frames_presented();
    bool drew = false;
    Timed(SectionTimers::kXmasRecolour, [&] {
      drew = ChristmasRecolourMake(g_device->device(), g_device->context(), g_device->frames_presented());
      return drew;
    });
    if (drew) g_draw->TargetsChanged();
  }
  // The fog, before the first draw that follows the game's sky dome's (Battlefield 1943: 8ABF56776060E64C, six draws
  // after the water's; with a sky of the renderer's own they are not drawn, but they still come by here).
  // D267 (the user, 30 Nov 2026: "The runway tire tracks are drawing overtop the fog still"): the world's own draws
  // that come after the dome on its targets with the depth test on (decals that multiply the ground's colour, the
  // tracks; lamps' glows; run gf4_draws) are drawn under the fog now: it waits for the first draw that is not one (the
  // effects' layer, the screen's passes). NXR_FOG_EARLY=1: before the first draw after the dome, as before.
  if ((g_fog_ready || g_sky_late) && c.programs[1]) {
    static uint32_t dome_color = 0, dome_depth = 0;
    static const bool fog_early = [] {
      const char* v = std::getenv("NXR_FOG_EARLY");
      return v && *v == '1';
    }();
    const uint32_t* regs = g_registers->values;
    if (g_draw->PixelShaderHash(*c.programs[1]) == 0x8ABF56776060E64Cull) {
      g_fog_dome = true;
      dome_color = regs[0x2001], dome_depth = regs[0x2002];  // RB_COLOR_INFO, RB_DEPTH_INFO
    } else if (g_fog_dome) {
      const uint32_t initiator = regs[rex::graphics::XE_GPU_REG_VGT_DRAW_INITIATOR];
      const bool screen_quad = (initiator >> 16) == 6 && ((initiator >> 6) & 3) == 2;  // six auto-indexed vertices
      const bool world = regs[0x2001] == dome_color && regs[0x2002] == dome_depth && (regs[0x2200] & 2) != 0 &&
                         !screen_quad;  // RB_DEPTHCONTROL's Z_ENABLE
      if (g_sky_late) ApplyLateSky();
      else if (fog_early || !world) ApplyFog();
    }
  }
  std::array<HostTarget*, 5> targets;
  const HostTarget* first_target = nullptr;
  for (uint32_t i = 0; i < 5; ++i) targets[i] = TargetFor(Tiled(c.surfaces[i]), BindingOf(c));
  if (targets[4]) CarryColorIntoDepth(Tiled(c.surfaces[4]), targets[4]);
  for (uint32_t i = 0; i < 5; ++i) {
    if (targets[i]) targets[i]->written = ++g_target_writes;
    if (targets[i] && !first_target) first_target = targets[i];
  }
  // D834: the colour kept again for the reactive mask just before the frame's first effect draw after the sky dome's
  // (D195's particle shaders, the same on every map: smoke, dust, spray, fire, flashes, tracers). What is drawn before
  // it is the picture the history should keep: the decals and glows after the opaque end, the sky, and a plane's own
  // cockpit and nose (its near partition, D833, drawn after D829's copy: between the dome's first draw, into the
  // effects layer, and its main one). E20CB2628975A77D counts only into a target of
  // another size than the output's (the effects' half size layer): at the output's size it is also the painted
  // clouds' (D249). A frame without an effect keeps none, and its mask is 0.
  if (g_temporal && g_scene_view && c.programs[1] && REXCVAR_GET(native_x_renderer_reactive_mask) &&
      REXCVAR_GET(native_x_renderer_reactive_before_effects)) {
    static uint64_t dome_frame = ~0ull, kept_frame = ~0ull;
    const uint64_t frame = g_device->frames_presented();
    const uint64_t ps = g_draw->PixelShaderHash(*c.programs[1]);
    // NXR_EFFECT_SCAN=1 (tests): each distinct pixel shader drawn after the dome, blended, without depth writes, once,
    // with its vertices, target size, blend and depth control words and draws since the dome; 2: every one.
    static const int scan = [] {  // 2: every draw after the dome, blended or not
      const char* v = std::getenv("NXR_EFFECT_SCAN");
      return v ? std::atoi(v) : 0;
    }();
    static uint32_t since_dome = 0;
    if (scan && dome_frame == frame) {
      ++since_dome;
      const uint32_t* r = g_registers->values;
      const uint32_t blend = r[rex::graphics::XE_GPU_REG_RB_BLENDCONTROL0], depth = r[0x2200];
      const bool blended = !((blend & 0x1F) == 1 && ((blend >> 8) & 0x1F) == 0);
      static std::set<uint64_t> said;
      if ((scan >= 2 || (blended && !(depth & 4))) && said.size() < 200 && said.insert(ps).second) {
        REXLOG_INFO("[native_x_renderer] effect scan: pixel shader {:016X}, {} vertices, {} target, "
                    "blend {:08X}, depth {:08X}, {} draws after the dome (frame {})",
                    ps, r[rex::graphics::XE_GPU_REG_VGT_DRAW_INITIATOR] >> 16,
                    first_target && first_target->guest_width == g_profile->output_width ? "output sized" : "another",
                    blend, depth, since_dome, frame);
      }
    }
    if (ps == 0x8ABF56776060E64Cull) {
      dome_frame = frame;
      since_dome = 0;
    } else if (dome_frame == frame && kept_frame != frame) {
      const bool output_sized = first_target && first_target->guest_width == g_profile->output_width &&
                                first_target->guest_height == g_profile->output_height;
      const bool effect = ps == 0x0F79C07341B8A6DAull || ps == 0x2787E655836200FEull || ps == 0x56764E04420DC7EFull ||
                          ps == 0x66C95D39154FF344ull || ps == 0x92E4718A17BA7DE8ull || ps == 0xCB44050787464809ull ||
                          ps == 0xDE60E17F72CE8181ull || (ps == 0xE20CB2628975A77Dull && !output_sized) ||
                          ps == 0x1AA831CDF5B75782ull ||  // a muzzle flash on foot (added, at the output's size)
                          ps == 0xCECF4C44CCC81788ull;    // a plane's guns firing (runs t77, t78: NXR_EFFECT_SCAN)
      if (effect && g_scene_color && g_scene_color->texture) {
        kept_frame = frame;
        static int said = 0;
        if (said < 2) {
          ++said;
          REXLOG_INFO("[native_x_renderer] D834: the colour before the effects kept at frame {}, before pixel shader {:016X}",
                      frame, ps);
        }
        MsaaRead(g_scene_color);
        g_upscaler.KeepBeforeEffects(g_device->context(), g_scene_color->texture);
        g_draw->TargetsChanged();
      }
    }
  }
  // D101: a draw into a target of another size than the game's output (the first color target, else depth) waits for
  // its pipeline. Such passes may be drawn once and resolved: GH Metallica's post-processing mask, drawn at the
  // career's first song load, showed garbage for the session when its draw was skipped on a first run.
  // D128: only while the target is new (its first frames) without a limit; after that within a small budget a frame:
  // a pass the game draws every frame keeps its last frame's image when a draw is skipped, and Battlefield 1943's
  // offscreen passes waited up to 1.1 s for one pipeline, 23 s in a 9-minute session (its shader stutter).
  {
    const bool offscreen = REXCVAR_GET(native_x_renderer_wait_offscreen_pipelines) && first_target &&
                           (first_target->guest_width != g_profile->output_width ||
                            first_target->guest_height != g_profile->output_height);
    const bool new_target = first_target && g_targets.frame() - first_target->created_frame <= 2;
    // D266: a draw into the game's view waits too, within its own budget a frame (a short hitch in place of an
    // object missing for frames: players' vanishing objects while pipelines were built in play, 0.4.8.6 to 0.4.8.9).
    const double scene_ms = REXCVAR_GET(native_x_renderer_scene_pipeline_wait_ms);
    if (offscreen) {
      g_draw->SetWaitForPipelines(true, new_target ? 0.0
                                                   : std::max(0.0, REXCVAR_GET(native_x_renderer_pipeline_wait_budget_ms)));
    } else {
      // D406 (rendering plan stage 3 A2): into a target in its first frames (made at a level's load, or again for a
      // new MSAA setting or size) without the budget: a settings change's pipelines are made in one short hitch, the
      // "preparing" step, instead of their draws missing for the frames they compile in.
      // Measured: the stored set takes about 400 ms to make, longer than a target's first frames, so the wait without
      // the budget lasts until the background preparation is done.
      const bool unbudgeted = new_target || g_draw->MsaaPreparing();
      g_draw->SetWaitForPipelines(first_target && scene_ms > 0.0, unbudgeted ? 0.0 : std::min(scene_ms, 50.0));
    }
  }
  // Profile::box_2d_after_composite: the HUD's draws (and a frame without a 3D view) into the aspect box.
  bool box = g_aspect_box;
  float align = 0.5f;
  bool composite = false, hud = false;
  // (13 Nov 2026: with a HUD scale the HUD's draws are told apart on a 16:9 output too, without the box.)
  const float hud_scale = float(std::clamp(REXCVAR_GET(native_x_renderer_hud_scale), 50.0, 100.0) / 100.0);
  const float minimap_scale = float(std::clamp(REXCVAR_GET(native_x_renderer_minimap_scale), 50.0, 150.0) / 100.0);
  const bool hud_scaled = hud_scale != 1.0f || minimap_scale != 1.0f;
  const bool hide_hud = REXCVAR_GET(native_x_renderer_hide_hud);  // the phases are told apart for it too
  if (g_profile->box_2d_after_composite && (g_aspect_factor != 1.0 || hud_scaled || hide_hud) && targets[0] &&
      targets[0]->guest_width == g_profile->output_width && targets[0]->guest_height == g_profile->output_height) {
    const bool wide = g_aspect_factor != 1.0;
    if (g_hud_phase == 1) composite = true;
    else if (g_hud_phase == 2) box = box || wide, hud = true;
    else if (!g_scene_copied_this_frame && !g_scene_copied_last_frame) box = box || wide, hud = true;
  }
  g_draw->SetHudScale(hud_scale, minimap_scale);
  g_draw->SetAspectBox(box, align);
  // The HUD's draws are placed one by one from their vertex shader's constants (DrawPath::SetHudClassify).
  g_draw->SetHudClassify(hud, REXCVAR_GET(native_x_renderer_hud_layout) == "edges",
                         REXCVAR_GET(native_x_renderer_debug_hud));
  // The main view's draws: their targets kept for the upscaler, and jittered (a view found from the draws only after a
  // frame whose view reached the upscale point, D119).
  bool scene = g_scene_view && (g_temporal || g_gtao_on || g_ssgi_on);
  bool jitter = g_temporal && scene && (!g_auto_views || g_auto_upscaled_last_frame);
  g_draw->SetJitter(jitter, g_upscaler.jitter_x(), g_upscaler.jitter_y(), g_profile->output_width,
                    g_profile->output_height);
  g_draw->SetSceneStart(g_auto_views && !g_scene_view && !g_auto_view_done, g_auto_upscaled_last_frame);
  // The objects' own motion: the upscalers', or the motion blur's (taken at once from its settings).
  g_draw->SetObjectMotion(g_object_motion || (MotionBlurTaps() > 0 && REXCVAR_GET(native_x_renderer_motion_blur_objects)));
  g_draw->SetCameraVote(g_camera_vote);
  // (D204: the sea's debug views, 7 and up, keep the frame as played.)
  g_draw->SetSkipGameSky(SkyOn() && (REXCVAR_GET(native_x_renderer_sky_debug) == 0 || REXCVAR_GET(native_x_renderer_sky_debug) >= 7));
  {
    // The game's own daylight by the sky's hour (sky.h's SkyLightAt, DrawPath::SetOutdoorLight).
    // D247: worked out once a frame, at its first draw, and the same for every draw of the frame. Per draw it was 10
    // to 14 % of this thread (World, SkyLightAt twice, SkyFlashAt, the settings), for 1,500 to 3,000 draws a frame.
    static DrawPath::OutdoorLight light;
    static uint64_t light_frame = ~0ull;
    if (const uint64_t frame = g_device->frames_presented(); frame != light_frame) {
      light_frame = frame;
      light = DrawPath::OutdoorLight{};
      const WorldState world = World();
      const int sky_debug = REXCVAR_GET(native_x_renderer_sky_debug);
      SetSkyLightning(REXCVAR_GET(native_x_renderer_lightning));
      SetParityLightning(REXCVAR_GET(native_x_renderer_parity_lightning));  // D440
      SetSnowNoLightning(REXCVAR_GET(native_x_renderer_snow_no_lightning));  // D457
      SetSkyLightningStep(REXCVAR_GET(native_x_renderer_lightning_step));  // D521
      SetWeatherFixes(REXCVAR_GET(native_x_renderer_lightning_shared), REXCVAR_GET(native_x_renderer_thunder_shelter));  // D649
      SetCloudShadows(REXCVAR_GET(native_x_renderer_cloud_shadows));  // D214
      SetStormSway(REXCVAR_GET(native_x_renderer_storm_sway));
      SetWindShake(REXCVAR_GET(native_x_renderer_wind_shake));  // D515
      g_own_sky.SetStormEdgeSoft(REXCVAR_GET(native_x_renderer_storm_edge_soft));  // D460
      g_own_sky.SetFrostSpec(REXCVAR_GET(native_x_renderer_lens_frost_spec));  // D464
      g_own_sky.SetFrostMeasured(REXCVAR_GET(native_x_renderer_lens_frost_measured),
                                 REXCVAR_GET(native_x_renderer_lens_frost_bend));  // D505
      g_own_sky.SetLensLooks(REXCVAR_GET(native_x_renderer_lens_textured), REXCVAR_GET(native_x_renderer_lens_frost),
                             REXCVAR_GET(native_x_renderer_lens_frost_layer),
                             REXCVAR_GET(native_x_renderer_lens_sparse));  // D451, D452, D455, D458
      SetCloudBuffet(REXCVAR_GET(native_x_renderer_cloud_buffet));  // D269
      SetPhysicalSky(REXCVAR_GET(native_x_renderer_physical_sky));  // D277
      SetCloudSize(float(REXCVAR_GET(native_x_renderer_cloud_width)), float(REXCVAR_GET(native_x_renderer_cloud_depth)),
                   float(REXCVAR_GET(native_x_renderer_cloud_rain)));  // D293
      SetCloudKinds(float(REXCVAR_GET(native_x_renderer_cloud_deck)), float(REXCVAR_GET(native_x_renderer_cloud_deck_height)),
                    float(REXCVAR_GET(native_x_renderer_cloud_deck_depth)), float(REXCVAR_GET(native_x_renderer_cloud_shear)));  // D297
      SetCloudLayers(REXCVAR_GET(native_x_renderer_cloud_weather), float(REXCVAR_GET(native_x_renderer_cloud_mid)),
                     float(REXCVAR_GET(native_x_renderer_cloud_high)));  // D654
      SetAurora(float(REXCVAR_GET(native_x_renderer_aurora)));  // D658
      SetSkyDate(world.day_night ? int(REXCVAR_GET(native_x_renderer_date)) : 0,
                 float(REXCVAR_GET(native_x_renderer_latitude)), world.hour);  // D662
      SetOvercastLight(float(REXCVAR_GET(native_x_renderer_overcast_light)));  // D295
      // D317: the Christmas event's preset sets the snow's state quantities while it is on (christmas.h).
      float temperature = float(REXCVAR_GET(native_x_renderer_temperature));
      float snow_cover = float(REXCVAR_GET(native_x_renderer_snow_cover));
      float rain_here = float(REXCVAR_GET(native_x_renderer_rain_here));
      ChristmasWeather(&temperature, &snow_cover, &rain_here);
      SetRainMap(rain_here, float(REXCVAR_GET(native_x_renderer_ground_wet)));  // D298
      SetWindLocal(float(REXCVAR_GET(native_x_renderer_wind_local)));  // D299
      SetFogGlow(float(REXCVAR_GET(native_x_renderer_fog_glow)));  // D301
      SetSnow(temperature, snow_cover);  // D302
      SetAirHaze(float(REXCVAR_GET(native_x_renderer_air_haze)));  // D296
      SetHaze(float(REXCVAR_GET(native_x_renderer_haze)), float(REXCVAR_GET(native_x_renderer_haze_blur)));  // D444
      // D252: Off / SSR / Planar (native_x_renderer_reflection_mode; -1, from before it, as the old switch says).
      // D253: planar in place of SSR too (the user, 28 Nov 2026: "New planar reflections replace regular SSR as
      // well"): any reflection setting on (1, saved before as SSR, or the old switch) is planar.
      // 0.4.8.4 (TekRantGaming, 28 Nov 2026): with planar for every player who had SSR, 0.4.8.3 drew black textures all
      // over the screen (Daybreak "unplayable", players everywhere; Reflections set to Original cured it in his game).
      // Enhanced (any setting on) is SSR again, as every player had it in 0.4.8.2, and planar is drawn for no one until
      // it is fixed: NXR_PLANAR_REFLECTION=1 (developers) still gives planar for Enhanced.
      static const bool planar_allowed = [] {
        const char* v = std::getenv("NXR_PLANAR_REFLECTION");
        return v && *v == '1';
      }();
      const bool reflection_on = REXCVAR_GET(native_x_renderer_reflection_mode) >= 0
                                     ? REXCVAR_GET(native_x_renderer_reflection_mode) >= 1
                                     : REXCVAR_GET(native_x_renderer_reflections);
      const int32_t reflection_mode = !reflection_on ? 0 : planar_allowed ? 2 : 1;
      SetSeaReflection(reflection_mode >= 1 && SkyOn());
      // (Drawn every native_x_renderer_planar_every frames: the draws kept only on those.)
      g_planar_mode = reflection_mode == 2 && SkyOn();
      const uint64_t planar_every = uint64_t(std::clamp(REXCVAR_GET(native_x_renderer_planar_every), 1, 4));
      g_draw->SetPlanarReflection(g_planar_mode && g_device->frames_presented() % planar_every == 0);
      g_draw->SetPlanarCull(REXCVAR_GET(native_x_renderer_planar_cull));
      // D304: the rain's and the snow's blocker map: the world's draws kept on the frames it is made on (sky.h).
      // (D306: a slice of them each frame.)
      g_draw->SetBlockerKeep(SkyOn() && g_own_sky.BlockerDue(g_device->frames_presented()), g_own_sky.BlockerSlice(),
                             g_own_sky.BlockerSlices());
      SetHorizonHaze(REXCVAR_GET(native_x_renderer_horizon_haze) && SkyOn());  // D238
      g_draw->SetOwnSeaReflection(SeaReflection());
      // D837: the sea's mask for the reactive mask too (made at the upscale resolve, with or without the fog).
      g_draw->SetSeaMaskWanted(g_temporal && REXCVAR_GET(native_x_renderer_reactive_mask) &&
                               REXCVAR_GET(native_x_renderer_reactive_sea) > 0.0);
      // D240: the sea's cube maps as the hour's sky with the renderer's sky on, with or without its reflection.
      const bool sea_sky = SeaReflection() || (REXCVAR_GET(native_x_renderer_sea_sky) && SkyOn());
      g_draw->SetOwnSeaSky(sea_sky);
      if (float z[3], h[3]; sea_sky && g_own_sky.SeaSkyColours(z, h)) g_draw->SetSeaSky(z, h);
      if (float sea; g_own_sky.SeaLevel(&sea)) g_draw->SetSeaLevel(sea);  // D205
      // D191 (experimental, off: not yet seen working in a match): the window glass's own reflection.
      g_draw->SetOwnGlassReflection(SeaReflection() && REXCVAR_GET(native_x_renderer_glass_reflections));
      g_fog_wanted = world.fog > 0.001f || world.ground_fog > 0.001f || world.weather > 0.45f || sky_debug == 4 || sky_debug == 5 ||
                     SeaReflection() ||
                     sky_debug == 6 || REXCVAR_GET(native_x_renderer_rain_lens) || REXCVAR_GET(native_x_renderer_wetness) ||
                     (REXCVAR_GET(native_x_renderer_sky) && !SkyForcedOff());  // (the clouds over the view are laid with it)  // (the lens's water needs the sea's height)
      // D175: the night's lights come on as the cycle's sun sets (from 4 degrees up) and are full 6 degrees under.
      {
        float dark = 0.0f;
        if (world.day_night) {
          const float t = std::clamp((SkyLightAt(world.hour, world.weather).sun_elevation - 4.0f) / -10.0f, 0.0f, 1.0f);
          dark = t * t * (3.0f - 2.0f * t);
        }
        g_cycle_dark.store(dark, std::memory_order_relaxed);
      }
      if (world.day_night && REXCVAR_GET(native_x_renderer_sky_light)) {
        // (D295: under the clouds as they are drawn; as SkyLightAt where none are known, at night, and before.)
        const SkyLight at = SkyLightUnderClouds(world.hour, world.weather);
        light.on = true;
        light.sea = at.sea;
        light.game_sky = !SkyOn();  // the game's own sky is drawn: tinted by the hour
        for (int i = 0; i < 3; ++i) light.key[i] = at.key[i], light.sky[i] = at.sky[i], light.ground[i] = at.ground[i];
        // D302: snow lying round the eye throws light up (the ground's light, from below: undersides, the shade's side
        // of a soldier or a vehicle), half as much again over a whole cover. None without snow.
        if (const float snow = g_own_sky.SnowHere(); snow > 0.0f)
          for (int i = 0; i < 3; ++i) light.ground[i] *= 1.0f + 0.5f * snow;
        for (int i = 0; i < 3; ++i) light.painted[i] = at.painted[i];
        // The storm's lightning: for its moment the sky's light on everything, and the painted sky, flash blue-white.
        if (const float flash = SkyFlashAt(world.cloud_seconds, world.storm).light; flash > 0.0f) {  // (D208: the match's)
          const float tint[3] = {0.72f, 0.8f, 1.0f};
          for (int i = 0; i < 3; ++i) {
            light.sky[i] += flash * 0.9f * tint[i];
            light.ground[i] += flash * 0.6f * tint[i];
            light.painted[i] += flash * 0.5f * tint[i];
          }
        }
        // The aurora's glow (the user, 19 Dec 2026: "give it realistic ambient glow into the world").
        if (float glow[3]; AuroraGlow(at.sun_elevation, world.cloud_seconds, glow))
          for (int i = 0; i < 3; ++i) light.sky[i] += glow[i], light.ground[i] += 0.4f * glow[i], light.painted[i] += 0.5f * glow[i];
        // Community Night 1's neon80s theme (TekRantGaming, 3 Dec 2026: "the ambient colours, like everything"): the
        // light on the world in neon, as bright as it was and a little more: the moon's a pink violet, the sky's a
        // purple, what the ground gives back a magenta.
        if (const Disco d = DiscoNow(); d.theme == 1 && d.theme_amount > 0.001f) {
          const float t = std::clamp(d.theme_amount, 0.0f, 1.0f);
          auto neon = [t](float* c, const float* col, float times) {
            const float l = 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2];
            const float own = std::sqrt(std::max(0.2126f * col[0] + 0.7152f * col[1] + 0.0722f * col[2], 0.05f));
            for (int i = 0; i < 3; ++i) c[i] += (col[i] / own * l * times - c[i]) * t * 0.85f;
          };
          // (Softer and brighter, TekRantGaming on run cn1_t14: "a little too dark and too intense": each colour a
          // quarter toward white, and about two thirds over a plain night's light where it was a fifth under.)
          static constexpr float kKey[3] = {0.85f, 0.588f, 1.0f}, kSky[3] = {0.7f, 0.362f, 1.0f},
                                 kGround[3] = {1.0f, 0.4f, 0.775f};
          neon(light.key, kKey, 2.0f);
          neon(light.sky, kSky, 2.3f);
          neon(light.ground, kGround, 2.1f);
          neon(light.painted, kSky, 2.0f);
        }
        // Wake Island's show, the club's songs: the light on the world in the beat's colour, flaring on the beat.
        if (const Disco d = DiscoNow(); (d.show == 2 || d.show == 3) && d.show_amount > 0.001f) {
          const float t = std::clamp(d.show_amount, 0.0f, 1.0f) * 0.55f;
          const float beat = 1.2f + 2.2f * std::clamp(d.pulse, 0.0f, 1.0f);
          const float cl = std::sqrt(std::max(0.2126f * d.color[0] + 0.7152f * d.color[1] + 0.0722f * d.color[2], 0.05f));
          auto club = [&](float* c, float times) {
            const float l = 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2];
            for (int i = 0; i < 3; ++i) c[i] += (d.color[i] / cl * l * times * beat - c[i]) * t;
          };
          club(light.key, 1.0f);
          club(light.sky, 1.2f);
          club(light.ground, 1.0f);
          club(light.painted, 1.0f);
        }
        // Where the light comes from: the sun, or once it is down the moon (opposite it), never under 5 degrees.
        if (REXCVAR_GET(native_x_renderer_sky_sun_moves)) {
          const bool moon = at.sun_elevation < -1.5f;
          const float rad = 3.14159265f / 180.0f;
          light.turn = true;
          light.azimuth = (SkyNoonAzimuth() - at.sun_turn + (moon ? 180.0f : 0.0f)) * rad;
          light.elevation = std::max(moon ? -at.sun_elevation : at.sun_elevation, 5.0f) * rad;
          if (moon && SkyDated()) {  // D662: the moon where it is
            float to[3], power = 1.0f;
            NightLightFrom(world.hour, to, power);
            light.azimuth = std::atan2(to[0], to[2]);
            light.elevation = std::max(std::asin(std::clamp(to[1], -1.0f, 1.0f)), 5.0f * rad);
          }
          // While it rains (sky.cpp's rain: from 55% of the weather) the shadows go steep.
          light.steep = std::clamp((world.weather - 0.55f) / 0.4f, 0.0f, 1.0f);
          // D302: and while snow falls here (its sky an overcast): the snow's cover then keeps off what is under
          // something from nearly straight above, not what a low building shades from a low sun.
          light.steep = std::max(light.steep, std::clamp((g_own_sky.SnowFallingHere() - 0.1f) / 0.4f, 0.0f, 1.0f));
        }
      }
      // NXR_LIGHT_TEST=<nine numbers> (a developer's check of the mapping): the multipliers themselves, the sun's
      // r, g, b, the sky's and the ground's.
      static const std::vector<float> test = [] {
        std::vector<float> out;
        for (const char* q = std::getenv("NXR_LIGHT_TEST"); q && *q;) {
          char* e = nullptr;
          const float v = std::strtof(q, &e);
          if (e == q) break;
          out.push_back(v);
          q = *e == ',' ? e + 1 : e;
        }
        return out;
      }();
      if (test.size() == 9) {
        light.on = true;
        for (int i = 0; i < 3; ++i) light.key[i] = test[i], light.sky[i] = test[3 + i], light.ground[i] = test[6 + i];
      }
    }
    g_draw->SetOutdoorLight(light);
    static bool said_dir = false;
    float dir[3];
    if (!said_dir && g_draw->GameLightDir(dir)) {
      said_dir = true;
      REXLOG_INFO("[native_x_renderer] the game's outdoor light direction: {:.4f} {:.4f} {:.4f}", dir[0], dir[1], dir[2]);
    }
  }
  g_draw->SetProjectionVote((g_gtao_on || g_ssgi_on) && g_scene_view && !g_gtao_done);
  // The terrain's draws: the ground probe's (terrain.h), and the night's lights' camera (D163).
  g_draw->SetTerrainCapture(g_scene_view && !g_gtao_done && (g_opaque_moment || NightLightsWanted() || SkyOn() || FogOn()) ? &g_terrain : nullptr);
  // D427: the main view's camera in every depth partition, for the Christmas pieces (ChristmasView).
  g_draw->SetXmasViewCapture(g_scene_view && !g_gtao_done && ChristmasOn());
  // D217: the same models' bodies wet in the rain, by day or night.
  g_draw->SetWetModels(g_scene_view && !g_night_model_counts.empty() ? &g_night_model_counts : nullptr, &g_wet_model_clears);
  // D163: the models with lamps (a jeep's headlights), at night.
  g_draw->SetModelLamps(g_scene_view && !g_night_model_counts.empty() && NightPassOn() &&
                                REXCVAR_GET(native_x_renderer_night_lamps) > 0.0
                            ? &g_night_model_counts
                            : nullptr,
                        &ReportNightModelDraw);
  // D222: the buildings' standing parts, while the rooms may be lit.
  g_draw->SetIntactAll(RoomsPartsDiag());
  g_draw->SetXmasHutPlaces(ChristmasOn() ? &g_xmas_hut_places : nullptr);  // D422
  // (D422: and while the Christmas event is on, by day too: the sweets stand only on the roofs drawn.)
  g_draw->SetIntactParts(g_scene_view && !g_room_intact_counts.empty() &&
                                 (g_cycle_dark.load(std::memory_order_relaxed) > 0.0f || ChristmasOn())
                             ? &g_room_intact_counts
                             : nullptr,
                         &NoteIntactPart);
  std::array<DrawPath::Copy, 2> copies;
  for (uint32_t i = 0; i < c.copy_count; ++i) {
    copies[i] = {c.copies[i].address, c.data.data() + c.copies[i].offset, c.copies[i].size};
  }
  // D179: the effects' layer before the effects: the game draws its sky dome into the half size layer first
  // (E059F66662ECF0A4; not drawn with a sky of the renderer's own, but its draws still come by here), then the
  // effects. At the first other draw into that target, its texture is kept.
  if (NightPassOn() && c.programs[1] && targets[0] && !targets[0]->depth && targets[0]->samples == 1 &&
      targets[0]->texture && REXCVAR_GET(native_x_renderer_night_glow) > 0.0) {
    const bool dome = g_draw->PixelShaderHash(*c.programs[1]) == 0xE059F66662ECF0A4ull;
    if (dome && targets[0]->guest_width != g_profile->output_width) {
      g_night_glow_dome_into = targets[0];
    } else if (!dome && g_night_glow_dome_into == targets[0] &&
               g_night_glow_before_frame != g_device->frames_presented()) {
      using namespace Diligent;
      const TextureDesc& have = targets[0]->texture->GetDesc();
      if (!g_night_glow_before || g_night_glow_before->GetDesc().Width != have.Width ||
          g_night_glow_before->GetDesc().Height != have.Height || g_night_glow_before->GetDesc().Format != have.Format) {
        g_night_glow_before.Release();
        TextureDesc d;
        d.Name = "NativeXRenderer night effects' layer before them";
        d.Type = RESOURCE_DIM_TEX_2D;
        d.Width = have.Width, d.Height = have.Height;
        d.Format = have.Format;
        d.Usage = USAGE_DEFAULT;
        d.BindFlags = BIND_SHADER_RESOURCE;
        g_device->device()->CreateTexture(d, nullptr, &g_night_glow_before);
      }
      if (g_night_glow_before) {
        MsaaRead(targets[0]);
        g_device->context()->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
        CopyTextureAttribs copy{targets[0]->texture, RESOURCE_STATE_TRANSITION_MODE_TRANSITION, g_night_glow_before,
                                RESOURCE_STATE_TRANSITION_MODE_TRANSITION};
        g_device->context()->CopyTexture(copy);
        g_night_glow_before_frame = g_device->frames_presented();
        g_night_glow_before_of = targets[0];
        g_draw->TargetsChanged();
      }
    }
  }
  // D195: which pixel shaders draw the effects (into the effects' layer after its sky dome), named once each.
  if (NightPassOn() && c.programs[1] && targets[0] && targets[0] == g_night_glow_dome_into) {
    static std::mutex said_mutex;
    static std::set<uint64_t> said;
    const uint64_t h = g_draw->PixelShaderHash(*c.programs[1]);
    std::lock_guard lock(said_mutex);
    if (h != 0xE059F66662ECF0A4ull && said.size() < 64 && said.insert(h).second)
      REXLOG_INFO("[native_x_renderer] night: an effect drawn by pixel shader {:016X}", h);
  }
  g_draw->TakePackedRead();
  // native_x_renderer_hide_hud: the HUD's draws (after the composite of a frame with a 3D view) not drawn.
  if (!(hide_hud && g_hud_phase == 2))
    g_draw->Draw(c.programs[0] ? *c.programs[0] : StateTracker::kNoProgram,
                 c.programs[1] ? *c.programs[1] : StateTracker::kNoProgram, std::span(copies.data(), c.copy_count),
                 targets, g_tiling);
  if (composite) g_hud_phase = 2;
  // D162: the night on the game's composite, the first draw into a target of the output size after the scene's copy
  // (Battlefield 1943: its bloom chain draws only smaller targets in between): the picture with the game's bloom and
  // exposure, before the HUD drawn over it.
  if (g_night_pending && targets[0] && targets[0]->guest_width == g_profile->output_width &&
      targets[0]->guest_height == g_profile->output_height) {
    g_night_pending = false;
    HostTarget* t = targets[0];
    if (t->texture && t->view && t->samples == 1) {
      NightSettings night;
      const bool depth = g_night_depth && g_night_depth_frame == g_device->frames_presented();
      // The depth's coordinates from the target's: its texture may be larger than the output (the EDRAM's pitch).
      const TextureDesc& desc = t->texture->GetDesc();
      const float view_w = float(t->scale.HostWidth(g_profile->output_width));
      const float view_h = float(t->scale.HostHeight(g_profile->output_height));
      const bool world = g_night_world && g_night_world_frame == g_device->frames_presented();
      // Each depth with its own share of its texture (with an upscaler the textures can differ from the target's).
      const float to_u = view_w > 0 ? float(desc.Width) / view_w : 1.0f;
      const float to_v = view_h > 0 ? float(desc.Height) / view_h : 1.0f;
      // D175: the scene as the cycle drew it, with the lights only, as strong as the hour is dark.
      const float amount = NightLightsAmount();
      night.glow = float(std::clamp(REXCVAR_GET(native_x_renderer_night_glow), 0.0, 8.0)) * amount;
      // D1201: at night the effects' own light on the scene and their glow (muzzle flashes, explosions) at 60% (Reduce
      // flashing lights' Reduced) or 35% (Minimal).
      if (const int flash_level = FlashLevel()) night.glow *= flash_level == 2 ? 0.35f : 0.6f;
      // D539: with the Christmas bulbs lit the lamps' light at full strength, the level's own lamps given the darkness's
      // share of it (BuildNightCamera), the bulbs theirs.
      const bool xmas_lights = XmasLightsOn();
      g_level_lamps_share = xmas_lights ? amount : 1.0f;
      night.lamps = float(std::clamp(REXCVAR_GET(native_x_renderer_night_lamps), 0.0, 8.0)) * (xmas_lights ? 1.0f : amount);
      night.debug = REXCVAR_GET(native_x_renderer_night_debug);
      night.bloom = REXCVAR_GET(native_x_renderer_lamp_bloom) ? 1.0f : 0.0f;
      night.flare = REXCVAR_GET(native_x_renderer_lens_flare) ? 1.0f : 0.0f;
      // D639 (the user, 15 Dec 2026: "Yes, take both off", for FPS): no lens flare while the pass runs for the
      // Christmas bulbs alone (the event by day); the night's lamps keep theirs.
      if (XmasLightsOn() && !NightPassOn() && !XmasLookOld()) night.flare = 0.0f;
      night.seen_pass = REXCVAR_GET(native_x_renderer_night_lamp_visibility_pass);
      night.timing = REXCVAR_GET(native_x_renderer_gpu_sections);
      night.sphere_tiles = REXCVAR_GET(native_x_renderer_night_tiles_exact);  // hotfix 0.4.8.11
      // BF_NIGHT_AB=1 (tests): the lamps' visibility pass on and off by turns, 600 frames each (a stats line's span),
      // so both ways are timed in one run over the same scene.
      static const bool night_ab = [] {
        const char* v = std::getenv("BF_NIGHT_AB");
        return v && *v == '1';
      }();
      if (night_ab) night.seen_pass = AbPhase() == 0;
      // BF_NIGHT_FX_AB=1 (tests): the effects' lights' compute search and the old pixel pass by turns, 600 frames each.
      static const bool fx_ab = [] {
        const char* v = std::getenv("BF_NIGHT_FX_AB");
        return v && *v == '1';
      }();
      if (fx_ab) night.compute_lights = AbPhase() == 0;
      // BF_NIGHT_TILES_AB=1 (tests): the lights' screen tiles and all lights for every pixel by turns, 600 frames each.
      static const bool tiles_ab = [] {
        const char* v = std::getenv("BF_NIGHT_TILES_AB");
        return v && *v == '1';
      }();
      if (tiles_ab) night.tiles = AbPhase() == 0;
      // D177: the cycle's midnight draws the scene about a twelfth as bright as the game's day.
      night.scene_gain = 1.0f + 11.0f * g_cycle_dark.load(std::memory_order_relaxed);
      // D529: the air that shows the lights, from this frame's fog (sky.cpp's Fill: the distance fog's haze, the
      // storm's low mist) and the rain, its scatter times 8 (NXR_AIR_LIGHT): the fog pass's air at its thickest hides at about
      // a kilometre, where a lamp's glow would barely show, and a lamp in a mist is seen to glow far nearer than that.
      // NXR_AIR_LIGHT=0: none; a number: the gain instead.
      {
        static const float air_gain = [] {
          const char* v = std::getenv("NXR_AIR_LIGHT");
          return v && *v ? float(std::atof(v)) : 8.0f;
        }();
        const Sky::Inputs& fi = g_fog_in;
        auto smooth = [](float a, float b, float x) {
          const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
          return t * t * (3.0f - 2.0f * t);
        };
        const float weather = std::clamp(fi.weather, 0.0f, 1.0f), fog = std::clamp(fi.fog, 0.0f, 1.0f);
        const float mist = smooth(0.45f, 1.0f, weather), gale = smooth(0.75f, 1.0f, weather);
        float sea = 0.0f;
        g_own_sky.SeaLevel(&sea);
        night.air[0] = air_gain * (fog * fog * 0.0035f + mist * 0.0006f);
        night.air[1] = 500.0f + (300.0f - 500.0f) * mist * (1.0f - fog);
        night.air[2] = air_gain * (mist * 0.0035f + gale * 0.022f);
        night.air[3] = 0.3f * (28.0f + (60.0f - 28.0f) * mist + (12.0f - (28.0f + (60.0f - 28.0f) * mist)) * gale);
        night.air[4] = sea;
        night.air[5] = air_gain * 0.004f * smooth(0.55f, 0.95f, weather);
        // How far into a light's range its glow in the air reaches (NXR_AIR_REACH; the user, 13 Dec 2026: "Reduce the
        // cone length and amount of light dispersed through the fog").
        static const float air_reach = [] {
          const char* v = std::getenv("NXR_AIR_REACH");
          return v && *v ? float(std::atof(v)) : 0.5f;
        }();
        night.air[6] = air_reach;
        // D539 (the user, 14 Dec 2026: "Make it stronger, with a glow like we did the lamp light in fog"): while the
        // Christmas bulbs light, the event's falling snow shows them in the air, at least NXR_XMAS_AIR a metre (0.015;
        // the rain's own at its heaviest is 0.032) wherever the eye is.
        if (XmasLightsOn()) {
          static const float xmas_air = [] {
            const char* v = std::getenv("NXR_XMAS_AIR");
            return v && *v ? float(std::atof(v)) : 0.015f;
          }();
          night.air[5] = std::max(night.air[5], xmas_air);
          // The glow round each bulb kept close to it (the user, 14 Dec 2026: "I think the bloom radius is what's too
          // large around each bulb"): its share of the light's range NXR_XMAS_AIR_REACH (0.25: 2.5 m round a tinsel
          // bulb, 1.75 m round a palm's; a lamp's is half its range). The level's lamps are out by the event's day.
          static const float xmas_reach = [] {
            const char* v = std::getenv("NXR_XMAS_AIR_REACH");
            return v && *v ? float(std::atof(v)) : 0.25f;
          }();
          night.air[6] = std::min(night.air[6], xmas_reach);
        }
        if (night.lamps <= 0.0f && night.glow <= 0.0f) night.air[0] = night.air[2] = night.air[5] = 0.0f;
      }
      NightFrame f;
      f.depth = depth ? g_night_depth.RawPtr() : nullptr;
      f.depth_uv[0] = to_u * g_night_depth_uv[0], f.depth_uv[1] = to_v * g_night_depth_uv[1];
      f.world = world ? g_night_world->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE) : nullptr;
      f.world_uv[0] = to_u * g_night_world_uv[0], f.world_uv[1] = to_v * g_night_world_uv[1];
      // D163: the effects' layer covers the view (half its size).
      if (g_night_glow && g_night_glow_frame == g_device->frames_presented()) {
        f.glow = g_night_glow->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
        f.glow_uv[0] = to_u, f.glow_uv[1] = to_v;
      }
      // D163: the camera and the lamps it shows.
      if (BuildNightCamera(f, to_u, to_v, night)) {
        f.lights = g_night_frame_lights.data(), f.light_count = uint32_t(g_night_frame_lights.size());
        f.sprites = g_night_frame_sprites.data(), f.sprite_count = uint32_t(g_night_frame_sprites.size());
      }
      // BF_NIGHT_PARTS=1 (tests): the night pass's parts off by turns, 600 frames each, to time each: all on, the lens
      // flare off, the lamps' bloom off, the lamps' light on the scene off (their glass and bloom kept).
      static const bool parts = [] {
        const char* v = std::getenv("BF_NIGHT_PARTS");
        return v && *v == '1';
      }();
      if (parts) {
        const uint64_t part = (g_device->frames_presented() / 600) % 4;
        if (part == 1) night.flare = 0.0f;
        if (part == 2) night.bloom = 0.0f;
        if (part == 3) f.light_count = 0;
      }
      MsaaWrite(t);
      if (!AbOff("night")) g_night.Apply(g_device->device(), g_device->context(), t->texture, t->view, f, night);
      // The player's weapon skin's overlay (its storm's light, its cloud), kept from the scene's end for here.
      if (g_skin_overlay_frame == g_device->frames_presented() && g_skin_overlay.depth_srv && view_w > 0 && view_h > 0) {
        g_skin_overlay_frame = ~0ull;
        g_skin_overlay.color = t->texture;
        g_skin_overlay.width = uint32_t(view_w), g_skin_overlay.height = uint32_t(view_h);
        WeaponSkinBloom(g_device->device(), g_device->context(), g_skin_overlay);
      }
      t->written = ++g_target_writes;
      g_draw->TargetsChanged();
    }
  }
  // D168: the picture in picture scope. On the game's composite (after the night), while the view is not zoomed, the
  // finished scene is remembered, and from there the game's own scope mask pass is watched for (DrawPath::IsScopeMask:
  // a sniper scope's only; a sight's zoom, a vehicle's or a menu's has none). Right after that pass, the lens (its
  // middle, the game's reticle in it) and the world around it are drawn over the pass's picture, before the HUD.
  if (g_scope_pending && targets[0] && targets[0]->guest_width == g_profile->output_width &&
      targets[0]->guest_height == g_profile->output_height) {
    g_scope_pending = false;
    HostTarget* t = targets[0];
    ScopeCamera camera;
    float zoom = 1.0f;
    if (t->texture && t->view && t->samples == 1 &&
        ScopeView(camera.right, camera.up, camera.back, camera.tan_half_v, zoom)) {
      if (zoom > 0.97f) {
        // With the view's depth at its end (taken for the scope too): the first person weapon left out.
        // Its coordinates from the target's, as the night's: the target's texture may be larger than the view.
        const bool depth = g_night_depth && g_night_depth_frame == g_device->frames_presented();
        const TextureDesc& desc = t->texture->GetDesc();
        const float view_w = float(t->scale.HostWidth(g_profile->output_width));
        const float view_h = float(t->scale.HostHeight(g_profile->output_height));
        const float uv[2] = {(view_w > 0 ? float(desc.Width) / view_w : 1.0f) * g_night_depth_uv[0],
                             (view_h > 0 ? float(desc.Height) / view_h : 1.0f) * g_night_depth_uv[1]};
        MsaaRead(t);
        g_scope.Remember(g_device->device(), g_device->context(), t->texture, camera, depth ? g_night_depth.RawPtr() : nullptr,
                         uv);
      }
      const int research = ScopeResearch(zoom < kScopeZoom);
      g_scope_research_frame = g_scope_research_frame || research != 0;
      g_draw->SetScopeFrame(true, research);
      if (research) {
        REXLOG_INFO("[native_x_renderer] scope research: the composite on {}", fmt::ptr(t));
        ScopeProbe("the composite", t->texture);
      }
    }
  }
  if (g_draw->TakeScopeMaskDrawn() && targets[0] && targets[0]->texture && targets[0]->view &&
      targets[0]->samples == 1) {
    HostTarget* t = targets[0];
    ScopeCamera camera;
    float zoom = 1.0f;
    // Zoomed as a sniper scope zooms, too: the same pass blurs the view as the soldier spawns (run v41scope7).
    const bool noted = ScopeView(camera.right, camera.up, camera.back, camera.tan_half_v, zoom);
    if (noted && zoom >= kScopeZoom) ++g_scope_unzoomed;  // the periodic log: whether its shaders are a scope's alone
    if (noted && zoom < kScopeZoom) {
      if (g_scope_research_frame) ScopeProbe("before the scope's pass", t->texture);
      MsaaWrite(t);
      g_scope.Apply(g_device->device(), g_device->context(), t->texture, t->view, camera);
      t->written = ++g_target_writes;
      g_draw->TargetsChanged();
      {  // the game's reticle, drawn later with the HUD, cut to the lens (until the present)
        const TextureDesc& d = t->texture->GetDesc();
        int l, tp, r, b;
        Scope::LensSquare(d.Width, d.Height, l, tp, r, b);
        g_draw->SetScopeClip(l, tp, r, b);
      }
      g_scope_mask_seen = true;
      if (g_scope_research_frame) {
        REXLOG_INFO("[native_x_renderer] scope research: the scope's pass on {}", fmt::ptr(t));
        ScopeProbe("after the scope's pass", t->texture);
        g_scope_probe_texture = t->texture;
      }
    }
  }
  // D168 research: in a logged frame, the output's pixels after each of its draws (which of them paints the game's black
  // ring and its reticle in a steady scoped frame: there the game's composite and HUD, no mask pass, run v41scope13).
  if (g_scope_research_frame && targets[0] && targets[0]->texture && targets[0]->samples == 1 &&
      targets[0]->guest_width == g_profile->output_width && targets[0]->guest_height == g_profile->output_height &&
      g_scope_draw_probes < 220) {
    ++g_scope_draw_probes;
    ScopeProbe(fmt::format("after draw {}", g_scope_draw_probes).c_str(), targets[0]->texture);
  }
  // D113: which depth resolve's words the draw read, for a depth target at a color target's EDRAM.
  uint32_t packed = g_draw->TakePackedRead();
  const ResolvedTexture* words = packed ? g_resolved.FindNewest(packed) : nullptr;
  for (uint32_t i = 0; i < 4; ++i) {
    if (!targets[i]) continue;
    targets[i]->words_from = words ? packed : 0;
    targets[i]->words_from_resolve = words ? words->last_resolve : 0;
  }
  // D124: a draw of the 2D layer after the view, its inline vertices' positions (big-endian floats, x and y first) for
  // frame generation's motion; its kind: its shaders, vertex count, stride and primitive type.
  if (g_frame_generation && !g_present_with_swaps && g_profile->overlay_motion && g_view_ended && c.copy_count == 1 &&
      c.programs[0]) {
    uint32_t initiator = g_registers->values[rex::graphics::XE_GPU_REG_VGT_DRAW_INITIATOR];
    uint32_t primitive = initiator & 0x3F, count = initiator >> 16;
    const Command::Copy& copy = c.copies[0];
    uint32_t stride = count ? copy.size / count : 0;
    if (stride >= 8) {
      g_overlay_positions.resize(size_t(count) * 2);
      const uint8_t* data = c.data.data() + copy.offset;
      for (uint32_t i = 0; i < count * 2; ++i) {
        uint32_t word;
        std::memcpy(&word, data + size_t(i / 2) * stride + (i & 1) * 4, 4);
        word = rex::byte_swap(word);
        std::memcpy(&g_overlay_positions[i], &word, 4);
      }
      struct {
        uint64_t vertex_shader, pixel_shader;
        uint32_t count, stride, primitive, unused;
      } kind{c.programs[0]->hash, c.programs[1] ? c.programs[1]->hash : 0, count, stride, primitive, 0};
      g_overlay_motion.Add(XXH3_64bits(&kind, sizeof(kind)), c.programs[0]->hash, primitive, g_overlay_positions.data(),
                           count);
    }
  }
  if (g_auto_views && g_draw->TakeSceneStarted()) {  // D119: this draw started the main 3D view
    g_marks.Mark(g_device->device(), g_device->context(), kMarkView);
    g_scene_view = scene = true;
    g_scene_color = g_scene_depth = nullptr;
    // The game's 3D view on the GPU (SectionTimers kMainView), found from the draws too (27 Nov 2026: with auto views
    // the view's command never starts it).
    if (g_device) g_sections.Begin(g_device->device(), g_device->context(), SectionTimers::kMainView);
  }
  if (scene && targets[0] && targets[0]->guest_width == g_profile->output_width &&
      targets[0]->guest_height == g_profile->output_height) {
    g_scene_color = targets[0];
    g_scene_color_surface = Tiled(c.surfaces[0]);
    if (targets[4]) g_scene_depth = targets[4];
  }
}

// ClearF(dev, flags, rect, color*, Z (f1), stencil): bits 0-3 clear RT0-3, 0x10 depth, 0x20 stencil. The
// targets are the ones bound when ClearF ran, and the color what it pointed to then.
// A rectangle of guest pixels on a host target at its scale (the render scale, D37; the reduced one in an upscaled
// view, D49).
Blitter::Rect HostRect(const RenderScale& scale, const Blitter::Rect& r) {
  int32_t x0 = scale.HostX(r.x), y0 = scale.HostY(r.y);
  return Blitter::Rect{x0, y0, uint32_t(scale.HostX(int64_t(r.x) + r.width) - x0),
                       uint32_t(scale.HostY(int64_t(r.y) + r.height) - y0)};
}

// `r` (guest pixels) within the target, and whether it covers it whole.
bool ClipToTarget(const HostTarget& target, Blitter::Rect& r) {
  int32_t x1 = std::clamp(r.x, 0, int32_t(target.guest_width));
  int32_t y1 = std::clamp(r.y, 0, int32_t(target.guest_height));
  int32_t x2 = std::clamp(int32_t(int64_t(r.x) + r.width), x1, int32_t(target.guest_width));
  int32_t y2 = std::clamp(int32_t(int64_t(r.y) + r.height), y1, int32_t(target.guest_height));
  r = {x1, y1, uint32_t(x2 - x1), uint32_t(y2 - y1)};
  return x1 == 0 && y1 == 0 && r.width == target.guest_width && r.height == target.guest_height;
}

// The blitter's fills are single-sampled (D80): a multisampled target's part is not cleared, logged once.
bool FillableTarget(const HostTarget& target) {
  if (target.samples <= 1) return true;
  static bool logged = false;
  if (!logged) {
    logged = true;
    REXLOG_WARN("[native_x_renderer] a clear of part of a {}x{} target with {} samples was skipped: not supported",
                target.guest_width, target.guest_height, target.samples);
  }
  return false;
}

// Clears a color target's rectangle (guest pixels, within it): the whole target through DiligentCore, a part of it
// filled by the blitter (D80).
void ClearColorRect(HostTarget* target, Blitter::Rect r, const float color[4]) {
  if (ClipToTarget(*target, r)) {
    g_device->recorder().Do([view = target->view, msaa = target->msaa_view,
                             c = std::array<float, 4>{color[0], color[1], color[2], color[3]}](
                                IDeviceContext* context) mutable {
      context->SetRenderTargets(1, &view, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
      context->ClearRenderTarget(view, c.data(), RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
      if (msaa) {  // host MSAA: the twin too, and both are then alike
        context->SetRenderTargets(1, &msaa, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
        context->ClearRenderTarget(msaa, c.data(), RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
      }
    });
    if (target->msaa_view) target->msaa_stale = target->single_stale = target->msaa_delta = false;
  } else if (r.width && r.height && FillableTarget(*target)) {
    g_blit.FillColor(g_device->context(), target->view, HostRect(target->scale, r), color);
    if (target->msaa_view) g_blit.FillColor(g_device->context(), target->msaa_view, HostRect(target->scale, r), color);
  }
  target->written = ++g_target_writes;
  if (g_draw) g_draw->TargetsChanged();
}

// The same for a depth-stencil target's depth and/or stencil.
void ClearDepthStencilRect(HostTarget* target, Blitter::Rect r, bool depth, float z, bool stencil, uint8_t s) {
  if (ClipToTarget(*target, r)) {
    CLEAR_DEPTH_STENCIL_FLAGS clear_flags = CLEAR_DEPTH_FLAG_NONE;
    if (depth) clear_flags |= CLEAR_DEPTH_FLAG;
    if (stencil) clear_flags |= CLEAR_STENCIL_FLAG;
    if (depth) NoteDepthClear();
    g_device->recorder().Do([view = target->view, msaa = target->msaa_view, clear_flags, z, s](IDeviceContext* context) {
      context->SetRenderTargets(0, nullptr, view, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
      context->ClearDepthStencil(view, clear_flags, z, s, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
      if (msaa) {  // host MSAA: the twin too; alike once the depth is cleared (the stencil is not carried)
        context->SetRenderTargets(0, nullptr, msaa, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
        context->ClearDepthStencil(msaa, clear_flags, z, s, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
      }
    });
    if (target->msaa_view && depth) target->msaa_stale = target->single_stale = false;
  } else if (r.width && r.height && FillableTarget(*target)) {
    g_blit.FillDepthStencil(g_device->context(), target->view, HostRect(target->scale, r), depth, z, stencil, s);
    if (target->msaa_view)
      g_blit.FillDepthStencil(g_device->context(), target->msaa_view, HostRect(target->scale, r), depth, z, stencil, s);
  }
  target->written = ++g_target_writes;
  if (g_draw) g_draw->TargetsChanged();
}

// D267, fifth step: the fog before the view's depth is cleared, if it is still waiting in this frame. The second step
// has it wait after the sky dome for the first draw that is not the world's; when none comes before the first person
// weapon's draws, which clear the depth first, it waited for the frame's end, and the sea's reflection (its mask drawn
// against the view's depth) was lost from about 14 s after a spawn on the carrier, when the spawn's effects were over
// (the clouds' session's report, 30 Nov 2026: NXR_FOG_EARLY=1 kept it). Indoors, where no dome is drawn, the same.
void FogBeforeDepthClear(const HostTarget* target) {
  if (g_fog_ready && target && target == g_scene_depth && g_device && g_fog_ready_frame == g_device->frames_presented())
    ApplyFog();
}

// NXR_CLEAR_LOG=1 (a diagnosis aid, 0.4.8.6 horizon-0486: the black band is a rectangle filled before the sky): on
// every frame whose number is a multiple of 6 (the dumped ones), each clear and each resolve's clear: the rectangle,
// the guest surface (EDRAM base, pitch, format, size), the host target picked (its guest size; the scene's or not),
// whole or filled, colour and depth. At most 40000 lines.
bool ClearLogNow() {
  static const bool on = [] {
    const char* v = std::getenv("NXR_CLEAR_LOG");
    return v && *v == '1';
  }();
  static int lines = 0;
  return on && g_device && g_device->frames_presented() % 6 == 0 && lines++ < 40000;
}
void LogClear(const char* what, const GuestSurface& s, const HostTarget* t, const Blitter::Rect& r, bool whole,
              const float* color, double z, uint32_t flags) {
  REXLOG_INFO("[native_x_renderer] clear log: frame {} {} {} base {} pitch {} fmt {} {}x{} msaa {} -> target {} {}x{}{} "
              "rect {},{} {}x{} {} color {:.3f} {:.3f} {:.3f} {:.3f} z {:.4f} flags {:X}",
              g_device->frames_presented(), what, s.depth ? "depth" : "color", s.edram_base(), s.pitch(), s.format(),
              s.width, s.height, s.msaa(), fmt::ptr(t), t ? t->guest_width : 0, t ? t->guest_height : 0,
              t && (t == g_scene_color || t == g_scene_depth) ? " (scene)" : "", r.x, r.y, r.width, r.height,
              whole ? "whole" : "filled", color ? color[0] : -1.0f, color ? color[1] : -1.0f, color ? color[2] : -1.0f,
              color ? color[3] : -1.0f, z, flags);
}

void ExecuteClear(const Command& c) {
  RendererTime time(&g_phase.clears);
  uint32_t flags = c.r[1], stencil = c.r[5];
  // A rectangle (x1, y1, x2, y2): a target it covers is cleared whole (D78; Kameo clears its scene with the
  // target's own rectangle), a part of one is filled (D80).
  auto rect = [&](const HostTarget* target) {
    if (!c.has_rect) return Blitter::Rect{0, 0, target->guest_width, target->guest_height};
    return Blitter::Rect{c.rect[0], c.rect[1], uint32_t(std::max(0, c.rect[2] - c.rect[0])),
                         uint32_t(std::max(0, c.rect[3] - c.rect[1]))};
  };
  for (uint32_t i = 0; i < 4; ++i) {
    if (!(flags & (1u << i))) continue;
    HostTarget* target = TargetFor(Tiled(c.surfaces[i]));
    if (!target || !c.has_color) continue;
    if (ClearLogNow()) {
      Blitter::Rect r = rect(target);
      const bool whole = ClipToTarget(*target, r);
      LogClear("clear", c.surfaces[i], target, rect(target), whole, c.color.data(), c.f1, flags);
    }
    ClearColorRect(target, rect(target), c.color.data());
  }
  if (flags & 0x30) {
    Binding binding = BindingOf(c) == Binding::kDepthOnly ? Binding::kDepthOnly : Binding::kUnknown;
    HostTarget* target = TargetFor(Tiled(c.surfaces[4]), binding);
    if (target && ClearLogNow()) {
      Blitter::Rect r = rect(target);
      const bool whole = ClipToTarget(*target, r);
      LogClear("clear", c.surfaces[4], target, rect(target), whole, nullptr, c.f1, flags);
    }
    if (target && (flags & 0x10)) FogBeforeDepthClear(target);  // D267, fifth step
    if (target) {
      ClearDepthStencilRect(target, rect(target), (flags & 0x10) != 0, float(c.f1), (flags & 0x20) != 0,
                            uint8_t(stencil));
    }
  }
  ++g_stats.clears;
}

// The bytes a resolve destination covers in guest memory from its address: the base level, every slice or face,
// laid out as its fetch constant says (dword 0 the pitch and tiling, dword 5 the packed mips). Resolves write
// level 0 only (below).
uint32_t ResolveGuestBytes(uint32_t fetch0, uint32_t fetch5, uint32_t format, uint32_t width, uint32_t height,
                           uint32_t slices, bool cube) {
  namespace rg = rex::graphics;
  rg::texture_util::TextureGuestLayout layout = rg::texture_util::GetGuestTextureLayout(
      cube ? rg::xenos::DataDimension::kCube : rg::xenos::DataDimension::k2DOrStacked, (fetch0 >> 22) & 0x1FF, width,
      height, cube ? 6 : slices, (fetch0 >> 31) != 0, rg::xenos::TextureFormat(format), ((fetch5 >> 11) & 1) != 0,
      true, 0);
  return layout.base.level_data_extent_bytes;
}

// D430: a resolve the game reads on the CPU (Battlefield 1943's undergrowth cell masks, 64 x 64 k_8_8_8_8): its
// texels packed in the guest's layout on the GPU (Blitter::ReadBack, which waits for it) and written to guest memory
// where they differ. The endian is the copy's (RB_COPY_DEST_INFO bits 0-2, the 32-bit ones), else the fetch constant's.
// D430's count and times (logged at the first and every 100th): `took` the renderer's thread's time for one.
void NoteReadBack(const uint8_t* texels, uint32_t bytes, bool changed, double took, const Blitter::MirrorWrite& layout,
                  uint32_t width, uint32_t height, uint32_t format, double gpu_ms) {
  static uint64_t count = 0, written = 0, set = 0, queued = 0;
  static double ms = 0.0, slowest = 0.0, gpu = 0.0, gpu_slowest = 0.0;
  ++count, written += changed, ms += took, slowest = std::max(slowest, took);
  if (gpu_ms >= 0.0) ++queued, gpu += gpu_ms, gpu_slowest = std::max(gpu_slowest, gpu_ms);
  size_t not_zero = 0;
  for (uint32_t i = 0; i < bytes; ++i) not_zero += texels[i] != 0;
  set += not_zero != 0;
  if (count == 1 || count % 100 == 0)
    REXLOG_INFO("[native_x_renderer] D430: {} resolves the game reads on the CPU read back into guest memory ({} changed "
                "it, {} held something; the last {}x{} guest format {} endian {}{}: {} of {} bytes not zero), {:.2f} ms "
                "each on average, {:.2f} the slowest; {} queued (hotfix 0.4.8.11), the GPU done with them {:.2f} ms after "
                "on average, {:.2f} the latest",
                count, written, set, width, height, format, layout.endian, layout.tiled ? " tiled" : "", not_zero, bytes,
                ms / double(count), slowest, queued, queued ? gpu / double(queued) : 0.0, gpu_slowest);
}

// Hotfix 0.4.8.11 (TekRantGaming, 15 Dec 2026: the Christmas event's frame rate): D430's read backs queued. Waiting for
// the GPU at each (WaitForIdle) drained every frame queued before it: in the event's storm, a GPU-bound 16 ms a frame,
// 30 to 100 ms on the renderer's thread each time the camera crossed into new undergrowth (runs ev_iwo1, ev_iwo2: the
// slowest 1 % of frames 55 to 64 ms on low passes; 27 ms without the read backs, ev_iwo_nord). Now the copy is queued
// and the renderer's thread goes on; it writes the texels to guest memory when the GPU is done with them (after a later
// command, or while it has none), then marks the memory the resolve's again (Touch: the write was the renderer's).
// The command processor's next signal waits for that as it waited for the command (WaitReadBacks), so the game's
// jobs, which wait for the GPU's signal, read the same picture as before. native_x_renderer_read_back_queued false: as
// before.
struct PendingReadBack {
  uint64_t value = 0, command = 0, resolve = 0;
  uint32_t slot = 0, bytes = 0, guest_bytes = 0, width = 0, height = 0, format = 0, slices = 1;
  uint32_t t_address = 0, t_format = 0, t_width = 0, t_height = 0, t_slices = 1;
  bool t_shadow = false;
  uint8_t* guest = nullptr;
  Blitter::MirrorWrite layout;
  std::chrono::steady_clock::time_point queued;
  double took = 0.0;
};
std::deque<PendingReadBack> g_read_backs;  // the renderer's thread's
std::atomic<uint64_t> g_read_back_oldest{UINT64_MAX};  // the command index of the oldest queued (the gate's)
std::mutex g_read_back_mutex;
std::condition_variable g_read_back_cv;
bool g_read_back_queued = false;  // set at start: the renderer on its own thread, and the switch on

// The renderer's thread: the queued read backs the GPU is done with written (all of them with `wait`); true while some
// are still queued.
bool CompleteReadBacks(bool wait) {
  if (g_read_backs.empty()) return false;
  static std::vector<uint8_t> texels;
  bool any = false;
  while (!g_read_backs.empty()) {
    PendingReadBack& p = g_read_backs.front();
    if (!g_blit.ReadBackDone(p.value)) {
      if (!wait) break;
      g_blit.ReadBackWait(p.value);
    }
    texels.resize(p.bytes);
    const double gpu_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - p.queued).count();
    const auto start = std::chrono::steady_clock::now();
    if (g_blit.ReadBackTake(g_device->context(), p.slot, p.bytes, texels.data())) {
      const bool changed = std::memcmp(p.guest, texels.data(), p.bytes) != 0;
      if (changed) {
        std::memcpy(p.guest, texels.data(), p.bytes);
        // The renderer's own write: the memory the resolve's again, if nothing was resolved into the texture since.
        ResolvedTexture* t = g_resolved.Find(p.t_address, p.t_format, p.t_width, p.t_height, p.t_slices, false, p.t_shadow);
        if (t && t->last_resolve == p.resolve) g_resolved.Touch(t, p.guest_bytes);
      }
      const double took =
          p.took + std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
      NoteReadBack(texels.data(), p.bytes, changed, took, p.layout, p.width, p.height, p.format, gpu_ms);
    }
    g_read_backs.pop_front();
    any = true;
  }
  g_read_back_oldest.store(g_read_backs.empty() ? UINT64_MAX : g_read_backs.front().command, std::memory_order_seq_cst);
  if (any) {
    std::lock_guard lock(g_read_back_mutex);
    g_read_back_cv.notify_all();
  }
  return !g_read_backs.empty();
}

// The command processor's thread, at a signal (after the queue's commands before it ran): until the read backs queued
// by those commands are in guest memory.
void WaitReadBacks(uint64_t tag) {
  if (g_read_back_oldest.load(std::memory_order_seq_cst) >= tag) return;
  // (At most 2 s: a GPU that never gets there, a lost device, leaves the game the bytes there, as D165's zeros.)
  const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(2);
  std::unique_lock lock(g_read_back_mutex);
  while (g_read_back_oldest.load(std::memory_order_seq_cst) < tag && g_queue.Running()) {
    if (std::chrono::steady_clock::now() >= until) {
      static bool logged = false;
      if (!logged) {
        logged = true;
        REXLOG_WARN("[native_x_renderer] D430: a signal waited 2 s for queued read backs; going on");
      }
      return;
    }
    g_read_back_cv.wait_for(lock, std::chrono::milliseconds(2));
  }
}

void ReadBackResolve(const Command& c, ResolvedTexture* target, uint32_t address, uint32_t format, uint32_t width,
                     uint32_t height, uint32_t slices) {
  const uint32_t bytes = ResolveGuestBytes(c.fetch[0], c.fetch[5], format, width, height, slices, false);
  GuestMemory* memory = g_resolved.memory();
  uint8_t* guest = memory && bytes && bytes <= (1u << 20) ? memory->memory().TranslatePhysical<uint8_t*>(address) : nullptr;
  if (!guest || !target || !target->ArrayView()) return;
  Blitter::MirrorWrite layout;
  layout.width = width, layout.height = height;
  layout.pitch = ((c.fetch[0] >> 22) & 0x1FF) << 5;
  if (!layout.pitch) layout.pitch = width;
  layout.guest_format = format;
  layout.tiled = (c.fetch[0] >> 31) != 0;
  const uint32_t copy_endian = c.dest_info & 7;
  layout.endian = c.dest_info && copy_endian <= 3 ? copy_endian : (c.fetch[1] >> 6) & 3;
  layout.scale_x = target->scale.x, layout.scale_y = target->scale.y;
  const auto start = std::chrono::steady_clock::now();
  if (g_read_back_queued) {
    PendingReadBack p;
    p.value = g_blit.ReadBackStart(g_device->context(), target->ArrayView(), layout, bytes, &p.slot);
    if (p.value) {
      p.command = g_queue.running_index();
      p.bytes = bytes, p.width = width, p.height = height, p.format = format, p.slices = slices;
      p.guest = guest, p.layout = layout, p.queued = start;
      // (Touch comes after this, in ExecuteResolve: its counter then is the resolve's.)
      p.resolve = 0;
      // (The texture's key as ExecuteResolve's GetOrCreate has it, to find it again when the GPU is done.)
      p.t_address = address, p.t_format = format, p.t_width = width, p.t_height = height, p.t_slices = slices;
      p.t_shadow = target->shadow;
      p.guest_bytes = ResolveGuestBytes(c.fetch[0], c.fetch[5], format, width, height, slices, false);
      p.took = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
      if (g_read_backs.empty()) g_read_back_oldest.store(p.command, std::memory_order_seq_cst);
      g_read_backs.push_back(p);
      g_device->NoteReadBack();  // D630: the GPU kept closer behind while they come
      return;
    }
  }
  static std::vector<uint8_t> texels;
  texels.resize(bytes);
  if (!g_blit.ReadBack(g_device->context(), target->ArrayView(), layout, bytes, texels.data())) {
    static bool logged = false;
    if (!logged) {
      logged = true;
      REXLOG_WARN("[native_x_renderer] D430: a resolve the game reads on the CPU ({}x{} guest format {}) could not be "
                  "read back: the game reads zeros there (D165)", width, height, format);
    }
    return;
  }
  // Written only where it differs: the memory is watched (a resolve's, D70), and a write there invalidates it.
  const bool changed = std::memcmp(guest, texels.data(), bytes) != 0;
  if (changed) std::memcpy(guest, texels.data(), bytes);
  const double took = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
  NoteReadBack(texels.data(), bytes, changed, took, layout, width, height, format, -1.0);
}

// The clears a resolve does after its copy (D80), over the rectangle it copied (guest pixels of the source):
// 0x100 its color source with the call's color, 0x200 the depth-stencil surface with Z (f1) and RB_DEPTH_CLEAR's
// stencil, as the EDRAM copy does them (the SDK's resolve: the color one only when the source is a color target).
void ResolveClears(const Command& c, HostTarget* source, const Blitter::Rect& copied) {
  uint32_t flags = c.r[1];
  if ((flags & 0x100) && c.has_color && source && !source->depth && (flags & 7) < 4) {
    if (ClearLogNow()) {
      Blitter::Rect r = copied;
      LogClear("resolve", c.surfaces[0], source, copied, ClipToTarget(*source, r), c.color.data(), c.f1, flags);
    }
    ClearColorRect(source, copied, c.color.data());
  }
  if (flags & 0x200) {
    HostTarget* depth = (flags & 7) == 4 ? source : TargetFor(Tiled(c.surfaces[4]));
    if (depth && depth->depth) {
      if (ClearLogNow()) {
        Blitter::Rect r = copied;
        LogClear("resolve", c.surfaces[4], depth, copied, ClipToTarget(*depth, r), nullptr, c.f1, flags);
      }
      FogBeforeDepthClear(depth);  // D267, fifth step
      ClearDepthStencilRect(depth, copied, true, float(c.f1), true, uint8_t(c.clear_stencil));
    }
  }
}

// Resolve(dev, flags, srcRect*, destTexture, destPoint*, level, slice, clearColor*, Z (f1), stencil, ...).
// flags: 0-3 = RT0-3, 4 = depth; 0x10-0x80 = one sample (fragment 0-3) instead of the average; 0x100, 0x200:
// clear the color, the depth and stencil afterwards (ResolveClears).
void UpscaleScene();

// D163: the night's lights need the camera: night on and lamps wanted (asked on every draw: no lock).
bool NightLightsWanted() {
  return ((g_night_lamps_present.load(std::memory_order_relaxed) || !g_night_model_counts.empty()) && NightPassOn() &&
          REXCVAR_GET(native_x_renderer_night_lamps) > 0.0) ||
         XmasLightsOn();  // D539
}

// D163: the terrain's camera kept for the night's lights (at the AO's moment, before the terrain's frame is reset): its
// world-view-projection (the world in the level's own units), viewport and NDC transform, and the view's host size.
void NoteNightCamera() {
  if (!g_device || !g_terrain.valid || g_night_camera.frame == g_device->frames_presented()) return;
  if (!NightLightsPass()) return;
  std::memcpy(g_night_camera.wvp, g_terrain.wvp, sizeof(g_night_camera.wvp));
  g_night_camera.viewport = g_terrain.viewport;
  for (int i = 0; i < 3; ++i) {
    g_night_camera.ndc_scale[i] = g_terrain.ndc_scale[i];
    g_night_camera.ndc_offset[i] = g_terrain.ndc_offset[i];
  }
  g_night_camera.view_width = g_scene_depth ? float(g_scene_depth->scale.HostWidth(g_profile->output_width))
                                            : g_terrain.viewport.Width;
  g_night_camera.view_height = g_scene_depth ? float(g_scene_depth->scale.HostHeight(g_profile->output_height))
                                             : g_terrain.viewport.Height;
  g_night_camera.frame = g_device->frames_presented();
}

// D279: this view's camera from its terrain, kept for the sun's rays (before the terrain's frame is reset).
// D668: the roads this frame drew for the first time added to the level's map of them (DrawPath::DrawRoadMap), and the
// map given to the fog pass. Over the heightmap's square, 4096 texels (half a metre on a 2 km level), with mips; begun
// again with another level's terrain, or after 2 s without a view of one (a level loading).
void UpdateRoadMap() {
  static RefCntAutoPtr<ITexture> map;
  static float of[4] = {};
  static std::chrono::steady_clock::time_point seen{};
  if (!g_fog_terrain.valid || !g_fog_terrain.height || !g_fog_terrain.height_size) return;
  // (uv = (x - offset) / scale x uv.xy + uv.zw; the map's matrix takes it to clip, its rows growing with v.)
  const float *sc = g_fog_terrain.scale, *off = g_fog_terrain.offset, *uv = g_fog_terrain.uv;
  if (!(std::abs(sc[0]) > 1e-3f && std::abs(sc[2]) > 1e-3f)) return;
  const float ax = uv[0] / sc[0], bx = uv[2] - off[0] * ax, az = uv[1] / sc[2], bz = uv[3] - off[2] * az;
  // (Where the square lies, not the three figures that give it: those are of whichever patch was drawn last.)
  const float now_of[4] = {ax, bx, az, bz};
  const auto now = std::chrono::steady_clock::now();
  bool anew = now - seen > std::chrono::seconds(2);
  for (int i = 0; i < 4; ++i) anew = anew || std::abs(of[i] - now_of[i]) > (i & 1 ? 1e-4f : 1e-6f);
  seen = now;
  auto* context = g_device->context();
  if (!map) {
    if (!g_draw->HasRoadDraws()) return;
    TextureDesc d;
    d.Name = "NativeXRenderer roads' map";
    d.Type = RESOURCE_DIM_TEX_2D;
    d.Width = d.Height = 4096;
    d.Format = TEX_FORMAT_R8_UNORM;
    d.BindFlags = BIND_RENDER_TARGET | BIND_SHADER_RESOURCE;
    d.MipLevels = 0;
    d.MiscFlags = MISC_TEXTURE_FLAG_GENERATE_MIPS;
    g_device->device()->CreateTexture(d, nullptr, &map);
    if (!map) return;
    REXLOG_INFO("[native_x_renderer] roads' map (D668): 4096 texels over {:.0f} m", std::abs(sc[0] / std::max(uv[0], 1e-6f)));
  }
  TextureViewDesc vd;
  vd.ViewType = TEXTURE_VIEW_RENDER_TARGET;
  vd.TextureDim = RESOURCE_DIM_TEX_2D;
  vd.MostDetailedMip = 0, vd.NumMipLevels = 1;
  static RefCntAutoPtr<ITextureView> top;
  if (!top) map->CreateView(vd, &top);
  if (!top) return;
  static bool cleared = false;
  bool changed = false;
  if (anew || !cleared) {
    cleared = true, changed = true;
    std::memcpy(of, now_of, sizeof(of));
    g_draw->ForgetRoads();
    const float zero[4] = {};
    ITextureView* rtv = top;
    context->SetRenderTargets(1, &rtv, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    context->ClearRenderTarget(rtv, zero, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
    g_draw->TargetsChanged();
  }
  if (g_draw->HasRoadDraws()) {
    const float to_map[16] = {2.0f * ax, 0.0f, 0.0f, 2.0f * bx - 1.0f, 0.0f, 0.0f, -2.0f * az, 1.0f - 2.0f * bz,
                              0.0f, 0.0f, 0.0f, 0.5f, 0.0f, 0.0f, 0.0f, 1.0f};
    if (g_draw->DrawRoadMap(top, to_map) > 0) changed = true;
  }
  if (changed) {
    g_device->context()->GenerateMips(map->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
    g_draw->TargetsChanged();
  }
  g_fog_in.road_map = map->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
}

void NoteViewCamera() {
  if (!g_device || !g_terrain.valid || !SunRaysOn()) return;
  NightCamera& cam = g_view_camera;
  g_view_camera_notes = cam.frame == g_device->frames_presented() ? g_view_camera_notes + 1 : 1;
  std::memcpy(cam.wvp, g_terrain.wvp, sizeof(cam.wvp));
  cam.viewport = g_terrain.viewport;
  for (int i = 0; i < 3; ++i) cam.ndc_scale[i] = g_terrain.ndc_scale[i], cam.ndc_offset[i] = g_terrain.ndc_offset[i];
  cam.view_width = g_scene_depth ? float(g_scene_depth->scale.HostWidth(g_profile->output_width)) : g_terrain.viewport.Width;
  cam.view_height = g_scene_depth ? float(g_scene_depth->scale.HostHeight(g_profile->output_height)) : g_terrain.viewport.Height;
  cam.frame = g_device->frames_presented();
}

// The world (a direction, or a place less the eye) from clip x, y and w: the inverse of rows 0, 1 and 3's 3x3 part of
// `m`, in double precision; false when it has none.
bool InverseXYW(const float (*m)[4], double inv[3][3]) {
  const double a[3][3] = {{m[0][0], m[0][1], m[0][2]}, {m[1][0], m[1][1], m[1][2]}, {m[3][0], m[3][1], m[3][2]}};
  const double det = a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1]) - a[0][1] * (a[1][0] * a[2][2] - a[1][2] * a[2][0]) +
                     a[0][2] * (a[1][0] * a[2][1] - a[1][1] * a[2][0]);
  if (!(std::abs(det) > 1e-12)) return false;
  inv[0][0] = (a[1][1] * a[2][2] - a[1][2] * a[2][1]) / det;
  inv[0][1] = (a[0][2] * a[2][1] - a[0][1] * a[2][2]) / det;
  inv[0][2] = (a[0][1] * a[1][2] - a[0][2] * a[1][1]) / det;
  inv[1][0] = (a[1][2] * a[2][0] - a[1][0] * a[2][2]) / det;
  inv[1][1] = (a[0][0] * a[2][2] - a[0][2] * a[2][0]) / det;
  inv[1][2] = (a[0][2] * a[1][0] - a[0][0] * a[1][2]) / det;
  inv[2][0] = (a[1][0] * a[2][1] - a[1][1] * a[2][0]) / det;
  inv[2][1] = (a[0][1] * a[2][0] - a[0][0] * a[2][1]) / det;
  inv[2][2] = (a[0][0] * a[1][1] - a[0][1] * a[1][0]) / det;
  return true;
}
// The night target's texture coordinates to NDC: to the view's 0 to 1, its depth target's pixels, the draw's viewport
// (DiligentCore's, Direct3D's way round: NDC y +1 at its top), then the translated shaders' NDC transform undone.
bool NightToNdc(float out[4], float to_u, float to_v, float view_w, float view_h, const Diligent::Viewport& vp,
                const float ndc_scale[3], const float ndc_offset[3]) {
  if (!(vp.Width > 0.0f && vp.Height > 0.0f && ndc_scale[0] != 0.0f && ndc_scale[1] != 0.0f)) return false;
  out[0] = to_u * view_w * 2.0f / (vp.Width * ndc_scale[0]);
  out[1] = -to_v * view_h * 2.0f / (vp.Height * ndc_scale[1]);
  out[2] = (-vp.TopLeftX * 2.0f / vp.Width - 1.0f - ndc_offset[0]) / ndc_scale[0];
  out[3] = (vp.TopLeftY * 2.0f / vp.Height + 1.0f - ndc_offset[1]) / ndc_scale[1];
  return true;
}
// D163: this frame's camera for the night pass (`to_u`, `to_v`: the night target's texture coordinates to the view's
// 0 to 1), and the lamps it lights and shows: the nearest whose light reaches into the view, and the nearest bulbs in
// it. False without this frame's camera.
bool BuildNightCamera(NightFrame& f, float to_u, float to_v, const NightSettings& s) {
  const NightCamera& cam = g_night_camera;
  if (!g_device || cam.frame != g_device->frames_presented()) return false;
  const float(*m)[4] = cam.wvp;
  // World from clip x, y and w: the inverse of those three rows' 3x3 part.
  double inv[3][3];
  if (!InverseXYW(m, inv)) return false;
  const double t[3] = {m[0][3], m[1][3], m[3][3]};
  for (int r = 0; r < 3; ++r) {
    for (int c = 0; c < 3; ++c) f.inverse[r][c] = float(inv[r][c]);
    f.inverse_t[r] = float(t[r]);
    f.eye[r] = float(-(inv[r][0] * t[0] + inv[r][1] * t[1] + inv[r][2] * t[2]));  // where clip x, y and w are 0
  }
  // The night target's texture coordinates to NDC: to the view's 0 to 1, its depth target's pixels, the terrain's
  // viewport (DiligentCore's, Direct3D's way round: NDC y +1 at its top), then the translated shaders' NDC transform
  // undone.
  if (!NightToNdc(f.to_ndc, to_u, to_v, cam.view_width, cam.view_height, cam.viewport, cam.ndc_scale, cam.ndc_offset))
    return false;
  f.camera = true;
  // The lamps: their light where its sphere meets the view (clip -w <= x, y <= w, w >= 0), nearest first; their bulbs
  // where they are in the view, nearest first.
  g_night_frame_lights.clear();
  g_night_frame_sprites.clear();
  if (!(s.lamps > 0.0f)) return true;
  struct Near {
    float distance;
    uint32_t index;
  };
  static std::vector<Near> lit, shown;
  lit.clear(), shown.clear();
  // The level's lamps, and the models' placed from this frame's draws of them (their world matrices). D528: the render
  // thread's copy of the level's, less those whose objects were broken (their light going out, then none).
  static std::vector<NightLamp> lamps;
  lamps.clear();
  for (size_t i = 0; i < g_night_lamps_render.size(); ++i) {
    const float w = i < g_lamp_weight.size() ? g_lamp_weight[i] : 1.0f;
    if (!(w > 0.0f)) continue;
    lamps.push_back(g_night_lamps_render[i]);
    if (w < 1.0f)
      for (float& c : lamps.back().color) c *= w;
  }
  uint32_t placed_models = 0;
  for (size_t d = 0; d < g_night_model_draws.size(); ++d) {
    const NightModelDraw& draw = g_night_model_draws[d];
    const NightModelLamps* model = nullptr;
    for (const NightModelLamps& mm : g_night_models_render)
      if (mm.index_count == draw.index_count) model = &mm;
    if (!model) continue;
    // The draw's world matrix (rows: world = R x local + T).
    const Mat4d& mm = draw.m;
    double R[3][3], T[3];
    for (int r = 0; r < 3; ++r) {
      for (int c = 0; c < 3; ++c) R[r][c] = mm[r * 4 + c];
      T[r] = mm[r * 4 + 3];
    }
    // The same model drawn twice in the frame: once.
    bool seen = false;
    for (size_t e = 0; e < d && !seen; ++e) {
      const Mat4d& o = g_night_model_draws[e].m;
      seen = g_night_model_draws[e].index_count == draw.index_count && std::abs(o[3] - mm[3]) < 0.05 &&
             std::abs(o[7] - mm[7]) < 0.05 && std::abs(o[11] - mm[11]) < 0.05;
    }
    if (seen) continue;
    // D178: a vehicle's lamps are on only while someone is in it (the user, 16 Nov 2026). The player's own: the game
    // says when the player sits in a vehicle (NightVehicleSeated), and it is the model nearest the camera then (within
    // 14 m: the third person camera stands behind it). Any other: one that drives (over 0.5 m/s, its lamps kept on 6 s
    // after it stops); an empty one never moves by itself.
    {
      struct Track {
        double p[3];
        double seen_at, moved_at;
      };
      static std::vector<Track> tracks;
      static const auto t0 = std::chrono::steady_clock::now();
      const double now = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
      static uint64_t swept = ~0ull;
      if (swept != g_device->frames_presented()) {
        swept = g_device->frames_presented();
        std::erase_if(tracks, [now](const Track& k) { return now - k.seen_at > 3.0; });
      }
      Track* track = nullptr;
      double best = 9.0;  // the same vehicle as last frame: within 3 m of where one was
      for (Track& k : tracks) {
        const double q = (k.p[0] - T[0]) * (k.p[0] - T[0]) + (k.p[1] - T[1]) * (k.p[1] - T[1]) + (k.p[2] - T[2]) * (k.p[2] - T[2]);
        if (q < best && k.seen_at < now) best = q, track = &k;
      }
      if (!track) {
        tracks.push_back({{T[0], T[1], T[2]}, now, -1e9});
        track = &tracks.back();
      } else {
        const double dt = now - track->seen_at;
        if (dt > 1e-4 && dt < 0.5 && std::sqrt(best) / dt > 0.5) track->moved_at = now;
        track->p[0] = T[0], track->p[1] = T[1], track->p[2] = T[2], track->seen_at = now;
      }
      // NXR_VEHICLE_LAMPS_ON=1 (tests): every vehicle's lamps on, empty or not, to see them from outside (the
      // developer camera moves only the soldier's view, not a vehicle's).
      static const bool all_on = [] {
        const char* v = std::getenv("NXR_VEHICLE_LAMPS_ON");
        return v && *v == '1';
      }();
      bool on = all_on || now - track->moved_at < 6.0;
      if (!on && g_night_vehicle_seated.load(std::memory_order_relaxed)) {
        // The nearest model with lamps to the camera, within 14 m: the player's own.
        auto far2 = [&](const Mat4d& o) {
          const double x = o[3] - f.eye[0], y = o[7] - f.eye[1], z = o[11] - f.eye[2];
          return x * x + y * y + z * z;
        };
        const double mine = far2(mm);
        on = mine < 14.0 * 14.0;
        for (size_t e = 0; e < g_night_model_draws.size() && on; ++e) {
          bool known = false;
          for (const NightModelLamps& k : g_night_models_render) known = known || k.index_count == g_night_model_draws[e].index_count;
          if (known && far2(g_night_model_draws[e].m) < mine - 0.01) on = false;
        }
      }
      if (!on) continue;
    }
    ++placed_models;
    {
      static uint64_t logged_at = 0;
      if (g_device->frames_presented() >= logged_at + 600) {
        logged_at = g_device->frames_presented();
        REXLOG_INFO("[native_x_renderer] night: a model with lamps ({} indices) at {:.2f} {:.2f} {:.2f}, its axes x {:.2f} "
                    "{:.2f} {:.2f} y {:.2f} {:.2f} {:.2f} z {:.2f} {:.2f} {:.2f}; eye {:.1f} {:.1f} {:.1f} (D163)",
                    draw.index_count, T[0], T[1], T[2], R[0][0], R[1][0], R[2][0], R[0][1], R[1][1], R[2][1], R[0][2],
                    R[1][2], R[2][2], f.eye[0], f.eye[1], f.eye[2]);
      }
    }
    for (uint32_t i = 0; i < model->lamp_count && i < 4; ++i) {
      const NightLamp& local = model->lamps[i];
      NightLamp w = local;
      for (int r = 0; r < 3; ++r) {
        w.position[r] = float(R[r][0] * local.position[0] + R[r][1] * local.position[1] + R[r][2] * local.position[2] + T[r]);
        w.direction[r] = float(R[r][0] * local.direction[0] + R[r][1] * local.direction[1] + R[r][2] * local.direction[2]);
      }
      const float n = std::sqrt(w.direction[0] * w.direction[0] + w.direction[1] * w.direction[1] +
                                w.direction[2] * w.direction[2]);
      for (float& v : w.direction) v = n > 1e-4f ? v / n : 0.0f;
      lamps.push_back(w);
    }
  }
  g_night_models_placed += placed_models;
  // D539: by day with the Christmas bulbs lit, the level's and the models' lamps at the darkness's share (none by day).
  if (g_level_lamps_share < 0.999f) {
    if (g_level_lamps_share <= 0.001f) {
      lamps.clear();
    } else {
      for (NightLamp& l : lamps)
        for (float& c : l.color) c *= g_level_lamps_share;
    }
  }
  // D170: this frame's firelight and turning beams (seconds since the renderer started, each lamp its own phase from
  // where it is, so no two fires waver together).
  {
    static const auto t0 = std::chrono::steady_clock::now();
    const float t = std::chrono::duration<float>(std::chrono::steady_clock::now() - t0).count();
    for (NightLamp& l : lamps) {
      if (l.flicker <= 0.0f && l.spin == 0.0f) continue;
      const float phase = std::fmod(std::abs(l.position[0] * 0.73f + l.position[2] * 1.37f + l.position[1] * 0.31f), 6.2831853f);
      if (l.flicker > 0.0f) {
        // Three unrelated waves and a slow breath: a fire's light, never off, never a strobe.
        const float w = 0.5f * std::sin(t * 7.3f + phase) + 0.3f * std::sin(t * 13.1f + phase * 2.1f) +
                        0.2f * std::sin(t * 23.7f + phase * 3.7f);
        const float breath = 0.5f + 0.5f * std::sin(t * 0.9f + phase * 0.5f);
        const float k = 1.0f + l.flicker * (0.28f * w - 0.12f * breath);
        for (float& c : l.color) c *= std::max(0.3f, k);
      }
      if (l.spin != 0.0f) {
        const float a = t * l.spin + phase, ca = std::cos(a), sa = std::sin(a);
        const float x = l.direction[0], z = l.direction[2];
        l.direction[0] = x * ca - z * sa, l.direction[2] = x * sa + z * ca;
      }
    }
  }
  // Community Night 1's neon80s theme (TekRantGaming, 3 Dec 2026: "We could change the lighthouse colour"): every lamp
  // a neon (pink, cyan or violet by where it stands), as bright as it was; the lighthouse's turning beam an electric
  // cyan across the purple fog.
  if (const Disco d = DiscoNow(); d.theme == 1 && d.theme_amount > 0.001f) {
    static constexpr float kNeon[3][3] = {{1.0f, 0.05f, 0.65f}, {0.0f, 0.85f, 1.0f}, {0.6f, 0.05f, 1.0f}};
    static constexpr float kBeam[3] = {0.1f, 0.9f, 1.0f};
    const float t = std::clamp(d.theme_amount, 0.0f, 1.0f);
    for (NightLamp& l : lamps) {
      const uint32_t pick = uint32_t(std::abs(l.position[0] * 0.37f + l.position[2] * 0.61f)) % 3u;
      const float* col = l.spin != 0.0f ? kBeam : kNeon[pick];
      const float lum = 0.2126f * l.color[0] + 0.7152f * l.color[1] + 0.0722f * l.color[2];
      const float own = std::sqrt(std::max(0.2126f * col[0] + 0.7152f * col[1] + 0.0722f * col[2], 0.05f));
      for (int c = 0; c < 3; ++c) l.color[c] += (col[c] / own * lum * 1.3f - l.color[c]) * t;
    }
  }
  // Wake Island's show, the club's songs (TekRantGaming, 4 Dec 2026: "all the light sources on the map should suddenly
  // beat to the music"): every lamp a full colour of the rainbow, each a step on from its neighbour's and all a step
  // on at each beat, flaring on the beat and dimmer between.
  if (const Disco d = DiscoNow(); (d.show == 2 || d.show == 3) && d.show_amount > 0.001f) {
    static constexpr float kClub[6][3] = {{1.0f, 0.05f, 0.1f}, {1.0f, 0.75f, 0.0f}, {0.1f, 1.0f, 0.15f},
                                          {0.0f, 0.85f, 1.0f}, {0.2f, 0.2f, 1.0f},  {1.0f, 0.1f, 0.9f}};
    const float t = std::clamp(d.show_amount, 0.0f, 1.0f);
    const float beat = 0.55f + 1.6f * std::clamp(d.pulse, 0.0f, 1.0f);
    for (NightLamp& l : lamps) {
      const uint32_t pick = (uint32_t(std::abs(l.position[0] * 0.37f + l.position[2] * 0.61f)) + d.song_beat) % 6u;
      const float* col = kClub[pick];
      const float lum = std::max(0.2126f * l.color[0] + 0.7152f * l.color[1] + 0.0722f * l.color[2], 0.05f);
      const float own = std::sqrt(std::max(0.2126f * col[0] + 0.7152f * col[1] + 0.0722f * col[2], 0.05f));
      for (int c = 0; c < 3; ++c) l.color[c] += (col[c] / own * lum * 1.3f * beat - l.color[c]) * t;
    }
  }
  // D539: the Christmas tinsel's bulbs (christmas.h BulbLights), in their own colours, twinkling with their glass, at
  // any hour while the event is on. After the themes above: a bulb keeps its own colour. NXR_XMAS_LIGHT=<strength>,
  // <range>,<halo> (a tuning aid): the light at the bulb's full twinkle, its reach in metres (they hang 6 to 7 m up)
  // and its bloom's radius in metres (the glass's own is 0.09; 0 none).
  if (XmasLightsOn()) {
    static const std::array<float, 3> tune = [] {
      std::array<float, 3> v{6.0f, 10.0f, 0.06f};
      if (const char* e = std::getenv("NXR_XMAS_LIGHT")) std::sscanf(e, "%f,%f,%f", &v[0], &v[1], &v[2]);
      return v;
    }();
    g_christmas.BulbLights(lamps, tune[0] * float(std::clamp(REXCVAR_GET(native_x_renderer_xmas_lights), 0.0, 8.0)),
                           tune[1], tune[2]);
    // The palms' (the user, 14 Dec 2026: "Tree christmas lights should also be lit the same way too"): a few lights up
    // each trunk drawn last frame. NXR_XMAS_PALM_LIGHT=<strength>,<range>,<height>,<count> (a tuning aid).
    static const std::array<float, 4> palm = [] {
      std::array<float, 4> v{6.0f, 7.0f, 7.0f, 4.0f};
      if (const char* e = std::getenv("NXR_XMAS_PALM_LIGHT")) std::sscanf(e, "%f,%f,%f,%f", &v[0], &v[1], &v[2], &v[3]);
      return v;
    }();
    if (g_draw) {
      static uint64_t said_at = 0;
      if (g_device->frames_presented() >= said_at + 600) {
        said_at = g_device->frames_presented();
        const std::vector<float>& pl = g_draw->XmasPalmPlaces();
        REXLOG_INFO("[native_x_renderer] Christmas palms (D539): {} palms lit, the first at {:.1f} {:.1f} {:.1f}", pl.size() / 6,
                    pl.empty() ? 0.0f : pl[0], pl.empty() ? 0.0f : pl[1], pl.empty() ? 0.0f : pl[2]);
      }
    }
    if (g_draw)
      g_christmas.PalmLights(g_draw->XmasPalmPlaces(), lamps,
                             palm[0] * float(std::clamp(REXCVAR_GET(native_x_renderer_xmas_lights), 0.0, 8.0)), palm[1],
                             palm[2], int(palm[3]));
  }
  const float planes[5][4] = {
      {m[3][0] + m[0][0], m[3][1] + m[0][1], m[3][2] + m[0][2], m[3][3] + m[0][3]},
      {m[3][0] - m[0][0], m[3][1] - m[0][1], m[3][2] - m[0][2], m[3][3] - m[0][3]},
      {m[3][0] + m[1][0], m[3][1] + m[1][1], m[3][2] + m[1][2], m[3][3] + m[1][3]},
      {m[3][0] - m[1][0], m[3][1] - m[1][1], m[3][2] - m[1][2], m[3][3] - m[1][3]},
      {m[3][0], m[3][1], m[3][2], m[3][3]}};
  for (uint32_t i = 0; i < lamps.size(); ++i) {
    const NightLamp& l = lamps[i];
    const float dx = l.position[0] - f.eye[0], dy = l.position[1] - f.eye[1], dz = l.position[2] - f.eye[2];
    const float distance = std::sqrt(dx * dx + dy * dy + dz * dz);
    // D195 (the user, 18 Nov 2026: the light "projected by vehicle headlights and lamps/light sources" seen "from
    // across the entire map"): every lamp whose light reaches into the view, however far (was its range + 250 m).
    bool in_view = true;
    for (int p = 0; p < 5 && in_view; ++p) {
      const float n = std::sqrt(planes[p][0] * planes[p][0] + planes[p][1] * planes[p][1] + planes[p][2] * planes[p][2]);
      const float side = planes[p][0] * l.position[0] + planes[p][1] * l.position[1] + planes[p][2] * l.position[2] + planes[p][3];
      if (n > 0.0f && side < -l.range * n) in_view = false;
    }
    if (in_view) lit.push_back({distance, i});
    // D195 (the user, 18 Nov 2026: "The lamp lights should also be able to be seen from across the entire map"): every
    // bulb, however far (was 400 m); the nearest in view are taken below.
    if (l.glow > 0.0f) shown.push_back({distance, i});
  }
  auto nearest = [](std::vector<Near>& v, size_t keep) {
    // D615: only the nearest `keep` sorted (the Christmas lights put a thousand lamps in the list; all were sorted
    // every frame to keep 96).
    const auto closer = [](const Near& x, const Near& y) { return x.distance < y.distance; };
    if (v.size() > keep) {
      std::partial_sort(v.begin(), v.begin() + long(keep), v.end(), closer);
      v.resize(keep);
    } else {
      std::sort(v.begin(), v.end(), closer);
    }
  };
  nearest(lit, Night::kMaxLights);
  nearest(shown, shown.size());  // (all of them, nearest first: those out of view are passed over below)
  {
    static uint64_t logged_at = 0;
    const uint64_t frame = g_device->frames_presented();
    if (frame >= logged_at + 600) {
      logged_at = frame;
      const NightLamp* l = lit.empty() ? nullptr : &lamps[lit[0].index];
      REXLOG_INFO("[native_x_renderer] night: eye {:.1f} {:.1f} {:.1f}; {} lamps lit, the nearest at {:.1f} {:.1f} {:.1f} "
                  "({:.1f} m); to NDC {:.4f} {:.4f} {:.4f} {:.4f}; viewport {:.0f} {:.0f} {:.0f}x{:.0f}, view {:.0f}x{:.0f} "
                  "(D163)",
                  f.eye[0], f.eye[1], f.eye[2], lit.size(), l ? l->position[0] : 0.0f, l ? l->position[1] : 0.0f,
                  l ? l->position[2] : 0.0f, lit.empty() ? 0.0f : lit[0].distance, f.to_ndc[0], f.to_ndc[1],
                  f.to_ndc[2], f.to_ndc[3], cam.viewport.TopLeftX, cam.viewport.TopLeftY, cam.viewport.Width, cam.viewport.Height, cam.view_width,
                  cam.view_height);
    }
  }
  const float rad = 3.14159265f / 180.0f;
  for (const Near& n : lit) {
    const NightLamp& l = lamps[n.index];
    NightLight o;
    std::memcpy(o.position, l.position, sizeof(o.position));
    o.range = l.range;
    std::memcpy(o.color, l.color, sizeof(o.color));
    std::memcpy(o.direction, l.direction, sizeof(o.direction));
    o.cos_outer = std::cos(l.cone_outer * rad);
    o.cos_inner = std::cos(l.cone_inner * rad);
    g_night_frame_lights.push_back(o);
  }
  const float row_x = std::sqrt(m[0][0] * m[0][0] + m[0][1] * m[0][1] + m[0][2] * m[0][2]);
  const float row_y = std::sqrt(m[1][0] * m[1][0] + m[1][1] * m[1][1] + m[1][2] * m[1][2]);
  for (const Near& n : shown) {
    if (g_night_frame_sprites.size() >= Night::kMaxSprites) break;
    const NightLamp& l = lamps[n.index];
    const float* p = l.position;
    const float cx = m[0][0] * p[0] + m[0][1] * p[1] + m[0][2] * p[2] + m[0][3];
    const float cy = m[1][0] * p[0] + m[1][1] * p[1] + m[1][2] * p[2] + m[1][3];
    const float cw = m[3][0] * p[0] + m[3][1] * p[1] + m[3][2] * p[2] + m[3][3];
    if (!(cw > 0.2f)) continue;
    const float nx = cx / cw, ny = cy / cw;
    if (std::abs(nx) > 1.1f || std::abs(ny) > 1.1f) continue;
    NightSprite o;
    o.uv[0] = (nx - f.to_ndc[2]) / f.to_ndc[0];
    o.uv[1] = (ny - f.to_ndc[3]) / f.to_ndc[1];
    // A halo six times the bulb's radius, and never under four pixels of the target across.
    const float halo = l.glow * 6.0f;
    const float min_uv = 4.0f / std::max(1.0f, cam.view_width / std::max(to_u, 1e-3f));
    o.radius[0] = std::max(std::abs(halo * row_x / cw / f.to_ndc[0]), min_uv);
    o.radius[1] = std::max(std::abs(halo * row_y / cw / f.to_ndc[1]), min_uv * std::abs(f.to_ndc[0] / f.to_ndc[1]));
    o.depth = 0.1f / cw;
    // The air between: a bulb 2 km away keeps about a third (D195; was 700 m, which left the far side of a map dark).
    const float through = std::exp(-n.distance / 1800.0f);
    // D177: a hooded lamp or a headlight shows its bulb to those it shines toward: from the side less, from behind
    // only its spill.
    float seen = 1.0f;
    if (l.direction[0] * l.direction[0] + l.direction[1] * l.direction[1] + l.direction[2] * l.direction[2] > 0.25f) {
      const float d = std::max(n.distance, 1e-3f);
      const float toward = (l.direction[0] * (f.eye[0] - p[0]) + l.direction[1] * (f.eye[1] - p[1]) +
                            l.direction[2] * (f.eye[2] - p[2])) / d;
      const float t = std::clamp((toward + 0.25f) / 0.75f, 0.0f, 1.0f);
      seen = 0.08f + 0.92f * t * t * (3.0f - 2.0f * t);
    }
    for (int c = 0; c < 3; ++c) o.color[c] = l.color[c] * 0.35f * through * seen;
    // D183: the bulb in the world, for its glass to glow; the lens flare's strength from how bright it shows and how
    // near it is (a lamp across the map flares little).
    std::memcpy(o.world, p, sizeof(o.world));
    o.bulb = std::clamp(l.glow, 0.04f, 1.0f);
    const float lum = 0.2126f * o.color[0] + 0.7152f * o.color[1] + 0.0722f * o.color[2];
    const float closeness = n.distance / 35.0f;
    o.flare = std::clamp(lum * 0.25f / (1.0f + closeness * closeness), 0.0f, 1.0f);
    g_night_frame_sprites.push_back(o);
  }
  // D183: the four strongest flares first (the shader flares only the first four); the rest flare none.
  {
    std::vector<NightSprite>& v = g_night_frame_sprites;
    std::stable_sort(v.begin(), v.end(), [](const NightSprite& a, const NightSprite& b) { return a.flare > b.flare; });
    for (size_t i = 4; i < v.size(); ++i) v[i].flare = 0.0f;
  }
  return true;
}

// D163: the effects' layer (`from`: the source's host rectangle) copied for the night pass, with its mips for the glow.
void CopyNightGlow(HostTarget* source, const Blitter::Rect& from) {
  using namespace Diligent;
  if (!g_device || !source->srv || !from.width || !from.height) return;
  MsaaRead(source);
  if (!g_night_glow || g_night_glow->GetDesc().Width != from.width || g_night_glow->GetDesc().Height != from.height) {
    g_night_glow.Release();
    TextureDesc d;
    d.Name = "NativeXRenderer night effects";
    d.Type = RESOURCE_DIM_TEX_2D;
    d.Width = from.width;
    d.Height = from.height;
    d.MipLevels = 0;  // all of them
    d.Format = TEX_FORMAT_RGBA16_FLOAT;
    d.Usage = USAGE_DEFAULT;
    d.BindFlags = BIND_SHADER_RESOURCE | BIND_RENDER_TARGET;
    d.MiscFlags = MISC_TEXTURE_FLAG_GENERATE_MIPS;
    g_device->device()->CreateTexture(d, nullptr, &g_night_glow);
    if (!g_night_glow) return;
  }
  const Blitter::Rect to{0, 0, from.width, from.height};
  // D179: the layer began with something in it (the game's sky dome drawn into it, or with a sky of the renderer's own
  // whatever it held before): only what the effects added is their light. Without it the whole layer was added to
  // the picture whenever an effect was drawn: the sky flashed with every shot (the user, 16 Nov 2026).
  bool alone = false;
  if (g_night_glow_before && g_night_glow_before_frame == g_device->frames_presented() &&
      g_night_glow_before_of == source) {
    auto make = [&](RefCntAutoPtr<ITexture>& t, const char* name) {
      if (t && t->GetDesc().Width == from.width && t->GetDesc().Height == from.height) return;
      t.Release();
      TextureDesc d;
      d.Name = name;
      d.Type = RESOURCE_DIM_TEX_2D;
      d.Width = from.width, d.Height = from.height;
      d.Format = TEX_FORMAT_RGBA16_FLOAT;
      d.Usage = USAGE_DEFAULT;
      d.BindFlags = BIND_SHADER_RESOURCE | BIND_RENDER_TARGET;
      g_device->device()->CreateTexture(d, nullptr, &t);
    };
    make(g_night_glow_a, "NativeXRenderer night effects with their ground");
    make(g_night_glow_b, "NativeXRenderer night effects' ground");
    if (g_night_glow_a && g_night_glow_b) {
      g_blit.Copy(g_device->context(), source->srv, Blitter::Source::kColor, from,
                  g_night_glow_a->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET), to, Blitter::Options{});
      g_blit.Copy(g_device->context(), g_night_glow_before->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE),
                  Blitter::Source::kColor, from, g_night_glow_b->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET), to,
                  Blitter::Options{});
      alone = g_night.Subtract(g_device->device(), g_device->context(),
                               g_night_glow_a->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE),
                               g_night_glow_b->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE),
                               g_night_glow->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET));
    }
  }
  if (!alone)
    g_blit.Copy(g_device->context(), source->srv, Blitter::Source::kColor, from,
                g_night_glow->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET), to, Blitter::Options{});
  g_device->context()->GenerateMips(g_night_glow->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  g_night_glow_frame = g_device->frames_presented();
  ++g_night_glow_frames;
  static bool logged = false;
  if (!logged) {
    logged = true;
    REXLOG_INFO("[native_x_renderer] night: the effects' layer found, {}x{} on the host ({}x{} in the game), for their "
                "own light (D163)", from.width, from.height, source->guest_width, source->guest_height);
  }
  if (g_draw) g_draw->TargetsChanged();
}

// D222: the stored depth of the world's farthest partition as a distance, for the rooms (Sky::Inputs::room_depth).
// Battlefield 1943 stores 0.1 / distance in its nearer partitions, but its farthest (21.34 m to 6000 m, depth 0.0047
// to 0) reaches 0 at its far plane, not at no end: read as 0.1 / depth, a roof 200 m away was 6 m too deep, inside its
// room, and lit (TekRantGaming, 25 Nov 2026, from a plane: "I can see the light boxes for all the buildings"). From
// that partition's projection (clip z = a clip w + b) and depth range: stored = A / distance + B. BF_NIGHT_ROOMS_DEPTH=0
// (tests): 0.1 / depth everywhere, as before.
static void RoomDepth(Sky::Inputs& in) {
  static const bool off = [] {
    const char* v = std::getenv("BF_NIGHT_ROOMS_DEPTH");
    return v && *v == '0';
  }();
  in.room_depth[0] = in.room_depth[1] = in.room_depth[2] = 0.0f;
  if (off) return;
  const TerrainFrame::Partition* farthest = nullptr;
  const auto top = [](const TerrainFrame::Partition& q) { return std::max(q.viewport.MinDepth, q.viewport.MaxDepth); };
  for (uint32_t p = 0; p < g_terrain.partition_count && p < g_terrain.partitions.size(); ++p)
    if (!farthest || top(g_terrain.partitions[p]) < top(*farthest)) farthest = &g_terrain.partitions[p];
  if (!farthest || farthest->ndc_scale[2] == 0.0f) return;
  const float(*m)[4] = farthest->wvp;
  const double ww = double(m[3][0]) * m[3][0] + double(m[3][1]) * m[3][1] + double(m[3][2]) * m[3][2];
  if (ww < 1e-20) return;
  const double a = (double(m[2][0]) * m[3][0] + double(m[2][1]) * m[3][1] + double(m[2][2]) * m[3][2]) / ww;
  const double b = double(m[2][3]) - a * m[3][3];
  const double range = double(farthest->viewport.MaxDepth) - farthest->viewport.MinDepth;
  const double A = range * farthest->ndc_scale[2] * b;
  const double B = farthest->viewport.MinDepth + range * (double(farthest->ndc_scale[2]) * a + farthest->ndc_offset[2]);
  const float from = top(*farthest);
  // Only a curve near the nearer partitions' (0.1 / distance at the partition's near end) is taken.
  const bool sane = std::isfinite(A) && std::isfinite(B) && A > 0.05 && A < 0.2 && std::abs(B) < 1e-3 && from > 0.0f &&
                    from < 0.05f;
  static uint64_t said = 0;
  if (++said == 600 || said % 36000 == 0)
    REXLOG_INFO("[native_x_renderer] night rooms (D222): the farthest depth partition ({} of {}) stores {:.6f} / distance "
                "{:+.8f} from depth {:.6f} down{}", int(farthest - g_terrain.partitions.data()) + 1, g_terrain.partition_count,
                A, B, from, sane ? "" : ": not used");
  if (!sane) return;
  in.room_depth[0] = float(A), in.room_depth[1] = float(B), in.room_depth[2] = from;
}

// D427: the camera the Christmas boss's tree, Santa's Air Raid's targets and the Christmas models are drawn with. They
// had the terrain's depth partitions alone (g_terrain): where no terrain is drawn (looking up from a carrier) or only
// in some partitions, they were not drawn, or only in those (TekRantGaming's playtest of 10 Dec 2026: "the tree
// disappears when looking up", "balloons ... disappear at certain angles"). Now every partition the main view has
// had: the terrain's as they are, and the rest from one camera (the terrain's, else the world's listed draws',
// DrawPath::XmasViewNow) with each partition's own depth (its z row, a w + (0, 0, 0, b), and depth range, kept from
// when it was seen). Null if there is no camera at all.
namespace {
struct XmasBand {
  bool known = false;
  float min_depth = 0.0f, max_depth = 0.0f, a = 0.0f, b = 0.0f;
  float ndc_scale[3] = {}, ndc_offset[3] = {};
};
std::array<XmasBand, 4> g_xmas_bands;  // (a partition's depth range to 3e-4: the terrain's and a model's far one differ a little)
uint8_t g_xmas_depth_func = 0;  // the terrain's depth test, once seen

bool XmasSameCamera(const TerrainFrame::Partition& p, const TerrainFrame::Partition& q) {
  for (int r : {0, 1, 3}) {
    const float* x = p.wvp[r];
    const float* y = q.wvp[r];
    const float scale = std::sqrt(y[0] * y[0] + y[1] * y[1] + y[2] * y[2]) + 1e-6f;
    for (int j = 0; j < 3; ++j)
      if (std::abs(x[j] - y[j]) > 2e-3f * scale) return false;
    if (std::abs(x[3] - y[3]) > 2e-3f * std::max(std::abs(y[3]), scale) + 1e-3f * scale) return false;
  }
  return true;
}

void XmasLearnBand(const TerrainFrame::Partition& p) {
  const float* w = p.wvp[3];
  const float* z = p.wvp[2];
  const double ww = double(w[0]) * w[0] + double(w[1]) * w[1] + double(w[2]) * w[2];
  if (!(ww > 1e-10)) return;
  const double a = (double(z[0]) * w[0] + double(z[1]) * w[1] + double(z[2]) * w[2]) / ww;
  double residual = 0.0;
  for (int j = 0; j < 3; ++j) residual += (z[j] - a * w[j]) * (z[j] - a * w[j]);
  if (!std::isfinite(a) || residual > 1e-4 * ww * std::max(1.0, a * a)) return;  // (not a perspective's z)
  XmasBand* slot = nullptr;
  for (XmasBand& band : g_xmas_bands)
    if (band.known && std::abs(band.min_depth - p.viewport.MinDepth) < 3e-4f &&
        std::abs(band.max_depth - p.viewport.MaxDepth) < 3e-4f)
      slot = &band;
  if (!slot)
    for (XmasBand& band : g_xmas_bands)
      if (!band.known) {
        slot = &band;
        break;
      }
  if (!slot) return;
  const bool fresh = !slot->known;
  slot->known = true;
  slot->min_depth = p.viewport.MinDepth, slot->max_depth = p.viewport.MaxDepth;
  slot->a = float(a), slot->b = float(z[3] - a * w[3]);
  for (int i = 0; i < 3; ++i) slot->ndc_scale[i] = p.ndc_scale[i], slot->ndc_offset[i] = p.ndc_offset[i];
  if (fresh)
    REXLOG_INFO("[native_x_renderer] Christmas view (D427): a depth partition {:.4f} to {:.4f}, z = {:.6f} w {:+.6f}",
                slot->min_depth, slot->max_depth, slot->a, slot->b);
}

// D605: a carrier's own space, as the listed draws' cameras show it: world = r p + t (r a rotation), the eye of the
// last camera seen in it, in its space, and how many times in a row it was found in the same place (a plane's or a
// boat's space moves: only one found still 30 times is used).
struct XmasSpace {
  bool known = false;
  double r[3][3] = {}, t[3] = {}, eye[3] = {};
  uint64_t frame = 0;
  uint32_t steady = 0;
};
std::array<XmasSpace, 4> g_xmas_spaces;

double XmasDistance(const double* a, const double* b) {
  return std::sqrt((a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) + (a[2] - b[2]) * (a[2] - b[2]));
}

// A camera of the space in the world's: cam times the space's move inverted (r transposed, -r^T t).
void XmasSpaceToWorld(const XmasSpace& space, const float (*cam)[4], float (*world)[4]) {
  double rt_t[3];
  for (int k = 0; k < 3; ++k) rt_t[k] = space.r[0][k] * space.t[0] + space.r[1][k] * space.t[1] + space.r[2][k] * space.t[2];
  for (int row = 0; row < 4; ++row) {
    for (int j = 0; j < 3; ++j)
      world[row][j] = float(cam[row][0] * space.r[j][0] + cam[row][1] * space.r[j][1] + cam[row][2] * space.r[j][2]);
    world[row][3] = float(cam[row][3] - (cam[row][0] * rt_t[0] + cam[row][1] * rt_t[1] + cam[row][2] * rt_t[2]));
  }
}

// From the world's camera (the terrain's) and one of the same frame in another space (cam = world_cam M, M the move
// from that space to the world's), M from the rows x, y and w; kept when it is a rotation and a move.
void XmasLearnSpace(const float (*world_cam)[4], const float (*cam)[4], const double* eye, uint64_t frame) {
  const int rows[3] = {0, 1, 3};
  double a[3][3], inv[3][3];
  for (int i = 0; i < 3; ++i)
    for (int j = 0; j < 3; ++j) a[i][j] = world_cam[rows[i]][j];
  const double det = a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1]) - a[0][1] * (a[1][0] * a[2][2] - a[1][2] * a[2][0]) +
                     a[0][2] * (a[1][0] * a[2][1] - a[1][1] * a[2][0]);
  if (!std::isfinite(det) || std::abs(det) < 1e-12) return;
  for (int i = 0; i < 3; ++i)
    for (int j = 0; j < 3; ++j) {
      const int i1 = (j + 1) % 3, i2 = (j + 2) % 3, j1 = (i + 1) % 3, j2 = (i + 2) % 3;
      inv[i][j] = (a[i1][j1] * a[i2][j2] - a[i1][j2] * a[i2][j1]) / det;
    }
  XmasSpace s;
  for (int i = 0; i < 3; ++i) {
    for (int j = 0; j < 3; ++j)
      s.r[i][j] = inv[i][0] * cam[0][j] + inv[i][1] * cam[1][j] + inv[i][2] * cam[3][j];
    s.t[i] = inv[i][0] * (cam[0][3] - world_cam[0][3]) + inv[i][1] * (cam[1][3] - world_cam[1][3]) +
             inv[i][2] * (cam[3][3] - world_cam[3][3]);
  }
  for (int i = 0; i < 3; ++i)  // a rotation: r^T r = 1, det r = +1
    for (int j = 0; j < 3; ++j) {
      const double d = s.r[0][i] * s.r[0][j] + s.r[1][i] * s.r[1][j] + s.r[2][i] * s.r[2][j];
      if (!(std::abs(d - (i == j ? 1.0 : 0.0)) < 0.01)) return;
    }
  const double dr = s.r[0][0] * (s.r[1][1] * s.r[2][2] - s.r[1][2] * s.r[2][1]) -
                    s.r[0][1] * (s.r[1][0] * s.r[2][2] - s.r[1][2] * s.r[2][0]) +
                    s.r[0][2] * (s.r[1][0] * s.r[2][1] - s.r[1][1] * s.r[2][0]);
  if (!(dr > 0.0) || !std::isfinite(s.t[0] + s.t[1] + s.t[2])) return;
  s.known = true, s.frame = frame;
  std::copy(eye, eye + 3, s.eye);
  XmasSpace* slot = nullptr;
  for (XmasSpace& old : g_xmas_spaces)
    if (old.known && XmasDistance(old.t, s.t) < 2.0) slot = &old;
  if (slot) {
    double turn = 0.0;
    for (int i = 0; i < 3; ++i)
      for (int j = 0; j < 3; ++j) turn = std::max(turn, std::abs(slot->r[i][j] - s.r[i][j]));
    s.steady = XmasDistance(slot->t, s.t) < 0.05 && turn < 1e-3 ? slot->steady + 1 : 0;
  }
  const bool fresh = !slot;
  if (!slot)
    for (XmasSpace& old : g_xmas_spaces)
      if (!slot || !old.known || (slot->known && old.frame < slot->frame)) slot = &old;
  *slot = s;
  static int told = 0;
  if (fresh && told++ < 8)
    REXLOG_INFO("[native_x_renderer] Christmas view (D605): frame {}: another space's camera, eye ({:.1f}, {:.1f}, {:.1f}) "
                "in it; its origin in the world ({:.1f}, {:.1f}, {:.1f}), its x axis ({:.2f}, {:.2f}, {:.2f})",
                frame, eye[0], eye[1], eye[2], s.t[0], s.t[1], s.t[2], s.r[0][0], s.r[1][0], s.r[2][0]);
}

const TerrainFrame* ChristmasView(uint64_t frame) {
  static TerrainFrame view, captured;
  const bool terrain = g_terrain.valid && g_terrain.partition_count;
  static const bool old_way = std::getenv("NXR_XMAS_VIEW_OLD") != nullptr;  // (tests: the terrain's alone, as before)
  if (old_way) return terrain ? &g_terrain : nullptr;
  // D605 (TekRantGaming, 0.4.8.10-test4, 14 Dec 2026: "the tree jumps up into the sky when I look up"): on a carrier
  // the draws of the carrier's own things (its deck, guns, the soldiers' things on it) give, as view-projection times
  // their world's inverse, the camera in the carrier's space (run a5: eye (7.8, 14.8, -73.0) against the world's
  // (-548.4, 230.4, 31.4), 215.6 m lower). Looking up, with no terrain to take the camera from, the partition whose
  // camera most draws agree on could be one of those, and the tree, the sea's height in the world, was drawn 215 m up.
  // Now each frame with terrain learns, from the listed draws' cameras far from the terrain's, the carrier's place
  // (XmasSpace: the rigid move from its space to the world's, from the cameras' x, y and w rows), and a listed camera
  // where that space's cameras were (within 150 m of the last one's eye in its space) is moved into the world's before
  // it is voted on. The main view's eye: the local soldier's camera as the game places it (SetMainCameraEye, look.cpp),
  // else the terrain's camera's or the one taken. A listed camera is taken if its eye (moved, or as it is) is within
  // 30 m of it (3 m more a frame since it was known, 120 m at most); with none known for 120 frames (in a vehicle, a
  // cut), a space's camera by the space whose cameras were seen nearest it, any other as before.
  // NXR_XMAS_VIEW_ANY=1: as before always.
  static const bool any_camera = std::getenv("NXR_XMAS_VIEW_ANY") != nullptr;
  static double eye_was[3] = {};
  static uint64_t eye_frame = 0;
  static bool have_eye = false;
  const TerrainFrame::Partition* ref = nullptr;
  if (terrain) {
    for (uint32_t p = 0; p < g_terrain.partition_count; ++p)
      if (!ref || g_terrain.partitions[p].draws > ref->draws) ref = &g_terrain.partitions[p];
    g_xmas_depth_func = g_terrain.depth_func;
    double eye[3];
    if (XmasCameraEye(ref->wvp, eye)) {
      std::copy(eye, eye + 3, eye_was), eye_frame = frame, have_eye = true;
      if (!any_camera) {
        std::array<std::array<float, 16>, 24> cams;
        const uint32_t n = g_draw->XmasViewCameras(frame, cams.data(), uint32_t(cams.size()));
        for (uint32_t k = 0; k < n; ++k) {
          float cam[4][4];
          std::memcpy(cam, cams[k].data(), sizeof(cam));
          double e[3];
          if (XmasCameraEye(cam, e) && XmasDistance(e, eye) > 5.0) XmasLearnSpace(ref->wvp, cam, e, frame);
        }
      }
    }
  }
  // The game's own: the local soldier's camera (look.cpp), the surest when there is one (a cut, a new life).
  double game_eye[3];
  const bool from_game = !any_camera && !terrain && native_x_renderer::MainCameraEyeNow(game_eye);
  if (from_game) std::copy(game_eye, game_eye + 3, eye_was), eye_frame = frame, have_eye = true;
  const uint64_t age = have_eye && frame > eye_frame ? frame - eye_frame : 0;
  const bool recent = have_eye && age <= 120;
  const double radius = std::min(30.0 + 3.0 * double(age), 120.0);
  static uint64_t moved_frames = 0;
  bool moved = false;
  // (Two carriers of one model have the same space: a camera on one's deck can be near where the other's cameras were
  // too (runs a17 and a18, the Japanese carrier's taken after a cut). With the main view's eye, the space that puts it
  // nearest it; without, the space whose cameras were seen nearest this one, and none if two are as near, 5 m apart.)
  const DrawPath::XmasPick pick = [&](const float (*cam)[4], float (*use)[4]) {
    double e[3];
    if (!XmasCameraEye(cam, e)) return false;
    XmasSpace* chosen = nullptr;
    float chosen_world[4][4];
    double chosen_off = 0.0, second_off = 1e30;
    for (XmasSpace& space : g_xmas_spaces) {
      if (!space.known || space.steady < 30 || XmasDistance(e, space.eye) > 150.0) continue;
      float world[4][4];
      double w[3];
      XmasSpaceToWorld(space, cam, world);
      if (!XmasCameraEye(world, w)) continue;
      const double off = recent ? XmasDistance(w, eye_was) : XmasDistance(e, space.eye);
      if (recent && off > radius) continue;
      if (chosen && off >= chosen_off) {
        second_off = std::min(second_off, off);
        continue;
      }
      if (chosen) second_off = chosen_off;
      chosen = &space, chosen_off = off;
      std::memcpy(chosen_world, world, sizeof(world));
    }
    if (!recent) {
      static int shown = 0;
      if (shown < 6) {
        ++shown;
        std::string all;
        for (const XmasSpace& space : g_xmas_spaces)
          if (space.known)
            all += fmt::format(" [t ({:.1f}, {:.1f}, {:.1f}) steady {} eye ({:.1f}, {:.1f}, {:.1f}) off {:.1f}]", space.t[0],
                               space.t[1], space.t[2], space.steady, space.eye[0], space.eye[1], space.eye[2],
                               XmasDistance(e, space.eye));
        REXLOG_INFO("[native_x_renderer] Christmas view (D605): frame {}: no main view; a camera, eye ({:.1f}, {:.1f}, "
                    "{:.1f}); the spaces:{}", frame, e[0], e[1], e[2], all);
      }
    }
    if (chosen && (recent || second_off - chosen_off >= 5.0)) {
      std::memcpy(use, chosen_world, sizeof(chosen_world));
      std::copy(e, e + 3, chosen->eye);
      moved = true;
      return true;
    }
    if (chosen) return false;
    return !recent || XmasDistance(e, eye_was) <= radius;
  };
  const bool listed = g_draw->XmasViewNow(&captured, frame, any_camera ? DrawPath::XmasPick{} : pick);
  if (moved && !terrain && moved_frames++ % 600 == 0)
    REXLOG_INFO("[native_x_renderer] Christmas view (D605): frame {}: a carrier's camera moved into the world's "
                "({} frames so far)", frame, moved_frames);
  if (!any_camera && recent && !terrain && !listed) {
    static int refused = 0;
    if (refused++ < 8)
      REXLOG_INFO("[native_x_renderer] Christmas view (D605): frame {}: no terrain, and no camera of the listed draws "
                  "within {:.0f} m of the main view's of {} frames ago: not drawn this frame",
                  frame, radius, age);
  }
  if (!terrain && listed) {
    for (uint32_t p = 0; p < captured.partition_count; ++p)
      if (!ref || captured.partitions[p].draws > ref->draws) ref = &captured.partitions[p];
    double eye[3];
    if (ref && !any_camera && XmasCameraEye(ref->wvp, eye))
      std::copy(eye, eye + 3, eye_was), eye_frame = frame, have_eye = true;
  }
  if (!ref) return nullptr;
  if (terrain)
    for (uint32_t p = 0; p < g_terrain.partition_count; ++p)
      if (XmasSameCamera(g_terrain.partitions[p], *ref)) XmasLearnBand(g_terrain.partitions[p]);
  if (listed)
    for (uint32_t p = 0; p < captured.partition_count; ++p)
      if (XmasSameCamera(captured.partitions[p], *ref)) XmasLearnBand(captured.partitions[p]);
  view.partition_count = 0;
  view.depth_func = terrain ? g_terrain.depth_func
                            : (g_xmas_depth_func ? g_xmas_depth_func
                                                 : (captured.depth_func ? captured.depth_func
                                                                        : uint8_t(Diligent::COMPARISON_FUNC_GREATER_EQUAL)));
  view.depth_clip = terrain ? g_terrain.depth_clip : true;
  if (terrain)
    for (uint32_t p = 0; p < g_terrain.partition_count && view.partition_count < view.partitions.size(); ++p) {
      view.partitions[view.partition_count] = g_terrain.partitions[p];
      view.partitions[view.partition_count++].only_model = -1;
    }
  uint32_t made = 0;
  for (const XmasBand& band : g_xmas_bands) {
    if (!band.known || view.partition_count >= view.partitions.size()) continue;
    bool have = false;
    for (uint32_t p = 0; p < view.partition_count; ++p)
      have |= std::abs(view.partitions[p].viewport.MinDepth - band.min_depth) < 3e-4f &&
              std::abs(view.partitions[p].viewport.MaxDepth - band.max_depth) < 3e-4f;
    if (have) continue;
    TerrainFrame::Partition& q = view.partitions[view.partition_count++];
    q = TerrainFrame::Partition{};
    for (int r : {0, 1, 3}) std::memcpy(q.wvp[r], ref->wvp[r], sizeof(q.wvp[r]));
    for (int j = 0; j < 4; ++j) q.wvp[2][j] = band.a * ref->wvp[3][j];
    q.wvp[2][3] += band.b;
    q.viewport = ref->viewport;
    q.viewport.MinDepth = band.min_depth, q.viewport.MaxDepth = band.max_depth;
    q.scissor = ref->scissor;
    for (int i = 0; i < 3; ++i) q.ndc_scale[i] = band.ndc_scale[i], q.ndc_offset[i] = band.ndc_offset[i];
    q.only_model = -1;
    ++made;
  }
  view.valid = view.partition_count > 0;
  static const bool tell = std::getenv("NXR_XMAS_VIEW_LOG") != nullptr;
  static uint64_t told = 0;
  static int said = 0;
  if ((tell && frame >= told + 120) || (said < 4 && made && !terrain)) {
    ++said, told = frame;
    REXLOG_INFO("[native_x_renderer] Christmas view (D427): frame {}: {} terrain partitions, {} from the listed draws, {} "
                "made from the camera ({} partitions in all)",
                frame, terrain ? g_terrain.partition_count : 0, listed ? captured.partition_count : 0, made,
                view.partition_count);
    if (tell) {  // (D605, NXR_XMAS_VIEW_LOG=1) each partition's camera: its eye, its forward row, its y scale, its draws
      auto eye = [](const TerrainFrame::Partition& p) {
        const float* b = p.wvp[1];
        const float* c = p.wvp[3];
        double e[3];
        if (!XmasCameraEye(p.wvp, e)) return std::string("(none)");
        return fmt::format("eye ({:.1f}, {:.1f}, {:.1f}) fwd ({:.2f}, {:.2f}, {:.2f}) py {:.3f}", e[0], e[1], e[2], c[0], c[1], c[2],
                           std::sqrt(double(b[0]) * b[0] + double(b[1]) * b[1] + double(b[2]) * b[2]) /
                               std::max(1e-9, std::sqrt(double(c[0]) * c[0] + double(c[1]) * c[1] + double(c[2]) * c[2])));
      };
      for (uint32_t p = 0; terrain && p < g_terrain.partition_count; ++p)
        REXLOG_INFO("[native_x_renderer] Christmas view: terrain {} depth {:.4f}-{:.4f} draws {} {}", p,
                    g_terrain.partitions[p].viewport.MinDepth, g_terrain.partitions[p].viewport.MaxDepth,
                    g_terrain.partitions[p].draws, eye(g_terrain.partitions[p]));
      for (uint32_t p = 0; listed && p < captured.partition_count; ++p)
        REXLOG_INFO("[native_x_renderer] Christmas view: listed {} depth {:.4f}-{:.4f} votes {} {}{}", p,
                    captured.partitions[p].viewport.MinDepth, captured.partitions[p].viewport.MaxDepth,
                    captured.partitions[p].draws, eye(captured.partitions[p]), &captured.partitions[p] == ref ? " (ref)" : "");
    }
  }
  return view.valid ? &view : nullptr;
}
}  // namespace

// D132, D133: at the end of the main view's opaque draws, the ambient occlusion (GTAO) multiplied into the scene's
// colour, then the global illumination (SSGI) added to it, both King Kong Recompiled's, with one camera.
void ApplyOpaqueEffects() {
  if (!g_scene_color || !g_scene_depth || !g_draw || !g_scene_color->view) return;
  // The ground's height asked at a point (terrain.h), from this frame's terrain.
  if (g_opaque_moment && g_terrain.valid && g_terrain_probe_state >= 0) {
    if (g_terrain_probe_state == 0) g_terrain_probe_state = g_terrain_probe.Initialize(g_device->device()) ? 1 : -1;
    if (g_terrain_probe_state > 0 && Timed(SectionTimers::kGroundProbe, [&] {
          return g_terrain_probe.Run(g_device->context(), g_terrain, g_device->frames_presented());
        }))
      g_draw->TargetsChanged();
  }
  // D316: the Christmas event's snowmen and trees (christmas.h), into the scene; only while it is on.
  if (g_opaque_moment && ChristmasOn() && g_scene_depth->view) {
    RendererTime time(&g_phase.effects);
    const bool twins = g_scene_color->msaa_view && g_scene_depth->msaa_view &&
                       g_scene_color->msaa_samples == g_scene_depth->msaa_samples;
    MsaaRead(g_scene_color);
    MsaaRead(g_scene_depth);
    if (twins) {
      MsaaUp(g_scene_color);
      MsaaUp(g_scene_depth);
    } else {
      MsaaWrite(g_scene_color);
      MsaaWrite(g_scene_depth);
    }
    const WorldState world = World();
    if (Timed(SectionTimers::kChristmas, [&] {
          static std::vector<NightLamp> lamps;  // D317: the poles for the tinsel
          {
            std::lock_guard lock(g_night_lamps_mutex);
            lamps = g_night_lamps;
          }
          const bool decorations =
              g_christmas.Draw(g_device->device(), g_device->context(), g_terrain, g_night_rooms_render,
                               g_night_rooms_render_version, lamps, world.hour, world.weather, SkyNoonAzimuth(),
                               twins ? g_scene_color->msaa_view : g_scene_color->view,
                               twins ? g_scene_depth->msaa_view : g_scene_depth->view);
          return decorations;
        }) |
        Timed(SectionTimers::kXmasBoss, [&] {
          // The boss mode's tree and its things (xmas_boss.h): only while the game sets one (D426: its own section).
          // D427: with every depth partition's camera (ChristmasView), not the terrain's alone.
          const TerrainFrame* view = ChristmasView(g_device->frames_presented());
          if (!view) return false;
          return g_xmas_boss.Draw(g_device->device(), g_device->context(), *view, world.hour, world.weather,
                                  SkyNoonAzimuth(), twins ? g_scene_color->msaa_view : g_scene_color->view,
                                  twins ? g_scene_depth->msaa_view : g_scene_depth->view, g_device->frames_presented());
        })) {
      if (twins) g_scene_color->single_stale = g_scene_depth->single_stale = true;
      g_draw->TargetsChanged();
    }
  }
  // D602: Wake Island Frozen's ice (christmas_ice.h), into the scene as the decorations are: while the game gives its
  // field (the frozen level loaded), whatever the event's switch says (the raised lagoon is there either way).
  if (g_opaque_moment && FrozenIceSet() && g_scene_depth->view) {
    RendererTime time(&g_phase.effects);
    const bool twins = g_scene_color->msaa_view && g_scene_depth->msaa_view &&
                       g_scene_color->msaa_samples == g_scene_depth->msaa_samples;
    MsaaRead(g_scene_color);
    MsaaRead(g_scene_depth);
    if (twins) {
      MsaaUp(g_scene_color);
      MsaaUp(g_scene_depth);
    } else {
      MsaaWrite(g_scene_color);
      MsaaWrite(g_scene_depth);
    }
    const WorldState world = World();
    if (Timed(SectionTimers::kXmasIce, [&] {
          const TerrainFrame* view = ChristmasView(g_device->frames_presented());
          if (!view) return false;
          const DrawPath::ShadowMap& shadows = g_draw->shadow_map();
          const bool fresh = shadows.view && shadows.frame == g_device->frames_presented();
          static uint64_t frames = 0, with = 0;  // (how often this frame's shadow map was there for the ice)
          ++frames, with += fresh ? 1 : 0;
          if (frames == 600 || frames % 18000 == 0)
            REXLOG_INFO("[native_x_renderer] Wake Island Frozen's ice (D602): {} of {} frames had this frame's shadow map",
                        with, frames);
          return g_ice.Draw(g_device->device(), g_device->context(), *view, world.hour, world.weather, SkyNoonAzimuth(),
                            fresh ? shadows.view.RawPtr() : nullptr, fresh ? shadows.cascades : nullptr,
                            twins ? g_scene_color->msaa_view : g_scene_color->view,
                            twins ? g_scene_depth->msaa_view : g_scene_depth->view);
        })) {
      if (twins) g_scene_color->single_stale = g_scene_depth->single_stale = true;
      g_draw->TargetsChanged();
    }
  }
  // A drawing in the ground (ground_decal.h; 1943 Reborn's sand drawing on Wake Island): while the game gives one, into
  // the scene's colour as the ice is (after it: the drawing is on the beach, never on the ice).
  if (g_opaque_moment && GroundDecalSet() && g_scene_depth->view) {
    RendererTime time(&g_phase.effects);
    const bool twins = g_scene_color->msaa_view && g_scene_depth->msaa_view &&
                       g_scene_color->msaa_samples == g_scene_depth->msaa_samples;
    MsaaRead(g_scene_color);
    MsaaRead(g_scene_depth);
    if (twins) {
      MsaaUp(g_scene_color);
      MsaaUp(g_scene_depth);
    } else {
      MsaaWrite(g_scene_color);
      MsaaWrite(g_scene_depth);
    }
    const WorldState world = World();
    // (The terrain's own cameras: the drawing lies on the ground, so it is seen only where the terrain is drawn.)
    const TerrainFrame* view = g_terrain.valid && g_terrain.partition_count ? &g_terrain : nullptr;
    const DrawPath::ShadowMap& shadows = g_draw->shadow_map();
    const bool fresh = shadows.view && shadows.frame == g_device->frames_presented();
    if (view && g_ground_decal.Draw(g_device->device(), g_device->context(), *view, world.hour, world.weather,
                                    SkyNoonAzimuth(), fresh ? shadows.view.RawPtr() : nullptr,
                                    fresh ? shadows.cascades : nullptr,
                                    twins ? g_scene_color->msaa_view : g_scene_color->view,
                                    twins ? g_scene_depth->msaa_view : g_scene_depth->view)) {
      if (twins) g_scene_color->single_stale = g_scene_depth->single_stale = true;
      g_draw->TargetsChanged();
    }
  }
  // D417: the Christmas models (christmas_models.h): what the event's pieces added this frame (the presents under the
  // trees), into the scene as the decorations are; only while the event is on.
  if (g_opaque_moment && ChristmasOn() && g_scene_depth->view) {
    g_christmas.AddPresents(XmasModels());
    g_christmas.AddSweets(XmasModels(), g_night_rooms_render, g_room_seen, g_room_frame);  // D422
    ChristmasHatsAdd(g_device->frames_presented());  // D421
    ChristmasSleighsAdd(XmasModels(), g_device->frames_presented());  // D423
    if (XmasModels().Count()) {
      RendererTime time(&g_phase.effects);
      const bool twins = g_scene_color->msaa_view && g_scene_depth->msaa_view &&
                         g_scene_color->msaa_samples == g_scene_depth->msaa_samples;
      MsaaRead(g_scene_color);
      MsaaRead(g_scene_depth);
      if (twins) {
        MsaaUp(g_scene_color);
        MsaaUp(g_scene_depth);
      } else {
        MsaaWrite(g_scene_color);
        MsaaWrite(g_scene_depth);
      }
      const WorldState world = World();
      if (Timed(SectionTimers::kXmasModels, [&] {
            // D427: every depth partition's camera (ChristmasView); D423: where there is none at all (the air raid's
            // camera over the sea), the bombers' camera.
            static TerrainFrame raid;
            const TerrainFrame* every = ChristmasView(g_device->frames_presented());
            const bool raid_camera = !every && ChristmasRaidCameraNow(&raid, g_device->frames_presented());
            // D421: and the depth partitions the soldiers' heads were drawn in that the terrain's lack (their hats).
            static TerrainFrame view;
            const TerrainFrame& base = every ? *every : raid_camera ? raid : g_terrain;
            view.valid = base.valid, view.depth_func = base.depth_func, view.depth_clip = base.depth_clip;
            view.partitions = base.partitions, view.partition_count = base.partition_count;
            ChristmasHatCameras(&view, g_device->frames_presented());
            return XmasModels().Draw(g_device->device(), g_device->context(), view, world.hour, world.weather,
                                     SkyNoonAzimuth(), twins ? g_scene_color->msaa_view : g_scene_color->view,
                                     twins ? g_scene_depth->msaa_view : g_scene_depth->view);
          })) {
        if (twins) g_scene_color->single_stale = g_scene_depth->single_stale = true;
      }
      g_draw->TargetsChanged();
    }
  }
  XmasModels().Clear();  // (what was not drawn this frame)
  // D416: the Christmas look's lights in the palms (christmas_look.h): the palms' draws of this frame drawn again with
  // them, into the scene (its twins with MSAA, where the game drew them); only while the event is on.
  if (ChristmasOn() && g_draw->HasXmasPalms() && g_scene_depth->view) {
    RendererTime time(&g_phase.effects);
    const bool twins = g_scene_color->msaa_view && g_scene_depth->msaa_view &&
                       g_scene_color->msaa_samples == g_scene_depth->msaa_samples;
    MsaaRead(g_scene_color);
    MsaaRead(g_scene_depth);
    if (twins) {
      MsaaUp(g_scene_color);
      MsaaUp(g_scene_depth);
    } else {
      MsaaWrite(g_scene_color);
      MsaaWrite(g_scene_depth);
    }
    if (Timed(SectionTimers::kXmasPalms, [&] {
          return g_draw->DrawXmasPalms(twins ? g_scene_color->msaa_view : g_scene_color->view,
                                       twins ? g_scene_depth->msaa_view : g_scene_depth->view) > 0;
        })) {
      if (twins) g_scene_color->single_stale = g_scene_depth->single_stale = true;
    }
    g_draw->TargetsChanged();
  }
  // D322: the rings painted on the ground (Capture the Flag's return zones; ground_rings.h), into the scene's colour,
  // tested against its depth (read, one sample) so what stands on them covers them; only while the game hands any in.
  if (g_opaque_moment && g_scene_depth->srv && GroundRings::Any()) {
    RendererTime time(&g_phase.effects);
    const bool twins = g_scene_color->msaa_view != nullptr;
    MsaaRead(g_scene_color);
    MsaaRead(g_scene_depth);
    if (twins)
      MsaaUp(g_scene_color);
    else
      MsaaWrite(g_scene_color);
    const WorldState world = World();
    if (g_ground_rings.Draw(g_device->device(), g_device->context(), g_terrain, world.hour, world.weather,
                            twins ? g_scene_color->msaa_view : g_scene_color->view, g_scene_depth->srv)) {
      if (twins) g_scene_color->single_stale = true;
      g_draw->TargetsChanged();
    }
  }
  // The sky of its own (sky.h), where the view's depth holds nothing: before the game's water, effects and the first
  // person weapon are drawn over it. Its camera from the terrain's draws, as the night's (BuildNightCamera).
  {  // NXR_SKY_DRAWS=<frame>: the 60 draws after this moment in that frame of the view, logged (which is the game's sky)
    static const int at = [] {
      const char* v = std::getenv("NXR_SKY_DRAWS");
      return v && *v ? std::atoi(v) : 0;
    }();
    static const int count = [] {  // NXR_SKY_DRAWS=<frame>:<count>: that many instead of 60
      const char* v = std::getenv("NXR_SKY_DRAWS");
      const char* c = v ? std::strchr(v, ':') : nullptr;
      return c ? std::max(1, std::atoi(c + 1)) : 60;
    }();
    static int frames = 0;
    if (at > 0 && ++frames == at) DumpNextDraws(count);
  }
  if ((SkyOn() || FogOn()) && g_terrain.valid && g_scene_depth->srv) {
    RendererTime time(&g_phase.effects);
    Sky::Inputs in;
    const float(*m)[4] = g_terrain.wvp;
    const double a[3][3] = {{m[0][0], m[0][1], m[0][2]}, {m[1][0], m[1][1], m[1][2]}, {m[3][0], m[3][1], m[3][2]}};
    const double det = a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1]) - a[0][1] * (a[1][0] * a[2][2] - a[1][2] * a[2][0]) +
                       a[0][2] * (a[1][0] * a[2][1] - a[1][1] * a[2][0]);
    const Diligent::Viewport& vp = g_terrain.viewport;
    if (std::abs(det) > 1e-12 && vp.Width > 0.0f && vp.Height > 0.0f && g_terrain.ndc_scale[0] != 0.0f &&
        g_terrain.ndc_scale[1] != 0.0f) {
      double inv[3][3];
      inv[0][0] = (a[1][1] * a[2][2] - a[1][2] * a[2][1]) / det;
      inv[0][1] = (a[0][2] * a[2][1] - a[0][1] * a[2][2]) / det;
      inv[0][2] = (a[0][1] * a[1][2] - a[0][2] * a[1][1]) / det;
      inv[1][0] = (a[1][2] * a[2][0] - a[1][0] * a[2][2]) / det;
      inv[1][1] = (a[0][0] * a[2][2] - a[0][2] * a[2][0]) / det;
      inv[1][2] = (a[0][2] * a[1][0] - a[0][0] * a[1][2]) / det;
      inv[2][0] = (a[1][0] * a[2][1] - a[1][1] * a[2][0]) / det;
      inv[2][1] = (a[0][1] * a[2][0] - a[0][0] * a[2][1]) / det;
      inv[2][2] = (a[0][0] * a[1][1] - a[0][1] * a[1][0]) / det;
      const double t[3] = {m[0][3], m[1][3], m[3][3]};
      for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) in.inverse[r][c] = float(inv[r][c]);
        in.inverse_t[r] = float(t[r]);
        in.eye[r] = float(-(inv[r][0] * t[0] + inv[r][1] * t[1] + inv[r][2] * t[2]));
        for (int c = 0; c < 3; ++c) in.forward[r][c] = float(a[r][c]);
      }
      TrackSkyEye(in.eye, true);
      NoteListener(in.eye, a);
      in.width = g_scene_color->scale.HostWidth(g_profile->output_width);
      in.height = g_scene_color->scale.HostHeight(g_profile->output_height);
      in.to_ndc[0] = float(in.width) * 2.0f / (vp.Width * g_terrain.ndc_scale[0]);
      in.to_ndc[1] = -float(in.height) * 2.0f / (vp.Height * g_terrain.ndc_scale[1]);
      in.to_ndc[2] = (-vp.TopLeftX * 2.0f / vp.Width - 1.0f - g_terrain.ndc_offset[0]) / g_terrain.ndc_scale[0];
      in.to_ndc[3] = (vp.TopLeftY * 2.0f / vp.Height + 1.0f - g_terrain.ndc_offset[1]) / g_terrain.ndc_scale[1];
      RoomDepth(in);  // D222
      const WorldState world = World();
      in.seconds = world.cloud_seconds;
      in.evolve = world.cloud_evolve;
      in.weather = world.weather;
      StormInputs(world, in);  // D208
  CloudMassInputs(in);  // D232
      in.fog = world.fog;
      in.ground_fog = world.ground_fog;
      in.ground_fog_height = world.ground_fog_height, in.ground_fog_sparse = world.ground_fog_sparse;
      in.wind = world.wind;
      in.hour = world.hour;
      in.sun_azimuth = SkyNoonAzimuth();
      in.coverage = world.cloud_cover;
      in.exposure = float(REXCVAR_GET(native_x_renderer_sky_exposure));
      in.debug = REXCVAR_GET(native_x_renderer_sky_debug);
      in.cloud_height = world.cloud_height;
      WakeInputs(in);  // D234
      {  // NXR_CLOUD_LIFT=<metres> (a developer's check): the clouds seen as from that much higher, in them or over them
        static const float lift = [] {
          const char* v = std::getenv("NXR_CLOUD_LIFT");
          return v && *v ? float(std::atof(v)) : 0.0f;
        }();
        in.cloud_lift = lift;
      }
      if (SkyOn()) {
        MsaaRead(g_scene_depth);
        MsaaWrite(g_scene_color);
        in.color = g_scene_color->texture;
        in.depth_srv = g_scene_depth->srv;
        g_device->DumpStage("presky", in.color);  // NXR_STAGE_DUMP (horizon-0486)
        if (Timed(SectionTimers::kSky, [&] { in.skip_hidden_clouds = CloudSkipNow(); in.checker_clouds = CloudCheckerNow(); in.cloud_history_depth = REXCVAR_GET(native_x_renderer_cloud_history_depth); in.old_cloud_density = CloudDensityOldNow(); in.old_cloud_reach = CloudReachOldNow(); in.old_cloud_bands = CloudBandsOldNow(); in.cloud_ref = CloudRefNow(); in.cloud_full = CloudFullNow(); return g_own_sky.Apply(g_device->context(), in); })) g_draw->TargetsChanged();
      }
      g_last_sky_in = in, g_last_sky_valid = true;
      // The fog waits for the game's water (ApplyFog).
      if (FogOn()) {
        g_fog_in = in;
        g_fog_ready = true;
        g_fog_dome = false;
        g_fog_ready_frame = g_device->frames_presented();
      }
    }
  } else if ((SkyOn() || FogOn()) && !g_terrain.valid && g_last_sky_valid) {
    g_sky_late = true;  // no terrain in this view: after the sky dome's draws (ApplyLateSky)
    g_fog_dome = false;
  }
  NoteNightCamera();  // D163
  NoteViewCamera();   // D279
  if (g_terrain.valid && g_terrain.height && g_terrain.height_size) g_fog_terrain = g_terrain;  // D231
  if (g_terrain.partition_count > 0)
    g_planar_terrain = g_terrain, g_planar_terrain_frame = g_device->frames_presented();  // D252 (the fog's pass comes after this)
  g_terrain.Reset();
  // D668: the roads seen from above, over the heightmap's square, for the fog pass's lying snow.
  g_fog_in.snow_in_world = REXCVAR_GET(native_x_renderer_snow_in_world);
  g_fog_in.grass_speckle = REXCVAR_GET(native_x_renderer_snow_grass_speckle) && REXCVAR_GET(native_x_renderer_snow_foliage);
  g_fog_in.road_map = nullptr;
  if (g_fog_in.snow_in_world) UpdateRoadMap();
  // D447 to D450: the surface weather's mask, where the kept draws are the nearest thing, for the fog pass.
  g_fog_in.surface_mask = nullptr;
  if (g_draw->HasSurfaceMask() && g_scene_depth && g_scene_depth->view) {
    MsaaRead(g_scene_depth);
    const TextureDesc& dd = g_scene_depth->texture->GetDesc();
    if (!g_surface_mask || g_surface_mask->GetDesc().Width != dd.Width || g_surface_mask->GetDesc().Height != dd.Height) {
      g_surface_mask.Release();
      TextureDesc desc;
      desc.Name = "NativeXRenderer surface weather mask";
      desc.Type = RESOURCE_DIM_TEX_2D;
      desc.Width = dd.Width;
      desc.Height = dd.Height;
      desc.Format = TEX_FORMAT_RGBA8_UNORM;
      desc.Usage = USAGE_DEFAULT;
      desc.BindFlags = BIND_RENDER_TARGET | BIND_SHADER_RESOURCE;
      desc.MipLevels = 0;  // (D456: its whole chain, made each frame for the roads' smooth look)
      desc.MiscFlags = MISC_TEXTURE_FLAG_GENERATE_MIPS;
      g_device->device()->CreateTexture(desc, nullptr, &g_surface_mask);
    }
    if (g_surface_mask) {
      ITextureView* mask = g_surface_mask->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET);
      const float zero[4] = {};
      g_device->context()->ClearRenderTarget(mask, zero, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
      if (Timed(SectionTimers::kSurfaceMask, [&] {
            if (g_draw->DrawSurfaceMask(mask, g_scene_depth->view) == 0) return false;
            // D456: the mask's mips for the roads' smooth look (the fog pass reads them by a B-spline).
            if (REXCVAR_GET(native_x_renderer_snow_roads_smooth) && REXCVAR_GET(native_x_renderer_snow_roads) &&
                !g_fog_in.snow_in_world)  // (D668: the roads' own map)
              g_device->context()->GenerateMips(g_surface_mask->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
            return true;
          }))
        g_fog_in.surface_mask = g_surface_mask->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
      g_draw->TargetsChanged();
    }
  }
  g_fog_in.grass_neutral = REXCVAR_GET(native_x_renderer_snow_grass_neutral);
  g_fog_in.grass_match = REXCVAR_GET(native_x_renderer_snow_grass_match);
  g_fog_in.foliage_dust = REXCVAR_GET(native_x_renderer_snow_foliage);
  g_fog_in.snow_roads = REXCVAR_GET(native_x_renderer_snow_roads);
  g_fog_in.roads_smooth = REXCVAR_GET(native_x_renderer_snow_roads_smooth);  // D456
  g_fog_in.grass_white = SnowGrassWhite();
  g_fog_in.grass_blades = REXCVAR_GET(native_x_renderer_snow_grass_blades);  // D526
  g_fog_in.ground_haze = REXCVAR_GET(native_x_renderer_snow_ground_haze);  // D535
  g_fog_in.ground_haze_white = REXCVAR_GET(native_x_renderer_snow_ground_haze_white);  // D543
  g_fog_in.snow_one_look = REXCVAR_GET(native_x_renderer_snow_one_look) && REXCVAR_GET(native_x_renderer_snow_measured) &&
                           REXCVAR_GET(native_x_renderer_snow_look_measured);  // D538
  g_fog_in.grass_lift = REXCVAR_GET(native_x_renderer_snow_grass_lift);  // D534
  GtaoSettings ao = GtaoSettings::FromCvars();
  ao.temporal_upscaler = g_temporal;
  SsgiSettings gi = SsgiSettings::FromCvars();
  gi.temporal_upscaler = g_temporal;
  const bool ao_on = g_gtao_on && ao.mode > 0;
  const bool gi_on = g_ssgi_on && gi.mode > 0;
  g_gtao.Configure(ao);
  g_ssgi.Configure(gi);
  if (!ao_on && !gi_on) return;
  // The projection most of the view's draws agree on (the first draw is the weapon's own camera in Battlefield
  // 1943).
  GtaoProjection projection;
  float z_min = 0.0f, z_max = 1.0f;
  if (!g_draw->TakeProjection(projection, z_min, z_max)) return;
  RendererTime time(&g_phase.effects);
  const uint32_t width = g_scene_color->scale.HostWidth(g_profile->output_width);
  const uint32_t height = g_scene_color->scale.HostHeight(g_profile->output_height);
  const uint64_t frame = g_device->frames_presented();
  // Without an upscaler the camera vote is the effects' own (their local histories' reprojection); with one,
  // UpscaleScene takes it later in the view.
  Mat4d vote;
  uint32_t votes = 0, offers = 0;
  const bool voted = !g_temporal && g_camera_vote && g_draw->TakeCameraVote(vote, votes, offers);
  if (voted) g_blur_vote = vote, g_blur_voted = true;  // the motion blur's too, at the view's end
  bool applied = false;
  // Host MSAA: the effects read the one-sample depth. The ambient occlusion alone multiplies its factor into the
  // colour's twin, every sample of a pixel alike, so the edges' samples stay apart for what is drawn after it; the
  // global illumination reads the colour too, and takes the one-sample texture.
  MsaaRead(g_scene_depth);
  const bool ao_twin = ao_on && !gi_on && g_scene_color->msaa_view;
  if (ao_twin) MsaaUp(g_scene_color);
  else MsaaWrite(g_scene_color);
  if (ao_on) {
    Gtao::Inputs in;
    in.projection = projection;
    in.depth = g_scene_depth->texture;
    in.color = ao_twin ? g_scene_color->msaa_view : g_scene_color->view;
    in.width = width;
    in.height = height;
    in.scale = g_scene_color->scale;
    in.display_scale = g_scale;  // D843
    in.z_min = z_min;
    in.z_max = z_max;
    // The radius in near plane distances (KK's 6, 8 or 12) from the depth curve's own near plane, where the stored
    // depth reaches 1: the view's projection alone gives the world partition's (Battlefield 1943: 21.34, its
    // weapon and the world together store 0.1 / distance), and a radius of 256 units darkened everything alike.
    if (ao.radius <= 0.0f) {
      const GtaoProjection& p = in.projection;
      const float zs = z_max - z_min;
      const float d = zs != 0.0f ? (1.0f - z_min) / zs - p.a : 0.0f;
      const float near_plane = d != 0.0f ? p.b / d : 0.0f;
      if (near_plane > 0.0f && std::isfinite(near_plane) && near_plane < p.near_plane()) {
        GtaoSettings s = ao;
        s.radius = Gtao::RadiusInNearPlanes(s.strength) * near_plane * std::max(s.radius_scale, 0.01f);
        g_gtao.Configure(s);
      }
    }
    in.frame = frame;
    if (voted) {
      in.reprojection = &vote;
      in.votes = votes;
      in.offers = offers;
    }
    // D432: where the draws kept out of the occlusion (the undergrowth) are the nearest, marked in a mask of the
    // targets' size against the one-sample depth; the occlusion is not multiplied in there.
    if (g_draw->HasAoKeepOut() && g_scene_depth->view) {
      const TextureDesc& dd = g_scene_depth->texture->GetDesc();
      if (!g_ao_keep_out || g_ao_keep_out->GetDesc().Width != dd.Width || g_ao_keep_out->GetDesc().Height != dd.Height) {
        g_ao_keep_out.Release();
        TextureDesc desc;
        desc.Name = "NativeXRenderer AO keep-out mask";
        desc.Type = RESOURCE_DIM_TEX_2D;
        desc.Width = dd.Width;
        desc.Height = dd.Height;
        desc.Format = TEX_FORMAT_R8_UNORM;
        desc.Usage = USAGE_DEFAULT;
        desc.BindFlags = BIND_RENDER_TARGET | BIND_SHADER_RESOURCE;
        g_device->device()->CreateTexture(desc, nullptr, &g_ao_keep_out);
      }
      if (g_ao_keep_out) {
        ITextureView* mask = g_ao_keep_out->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET);
        const float zero[4] = {};
        g_device->context()->ClearRenderTarget(mask, zero, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
        if (Timed(SectionTimers::kGtao, [&] { return g_draw->DrawAoKeepOut(mask, g_scene_depth->view) > 0; }))
          in.keep_out = g_ao_keep_out->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
        g_draw->TargetsChanged();
      }
    }
    if (g_scene_color) g_device->DumpStage("preao", g_scene_color->texture);  // NXR_STAGE_DUMP (horizon-0486)
    const bool ao_applied = !AbOff("ao") && Timed(SectionTimers::kGtao, [&] { return g_gtao.Apply(g_device->context(), in); });
    if (ao_applied && ao_twin) g_scene_color->single_stale = true;
    applied = ao_applied || applied;
  }
  if (gi_on) {
    Ssgi::Inputs in;
    in.projection = projection;
    in.depth = g_scene_depth->texture;
    in.color = g_scene_color->view;
    in.color_texture = g_scene_color->texture;
    in.width = width;
    in.height = height;
    in.scale = g_scene_color->scale;
    in.z_min = z_min;
    in.z_max = z_max;
    in.frame = frame;
    if (voted) {
      in.reprojection = &vote;
      in.votes = votes;
      in.offers = offers;
    }
    in.ao_on = ao_on;  // KK's rule: with the AO on, the GI only adds light
    applied = (!AbOff("gi") && Timed(SectionTimers::kSsgi, [&] { return g_ssgi.Apply(g_device->context(), in); })) || applied;
  }
  if (applied) g_draw->TargetsChanged();
}

// The renderer's sky in a view without terrain (g_sky_late), then its fog.
// The eye's place for the sky, followed from frame to frame: `fresh`, it is kept with its speed; else it is set to
// where that speed has carried it since (for twenty seconds at the most).
void TrackSkyEye(float eye[3], bool fresh) {
  static float last[3] = {}, speed[3] = {};
  static std::chrono::steady_clock::time_point at{};
  static bool known = false;
  const auto now = std::chrono::steady_clock::now();
  const float dt = known ? std::chrono::duration<float>(now - at).count() : 0.0f;
  if (fresh) {
    if (known && dt > 1e-4f && dt < 0.5f) {
      for (int i = 0; i < 3; ++i) {
        const float v = (eye[i] - last[i]) / dt;
        speed[i] = std::abs(v) < 400.0f ? speed[i] + (v - speed[i]) * std::min(1.0f, dt * 8.0f) : 0.0f;  // (a jump: a respawn)
      }
    } else {
      speed[0] = speed[1] = speed[2] = 0.0f;
    }
    for (int i = 0; i < 3; ++i) last[i] = eye[i];
    at = now, known = true;
  } else if (known && dt < 20.0f) {
    for (int i = 0; i < 3; ++i) eye[i] = last[i] + speed[i] * dt;
  }
}

void ApplyLateSky() {
  if (!g_sky_late) return;
  g_sky_late = g_fog_dome = false;
  float m[4][4];
  if (!g_scene_color || !g_scene_depth || !g_draw || !g_scene_color->texture || !g_scene_depth->srv ||
      !g_draw->DomeCamera(m)) {
    return;
  }
  const double a[3][3] = {{m[0][0], m[0][1], m[0][2]}, {m[1][0], m[1][1], m[1][2]}, {m[3][0], m[3][1], m[3][2]}};
  const double det = a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1]) - a[0][1] * (a[1][0] * a[2][2] - a[1][2] * a[2][0]) +
                     a[0][2] * (a[1][0] * a[2][1] - a[1][1] * a[2][0]);
  if (std::abs(det) < 1e-12) return;
  Sky::Inputs in = g_last_sky_in;  // the view's size as it last was
  // The eye's place now, from the game's lit draws (a plane climbing with its nose up shows no terrain for as long
  // as it climbs: with the eye kept where the terrain last gave it, the clouds never came nearer, and jumped down
  // when the nose came down again; the user, 16 Nov 2026).
  {
    float eye[3];
    if (g_draw->WorldCamera(eye)) {
      static bool said_eye = false;
      if (!said_eye) {
        said_eye = true;
        REXLOG_INFO("[native_x_renderer] sky: a view without terrain: the eye at {:.1f} {:.1f} {:.1f} from the game's lit draws "
                    "(the terrain's last gave {:.1f} {:.1f} {:.1f})", eye[0], eye[1], eye[2], in.eye[0], in.eye[1], in.eye[2]);
      }
    }
    // Fresh when a lit draw of the world's gave it within the last two frames; else (a cockpit's view of nothing but
    // sky) the eye goes on from where it last was at the speed it last had.
    uint64_t at = 0;
    const bool fresh = g_draw->WorldCamera(eye, &at) && at + 2 >= g_device->frames_presented();
    if (fresh)
      for (int i = 0; i < 3; ++i) in.eye[i] = eye[i];
    TrackSkyEye(in.eye, fresh);
  }
  const double inv[3][3] = {
      {(a[1][1] * a[2][2] - a[1][2] * a[2][1]) / det, (a[0][2] * a[2][1] - a[0][1] * a[2][2]) / det,
       (a[0][1] * a[1][2] - a[0][2] * a[1][1]) / det},
      {(a[1][2] * a[2][0] - a[1][0] * a[2][2]) / det, (a[0][0] * a[2][2] - a[0][2] * a[2][0]) / det,
       (a[0][2] * a[1][0] - a[0][0] * a[1][2]) / det},
      {(a[1][0] * a[2][1] - a[1][1] * a[2][0]) / det, (a[0][1] * a[2][0] - a[0][0] * a[2][1]) / det,
       (a[0][0] * a[1][1] - a[0][1] * a[1][0]) / det}};
  for (int row = 0; row < 3; ++row)
    for (int col = 0; col < 3; ++col) in.inverse[row][col] = float(inv[row][col]), in.forward[row][col] = float(a[row][col]);
  NoteListener(in.eye, a);
  const WorldState world = World();
  in.seconds = world.cloud_seconds;
  in.evolve = world.cloud_evolve;
  in.weather = world.weather;
  StormInputs(world, in);  // D208
  CloudMassInputs(in);  // D232
  in.fog = world.fog;
  in.ground_fog = world.ground_fog;
  in.ground_fog_height = world.ground_fog_height, in.ground_fog_sparse = world.ground_fog_sparse;
  in.wind = world.wind;
  in.cloud_height = world.cloud_height;
  WakeInputs(in);  // D234
  in.hour = world.hour;
  in.sun_azimuth = SkyNoonAzimuth();
  in.coverage = world.cloud_cover;
  in.debug = REXCVAR_GET(native_x_renderer_sky_debug);
  RendererTime time(&g_phase.effects);
  if (SkyOn()) {
    MsaaRead(g_scene_depth);
    MsaaWrite(g_scene_color);
    in.color = g_scene_color->texture;
    in.depth_srv = g_scene_depth->srv;
    g_device->DumpStage("presky", in.color);  // NXR_STAGE_DUMP (horizon-0486)
    if (Timed(SectionTimers::kSky, [&] { in.skip_hidden_clouds = CloudSkipNow(); in.checker_clouds = CloudCheckerNow(); in.cloud_history_depth = REXCVAR_GET(native_x_renderer_cloud_history_depth); in.old_cloud_density = CloudDensityOldNow(); in.old_cloud_reach = CloudReachOldNow(); in.old_cloud_bands = CloudBandsOldNow(); in.cloud_ref = CloudRefNow(); in.cloud_full = CloudFullNow(); return g_own_sky.Apply(g_device->context(), in); })) g_draw->TargetsChanged();
  }
  static bool said = false;
  if (!said) {
    said = true;
    REXLOG_INFO("[native_x_renderer] sky: a view without terrain: the sky drawn from the sky dome's camera");
  }
  if (FogOn()) {
    g_fog_in = in;
    g_fog_ready = true;
    ApplyFog();
  }
}

// The fog over this frame's view (sky.h's Fog), once: after the game's sky dome's draws (ExecuteDraw), or, in a view
// that drew none, before the finished scene is copied (ExecuteResolve).
// D232: the clouds' mass as particles, stepped at 20 Hz (the far level: slow): the eye, the sky's weather map and its
// drift (the clouds' wind is how fast that goes), the storm.
void StepCloudMass(IDeviceContext* context) {
  SetStrikeByMass(REXCVAR_GET(native_x_renderer_cloud_particles) && g_cloud_mass.Ready() && SkyOn());
  if (!REXCVAR_GET(native_x_renderer_cloud_particles) || !g_device || !context || !SkyOn()) return;
  static bool tried = false, made = false;
  if (!tried) tried = true, made = g_cloud_mass.Initialize(g_device->device());
  if (!made) return;
  ITextureView* weather = nullptr;
  float drift[2] = {}, scale = 1.0f;
  if (!g_own_sky.CloudMap(&weather, drift, &scale) || !weather) return;
  static std::chrono::steady_clock::time_point last{};
  static double owed = 0.0;
  static float drift_was[2] = {};
  static bool have_drift = false;
  const auto now = std::chrono::steady_clock::now();
  const double frame = last.time_since_epoch().count() ? std::chrono::duration<double>(now - last).count() : 0.0;
  last = now;
  owed += frame < 0.5 ? frame : 0.0;
  constexpr double kStep = 1.0 / 20.0;
  if (owed < kStep) return;
  const double dt = std::min(owed, 0.2);
  owed = 0.0;
  CloudMass::Step step;
  step.eye[0] = g_fog_in.eye[0], step.eye[1] = g_fog_in.eye[2];
  step.dt = float(dt), step.scale = scale, step.weather = weather;
  step.drift[0] = drift[0], step.drift[1] = drift[1];
  // (The clouds' wind: the weather map is read at a place plus its drift, 6 and 3 of the clouds' units a second of the
  // clouds' clock (sky.cpp), so what it shows goes the other way. The clock: the match's, every player's the same.)
  step.wind[0] = -6.0f * scale, step.wind[1] = -3.0f * scale;
  step.seconds = g_fog_in.seconds;
  (void)drift_was, (void)have_drift;
  if (g_fog_in.storm_b[2] > 0.5f) {
    step.storm[0] = g_fog_in.storm_a[0], step.storm[1] = g_fog_in.storm_a[1];
    step.storm[2] = g_fog_in.storm_a[3], step.storm[3] = g_fog_in.storm_b[0];
    step.storm_eye = g_fog_in.storm_a[2];
  }
  g_cloud_mass.Advance(context, step);
}

// D231: the ground fog pushed about (ground_fog.h): what the game says moves through it, its blasts and shots, kept
// here until the field's next step; the field stepped at 30 Hz before the fog pass, which reads it.
struct FogPush {
  std::mutex mutex;
  std::vector<GroundFog::Pusher> movers, once;  // once: blasts and shots, for one step
  std::chrono::steady_clock::time_point movers_at{};
};
FogPush g_fog_push;
// D234: the planes' wakes through the clouds (sky.cpp wake_density). What flies fast enough to be a plane (35 to 400
// m/s): the camera itself (a plane's pilot or gunner: the local player's own plane) and the ground fog's movers (D231:
// the vehicles within 110 m of the camera; a plane's body is 2.8 m round). Each one's path is cut into pieces of 150 m
// while it is at the clouds' heights; a piece is kept 45 s, the newest 24 in all (the one still being flown among them,
// so the hole follows the plane at once).
struct WakeSegment {
  float a[3], b[3];
  double at_a, at_b;
};
struct WakeSource {
  float at[3], from[3];
  double from_t = 0.0, seen = 0.0;
  bool camera = false;
};
struct Wakes {
  std::vector<WakeSegment> done;
  std::vector<WakeSource> sources;
  float eye[3] = {};
  double eye_t = -1.0;
  bool eye_moving = false;
} g_wakes;
void WakeInputs(Sky::Inputs& in) {
  Wakes& w = g_wakes;
  in.wake_count = 0;
  const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
  constexpr double kKeep = 45.0;
  constexpr float kPiece = 150.0f;
  // The clouds' heights in the world (sky.cpp: over the sea, the layer's base at the height set, 3,200 of its
  // 1,500-unit base over it).
  float sea = 0.0f;
  if (!g_own_sky.SeaLevel(&sea)) sea = in.eye[1] - 30.0f;
  const float base = sea + std::clamp(in.cloud_height, 100.0f, 3000.0f);
  // (D293: the layer's top as the sky last drew it: its size is no longer its base's height times 3,200 / 1,500.)
  float top = (base - sea) * (1.0f + 3200.0f / 1500.0f);
  g_own_sky.CloudTop(&top);
  const float lo = base - 150.0f, hi = sea + top + 150.0f;
  auto in_band = [&](const float* p) { return p[1] > lo && p[1] < hi; };
  auto close = [&](WakeSource& s) {
    const float d = std::hypot(s.at[0] - s.from[0], s.at[1] - s.from[1], s.at[2] - s.from[2]);
    if (d > 5.0f && (in_band(s.at) || in_band(s.from))) {
      WakeSegment g;
      std::memcpy(g.a, s.from, sizeof(g.a)), std::memcpy(g.b, s.at, sizeof(g.b));
      g.at_a = s.from_t, g.at_b = s.seen;
      w.done.push_back(g);
    }
    std::memcpy(s.from, s.at, sizeof(s.from));
    s.from_t = s.seen;
  };
  struct Seen {
    float p[3];
    bool camera;
  };
  std::vector<Seen> seen;
  // (The camera's speed over a tenth of a second or more: it moves with the game's ticks, so from one frame to the next
  // it often stands still and then jumps two frames' way, run st_wake10.)
  if (w.eye_t < 0.0 || now - w.eye_t > 1.0) {
    std::memcpy(w.eye, in.eye, sizeof(w.eye)), w.eye_t = now, w.eye_moving = false;
  } else if (now - w.eye_t >= 0.1) {
    const float dist = std::hypot(in.eye[0] - w.eye[0], in.eye[1] - w.eye[1], in.eye[2] - w.eye[2]);
    const float speed = dist / float(now - w.eye_t);
    w.eye_moving = speed > 35.0f && speed < 400.0f;
    std::memcpy(w.eye, in.eye, sizeof(w.eye)), w.eye_t = now;
  }
  if (w.eye_moving) seen.push_back({{in.eye[0], in.eye[1], in.eye[2]}, true});
  // NXR_WAKE_TEST=x,y,z,dx,dy,dz,speed,after,seconds (a developer's check): a plane that is not drawn, flown in a
  // straight line from (x, y, z) along (dx, dy, dz) at speed m/s, from `after` seconds after the first wakes were
  // asked for, for `seconds`; taken as a mover is (not the camera), so its wake is seen from wherever the camera is.
  {
    static const std::array<float, 9> test = [] {
      std::array<float, 9> q{};
      const char* v = std::getenv("NXR_WAKE_TEST");
      if (!v || std::sscanf(v, "%f,%f,%f,%f,%f,%f,%f,%f,%f", &q[0], &q[1], &q[2], &q[3], &q[4], &q[5], &q[6], &q[7], &q[8]) != 9)
        q[6] = 0.0f;
      return q;
    }();
    static const double test_from = now;
    const double t = now - test_from - test[7];
    if (test[6] > 0.0f && t >= 0.0 && t <= test[8]) {
      const float len = std::max(std::hypot(test[3], test[4], test[5]), 1e-3f);
      const float d = test[6] * float(t) / len;
      seen.push_back({{test[0] + test[3] * d, test[1] + test[4] * d, test[2] + test[5] * d}, false});
    }
  }
  {
    std::lock_guard lock(g_fog_push.mutex);
    if (std::chrono::steady_clock::now() - g_fog_push.movers_at < std::chrono::milliseconds(500))
      for (const GroundFog::Pusher& p : g_fog_push.movers) {
        const float v = std::hypot(p.velocity[0], p.velocity[1], p.velocity[2]);
        if (p.kind != 0 || p.radius < 2.0f || v < 35.0f || v > 400.0f) continue;
        // (Not the camera's own plane again.)
        if (std::hypot(p.position[0] - in.eye[0], p.position[1] - in.eye[1], p.position[2] - in.eye[2]) < 25.0f) continue;
        seen.push_back({{p.position[0], p.position[1], p.position[2]}, false});
      }
  }
  for (const Seen& s : seen) {
    WakeSource* best = nullptr;
    float best_d = 0.0f;
    for (WakeSource& src : w.sources) {
      if (src.seen >= now) continue;  // (one source a thing a frame)
      const float d = std::hypot(s.p[0] - src.at[0], s.p[1] - src.at[1], s.p[2] - src.at[2]);
      const float most = 60.0f + 400.0f * float(now - src.seen);
      if ((s.camera == src.camera) && d < most && (!best || d < best_d)) best = &src, best_d = d;
    }
    if (!best) {
      WakeSource src;
      std::memcpy(src.at, s.p, sizeof(src.at)), std::memcpy(src.from, s.p, sizeof(src.from));
      src.from_t = src.seen = now, src.camera = s.camera;
      w.sources.push_back(src);
      continue;
    }
    std::memcpy(best->at, s.p, sizeof(best->at));
    best->seen = now;
    if (std::hypot(best->at[0] - best->from[0], best->at[1] - best->from[1], best->at[2] - best->from[2]) > kPiece) close(*best);
  }
  for (size_t i = 0; i < w.sources.size();) {  // gone a second: its last piece kept, the source let go
    if (now - w.sources[i].seen > 1.0) {
      close(w.sources[i]);
      w.sources.erase(w.sources.begin() + i);
    } else {
      ++i;
    }
  }
  w.done.erase(std::remove_if(w.done.begin(), w.done.end(), [&](const WakeSegment& g) { return now - g.at_b > kKeep; }),
               w.done.end());
  // The pieces still being flown first, then the newest done ones.
  int n = 0;
  auto put = [&](const float* a, double at_a, const float* b, double at_b) {
    if (n >= Sky::Inputs::kWakeSegments) return;
    float* o = in.wake[n++];
    o[0] = a[0], o[1] = a[1], o[2] = a[2], o[3] = float(now - at_a);
    o[4] = b[0], o[5] = b[1], o[6] = b[2], o[7] = float(now - at_b);
  };
  for (const WakeSource& s : w.sources)
    if ((in_band(s.at) || in_band(s.from)) && std::hypot(s.at[0] - s.from[0], s.at[1] - s.from[1], s.at[2] - s.from[2]) > 1.0f)
      put(s.from, s.from_t, s.at, s.seen);
  for (auto it = w.done.rbegin(); it != w.done.rend(); ++it) put(it->a, it->at_a, it->b, it->at_b);
  in.wake_count = n;
  static double said = 0.0;
  if (n > 0 && now - said > 10.0) {
    said = now;
    REXLOG_INFO("[native_x_renderer] wakes (D234): {} pieces in the clouds from {} planes, the newest at {:.0f} {:.0f} {:.0f}",
                n, w.sources.size(), in.wake[0][4], in.wake[0][5], in.wake[0][6]);
  }
}
GroundFog g_ground_fog;
void StepGroundFog(IDeviceContext* context) {
  g_fog_in.ground = nullptr, g_fog_in.ground_amount = nullptr, g_fog_in.ground_size = 0.0f;
  g_fog_in.terrain = nullptr, g_fog_in.terrain_size = 0.0f;
  float terrain_decode = 0.0f;
  if (g_fog_terrain.valid && g_fog_terrain.height) {
    // (How the heightmap's texels are read: terrain.cpp's rule.)
    const TEXTURE_FORMAT f = g_fog_terrain.height->GetDesc().Format;
    terrain_decode = !g_fog_terrain.height_unorm ? 0.0f : f == TEX_FORMAT_R16_FLOAT ? 1.0f : f == TEX_FORMAT_R16_SNORM ? 2.0f : 0.0f;
    g_fog_in.terrain = g_fog_terrain.height;
    std::memcpy(g_fog_in.terrain_scale, g_fog_terrain.scale, sizeof(g_fog_in.terrain_scale));
    std::memcpy(g_fog_in.terrain_offset, g_fog_terrain.offset, sizeof(g_fog_in.terrain_offset));
    std::memcpy(g_fog_in.terrain_uv, g_fog_terrain.uv, sizeof(g_fog_in.terrain_uv));
    g_fog_in.terrain_size = float(g_fog_terrain.height_size), g_fog_in.terrain_decode = terrain_decode;
  }
  if (!REXCVAR_GET(native_x_renderer_fog_push) || !g_device || !context) return;
  // (Only while there is a ground fog: the fog pass's sheet reads it. D503: or the wind fog, made from the same fluid
  // by the fog pass, while the weather has a term for it: rain or snow falling, or a wind.)
  const bool ground_on = g_fog_in.ground_fog > 0.001f;
  float real_wind[3] = {};
  const bool wind_fog_on = REXCVAR_GET(native_x_renderer_wind_fog) && g_own_sky.WindNow(real_wind) &&
                           (g_fog_in.weather > 0.01f || g_fog_in.wind > 0.01f);
  static double wind_fog_shift[2] = {};
  g_fog_in.wind_fog_shift[0] = float(wind_fog_shift[0]), g_fog_in.wind_fog_shift[1] = float(wind_fog_shift[1]);
  if (!ground_on && !wind_fog_on) return;
  static bool tried = false, made = false;
  if (!tried) tried = true, made = g_ground_fog.Initialize(g_device->device());
  static bool said_terrain = false;
  if (!said_terrain && g_fog_in.terrain) {
    said_terrain = true;
    REXLOG_INFO("[native_x_renderer] ground fog: the terrain's heightmap {} texels (read as {}), scale {:.3f} {:.3f} {:.3f}, "
                "offset {:.1f} {:.1f} {:.1f}, uv {:.6f} {:.6f} {:.4f} {:.4f}", g_fog_in.terrain_size, terrain_decode,
                g_fog_in.terrain_scale[0], g_fog_in.terrain_scale[1], g_fog_in.terrain_scale[2], g_fog_in.terrain_offset[0],
                g_fog_in.terrain_offset[1], g_fog_in.terrain_offset[2], g_fog_in.terrain_uv[0], g_fog_in.terrain_uv[1],
                g_fog_in.terrain_uv[2], g_fog_in.terrain_uv[3]);
  }
  if (!made) return;
  static const bool test = [] {  // NXR_GROUND_FOG_TEST=1 (a developer's): something circling the eye, a blast, a shot
    const char* v = std::getenv("NXR_GROUND_FOG_TEST");
    return v && *v == '1';
  }();
  static std::chrono::steady_clock::time_point last{};
  static double owed = 0.0, clock = 0.0;
  const auto now = std::chrono::steady_clock::now();
  const double frame = last.time_since_epoch().count() ? std::chrono::duration<double>(now - last).count() : 0.0;
  last = now;
  owed += frame < 0.5 ? frame : 0.0;
  constexpr double kStep = 1.0 / 60.0;  // (60 Hz: the user, 21 Nov 2026)
  auto smooth = [](float a, float b, float x) {
    const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
  };
  // D267, third step: the level's rooms (D222's boxes, by day too) nearest the eye, on the ground: they stand in the fog,
  // and no fog lies inside them. (A destroyed house's room is still one: what is left of its walls stands.)
  std::vector<GroundFog::Room> rooms;
  {
    struct Near {
      float d2;
      GroundFog::Room room;
    };
    std::vector<Near> close_by;
    for (const NightRoom& r : g_night_rooms_render) {
      const float dx = r.centre[0] - g_fog_in.eye[0], dz = r.centre[2] - g_fog_in.eye[2];
      const float reach = GroundFog::kSize * 0.75f + std::max(r.half[0], r.half[2]);
      if (dx * dx + dz * dz > reach * reach) continue;
      // Its x axis in the world is its to_local's first row (a turn about the vertical).
      const float ax = r.to_local[0][0], az = r.to_local[0][2], al = std::hypot(ax, az);
      if (al < 1e-3f) continue;
      Near e;
      e.d2 = dx * dx + dz * dz;
      e.room.centre[0] = r.centre[0], e.room.centre[1] = r.centre[2];
      e.room.axis[0] = ax / al, e.room.axis[1] = az / al;
      e.room.half[0] = r.half[0], e.room.half[1] = r.half[2];
      close_by.push_back(e);
    }
    std::sort(close_by.begin(), close_by.end(), [](const Near& a, const Near& b) { return a.d2 < b.d2; });
    for (const Near& e : close_by)
      if (rooms.size() < size_t(GroundFog::kMaxRooms)) rooms.push_back(e.room);
    static auto said = std::chrono::steady_clock::time_point{};
    if (now - said > std::chrono::seconds(60)) {  // (for the log: the rooms near, and how far the eye is inside the nearest)
      said = now;
      float inside = -1e9f;
      for (const GroundFog::Room& r : rooms) {
        const float dx = g_fog_in.eye[0] - r.centre[0], dz = g_fog_in.eye[2] - r.centre[1];
        const float a = dx * r.axis[0] + dz * r.axis[1], c = -dx * r.axis[1] + dz * r.axis[0];
        inside = std::max(inside, -std::max(std::abs(a) - r.half[0], std::abs(c) - r.half[1]));
      }
      REXLOG_INFO("[native_x_renderer] ground fog (D267): {} of the level's {} rooms near; the eye at {:.1f} {:.1f} {:.1f}, "
                  "{:.1f} m inside the nearest's footprint (under 0: outside)", rooms.size(), g_night_rooms_render.size(),
                  g_fog_in.eye[0], g_fog_in.eye[1], g_fog_in.eye[2], rooms.empty() ? 0.0f : inside);
    }
  }
  for (int steps = 0; owed >= kStep && steps < 3; ++steps) {
    owed -= kStep, clock += kStep;
    GroundFog::Step step;
    step.rooms = rooms.data(), step.room_count = int(rooms.size());
    std::memcpy(step.eye, g_fog_in.eye, sizeof(step.eye));
    // (The gusts and the rain's dimples by the match's clock, every player's the same.)
    step.dt = float(kStep), step.seconds = g_fog_in.seconds;
    if (steps == 0) {  // what stands in the fog, from this frame's view (once a frame)
      step.depth = g_fog_in.depth_srv;
      std::memcpy(step.to_ndc, g_fog_in.to_ndc, sizeof(step.to_ndc));
      std::memcpy(step.inverse, g_fog_in.inverse, sizeof(step.inverse));
      step.depth_near = g_fog_in.depth_near, step.width = g_fog_in.width, step.height = g_fog_in.height;
      step.terrain = g_fog_in.terrain;
      std::memcpy(step.terrain_scale, g_fog_in.terrain_scale, sizeof(step.terrain_scale));
      std::memcpy(step.terrain_offset, g_fog_in.terrain_offset, sizeof(step.terrain_offset));
      std::memcpy(step.terrain_uv, g_fog_in.terrain_uv, sizeof(step.terrain_uv));
      step.terrain_size = g_fog_in.terrain_size, step.terrain_decode = terrain_decode;
      float sea = 0.0f;
      if (g_own_sky.SeaLevel(&sea)) step.sea_floor = sea;
    }
    const float mist = smooth(0.45f, 1.0f, g_fog_in.weather), gale = smooth(0.75f, 1.0f, g_fog_in.weather);
    // The wind: the way the surface fog's billows drifted before they were carried by the air (sky.cpp: the clouds'
    // clock drifts 6 and 3 m a second, 0.05 of it for the surface fog, read that far on, so it moves the other way),
    // four times that in a gale (D267, third step: the wind is now in the air's motion, and carries the billows).
    const float carried = 0.05f + 0.15f * gale;
    step.wind[0] = -6.0f * carried, step.wind[1] = -3.0f * carried;
    // D503: with no ground fog the fluid is the wind fog's alone: carried by the real wind (the original's offset grows
    // at a rate not measured; the wind itself settles it). With a ground fog its wind stays the ground fog's, and the
    // wind fog's billows take the rest of the real wind's drift by themselves (wind_fog_shift).
    if (!ground_on) step.wind[0] = real_wind[0], step.wind[1] = real_wind[2];
    if (wind_fog_on) {
      double* shift = wind_fog_shift;
      const double dx = (real_wind[0] - step.wind[0]) * kStep, dz = (real_wind[2] - step.wind[1]) * kStep;
      // (In the billows' turned frame, fog_ps.glsl's kTurnB, wrapped at their 8.75 m tile.)
      shift[0] = std::fmod(shift[0] + 0.8 * dx - 0.6 * dz, 8.75), shift[1] = std::fmod(shift[1] + 0.6 * dx + 0.8 * dz, 8.75);
      g_fog_in.wind_fog_shift[0] = float(shift[0]), g_fog_in.wind_fog_shift[1] = float(shift[1]);
    }
    step.gust = 0.2f + 1.2f * std::clamp(g_fog_in.wind, 0.0f, 1.0f);
    step.rain = mist;
    // (The sheet lies on the ground wherever that is, which is not known here: nothing is left out by its height.)
    step.layer_known = false;
    std::vector<GroundFog::Pusher> pushers;
    {
      std::lock_guard lock(g_fog_push.mutex);
      if (now - g_fog_push.movers_at < std::chrono::milliseconds(500)) {
        // (Each carried on from where the game's last tick left it, along its motion: the game says where they are
        // once a tick, the fog steps more often.)
        pushers = g_fog_push.movers;
        const float since = std::min(std::chrono::duration<float>(now - g_fog_push.movers_at).count(), 0.1f);
        for (GroundFog::Pusher& p : pushers)
          for (int c = 0; c < 3; ++c) p.position[c] += p.velocity[c] * since;
      }
      pushers.insert(pushers.end(), g_fog_push.once.begin(), g_fog_push.once.end());
      g_fog_push.once.clear();
    }
    if (test) {
      const float a = float(clock * 0.7);
      GroundFog::Pusher mover;
      mover.position[0] = step.eye[0] + 12.0f * std::cos(a), mover.position[1] = step.eye[1];
      mover.position[2] = step.eye[2] + 12.0f * std::sin(a);
      mover.velocity[0] = -8.4f * std::sin(a), mover.velocity[2] = 8.4f * std::cos(a);
      mover.radius = 1.8f;
      pushers.push_back(mover);
      const int tick = int(clock * 30.0 + 0.5);
      if (tick % 150 == 0) {
        GroundFog::Pusher blast;
        blast.kind = 1, blast.radius = 7.0f, blast.strength = 14.0f;
        blast.position[0] = step.eye[0] + 18.0f, blast.position[1] = step.eye[1], blast.position[2] = step.eye[2] + 6.0f;
        pushers.push_back(blast);
      }
      if (tick % 60 == 30) {
        GroundFog::Pusher shot;
        shot.kind = 2, shot.radius = 0.8f, shot.strength = 5.0f;
        shot.position[0] = step.eye[0] - 2.0f, shot.position[1] = step.eye[1], shot.position[2] = step.eye[2] + 3.0f;
        shot.velocity[0] = step.eye[0] - 30.0f, shot.velocity[1] = step.eye[1], shot.velocity[2] = step.eye[2] + 40.0f;
        pushers.push_back(shot);
      }
    }
    // (The nearest first when there are too many.)
    if (pushers.size() > size_t(GroundFog::kMaxPushers)) {
      auto away = [&](const GroundFog::Pusher& p) {
        const float dx = p.position[0] - step.eye[0], dz = p.position[2] - step.eye[2];
        return dx * dx + dz * dz;
      };
      std::sort(pushers.begin(), pushers.end(), [&](const auto& l, const auto& r) { return away(l) < away(r); });
      pushers.resize(GroundFog::kMaxPushers);
    }
    g_ground_fog.Advance(context, step, pushers.data(), int(pushers.size()));
  }
  if (owed > kStep) owed = 0.0;  // (a slow frame: not made up for)
  if (g_ground_fog.View()) {
    g_fog_in.ground = g_ground_fog.View();
    g_fog_in.ground_amount = g_ground_fog.AmountView();
    const GroundFog::Flow& f = g_ground_fog.flow();
    const float flow[9] = {f.age[0], f.age[1], f.weight0, f.shift[0][0], f.shift[0][1], f.shift[1][0], f.shift[1][1], f.wind[0], f.wind[1]};
    std::memcpy(g_fog_in.ground_flow, flow, sizeof(flow));
    // NXR_GROUND_FOG_FLOWMAP=0 (a developer's): the billows read once each, drifting, as before the carried layers;
    // BF_GROUND_FOG_FLOW_AB=1 (tests): with them and without by turns, 600 frames each.
    static const bool flow_off = [] {
      const char* v = std::getenv("NXR_GROUND_FOG_FLOWMAP");
      return v && *v == '0';
    }();
    static const bool flow_ab = [] {
      const char* v = std::getenv("BF_GROUND_FOG_FLOW_AB");
      return v && *v == '1';
    }();
    g_fog_in.ground_flow[9] = flow_off || (flow_ab && AbPhase() == 1) ? 0.0f : 1.0f;
    g_fog_in.ground_origin[0] = g_ground_fog.origin()[0], g_fog_in.ground_origin[1] = g_ground_fog.origin()[1];
    g_fog_in.ground_size = GroundFog::kSize;
  }
}
// The parity plan's strikes: each strike's heading latched when it is first seen (keyed by its start), so it stays where
// it struck as the camera turns; its place on the cloud base. (sky.cpp's flash reads it too: ParityStrikePlace.)
struct ParityPlace {
  double start = -1.0;
  float xyz[3] = {};
};
ParityPlace g_parity_places[4];
std::mutex g_parity_places_mutex;
// D440: the eye, its heading and the clouds' base the weather's particles last saw (under g_parity_places_mutex), so
// the sky's flash and the thunder can place a strike before its bolt is drawn.
struct ParityView {
  bool known = false;
  float eye[3] = {}, forward[3] = {}, base = 0.0f;
} g_parity_view;

bool ParityStrikePlace(double start, float out[3]) {
  std::lock_guard lock(g_parity_places_mutex);
  for (const ParityPlace& p : g_parity_places)
    if (p.start == start) {
      std::copy(p.xyz, p.xyz + 3, out);
      return true;
    }
  return false;
}

// The thunder value of the measured strikes (0 to 10) from the world's: the storm's strength (lightning.rs's
// storm_strength: 0.6 to 0.95 of the weather) times 10.
float ParityThunder(const WorldState& w) { return ParityThunderFor(std::max(w.storm, w.weather)); }

// D439: the clouds' base in the world, as the sky draws it (its height over the sea); with
// native_x_renderer_bolt_cloud_base off, the cloud height's number alone, as before.
float ParityCloudBase(const WorldState& w, const float eye[3]) {
  if (!REXCVAR_GET(native_x_renderer_bolt_cloud_base)) return w.cloud_height;
  float sea = 0.0f;
  if (!g_own_sky.SeaLevel(&sea)) sea = eye[1] - 30.0f;
  return sea + std::clamp(w.cloud_height, 100.0f, 3000.0f);
}

// The latched place of a strike seen now (from the eye and its heading this frame) or as first seen.
void LatchParityPlace(const WsParityStrike& st, const float eye[3], const float forward[3], float cloud_base, float out[3]) {
  std::lock_guard lock(g_parity_places_mutex);
  for (const ParityPlace& p : g_parity_places)
    if (p.start == st.start) {
      std::copy(p.xyz, p.xyz + 3, out);
      return;
    }
  const float heading = std::atan2(forward[0], forward[2]) + st.bearing * 3.14159265f / 180.0f;
  out[0] = eye[0] + std::sin(heading) * st.distance;
  out[1] = cloud_base;
  out[2] = eye[2] + std::cos(heading) * st.distance;
  ParityPlace* oldest = &g_parity_places[0];
  for (ParityPlace& p : g_parity_places)
    if (p.start < oldest->start) oldest = &p;
  oldest->start = st.start;
  std::copy(out, out + 3, oldest->xyz);
}

// The weather's GPU particles over the finished view, before the lens: the measured lightning's bolts (one emitter a
// strike, alternating, as a new strike never cuts off the last). False when nothing was drawn.
// NXR_SNOW_COMPARE=<seconds>[,<seconds>...] (a developer's, D502's check): at those seconds the view before the weather's
// particles (the scene's copy D492 takes while it snows) and after them, read back and compared as the original's
// capture 364390 was measured (linear HDR, the luminance): the share of pixels made more than 3% brighter, those
// pixels' median, p90 and p99 brightening, and the whole frame's. Logged as "[native_x_renderer] D502 compare".
void SnowCompare(Diligent::ITextureView* before_view, double seconds) {
  using namespace Diligent;
  static const std::vector<double> at = [] {
    std::vector<double> v;
    if (const char* e = std::getenv("NXR_SNOW_COMPARE"))
      for (const char* q = e; *q;) {
        char* end = nullptr;
        const double x = std::strtod(q, &end);
        if (end == q) { ++q; continue; }
        v.push_back(x), q = end;
      }
    return v;
  }();
  static size_t next = 0;
  if (next >= at.size() || seconds < at[next] || !before_view || !g_scene_color || !g_device) return;
  ++next;
  ITexture* before = before_view->GetTexture();
  ITexture* after = g_scene_color->texture;
  const TextureDesc& d = after->GetDesc();
  if (before->GetDesc().Format != d.Format || before->GetDesc().Width != d.Width) return;
  RefCntAutoPtr<ITexture> st[2];
  for (auto& t : st) {
    TextureDesc sd;
    sd.Name = "NativeXRenderer D502 compare";
    sd.Type = RESOURCE_DIM_TEX_2D, sd.Width = d.Width, sd.Height = d.Height, sd.Format = d.Format;
    sd.Usage = USAGE_STAGING, sd.CPUAccessFlags = CPU_ACCESS_READ;
    g_device->device()->CreateTexture(sd, nullptr, &t);
    if (!t) return;
  }
  IDeviceContext* ctx = g_device->context();
  ctx->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
  CopyTextureAttribs c0(before, RESOURCE_STATE_TRANSITION_MODE_TRANSITION, st[0], RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  ctx->CopyTexture(c0);
  CopyTextureAttribs c1(after, RESOURCE_STATE_TRANSITION_MODE_TRANSITION, st[1], RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  ctx->CopyTexture(c1);
  ctx->WaitForIdle();
  MappedTextureSubresource m[2];
  ctx->MapTextureSubresource(st[0], 0, 0, MAP_READ, MAP_FLAG_NONE, nullptr, m[0]);
  ctx->MapTextureSubresource(st[1], 0, 0, MAP_READ, MAP_FLAG_NONE, nullptr, m[1]);
  auto half = [](uint16_t h) {
    const uint32_t sign = uint32_t(h >> 15) << 31, ex = (h >> 10) & 31, man = h & 1023;
    if (ex == 0) return float(man) / 1024.0f / 16384.0f;
    const uint32_t bits = ex == 31 ? (sign | 0x7F800000u | (man << 13)) : (sign | ((ex + 112) << 23) | (man << 13));
    float f;
    std::memcpy(&f, &bits, 4);
    return f;
  };
  auto small = [](uint32_t v, uint32_t mb) {
    const uint32_t ex = v >> mb, man = v & ((1u << mb) - 1);
    if (ex == 0) return float(man) / float(1u << mb) / 16384.0f;
    return std::ldexp(1.0f + float(man) / float(1u << mb), int(ex) - 15);
  };
  auto lum = [&](const uint8_t* row, uint32_t x) -> float {
    float r = 0, g = 0, b = 0;
    if (d.Format == TEX_FORMAT_RGBA16_FLOAT) {
      const uint16_t* p = reinterpret_cast<const uint16_t*>(row) + x * 4;
      r = half(p[0]), g = half(p[1]), b = half(p[2]);
    } else if (d.Format == TEX_FORMAT_R11G11B10_FLOAT) {
      uint32_t v;
      std::memcpy(&v, row + x * 4, 4);
      r = small(v & 2047u, 6), g = small((v >> 11) & 2047u, 6), b = small(v >> 22, 5);
    } else if (d.Format == TEX_FORMAT_RGBA32_FLOAT) {
      const float* p = reinterpret_cast<const float*>(row) + x * 4;
      r = p[0], g = p[1], b = p[2];
    } else {
      const uint8_t* p = row + x * 4;
      r = p[0] / 255.0f, g = p[1] / 255.0f, b = p[2] / 255.0f;
    }
    return 0.2126f * r + 0.7152f * g + 0.0722f * b;
  };
  if (m[0].pData && m[1].pData) {
    std::vector<float> up;
    double sum0 = 0.0, sum1 = 0.0;
    uint64_t all = 0, band_all[2] = {};
    std::vector<float> band_up[2];
    // (The view's own pixels: the game's view within the target.)
    const uint32_t w = std::min<uint32_t>(d.Width, g_fog_in.width ? g_fog_in.width : d.Width);
    const uint32_t h = std::min<uint32_t>(d.Height, g_fog_in.height ? g_fog_in.height : d.Height);
    for (uint32_t y = 0; y < h; ++y) {
      const uint8_t* r0 = static_cast<const uint8_t*>(m[0].pData) + uint64_t(m[0].Stride) * y;
      const uint8_t* r1 = static_cast<const uint8_t*>(m[1].pData) + uint64_t(m[1].Stride) * y;
      for (uint32_t x = 0; x < w; ++x) {
        const float a = lum(r0, x), b = lum(r1, x);
        if (!std::isfinite(a) || !std::isfinite(b)) continue;
        sum0 += a, sum1 += b, ++all;
        if (a > 1e-5f && b > a * 1.03f) up.push_back(b / a - 1.0f);
        const int band = y < h / 3 ? 0 : y >= h - h / 3 ? 1 : -1;
        if (band >= 0) {
          ++band_all[band];
          if (a > 1e-5f && b > a * 1.03f) band_up[band].push_back(b / a - 1.0f);
        }
      }
    }
    // D538's check: the view's top third (the sky, in its views) and bottom third (the ground) apart.
    for (int k = 0; k < 2; ++k) {
      std::vector<float>& u = band_up[k];
      std::sort(u.begin(), u.end());
      auto q = [&](double f) { return u.empty() ? 0.0 : 100.0 * double(u[size_t(f * double(u.size() - 1))]); };
      REXLOG_INFO("[native_x_renderer] D538 compare at {:.1f} s, the view's {} third: {:.2f}% of pixels brighter by over "
                  "3%, those median +{:.1f}% p90 +{:.1f}%", seconds, k == 0 ? "top" : "bottom",
                  band_all[k] ? 100.0 * double(u.size()) / double(band_all[k]) : 0.0, q(0.5), q(0.9));
    }
    std::sort(up.begin(), up.end());
    auto pct = [&](double q) { return up.empty() ? 0.0 : double(up[size_t(q * double(up.size() - 1))]); };
    REXLOG_INFO("[native_x_renderer] D502 compare at {:.1f} s ({} x {}, format {}): {:.2f}% of pixels brighter by over 3%, "
                "those median +{:.1f}% p90 +{:.1f}% p99 +{:.1f}%; the frame +{:.2f}%",
                seconds, w, h, int(d.Format), all ? 100.0 * double(up.size()) / double(all) : 0.0, 100.0 * pct(0.5),
                100.0 * pct(0.9), 100.0 * pct(0.99), sum0 > 0.0 ? 100.0 * (sum1 / sum0 - 1.0) : 0.0);
    // D511's check: each flake as the reference data's were measured (weather-spec-package.md, "per-flake screen
    // stats"): the brightened pixels' 8-connected blobs, each one's peak ratio over the scene behind, its mean over its
    // peak brightening, its area and its box's long side; and the scene's luminance under them.
    std::vector<float> L0(size_t(w) * h, 0.0f), L1(size_t(w) * h, 0.0f);
    for (uint32_t y = 0; y < h; ++y) {
      const uint8_t* r0 = static_cast<const uint8_t*>(m[0].pData) + uint64_t(m[0].Stride) * y;
      const uint8_t* r1 = static_cast<const uint8_t*>(m[1].pData) + uint64_t(m[1].Stride) * y;
      for (uint32_t x = 0; x < w; ++x) {
        const float a = lum(r0, x), b = lum(r1, x);
        L0[size_t(y) * w + x] = std::isfinite(a) ? a : 0.0f, L1[size_t(y) * w + x] = std::isfinite(b) ? b : 0.0f;
      }
    }
    auto lit = [&](size_t k) { return L0[k] > 1e-5f && L1[k] > L0[k] * 1.03f; };
    std::vector<uint8_t> seen(L0.size(), 0);
    std::vector<float> peaks, means, areas, sides, behind;
    std::vector<size_t> stack;
    uint32_t two_px = 0;
    for (size_t k0 = 0; k0 < L0.size(); ++k0) {
      if (seen[k0] || !lit(k0)) continue;
      seen[k0] = 1, stack.assign(1, k0);
      float peak = 0.0f;
      double sum = 0.0;
      uint32_t n = 0, x0 = w, x1 = 0, y0 = h, y1 = 0;
      while (!stack.empty()) {
        const size_t k = stack.back();
        stack.pop_back();
        const uint32_t x = uint32_t(k % w), y = uint32_t(k / w);
        const float r = L1[k] / L0[k] - 1.0f;
        peak = std::max(peak, r), sum += r, ++n, behind.push_back(L0[k]);
        x0 = std::min(x0, x), x1 = std::max(x1, x), y0 = std::min(y0, y), y1 = std::max(y1, y);
        for (int dy = -1; dy <= 1; ++dy)
          for (int dx = -1; dx <= 1; ++dx) {
            const int xx = int(x) + dx, yy = int(y) + dy;
            if (xx < 0 || yy < 0 || xx >= int(w) || yy >= int(h)) continue;
            const size_t q = size_t(yy) * w + size_t(xx);
            if (!seen[q] && lit(q)) seen[q] = 1, stack.push_back(q);
          }
      }
      peaks.push_back(1.0f + peak), means.push_back(peak > 0.0f ? float(sum / n) / peak : 0.0f);
      areas.push_back(float(n)), sides.push_back(float(std::max(x1 - x0, y1 - y0) + 1));
      if (n >= 2) ++two_px;
    }
    auto q = [](std::vector<float>& v, double p) {
      if (v.empty()) return 0.0;
      std::sort(v.begin(), v.end());
      return double(v[size_t(p * double(v.size() - 1))]);
    };
    // (The reference's figures at its 1440 lines scaled to this view's: areas by the lines' square, lengths by them.)
    const double to_ref = 1440.0 / double(std::max<uint32_t>(h, 1));
    REXLOG_INFO("[native_x_renderer] D511 flakes at {:.1f} s: {} blobs ({} of 2 px or more); peak x{:.2f} (p10 x{:.2f}, "
                "p90 x{:.2f}, p99 x{:.2f}); mean/peak {:.2f}; area {:.0f} px ({:.0f} at 1440 lines), long side {:.0f} px "
                "({:.0f} at 1440); the scene under them {:.3f}",
                seconds, peaks.size(), two_px, q(peaks, 0.5), q(peaks, 0.1), q(peaks, 0.9), q(peaks, 0.99), q(means, 0.5),
                q(areas, 0.5), q(areas, 0.5) * to_ref * to_ref, q(sides, 0.5), q(sides, 0.5) * to_ref, q(behind, 0.5));
    // NXR_SNOW_COMPARE_DUMP=<folder>: the view's luminance before and after the particles, as float PFM files (the
    // per-flake crop sheets).
    if (const char* dir = std::getenv("NXR_SNOW_COMPARE_DUMP"); dir && *dir) {
      for (int k = 0; k < 2; ++k) {
        const std::string path = fmt::format("{}/snow_{}_{:.0f}.pfm", dir, k ? "after" : "before", seconds);
        if (FILE* f = std::fopen(path.c_str(), "wb")) {
          std::fprintf(f, "Pf\n%u %u\n-1.0\n", w, h);
          const std::vector<float>& L = k ? L1 : L0;
          for (uint32_t y = h; y-- > 0;) std::fwrite(L.data() + size_t(y) * w, 4, w, f);  // (PFM: bottom row first)
          std::fclose(f);
        }
      }
    }
  }
  ctx->UnmapTextureSubresource(st[0], 0, 0);
  ctx->UnmapTextureSubresource(st[1], 0, 0);
}

bool ApplyWeatherParticles() {
  g_weather_drawn.store(0, std::memory_order_relaxed);
  if (!REXCVAR_GET(native_x_renderer_weather_particles) || !g_device || !g_scene_color || !g_scene_color->texture ||
      !g_scene_depth || !g_scene_depth->srv || !g_scene_depth->texture || g_weather_particles_state < 0 ||
      g_view_camera.frame != g_device->frames_presented())
    return false;
  const NightCamera& cam = g_view_camera;
  double inv[3][3];
  if (!InverseXYW(cam.wvp, inv)) return false;
  float to_ndc[4];
  if (!NightToNdc(to_ndc, 1.0f, 1.0f, cam.view_width, cam.view_height, cam.viewport, cam.ndc_scale, cam.ndc_offset) ||
      to_ndc[0] == 0.0f || to_ndc[1] == 0.0f)
    return false;
  const WorldState world = World();
  static double last_seconds = -1.0;
  const double seconds = world.cloud_seconds;
  const float dt = last_seconds < 0.0 || seconds < last_seconds ? 0.0f : float(std::min(seconds - last_seconds, 0.1));
  last_seconds = seconds;
  WeatherParticles::Inputs in;
  const double t[3] = {cam.wvp[0][3], cam.wvp[1][3], cam.wvp[3][3]};
  for (int r = 0; r < 3; ++r) in.eye[r] = float(-(inv[r][0] * t[0] + inv[r][1] * t[1] + inv[r][2] * t[2]));
  WetBakeSetEye(in.eye);  // D482
  // The view's right and up in the world: where clip x and y grow; forward: where clip w grows.
  float fwd[3];
  for (int r = 0; r < 3; ++r) in.right[r] = float(inv[r][0]), in.up[r] = float(inv[r][1]), fwd[r] = float(inv[r][2]);
  auto unit = [](float* v) {
    const float l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (l > 1e-12f) v[0] /= l, v[1] /= l, v[2] /= l;
  };
  unit(in.right), unit(in.up), unit(fwd);
  // The game's clip to the view's NDC (as the sun's rays place the sun): x = 2 u - 1, y = 1 - 2 v, the depth unused.
  const float(*m)[4] = cam.wvp;
  float rows[4][4];
  for (int c = 0; c < 4; ++c) {
    rows[0][c] = 2.0f / to_ndc[0] * m[0][c] - (2.0f * to_ndc[2] / to_ndc[0] + 1.0f) * m[3][c];
    rows[1][c] = -2.0f / to_ndc[1] * m[1][c] + (2.0f * to_ndc[3] / to_ndc[1] + 1.0f) * m[3][c];
    rows[2][c] = 0.5f * m[3][c];
    rows[3][c] = m[3][c];
  }
  for (int c = 0; c < 4; ++c)
    for (int r = 0; r < 4; ++r) in.view_proj[c * 4 + r] = rows[r][c];
  // The emitters: two bolts (points 0 and 1); D434 to D437: the weather's after them (kinds 3 to 14), while it rains,
  // snows or the surfaces are wet and their switches are on.
  // D1951 (TekRantGaming, 18 Dec 2026, a Classic match on Wake Island after the Christmas event's: "it was snowing ...
  // when I started moving my player, the rain effect, but it was snow ... We should never have any of that active
  // during classic"): the sky's weather only from a fog pass of this frame or the two before (the fog pass comes first
  // in a frame, ApplyFog). Its constants were taken however old: once the fog pass stopped (a Classic server turns the
  // sky and the weather system off) the last world's rain or snow went on falling round the eye for the whole match.
  // NXR_PARTICLES_STALE=1 (a developer's A/B): as before.
  static const bool stale_ok = [] {
    const char* v = std::getenv("NXR_PARTICLES_STALE");
    return v && *v == '1';
  }();
  static uint64_t fog_made_seen = 0, fog_made_frame = 0;
  const uint64_t frame_now = g_device->frames_presented();
  if (const uint64_t made = g_own_sky.FogConstantsMade(); made != fog_made_seen) fog_made_seen = made, fog_made_frame = frame_now;
  const bool fog_fresh = fog_made_seen > 0 && frame_now - fog_made_frame <= 2;
  {
    static int said = -1;
    if (int(fog_fresh) != said && (said >= 0 || !fog_fresh)) {
      REXLOG_INFO("[native_x_renderer] weather particles (D1951): {}", fog_fresh ? "the fog pass's weather (it runs)"
                  : stale_ok ? "no fog pass: its last weather kept (NXR_PARTICLES_STALE)"
                             : "no fog pass: no rain, snow or drips (none of the last world's)");
    }
    said = int(fog_fresh);
  }
  Sky::ParticleWorldNow sky_world;
  const bool have_world = (fog_fresh || stale_ok) && g_own_sky.ParticleWorld(sky_world);
  const bool rain_on = REXCVAR_GET(native_x_renderer_particle_rain);
  const bool splash_on = rain_on && REXCVAR_GET(native_x_renderer_particle_splashes);
  const bool drips_on = REXCVAR_GET(native_x_renderer_particle_drips);
  const bool snow_on = REXCVAR_GET(native_x_renderer_particle_snow);
  const bool sleet_on = REXCVAR_GET(native_x_renderer_particle_sleet);
  const bool weather_wanted = have_world && (rain_on || drips_on || snow_on || sleet_on) &&
                              (sky_world.rain > 0.001f || sky_world.snow > 0.001f || sky_world.wet > 0.01f);
  static int next_bolt = 0;
  static double bolt_start[2] = {-1.0, -1.0};
  constexpr int kWeatherKinds = 14;  // 3 .. 16 (D467: 15 the openings' drips; D496: 16 the stuck snow)
  WeatherParticles::Emitter emitters[2 + kWeatherKinds];
  for (int k = 0; k < 2; ++k) {
    const WsEmitter e = ws_particle_emitter(2, uint32_t(k), 1, 0.0f);
    std::memcpy(emitters[k].numbers, e.numbers, sizeof(e.numbers));
    emitters[k].slots = 64;
  }
  int count = 2;
  float rates[2 + kWeatherKinds] = {};
  static float carries[2 + kWeatherKinds] = {};
  if (weather_wanted) {
    // The gusts (AtmosphereKit runtime.md 12, measured: 0.25, 0.5) on the match's wind; its drift (13).
    const float gust = ws_particle_gust(seconds, 0.25f, 0.5f);
    const float speed = sky_world.wind_speed * gust;
    const float share = ws_particle_drift_share(speed);
    float way[2] = {sky_world.wind_way[0], sky_world.wind_way[1]};
    const float wl = std::sqrt(way[0] * way[0] + way[1] * way[1]);
    if (wl > 1e-4f) way[0] /= wl, way[1] /= wl;
    WsWeatherNow now;
    now.rain = sky_world.rain, now.snow = sky_world.snow, now.wet = sky_world.wet;
    now.wind_mps = speed;
    now.quality = float(std::clamp(REXCVAR_GET(native_x_renderer_particle_quality), 0.1, 1.5));
    for (int k = 0; k < kWeatherKinds; ++k) {
      const int kind = 3 + k;
      uint32_t slots = 64;
      WsEmitter e = ws_particle_weather_emitter(kind, now, &rates[count], &slots);
      const bool on = kind == 3    ? rain_on
                      : kind <= 7  ? splash_on
                      : kind <= 10 ? drips_on
                      : kind <= 12 ? snow_on
                      : kind == 13 ? snow_on && REXCVAR_GET(native_x_renderer_snow_blowing)  // D502
                      : kind == 14 ? sleet_on
                      : kind == 16 ? snow_on && REXCVAR_GET(native_x_renderer_snow_stuck)
                                   : drips_on && REXCVAR_GET(native_x_renderer_opening_drips);
      // (A developer's check: NXR_PT_OFF="6,7" turns those kinds off, to find which one draws a thing.)
      static const uint32_t dev_off = [] {
        uint32_t bits = 0;
        if (const char* v = std::getenv("NXR_PT_OFF"))
          for (const char* q = v; *q;) {
            char* end = nullptr;
            const long k = std::strtol(q, &end, 10);
            if (end == q) { ++q; continue; }
            if (k >= 0 && k < 32) bits |= 1u << k;
            q = end;
          }
        return bits;
      }();
      if (!on || (dev_off >> kind & 1u)) rates[count] = 0.0f, e.numbers[12][0] = 0.0f;  // (its ring kept: no other's moves)
      // D459: the crowns throw their own droplets (WeatherSphere leaves the droplets' emitter off, the crowns' look 3).
      // Off (or D454 or D446 off): the droplets' emitter on again at its rate (the crowns' times its 8 m^2 x 4.5 over
      // their radius^2), the crowns' look 2.
      static float crown_rate = 0.0f, crown_r = 1.0f;
      const bool one_event = REXCVAR_GET(native_x_renderer_splash_one_event) &&
                             REXCVAR_GET(native_x_renderer_splash_crisp) && REXCVAR_GET(native_x_renderer_splash_dense);
      // D463 off: D454's quick, more opaque splashes (crowns 0.06 to 0.12 s, droplets 0.08 to 0.12, alpha 0.4 to 0.6).
      if ((kind == 4 || kind == 5) && !REXCVAR_GET(native_x_renderer_splash_soft) && e.numbers[10][3] > 1.5f) {
        e.numbers[0][0] = kind == 4 ? 0.06f : 0.08f, e.numbers[0][1] = 0.12f;
        e.numbers[1][2] = 0.4f, e.numbers[1][3] = 0.6f;
      }
      // D465 off: D463's crisp splashes (their sizes back by WeatherSphere's SPLASH_PRESENCE, 1.25; no fuller rim).
      if ((kind == 4 || kind == 5 || kind == 7) && !REXCVAR_GET(native_x_renderer_splash_presence) &&
          e.numbers[10][3] - std::floor(e.numbers[10][3]) > 0.1f) {
        e.numbers[10][3] = std::floor(e.numbers[10][3]);
        e.numbers[1][0] /= 1.25f, e.numbers[1][1] /= 1.25f;
      }
      // D466 off: D436's eave drips (within 20 m, 12 looks, the edge's middle, 6 to 12.5% alpha, 1.5 sizes wide, not
      // sky-lit, 4000 a second; their splashes within 20 m; the streams' 25 m as they were).
      if (kind >= 8 && kind <= 10 && !REXCVAR_GET(native_x_renderer_eave_drips_seen)) {
        float(&n)[13][4] = e.numbers;
        n[11][2] = 0.0f, n[10][3] = 0.0f;
        if (kind == 8) {
          n[1][2] = 0.06f, n[1][3] = 0.125f, n[7][1] = 20.0f, n[9][2] = 1.5f;
          rates[count] *= 4000.0f / 3000.0f;
        } else if (kind == 9) {
          n[7][1] = 20.0f;
        }
      }
      // D480: the drips as the measured (runtime.md 16: 1.5 sizes wide), a little fainter: their clear water shows them.
      if ((kind == 8 || kind == 15 || kind == 10) && REXCVAR_GET(native_x_renderer_particle_clear_water) &&
          REXCVAR_GET(native_x_renderer_eave_drips_seen)) {
        float(&n)[13][4] = e.numbers;
        if (kind != 10) n[9][2] = 1.5f;
        n[1][2] *= 0.7f, n[1][3] *= 0.7f;
      }
      if (kind == 4) {
        crown_rate = rates[count], crown_r = std::max(e.numbers[7][1], 0.1f);
        if (!one_event && e.numbers[10][3] > 2.5f) e.numbers[10][3] = 2.0f;
      } else if (kind == 5 && !one_event && rates[count] <= 0.0f && on) {
        rates[count] = crown_rate * (e.numbers[7][1] * e.numbers[7][1] * 4.5f) / (crown_r * crown_r);
      }
      // D454 off (or D446 off): the crowns, droplets and puddle splashes as D446 had them (WeatherSphere's crowns 0.1
      // to 0.2 s, 3 to 12 cm grown 0.6 to 1.583 times, alpha 0.55 to 0.9; droplets 0.12 to 0.16 s, 0.75 to 1.8 cm,
      // alpha 0.25 to 0.75, up at 1.2 to 2 m/s (1.3 aside), streaks 1.5 + 2 to 4 sizes, 1.8 a landing within 20 m;
      // puddle splashes 0.15 to 0.3 s, 4 to 10 cm, alpha 0.4 to 0.7, not sky-lit; lit white by the sky, soft).
      if ((kind == 4 || kind == 5 || kind == 7) &&
          (!REXCVAR_GET(native_x_renderer_splash_crisp) || !REXCVAR_GET(native_x_renderer_splash_dense))) {
        float(&n)[13][4] = e.numbers;
        if (kind == 4) {
          n[0][0] = 0.1f, n[0][1] = 0.2f;
          n[1][0] = 0.03f, n[1][1] = 0.12f, n[1][2] = 0.55f, n[1][3] = 0.9f;
          n[5][0] = 0.6f, n[5][1] = 1.583f, n[5][2] = 0.0f, n[5][3] = 1.0f;
        } else if (kind == 5) {
          // (D454's 4.5 a landing within 8 m back to 1.8 within 20: 20^2 x 1.8 / (8^2 x 4.5) = 2.5 times the rate.)
          if (n[10][3] > 1.5f) rates[count] *= (20.0f * 20.0f * 1.8f) / (n[7][1] * n[7][1] * 4.5f);
          n[0][0] = 0.12f, n[0][1] = 0.16f;
          n[1][0] = 0.0075f, n[1][1] = 0.018f, n[1][2] = 0.25f, n[1][3] = 0.75f;
          n[2][0] = 1.2f, n[2][1] = 2.0f, n[2][2] = 1.3f;
          n[4][0] = 1.5f, n[4][1] = 2.0f, n[4][2] = 4.0f, n[4][3] = 3.0f;
          n[7][1] = 20.0f, n[9][0] = 40.0f;
        } else {
          n[0][0] = 0.15f, n[0][1] = 0.3f;
          n[1][0] = 0.04f, n[1][1] = 0.1f, n[1][2] = 0.4f, n[1][3] = 0.7f;
          n[10][3] = 0.0f;
        }
        if (n[10][3] > 1.5f) n[10][3] = 1.0f;
      }
      // D446 off: the splashes as D435 had them (600 a second within 10 m, not lit by the sky). (Their rings as now.)
      if (kind >= 4 && kind <= 7 && !REXCVAR_GET(native_x_renderer_splash_dense)) {
        const float r = e.numbers[7][1];
        rates[count] *= 600.0f / (30000.0f / (25.0f * 25.0f) * r * r * (kind <= 5 ? 4.0f : 1.0f));  // (SPLASH_SHOWN)
        e.numbers[7][1] = 10.0f, e.numbers[10][3] = 0.0f;
        if (kind == 4) e.numbers[1][2] = 0.26f, e.numbers[1][3] = 0.55f;  // (the crowns' measured alpha)
        e.numbers[10][2] = 0.0f;  // (no rings of their own)
      }
      // D488 (the owner: "The rain impact effects still look a bit too blob-like, as if all the layers (crown, splash,
      // bounce, etc) are all directly on top of each other"): D459 drew the droplets inside the crown's own quad, with
      // its centre, life and a fifth of its size, so they rose 1 to 4 cm and never left it; D454 and D465 scaled every
      // layer by 0.4 x 1.25. Now the kit's impact_splash (v1.3.0) for each layer, the droplets their own emitter.
      // (The crown stays upright on the surface, D483: the owner's choice, the kit's faces the camera.)
      static float kit_crown_rate = 0.0f, kit_crown_r = 1.0f;
      if (kind >= 4 && kind <= 7 && on && REXCVAR_GET(native_x_renderer_splash_kit) &&
          REXCVAR_GET(native_x_renderer_splash_dense)) {
        float(&n)[13][4] = e.numbers;
        if (kind == 4) {
          n[0][0] = 0.1f, n[0][1] = 0.2f;
          n[1][0] = 0.075f * 0.4f, n[1][1] = 0.075f * 1.6f, n[1][2] = n[1][3] = 0.4f;
          n[5][0] = 0.6f, n[5][1] = 1.583f, n[5][2] = 0.0f, n[5][3] = 1.0f;
          n[8][1] = 0.01f;
          n[10][3] = 2.0f;  // (crisp clear water; no droplets of its own, no D465 rim)
          kit_crown_rate = rates[count], kit_crown_r = std::max(n[7][1], 0.1f);
        } else if (kind == 5) {
          n[0][0] = 0.12f, n[0][1] = 0.16f;
          n[1][0] = 0.01275f * 0.59f, n[1][1] = 0.01275f * 1.41f, n[1][2] = n[1][3] = 0.5f;
          n[2][0] = 1.2f, n[2][1] = 2.0f, n[2][2] = 1.3f;  // (1.6 +-0.4 m/s up the normal, a 50 degree cone)
          n[3][0] = 9.81f, n[3][1] = 0.0f, n[3][3] = 10.0f;
          n[5][0] = n[5][1] = 1.0f, n[5][2] = 0.0f, n[5][3] = 0.3f;
          n[8][1] = 0.0f;
          n[10][3] = 2.0f;
          // Three a landing, within the 8 m they are drawn (past it a centimetre is under a pixel).
          const float r = n[7][1] = n[9][0] = 8.0f;
          rates[count] = kit_crown_rate * 3.0f * (r * r) / (kit_crown_r * kit_crown_r);
        } else if (kind == 6) {
          n[1][2] = n[1][3];  // (alpha 0.45 x the amount, not 0.3 to 0.45)
          n[8][1] = 0.004f;
        } else {
          rates[count] = 0.0f;
        }
      }
      // D490 (the owner, of the deck: "rain now looks like larger white streaks"): the near streaks at the measured
      // drop's width; WeatherSphere drew them 2.5 times as wide (D434), 1 cm bars near the eye. Past a few metres the
      // pixel floor keeps them a pixel wide and fades them by their share of it (draw_vs.glsl).
      if (kind == 3 && REXCVAR_GET(native_x_renderer_rain_width_measured)) e.numbers[9][2] = 1.0f;
      // D491 (the owner: "Let's try using the kit's own method to compare"): the kit's rain_fall volume and its impact
      // probes' splashes (presets/effects/rain_fall.json v1.3.0; forward_bias as its behaviours and Godot adapter
      // define it, core.behaviors.json and ak_effect.gd).
      if (REXCVAR_GET(native_x_renderer_rain_kit_volume) && on) {
        float(&n)[13][4] = e.numbers;
        const float intensity = std::clamp(sky_world.rain, 0.0f, 1.0f);
        if (kind == 3) {
          n[0][0] = 1.5f, n[0][1] = 2.5f;
          n[1][2] = n[1][3] = 0.5f;
          n[2][0] = 7.0f * 0.85f, n[2][1] = 7.0f * 1.15f;
          n[10][0] = 25.0f, n[10][1] = 15.0f, n[10][2] = -2.0f, n[10][3] = 18.0f;
          n[7][3] = 1.0f;  // (the kit's cylinder: sim_cs.glsl)
          slots = uint32_t(double(slots) * 60000.0 / 64000.0);  // (its max_particles: 30000 a second of ~2 s)
        } else if (kind == 4 || kind == 6) {
          n[7][1] = 10.0f;
          rates[count] = 600.0f * intensity;
          if (kind == 4) kit_crown_rate = rates[count], kit_crown_r = 10.0f;
        } else if (kind == 5 && REXCVAR_GET(native_x_renderer_splash_kit)) {
          const float r = n[7][1];
          rates[count] = kit_crown_rate * 3.0f * (r * r) / (kit_crown_r * kit_crown_r);
        }
      }
      // D492 (the owner: "Let's focus on getting the snow done right now", the measured numbers first): the near and far
      // snow as the captures measured them (weather-spec-package.md, SNOW and its refinements).
      // D502 (the owner: "I don't recall the massive horizontal particles blasting across the ground", and "let's
      // definitely turn off those horizontal particles blowing across the ground though"): the original runs GPU_Snow,
      // GPU_Stuck_Snow and Wind_Debris only; no ground-hugging blowing snow (captures 297513, 364390). Kind 13 is off
      // (above) unless native_x_renderer_snow_blowing, its slots too.
      if (kind == 13 && !on) slots = 64;
      if ((kind == 11 || kind == 12) && REXCVAR_GET(native_x_renderer_snow_measured)) {
        float(&n)[13][4] = e.numbers;
        const float s = std::clamp(sky_world.snow, 0.0f, 1.0f);
        // (Light snow 2 m/s at 45 degrees: 1.41 down. A blizzard: AtmosphereKit runtime.md's drift, 6.5 m/s sideways at
        // W 10, at the measured 58 to 64 degrees from vertical (61 on the mean): 3.6 down, 7.4 m/s in all, the measured
        // 7.3. D492 first had 3.0 with a 6.0 drift: 63 degrees.)
        const float fall = 1.41f + (3.6f - 1.41f) * s;
        n[2][0] = fall * 0.85f, n[2][1] = fall * 1.15f;
        n[1][0] = 0.015f, n[1][1] = 0.036f;
        n[1][2] = n[1][3] = 0.26f + (0.19f - 0.26f) * s;  // (the median at some 10 m; D492's ramp in draw_vs.glsl)
        // D502: the particle's alpha the measured ramp itself (0.108 within 2 m to 0.292 at 20-30 m: draw_vs.glsl's
        // ramp over 0.2), times Snow Sprite Alpha 0.5 (PS 76e8ac55): 0.05 near to 0.15 far before the flake's mask.
        if (REXCVAR_GET(native_x_renderer_snow_look_measured)) n[1][2] = n[1][3] = 0.5f * 0.2f;
        n[4][0] = 1.0f, n[4][1] = 1.0f, n[4][2] = 12.0f, n[4][3] = 7.0f;  // (1 + 1 to 12 sizes at 7 m/s)
        n[9][2] = 1.0f;          // (the measured width; the pixel floor beyond)
        n[10][3] = 6.5f;         // (the drift's full speed: runtime.md's snow 6.5 m/s at W 10, not the actor's 15)
        if (kind == 11) {        // (13 to 15 a cubic metre within 1 m, 10 at 1 to 2 m, 5 to 7 at 2 to 5 m)
          n[10][0] = 4.0f, n[10][1] = 4.0f, n[10][2] = 3.0f;
          slots = uint32_t(4500.0 * std::clamp(REXCVAR_GET(native_x_renderer_particle_quality), 0.1, 1.5));
        } else {                 // (about 1 a cubic metre at 5 to 10 m and on, within 25 m)
          n[10][0] = 25.0f, n[10][1] = 12.0f, n[10][2] = 5.0f;
          slots = uint32_t(42500.0 * std::clamp(REXCVAR_GET(native_x_renderer_particle_quality), 0.1, 1.5));
        }
        // D511 (the owner: "Snow still looks see-through transparent and bright"): the reference data's flakes on the
        // screen by distance in an open blizzard view (weather-spec-package.md, "per-flake screen stats": 170 within
        // 2 m, 2550 at 2-5 m, 4400 at 5-10 m, 3940 at 10-30 m, in its 120 x 71.8 degree view): as densities with the
        // ground 1.7 m under the eye, about 36 a cubic metre within 4 m, 13 to 15 at 6 to 8.4 m, 0.4 past 9.6 m to 30 m
        // (draw_vs.glsl thins each box to that by distance). The near box holds the first 9.6 m at 36 a cubic metre
        // (19.2 x 19.2 m, 6 m over the eye to 3 m under: 102000 slots with flat ground 1.7 m down), the far one 0.45 a
        // cubic metre in its 50 x 50 m, 12 m over to 5 m under (15400). The medium snow (6.5 of 10) and the blizzard
        // draw about the same count (11000 each), so the count is whole from 0.65 of the snow and less below it in
        // proportion (Light Snow, 3.5, has no measured count: a choice). Off: D492's boxes, their count the snow's.
        // D540: with D538 and native_x_renderer_snow_dense, these counts too, times its share.
        const bool dense = REXCVAR_GET(native_x_renderer_snow_dense) && REXCVAR_GET(native_x_renderer_snow_one_look);
        if ((REXCVAR_GET(native_x_renderer_snow_count_measured) || dense) && REXCVAR_GET(native_x_renderer_snow_look_measured)) {
          const double q = std::clamp(REXCVAR_GET(native_x_renderer_particle_quality), 0.1, 1.5);
          if (kind == 11) n[10][0] = 9.6f, n[10][1] = 6.0f, n[10][2] = 3.0f, slots = uint32_t(102000.0 * q);
          else n[10][0] = 25.0f, n[10][1] = 12.0f, n[10][2] = 5.0f, slots = uint32_t(15400.0 * q);
          if (n[12][0] > 0.0f) n[12][0] = std::clamp(s / 0.65f, 0.0f, 1.0f);
          const float count_scale = float(std::clamp(REXCVAR_GET(native_x_renderer_snow_count_scale), 0.0, 1.0));
          if (dense && REXCVAR_GET(native_x_renderer_snow_to_ground)) {
            // D541: the box down to the ground under the eye (CameraGround, a few frames late), at most its own reach
            // (the near box's 9.6 m, the far's 30 m: no flake past them is drawn). Its slots for the deepest box,
            // fixed (a change of slots lays the particles out again: every flake would start over), times D540's
            // share; the share shown the box's height over the deepest's, so a cubic metre holds as many at any depth.
            const float top = n[10][1], least = n[10][2], reach = kind == 11 ? 9.6f : 30.0f;
            float ground = 0.0f, bottom = least;
            if (CameraGround(g_fog_in.eye[0], g_fog_in.eye[2], &ground))
              bottom = std::clamp(g_fog_in.eye[1] - ground + 1.0f, least, reach);
            n[10][2] = bottom;
            slots = uint32_t(double(slots) * count_scale * (top + reach) / (top + least));
            n[12][0] *= (top + bottom) / (top + reach);
          } else if (dense) {
            n[12][0] *= count_scale;
          }
        }
      }
      // NXR_RINGS_EVERYWHERE=1 (a developer's, D446, with NXR_SKY_DEFINES=RING_VIEW): every crown leaves its ring,
      // puddle or not, to see the rings grow out of the splashes on any wet ground.
      static const bool rings_everywhere = [] {
        const char* v = std::getenv("NXR_RINGS_EVERYWHERE");
        return v && *v == '1';
      }();
      if (rings_everywhere && kind == 4 && e.numbers[10][2] > 0.5f) e.numbers[10][2] = 1.0f;
      // NXR_PARTICLE_WIDTH=<x>, NXR_PARTICLE_KILL=<bits> (a developer's, D434's checks): the widths that many times;
      // what ends a bubble's drop or flake (1 the terrain, 2 cover) as given.
      static const float dev_width = [] {
        const char* v = std::getenv("NXR_PARTICLE_WIDTH");
        return v && *v ? float(std::atof(v)) : 1.0f;
      }();
      static const int dev_kill = [] {
        const char* v = std::getenv("NXR_PARTICLE_KILL");
        return v && *v ? std::atoi(v) : -1;
      }();
      if (dev_width > 0.0f) e.numbers[9][2] *= dev_width;
      if (dev_kill >= 0 && e.numbers[7][0] > 1.5f && e.numbers[7][0] < 2.5f) e.numbers[11][2] = float(dev_kill);
      std::memcpy(emitters[count].numbers, e.numbers, sizeof(e.numbers));
      emitters[count].slots = slots;
      ++count;
    }
    WeatherParticles::Inputs::World& w = in.world;
    std::memcpy(w.block, sky_world.block, sizeof(w.block));
    w.block[2][2] = sky_world.puddles ? 1.0f : 0.0f;
    w.blocker = sky_world.blocker;
    w.puddle_noise = sky_world.puddle_noise;
    if (g_fog_in.terrain && g_fog_in.terrain_size > 0.0f) {
      w.terrain = g_fog_in.terrain;
      std::memcpy(w.terr[0], g_fog_in.terrain_scale, 16), std::memcpy(w.terr[1], g_fog_in.terrain_offset, 16);
      std::memcpy(w.terr[2], g_fog_in.terrain_uv, 16);
      w.terr[3][0] = g_fog_in.terrain_size, w.terr[3][1] = g_fog_in.terrain_decode, w.terr[3][2] = 1.0f;
    }
    w.weather[0] = sky_world.rain, w.weather[1] = sky_world.snow, w.weather[2] = sky_world.wet, w.weather[3] = gust;
    w.drift[0] = way[0] * share, w.drift[1] = 0.0f, w.drift[2] = way[1] * share, w.drift[3] = speed;
    std::copy(sky_world.ambient, sky_world.ambient + 3, in.ambient);
    std::copy(sky_world.sun, sky_world.sun + 3, in.sun_color);
    // D466: the sea's height (it is not in the blocker map: what drips off the carrier's deck lands on it).
    float sea = 0.0f;
    if (g_own_sky.SeaLevel(&sea)) in.sea_level = sea;
    in.depth_hits = REXCVAR_GET(native_x_renderer_particle_depth_hits);  // D468
    in.projected_streaks = REXCVAR_GET(native_x_renderer_particle_streaks_projected);  // D469
    in.eave_lips = REXCVAR_GET(native_x_renderer_eave_lips);  // D471
    in.bolt_world = REXCVAR_GET(native_x_renderer_bolt_world);  // D472
    in.runoff_keep_out = REXCVAR_GET(native_x_renderer_runoff_keep_out);  // D475 (its mask: the fog pass's, this frame)
    in.surface_mask = g_fog_in.surface_mask;
    in.eave_edge = REXCVAR_GET(native_x_renderer_eave_edge);  // D476
    in.sprite_cells = REXCVAR_GET(native_x_renderer_sprite_cells);  // D478
    in.crown_up = REXCVAR_GET(native_x_renderer_crown_upright);  // D483
    in.clear_splashes = REXCVAR_GET(native_x_renderer_particle_clear_splashes);  // D484
    in.clear_unbent = REXCVAR_GET(native_x_renderer_particle_clear_unbent);  // D487
  }
  if (g_weather_particles_state == 0) {
    g_weather_particles_state = g_weather_particles.Load(g_device->device(), 1u << 18, 1u << 12) ? 1 : -1;
    if (g_weather_particles_state != 1) return false;
  }
  g_weather_particles.SetEmitters(emitters, count);
  {
    // (The slots asked for in all, said when it changes: D511's boxes against the ring's 262144.)
    static uint64_t said = 0;
    uint64_t all = 0;
    for (int k = 0; k < count; ++k) all += emitters[k].slots;
    if (all != said) {
      said = all;
      REXLOG_INFO("[native_x_renderer] weather particles: {} slots asked for (the near snow {}, the far {})", all,
                  count > 10 ? emitters[10].slots : 0u, count > 11 ? emitters[11].slots : 0u);
    }
  }
  for (int k = 2; k < count; ++k) in.spawn[k] = ws_spawn_count(rates[k], dt, &carries[k]);
  bool any = false;
  {
    std::lock_guard lock(g_parity_places_mutex);
    g_parity_view.known = true, g_parity_view.base = ParityCloudBase(world, in.eye);
    std::copy(in.eye, in.eye + 3, g_parity_view.eye), std::copy(fwd, fwd + 3, g_parity_view.forward);
  }
  // D1201: no bolts at Reduce flashing lights' Minimal (the sky's flash is still there, dimmed and slowed).
  if (REXCVAR_GET(native_x_renderer_parity_lightning) && REXCVAR_GET(native_x_renderer_lightning) && FlashLevel() < 2) {
    WsParityStrike strikes[2];
    uint32_t n = ws_parity_strikes(seconds, ParityThunder(world), strikes);
    // NXR_PARITY_BOLT=<m>,<degrees> (a developer's check, D439): a strike every 1.2 s, that far, straight ahead, its bolt
    // leaning that many degrees across the view (0: straight down), in place of the measured ones.
    // D472: a third number, a heading in degrees (0 +z, 90 +x), holds the strikes there in the world, so the view can
    // turn while the bolt stays.
    static const std::array<float, 3> dev_bolt = [] {
      std::array<float, 3> v{0.0f, 0.0f, -999.0f};
      if (const char* e = std::getenv("NXR_PARITY_BOLT"); e && *e) std::sscanf(e, "%f,%f,%f", &v[0], &v[1], &v[2]);
      return v;
    }();
    const float dev_h = dev_bolt[2] * 3.14159265f / 180.0f;
    const float dev_way[3] = {dev_bolt[2] > -998.0f ? std::sin(dev_h) : fwd[0], 0.0f,
                              dev_bolt[2] > -998.0f ? std::cos(dev_h) : fwd[2]};
    if (dev_bolt[0] > 0.0f) {
      WsParityStrike st{};
      st.start = std::floor(seconds / 1.2) * 1.2, st.flash_length = 2.0f, st.distance = dev_bolt[0];
      const float lean = dev_bolt[1] * 3.14159265f / 180.0f, side_x = dev_way[2], side_z = -dev_way[0];
      const float sl = std::max(std::sqrt(side_x * side_x + side_z * side_z), 1e-4f);
      st.down[0] = std::sin(lean) * side_x / sl, st.down[1] = -std::cos(lean), st.down[2] = std::sin(lean) * side_z / sl;
      st.seed = uint32_t(st.start * 10.0), st.light_at_distance = 1.0f, st.thunder_volume = 1.0f;
      strikes[0] = st, n = 1;
    }
    float points[2][8] = {};
    for (uint32_t i = n; i-- > 0;) {
      const WsParityStrike& st = strikes[i];
      if (st.start == bolt_start[0] || st.start == bolt_start[1]) continue;
      if (dev_bolt[0] <= 0.0f && !LightningKept(st.start)) continue;  // (D457: none in snow)
      if (seconds - st.start > 0.25) continue;  // (one seen late, as on joining: its bolt is gone)
      const int k = next_bolt;
      next_bolt ^= 1;
      bolt_start[k] = st.start;
      float place[3];
      LatchParityPlace(st, in.eye, dev_bolt[0] > 0.0f ? dev_way : fwd, ParityCloudBase(world, in.eye), place);
      float point[8] = {place[0], place[1], place[2], -1e30f, st.down[0], st.down[1], st.down[2], 0.0f};
      std::memcpy(points[k], point, sizeof(point));
      in.spawn[k] = 1;
      any = true;
    }
    if (any) g_weather_particles.SetPoints(g_device->context(), &points[0][0], 2);
  }
  MsaaWrite(g_scene_color);
  MsaaRead(g_scene_depth);
  const TextureDesc& depth = g_scene_depth->texture->GetDesc();
  in.target = g_scene_color->texture->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET);
  in.width = g_scene_color->scale.HostWidth(g_profile->output_width);
  in.height = g_scene_color->scale.HostHeight(g_profile->output_height);
  in.depth = g_scene_depth->srv;
  // D489: the world's depth before the first person weapon's draws cleared the view's (D162's copy, this frame's).
  in.world_depth = nullptr;
  if (REXCVAR_GET(native_x_renderer_particle_world_depth) && g_night_world &&
      g_night_world_frame == g_device->frames_presented() &&
      g_night_world->GetDesc().Width == depth.Width && g_night_world->GetDesc().Height == depth.Height)
    in.world_depth = g_night_world->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
  in.depth_uv[0] = float(g_scene_depth->scale.HostWidth(g_profile->output_width)) / float(depth.Width);
  in.depth_uv[1] = float(g_scene_depth->scale.HostHeight(g_profile->output_height)) / float(depth.Height);
  in.seconds = seconds;
  in.dt = dt;
  in.cloud_base = ParityCloudBase(world, in.eye);
  // D480: the view's colour as it is, for the rain's, drips' and droplets' clear water to bend (only while it rains or
  // the surfaces drip: one copy of the view a frame).
  if (REXCVAR_GET(native_x_renderer_particle_clear_water) && weather_wanted && (sky_world.rain > 0.001f || sky_world.wet > 0.01f)) {
    // D487: with no bending the copy is not drawn from (with D484 every sprite that read it is clear water); only D454's
    // white splashes, when D484 is off, still read it.
    const bool unbent = REXCVAR_GET(native_x_renderer_particle_clear_unbent);
    if (!unbent || !REXCVAR_GET(native_x_renderer_particle_clear_splashes)) {
      const TextureDesc& cd = g_scene_color->texture->GetDesc();
      in.scene = g_own_sky.SceneCopyNow(g_device->context(), g_scene_color->texture);
      in.scene_uv[0] = float(in.width) / float(cd.Width), in.scene_uv[1] = float(in.height) / float(cd.Height);
    }
    in.clear_water = in.scene != nullptr || unbent;
  }
  // D492: the snow's flakes lit by the scene behind them (5.5 c^4): its copy while it snows.
  in.snow_measured = REXCVAR_GET(native_x_renderer_snow_measured);
  in.snow_look = REXCVAR_GET(native_x_renderer_snow_look_measured);  // D502
  in.snow_lit = REXCVAR_GET(native_x_renderer_snow_lit_part);  // D510
  in.snow_count = REXCVAR_GET(native_x_renderer_snow_count_measured) && in.snow_measured && in.snow_look;  // D511
  in.snow_one_look = REXCVAR_GET(native_x_renderer_snow_one_look) && in.snow_measured && in.snow_look;  // D538
  in.snow_dense = REXCVAR_GET(native_x_renderer_snow_dense) && in.snow_one_look;  // D540
  in.snow_flake_measured = REXCVAR_GET(native_x_renderer_snow_flake_measured);  // D546
  if (in.snow_dense) in.snow_count = true;
  in.under_weapon = REXCVAR_GET(native_x_renderer_particles_under_weapon) && in.world_depth;  // D506
  std::copy(sky_world.snow_fog, sky_world.snow_fog + 3, in.snow_fog);
  if (in.snow_measured && !in.scene && weather_wanted && sky_world.snow > 0.001f) {
    const TextureDesc& cd = g_scene_color->texture->GetDesc();
    in.scene = g_own_sky.SceneCopyNow(g_device->context(), g_scene_color->texture);
    in.scene_uv[0] = float(in.width) / float(cd.Width), in.scene_uv[1] = float(in.height) / float(cd.Height);
  }
  // D835: the colour before them, for the reactive mask (only while an upscaler makes one this frame).
  const bool weather_mask = g_temporal && weather_wanted && REXCVAR_GET(native_x_renderer_reactive_mask) &&
                            REXCVAR_GET(native_x_renderer_reactive_weather);
  if (weather_mask) g_upscaler.KeepBeforeWeather(g_device->context(), g_scene_color->texture);
  const bool drawn = Timed(SectionTimers::kParticles, [&] { return g_weather_particles.Apply(g_device->context(), in); });
  if (weather_mask && drawn)
    g_upscaler.MarkWeather(g_device->context(), g_scene_color->texture, float(REXCVAR_GET(native_x_renderer_reactive_scale)));
  SnowCompare(in.scene, seconds);  // D502's check (NXR_SNOW_COMPARE)
  if (drawn && count > 2) g_weather_drawn.store((rain_on ? 1 : 0) | (snow_on ? 2 : 0), std::memory_order_relaxed);
  // NXR_PARTICLES_LOG=1 (a developer's, D434): what the weather's particles were given, every 10 s.
  static const bool say = [] {
    const char* v = std::getenv("NXR_PARTICLES_LOG");
    return v && *v == '1';
  }();
  static double said_at = -1e9;
  if (say && seconds - said_at >= 10.0) {
    said_at = seconds;
    REXLOG_INFO("[native_x_renderer] weather particles: world {} rain {:.2f} snow {:.2f} wet {:.2f} wind {:.1f} m/s, "
                "blocker {} terrain {} puddles {}, ambient {:.3f} {:.3f} {:.3f} sun {:.3f} {:.3f} {:.3f}, emitters {}, drawn {}, "
                "rain slots {} snow slots {} {}, all {}; the eye at {:.1f} {:.1f} {:.1f} facing {:.2f} {:.2f} {:.2f}; "
                "the world's depth {} ({}x{}, frame {}, now {}), the view's {}x{}",
                have_world, sky_world.rain, sky_world.snow, sky_world.wet, sky_world.wind_speed, in.world.blocker != nullptr,
                in.world.terrain != nullptr, sky_world.puddles, in.ambient[0], in.ambient[1], in.ambient[2],
                in.sun_color[0], in.sun_color[1], in.sun_color[2], count, drawn, count > 2 ? emitters[2].slots : 0u,
                count > 10 ? emitters[10].slots : 0u, count > 11 ? emitters[11].slots : 0u, [&] {
                  uint32_t all = 0;
                  for (int k = 0; k < count; ++k) all += emitters[k].slots;
                  return all;
                }(), in.eye[0], in.eye[1], in.eye[2], fwd[0], fwd[1], fwd[2], in.world_depth != nullptr,
                g_night_world ? g_night_world->GetDesc().Width : 0u, g_night_world ? g_night_world->GetDesc().Height : 0u,
                g_night_world_frame, g_device->frames_presented(), depth.Width, depth.Height);
  }
  return drawn;
}

// D190: where the sea is drawn this frame, from its kept draws drawn again with the scene's depth (flat ground at its
// height is not it), into g_sea_mask (the scene colour's size: the sea's depth where it is, 0 elsewhere). Once a frame: D837's reactive mask
// makes it at the upscale resolve, the fog's reflection reuses it. False when no sea draw was kept or drawn.
uint64_t g_sea_mask_frame = ~0ull;
bool g_sea_mask_drawn = false;
bool MakeSeaMask() {
  const uint64_t frame = g_device->frames_presented();
  if (g_sea_mask_frame == frame) return g_sea_mask_drawn;
  g_sea_mask_frame = frame;
  g_sea_mask_drawn = false;
  if (!g_draw || g_draw->sea_draw_count() == 0 || !g_scene_color || !g_scene_color->texture || !g_scene_depth ||
      !g_scene_depth->view)
    return false;
  const TextureDesc& cd = g_scene_color->texture->GetDesc();
  if (!g_sea_mask || g_sea_mask->GetDesc().Width != cd.Width || g_sea_mask->GetDesc().Height != cd.Height) {
    g_sea_mask.Release();
    TextureDesc m;
    m.Name = "NativeXRenderer sea mask";
    m.Type = RESOURCE_DIM_TEX_2D;
    m.Width = cd.Width, m.Height = cd.Height;
    m.Format = TEX_FORMAT_R32_FLOAT;
    m.BindFlags = BIND_SHADER_RESOURCE | BIND_RENDER_TARGET;
    g_device->device()->CreateTexture(m, nullptr, &g_sea_mask);
    if (!g_sea_mask) return false;
  }
  ITextureView* rtv = g_sea_mask->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET);
  const float zero[4] = {};
  g_device->context()->SetRenderTargets(1, &rtv, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  g_device->context()->ClearRenderTarget(rtv, zero, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  g_sea_mask_drawn = g_draw->DrawGlassMask(rtv, true, g_scene_depth->view) > 0;
  g_draw->TargetsChanged();
  g_device->context();  // (what was recorded is done before the mask is read)
  return g_sea_mask_drawn;
}

void ApplyFog() {
  if (!g_fog_ready) return;
  const bool dome = g_fog_dome;  // (D426: the fog at the sky dome's moment, the world's depth in the view)
  g_fog_ready = g_fog_dome = false;
  g_lens_due = true;
  if (!g_scene_color || !g_scene_depth || !g_draw || !g_scene_color->texture || !g_scene_depth->srv) return;
  RendererTime time(&g_phase.effects);
  MsaaRead(g_scene_depth);
  MsaaWrite(g_scene_color);
  g_fog_in.color = g_scene_color->texture;
  g_fog_in.depth_srv = g_scene_depth->srv;
  // D267, fourth step (the user, 30 Nov 2026, of the storeroom at Wake Island's airfield: the fog filled it): the world's
  // depth as the game's depth copy for its ambient occlusion had it, before the first person weapon's draws clear the
  // depth (D162's copy). Where the sky dome is not drawn (indoors) the fog waits for the frame's end, and the view's
  // depth then held only the weapon: the fog was marched through the walls (run gf10_depth). The fog pass takes the
  // nearer of the two at each pixel: the weapon where it is, the world elsewhere.
  g_fog_in.world_depth = nullptr;
  if (g_night_world && g_night_world_frame == g_device->frames_presented() && g_scene_depth->texture &&
      g_night_world->GetDesc().Width == g_scene_depth->texture->GetDesc().Width &&
      g_night_world->GetDesc().Height == g_scene_depth->texture->GetDesc().Height)
    g_fog_in.world_depth = g_night_world->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
  // The rain's cover: this frame's shadow map, if the game drew with one.
  const DrawPath::ShadowMap& shadows = g_draw->shadow_map();
  g_fog_in.cover = shadows.view && shadows.frame == g_device->frames_presented() ? shadows.view.RawPtr() : nullptr;
  std::memcpy(g_fog_in.cover_m, shadows.cascades, sizeof(g_fog_in.cover_m));
  {  // D427 (the snow's tests): how many frames had this frame's shadow map for the snow's cover and light.
    static uint64_t frames = 0, with = 0, said_at = 0;
    ++frames, with += g_fog_in.cover ? 1 : 0;
    if (ChristmasOn() && g_device->frames_presented() >= said_at + 1800) {
      said_at = g_device->frames_presented();
      REXLOG_INFO("[native_x_renderer] snow cover (D427): {} of the last {} fog passes had this frame's shadow map", with,
                  frames);
      frames = with = 0;
    }
  }
  // D190: the picture after the sea, if the sea was the last drawn (before the clouds go over it).
  if (g_draw->sea_after_due()) g_draw->TakeSeaAfter();
  // The clouds over what the view holds (planes in them, the ground under them), then the fog over all.
  g_device->DumpStage("prefog", g_fog_in.color);  // NXR_STAGE_DUMP (horizon-0486)
  const bool over = SkyOn() && !AbOff("over") && Timed(SectionTimers::kCloudsOver, [&] { return g_own_sky.CloudsOver(g_device->context(), g_fog_in); });
  // D252: the planar reflection, the world's draws of this frame drawn again mirrored in the sea, before the fog's
  // pass reads it.
  g_own_sky.planar = nullptr;
  g_own_sky.planar_depth = nullptr;
  // (Only with the sea in view: inland, where the game drew none of its sea this frame, nothing is drawn again.)
  if (SeaReflection() && g_draw->planar_draw_count() > 0 && !g_draw->sea_seen()) {
    g_draw->DrawPlanar(nullptr, nullptr, 0.0f, 0, nullptr);  // (the kept draws let go)
  } else if (SeaReflection() && g_draw->planar_draw_count() > 0) {
    const TextureDesc& cd = g_scene_color->texture->GetDesc();
    float sea = 0.0f;
    const float planar_scale = float(std::clamp(REXCVAR_GET(native_x_renderer_planar_scale), 0.25, 1.0));
    const uint32_t pw = std::max(1u, uint32_t(std::lround(float(cd.Width) * planar_scale)));
    const uint32_t ph = std::max(1u, uint32_t(std::lround(float(cd.Height) * planar_scale)));
    if (!g_planar_color || g_planar_color->GetDesc().Width != pw || g_planar_color->GetDesc().Height != ph) {
      g_planar_color.Release();
      g_planar_depth.Release();
      TextureDesc t;
      t.Name = "NativeXRenderer planar reflection";
      t.Type = RESOURCE_DIM_TEX_2D;
      t.Width = pw, t.Height = ph;
      t.Format = TEX_FORMAT_RGBA16_FLOAT;
      t.BindFlags = BIND_SHADER_RESOURCE | BIND_RENDER_TARGET;
      g_device->device()->CreateTexture(t, nullptr, &g_planar_color);
      t.Name = "NativeXRenderer planar reflection depth";
      t.Format = TEX_FORMAT_D32_FLOAT;
      t.BindFlags = BIND_SHADER_RESOURCE | BIND_DEPTH_STENCIL;
      g_device->device()->CreateTexture(t, nullptr, &g_planar_depth);
    }
    if (g_planar_color && g_planar_depth && g_own_sky.SeaLevel(&sea)) {
      static const int planar_debug = [] {
        const char* v = std::getenv("NXR_PLANAR_DEBUG");
        return v && *v ? std::atoi(v) : 0;
      }();
      ITextureView* rtv = g_planar_color->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET);
      ITextureView* dsv = g_planar_depth->GetDefaultView(TEXTURE_VIEW_DEPTH_STENCIL);
      const float zero[4] = {};
      g_device->context()->SetRenderTargets(1, &rtv, dsv, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
      g_device->context()->ClearRenderTarget(rtv, zero, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
      g_device->context()->ClearDepthStencil(dsv, CLEAR_DEPTH_FLAG, 0.0f, 0, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
      if (g_draw->DrawPlanar(rtv, dsv, sea, planar_debug, &g_planar_terrain, float(pw) / float(cd.Width)) > 0) {
        g_planar_drawn_frame = g_device->frames_presented();
        g_own_sky.planar = g_planar_color->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
        g_own_sky.planar_depth = g_planar_depth->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
        g_own_sky.sea_mask_uv[0] = float(g_fog_in.width) / float(cd.Width);  // (its share, as the sea mask's)
        g_own_sky.sea_mask_uv[1] = float(g_fog_in.height) / float(cd.Height);
      }
      g_draw->TargetsChanged();
      g_device->context();  // (what was recorded is done before the fog reads it)
    } else {
      g_draw->DrawPlanar(nullptr, nullptr, 0.0f, 0, nullptr);  // (the kept draws let go)
    }
  }
  // The frames between: the last one drawn, if it is recent and of this size.
  if (!g_own_sky.planar && g_planar_mode && SeaReflection() && g_planar_color && g_planar_depth && g_draw->sea_seen() &&
      g_device->frames_presented() - g_planar_drawn_frame <= 4) {
    const TextureDesc& cd = g_scene_color->texture->GetDesc();
    g_own_sky.planar = g_planar_color->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
    g_own_sky.planar_depth = g_planar_depth->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
    g_own_sky.sea_mask_uv[0] = float(g_fog_in.width) / float(cd.Width);
    g_own_sky.sea_mask_uv[1] = float(g_fog_in.height) / float(cd.Height);
  }
  // D304: the rain's and the snow's blocker map: this frame's kept world draws drawn again from above along the rain's
  // lean round the eye (Sky::BlockerTarget places it), before the fog's pass reads it.
  // (D306: on every frame its draws are kept, a slice of them, even of none: the map is read once all its slices are in.)
  if (g_draw->blocker_keeping()) {
    ITextureView* rtv = nullptr;
    ITextureView* dsv = nullptr;
    double to_map[16];
    uint32_t size = 0;
    bool fresh = false;
    // (D668: with no terrain in this view, up at the sky, g_planar_terrain is an earlier frame's: this frame's draws
    // placed by that camera stood elsewhere on the map. Then the last map stays.)
    const bool no_camera = g_fog_in.snow_in_world && g_planar_terrain_frame != g_device->frames_presented();
    if (no_camera) g_own_sky.BlockerHold();
    if (!no_camera && g_planar_terrain.partition_count > 0 && g_own_sky.BlockerTarget(g_fog_in, &rtv, &dsv, to_map, &size, &fresh)) {
      uint32_t drawn = 0;
      Timed(SectionTimers::kBlocker, [&] {
        const float zero[4] = {};
        g_device->context()->SetRenderTargets(1, &rtv, dsv, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
        g_device->context()->ClearRenderTarget(rtv, zero, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
        if (fresh) g_device->context()->ClearDepthStencil(dsv, CLEAR_DEPTH_FLAG, 0.0f, 0, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
        drawn = g_draw->DrawBlockers(rtv, dsv, to_map, size, &g_planar_terrain);
        if (ChristmasOn() && g_fog_terrain.valid)  // D318: the blasts' cleared patches in the snow
          g_christmas.DrawCraters(g_device->device(), g_device->context(), g_fog_terrain, rtv, dsv, to_map, size);
        if (FrozenIceSet())  // D602: the ice's middle kept free of the lying snow (its drifts along the shores)
          g_ice.DrawCover(g_device->device(), g_device->context(), rtv, dsv, to_map, size);
        g_device->context();  // (what was recorded is done before the fog reads it, and inside the section)
        const uint32_t missing = g_draw->TakeBlockerMissing();  // D643
        g_own_sky.BlockerDrawn(drawn, REXCVAR_GET(native_x_renderer_snow_steady_tops) ? missing : 0, g_device->context(), &g_fog_in);
        g_draw->TargetsChanged();
        return true;
      });
    } else {
      g_draw->DrawBlockers(nullptr, nullptr, nullptr, 0, nullptr);  // (the kept draws let go)
    }
  }
  // D190: where the sea is drawn, from its draws drawn again (flat ground at its height is not it).
  g_own_sky.sea_mask = nullptr;
  g_own_sky.sea_after = nullptr;
  g_own_sky.sea_floor = nullptr;
  // (D837: made at the upscale resolve already when the reactive mask took the sea; the same mask then.)
  if (SeaReflection() && MakeSeaMask()) {
    const TextureDesc& cd = g_scene_color->texture->GetDesc();
    g_own_sky.sea_mask = g_sea_mask->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
    g_own_sky.sea_mask_uv[0] = float(g_fog_in.width) / float(cd.Width);
    g_own_sky.sea_mask_uv[1] = float(g_fog_in.height) / float(cd.Height);
    // (Pixel for pixel with the fog's own picture, or not used.)
    ITexture* after = g_draw->sea_after();
    if (after && after->GetDesc().Width == cd.Width && after->GetDesc().Height == cd.Height)
      g_own_sky.sea_after = after->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
    if (g_night_world && g_night_world_frame == g_device->frames_presented() &&
        g_night_world->GetDesc().Width == cd.Width && g_night_world->GetDesc().Height == cd.Height)
      g_own_sky.sea_floor = g_night_world->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
    static bool said_after = false;
    if (!said_after) {
      said_after = true;
      REXLOG_INFO("[native_x_renderer] sea reflection: the picture after the sea {} ({}, the scene's {}x{}); the "
                  "world's depth without it {}", g_own_sky.sea_after ? "used" : "not used", after ? "taken" : "not taken",
                  cd.Width, cd.Height, g_own_sky.sea_floor ? "used" : "not used");
    }
  }
  {
    // BF_FOG_AB=1 (tests): the rain's cover looked up the old way and the new by turns, 600 frames each.
    static const bool fog_ab = [] {
      const char* v = std::getenv("BF_FOG_AB");
      return v && *v == '1';
    }();
    g_fog_in.old_rain_order = fog_ab && AbPhase() == 1;
    // BF_FOG_REF_AB=1 (tests, D622): the fog pass by the reference shader (BF_FOG_CHECK_REF) and by this one, by turns.
    static const bool fog_ref_ab = [] {
      const char* v = std::getenv("BF_FOG_REF_AB");
      return v && *v == '1';
    }();
    g_fog_in.fog_ref = fog_ref_ab && AbPhase() == 1;
    static const bool cloud_ref_ab = [] {  // BF_CLOUD_REF_AB=1 (tests, D622): the clouds' march so too
      const char* v = std::getenv("BF_CLOUD_REF_AB");
      return v && *v == '1';
    }();
    g_fog_in.cloud_ref = cloud_ref_ab && AbPhase() == 1;
    static const bool fog_variant_ab = [] {  // BF_FOG_VARIANT_AB=1 (tests, D623): the fog pass's variants and the whole pass
      const char* v = std::getenv("BF_FOG_VARIANT_AB");
      return v && *v == '1';
    }();
    g_fog_in.fog_full = fog_variant_ab && AbPhase() == 1;
    // D637: the lying snow in its own pass. NXR_SNOW_SPLIT=0 (tests): in the pass as before; BF_SNOW_SPLIT_AB=1 (tests):
    // the split and the one pass by turns of 600 frames.
    static const int snow_split = [] {
      const char* v = std::getenv("NXR_SNOW_SPLIT");
      const char* ab = std::getenv("BF_SNOW_SPLIT_AB");
      return v && *v == '0' ? 0 : ab && *ab == '1' ? 2 : 1;
    }();
    g_fog_in.snow_split = snow_split == 1 || (snow_split == 2 && AbPhase() == 0);
    // D639 (the user, 15 Dec 2026: "Yes, take both off", for FPS): in the Christmas event the snow's far curtains (the
    // fog pass's rain shafts) are left out. NXR_XMAS_LOOK_OLD=1 keeps them; BF_XMAS_LOOK_AB=1 by turns (tests).
    g_fog_in.curtains_off = ChristmasOn() && !XmasLookOld();
    // BF_FOG_PARTS=1 (tests): by turns of 600 frames, all of the fog pass, then without its ground fog, its rain
    // shafts, the rain here (streaks, rings, splashes), the sea's reflection: what each costs.
    static const bool fog_parts = [] {
      const char* v = std::getenv("BF_FOG_PARTS");
      return v && *v == '1';
    }();
    // BF_FOG_PARTS_LIST=<bits>,<bits>,... (tests, hotfix 0.4.8.11): those turns instead (e.g. 0,8,16,32,64,128).
    static const std::vector<int> kOff = [] {
      std::vector<int> out;
      const char* v = std::getenv("BF_FOG_PARTS_LIST");
      for (std::string rest = v ? v : "0,8,16,32,64"; !rest.empty();) {
        const size_t comma = rest.find(',');
        out.push_back(std::atoi(rest.substr(0, comma).c_str()));
        rest = comma == std::string::npos ? "" : rest.substr(comma + 1);
      }
      return out;
    }();
    g_fog_in.fog_parts_off = fog_parts && !kOff.empty() ? kOff[(g_device->frames_presented() / 600) % kOff.size()] : 0;
    // NXR_FOG_OFF=<bits> (a developer's, D229): those parts off all the time (8 the ground fog, 16 the shafts, 32 the
    // rain here, 64 the sea's reflection).
    static const int fog_off = [] {
      const char* v = std::getenv("NXR_FOG_OFF");
      return v && *v ? std::atoi(v) : 0;
    }();
    g_fog_in.fog_parts_off |= fog_off;
    g_fog_in.checker_clouds = CloudCheckerNow();  // Fast clouds: the rain shafts' march halved too (ally-0486)
    g_fog_in.wet_gloss = REXCVAR_GET(native_x_renderer_wet_gloss);  // D433
    g_fog_in.particles_drawn = g_weather_drawn.load(std::memory_order_relaxed);  // D434, D437
    g_fog_in.wall_runoff = REXCVAR_GET(native_x_renderer_wall_runoff);  // D436
    g_fog_in.snow_buildup = REXCVAR_GET(native_x_renderer_snow_buildup);  // D438
    g_fog_in.rain_rings = REXCVAR_GET(native_x_renderer_rain_rings);  // D435
    g_fog_in.smooth_ground = REXCVAR_GET(native_x_renderer_smooth_ground);  // D442
    g_fog_in.soft_cover = REXCVAR_GET(native_x_renderer_soft_cover);  // D445
    // D446: the drops' own rings, with the particles' splashes and the dense splashes on.
    g_fog_in.ring_cells = g_weather_particles_state == 1 ? g_weather_particles.RingsView() : nullptr;
    g_fog_in.impact_rings = REXCVAR_GET(native_x_renderer_splash_dense) && REXCVAR_GET(native_x_renderer_particle_rain) &&
                            REXCVAR_GET(native_x_renderer_particle_splashes);
    g_fog_in.wall_beads = REXCVAR_GET(native_x_renderer_window_rain);  // D453
    g_fog_in.opening_runoff = REXCVAR_GET(native_x_renderer_opening_runoff);  // D467
    g_fog_in.runoff_keep_out = REXCVAR_GET(native_x_renderer_runoff_keep_out);  // D475
    g_fog_in.kit_only = REXCVAR_GET(native_x_renderer_kit_only);  // D479
    g_fog_in.puddle_ground_only = REXCVAR_GET(native_x_renderer_puddle_ground_only);  // D481
    g_fog_in.darken_only_cloth = REXCVAR_GET(native_x_renderer_wet_darken_only_cloth);  // D485
    g_fog_in.snow_kit_textures = REXCVAR_GET(native_x_renderer_snow_kit_textures);  // D494
    g_fog_in.snow_shelter = REXCVAR_GET(native_x_renderer_snow_shelter);  // D495
    g_fog_in.snow_shelter_soft = REXCVAR_GET(native_x_renderer_snow_shelter_soft);  // D498
    g_fog_in.snow_brighter = REXCVAR_GET(native_x_renderer_snow_brighter);  // D499
    g_fog_in.snow_even = REXCVAR_GET(native_x_renderer_snow_even);  // D500
    g_fog_in.snow_off_vehicles = REXCVAR_GET(native_x_renderer_snow_off_vehicles);  // D504
    g_fog_in.snow_deck_light = REXCVAR_GET(native_x_renderer_snow_deck_light);      // D642
    g_fog_in.snow_edges_soft = REXCVAR_GET(native_x_renderer_snow_edges_soft);      // D646
    g_fog_in.snow_open_above = REXCVAR_GET(native_x_renderer_snow_open_above);      // D647
    g_fog_in.snow_tops_soft = REXCVAR_GET(native_x_renderer_snow_tops_soft);  // D508
    g_fog_in.snow_march = REXCVAR_GET(native_x_renderer_snow_march);  // D501
    g_fog_in.wind_fog = REXCVAR_GET(native_x_renderer_wind_fog);  // D503
    g_fog_in.dust = float(std::max(REXCVAR_GET(native_x_renderer_dust), 0.0));  // D548
  }
  {  // NXR_GROUND_FOG_HEIGHT=<metres> (a developer's, D231): the ground fog's top, whatever the match says
    static const float height = [] {
      const char* v = std::getenv("NXR_GROUND_FOG_HEIGHT");
      return v && *v ? float(std::atof(v)) : 0.0f;
    }();
    if (height > 0.0f) g_fog_in.ground_fog_height = height;
  }
  {  // NXR_GROUND_FOG_SPARSE=<0 to 1> (a developer's): how sparse it is, whatever the match says
    static const float sparse = [] {
      const char* v = std::getenv("NXR_GROUND_FOG_SPARSE");
      return v && *v ? float(std::atof(v)) : -1.0f;
    }();
    if (sparse >= 0.0f) g_fog_in.ground_fog_sparse = sparse;
  }
  {  // NXR_GROUND_FOG_REACH=<metres> (a developer's, D267): how high over the sea it lies (14 m); Wake's airfield: 18.5
    static const float reach = [] {
      const char* v = std::getenv("NXR_GROUND_FOG_REACH");
      return v && *v ? float(std::atof(v)) : 0.0f;
    }();
    if (reach > 0.0f) g_fog_in.ground_fog_reach = reach;
  }
  StepGroundFog(g_device->context());  // D231
  {
    // D222: the buildings' rooms, as bright as the cycle is dark (none by day) and as the player's setting says.
    // BF_NIGHT_ROOMS_AB=1 (tests): with them and without by turns, 600 frames each.
    static const bool rooms_ab = [] {
      const char* v = std::getenv("BF_NIGHT_ROOMS_AB");
      return v && *v == '1';
    }();
    const float amount = float(std::clamp(REXCVAR_GET(native_x_renderer_night_rooms), 0.0, 2.0)) *
                         g_cycle_dark.load(std::memory_order_relaxed);
    g_fog_in.room_amount = rooms_ab && AbPhase() == 1 ? 0.0f : amount;
    g_fog_in.room_debug = REXCVAR_GET(native_x_renderer_night_rooms_debug);
    g_night_rooms_frame.clear();
    uint32_t down = 0;
    if (g_fog_in.room_amount > 0.001f) {
      // A room whose building has a standing part is lit unless that part has been missing from its place for
      // kRoomMissing frames while its place was in view: the game culls a part out of view, so a roof above the top of
      // the picture says nothing, while a destroyed house's roof is never drawn again. Its light comes and goes over
      // half a second, not at once. (24 Nov 2026: no more "or while the eye is in it": walking in and out of a ruin's
      // door switched its light on and off, which TekRantGaming saw as flicker when moving. And TekRantGaming, the same
      // day: "when the building is damaged so that a section of the wall then becomes missing. If I'm walking outside,
      // I can see flickering between the indoor lighting and outdoor lighting": the lights went off 600 frames after
      // the roof went out of view, as it does walking beside a wall, and the inside showed through the hole; run
      // rooms_bots2.)
      if (g_room_weight.size() != g_night_rooms_render.size()) g_room_weight.assign(g_night_rooms_render.size(), 0.0f);
      if (g_room_missing.size() != g_night_rooms_render.size()) g_room_missing.assign(g_night_rooms_render.size(), kRoomMissing);
      // Whether a room's top (where its building's roof is: its middle and four points toward its corners) is in the
      // view, well inside its edges and within 200 m, so the game would draw a standing roof.
      // 0.4.8.6 (rain2): and the roof's foot along the walls (its underside there, at the corners and the walls'
      // middles), which a standing roof reaches down to, so the game draws it when that is in view. (TekRantGaming, 1
      // Dec 2026, outside a destroyed house: its room's light box stayed lit. A broken beach house goes all at once,
      // run r2_houseA2; standing beside it, looking at its floor, its top's five points were over the top of the
      // picture, so its missing roof was never counted and the box stayed lit as if roofed, for as long as he did not
      // look up.) NXR_ROOMS_RULE=old (tests): the top's five points alone.
      static const bool rule_old = [] {
        const char* v = std::getenv("NXR_ROOMS_RULE");
        return v && std::strcmp(v, "old") == 0;
      }();
      const auto top_in_view = [](const NightRoom& r) {
        const Sky::Inputs& f = g_fog_in;
        if (std::abs(f.to_ndc[0]) < 1e-6f || std::abs(f.to_ndc[1]) < 1e-6f) return false;
        // x, z (of the half sizes), and 1 for the roof's foot (its underside, not 0.3 m over it).
        static const float kAt[13][3] = {{0.0f, 0.0f, 0}, {0.8f, 0.8f, 0}, {-0.8f, 0.8f, 0}, {0.8f, -0.8f, 0},
                                         {-0.8f, -0.8f, 0}, {1.0f, 1.0f, 1}, {-1.0f, 1.0f, 1}, {1.0f, -1.0f, 1},
                                         {-1.0f, -1.0f, 1}, {0.0f, 1.0f, 1}, {0.0f, -1.0f, 1}, {1.0f, 0.0f, 1},
                                         {-1.0f, 0.0f, 1}};
        for (const auto& at : kAt) {
          if (rule_old && at[2] > 0.5f) break;
          const float l[3] = {at[0] * r.half[0],
                              r.half[1] - r.slope[0] * std::abs(at[0] * r.half[0]) - r.slope[1] * std::abs(at[1] * r.half[2]) +
                                  (at[2] > 0.5f ? 0.0f : 0.3f),
                              at[1] * r.half[2]};
          float d[3];
          for (int a = 0; a < 3; ++a)
            d[a] = r.centre[a] + r.to_local[0][a] * l[0] + r.to_local[1][a] * l[1] + r.to_local[2][a] * l[2] - f.eye[a];
          if (d[0] * d[0] + d[1] * d[1] + d[2] * d[2] > 200.0f * 200.0f) continue;
          float clip[3];
          for (int row = 0; row < 3; ++row) clip[row] = f.forward[row][0] * d[0] + f.forward[row][1] * d[1] + f.forward[row][2] * d[2];
          if (clip[2] < 1.0f) continue;
          const float u = (clip[0] / clip[2] - f.to_ndc[2]) / f.to_ndc[0], v = (clip[1] / clip[2] - f.to_ndc[3]) / f.to_ndc[1];
          if (u > 0.05f && u < 0.95f && v > 0.05f && v < 0.95f) return true;
        }
        return false;
      };
      for (size_t i = 0; i < g_night_rooms_render.size(); ++i) {
        const NightRoom& r = g_night_rooms_render[i];
        bool live = !r.intact[0] && !r.intact[1];
        if (!live) {
          uint32_t& missing = g_room_missing[i];
          if (i < g_room_seen.size() && g_room_seen[i] && g_room_frame - g_room_seen[i] <= 1)
            missing = 0;
          else if (missing < kRoomMissing && top_in_view(r))
            ++missing;
          live = missing < kRoomMissing;
        }
        float& w = g_room_weight[i];
        // With the developer's view (native_x_renderer_night_rooms_debug): each room's light going on or off, logged.
        // NXR_ROOMS_LOG=1 (tests, rain2): logged without the view's tint.
        static const bool rooms_log = [] {
          const char* v = std::getenv("NXR_ROOMS_LOG");
          return v && *v == '1';
        }();
        if ((g_fog_in.room_debug || rooms_log) && (live ? w <= 0.0f : w >= 1.0f)) {
          static uint32_t said = 0;
          if (said++ < 400)
            REXLOG_INFO("[native_x_renderer] night rooms (D222): room {} at {:.1f} {:.1f} {:.1f} {} at frame {} (its part "
                        "last seen {} frames ago, missing in view {})", i, r.building[0], r.building[1], r.building[2],
                        live ? "on" : "off", g_room_frame,
                        i < g_room_seen.size() && g_room_seen[i] ? g_room_frame - g_room_seen[i] : 0, g_room_missing[i]);
        }
        // In over 8 frames, out over 30: a room whose roof was hidden behind another building (the game draws no part
        // it cannot see, run rooms_bots3) comes back as it comes into view without a slow brightening.
        w = std::clamp(w + (live ? 1.0f / 8.0f : -1.0f / 30.0f), 0.0f, 1.0f);
        if (w > 0.0f) {
          NightRoom lit = r;
          lit.lift = 1.0f + (std::max(r.lift, 1.0f) - 1.0f) * w * w * (3.0f - 2.0f * w);
          g_night_rooms_frame.push_back(lit);
        }
        if (!live) ++down;
      }
    }
    if (RoomsPartsDiag() && g_room_frame % 600 == 0) {
      for (size_t i = 0; i < g_night_rooms_render.size() && i < g_room_parts.size(); ++i) {
        const NightRoom& r = g_night_rooms_render[i];
        const float dx = r.building[0] - g_fog_in.eye[0], dz = r.building[2] - g_fog_in.eye[2];
        if (dx * dx + dz * dz > 40.0f * 40.0f) continue;
        std::string parts;
        for (const auto& [count, at] : g_room_parts[i])
          if (g_room_frame - at <= 600) parts += fmt::format(" {}({})", count, g_room_frame - at);
        REXLOG_INFO("[native_x_renderer] night rooms parts: room {} at {:.1f} {:.1f} {:.1f} (standing parts {} {}), drawn "
                    "there in the last 600 frames (index count, frames ago):{}", i, r.building[0], r.building[1],
                    r.building[2], r.intact[0], r.intact[1], parts);
      }
    }
    static uint64_t said_at = 0;
    if (g_room_frame >= said_at + 3600 && !g_night_rooms_render.empty()) {
      said_at = g_room_frame;
      REXLOG_INFO("[native_x_renderer] night rooms (D222): {} of {} live ({} not seen standing), {} standing parts matched "
                  "since the last line", g_night_rooms_frame.size(), g_night_rooms_render.size(), down, g_room_matches);
      g_room_matches = 0;
    }
    g_fog_in.rooms = g_night_rooms_frame.data();
    g_fog_in.room_count = uint32_t(g_night_rooms_frame.size());
  }
  const bool drawn = !AbOff("fog") && Timed(g_fog_in.fog_ref ? SectionTimers::kFogRef : SectionTimers::kFog, [&] { return g_own_sky.Fog(g_device->context(), g_fog_in); });
  // D426: the Christmas boss's see-through effects (spray, foam, the storm's wisps, lightning's glow), over the sea and
  // its fog (the sea, drawn after the boss's solid parts, would cover them before). Only at the sky dome's moment: at
  // the frame's end the view's depth may hold only the weapon.
  if (dome && g_opaque_moment && ChristmasOn() && g_scene_color->view && g_scene_depth->view &&
      Timed(SectionTimers::kXmasBossFx, [&] {
        return g_xmas_boss.DrawFx(g_device->device(), g_device->context(), g_device->frames_presented(),
                                  g_scene_color->view, g_scene_depth->view);
      }))
    g_draw->TargetsChanged();
  g_device->DumpStage("postfog", g_fog_in.color);  // NXR_STAGE_DUMP (horizon-0486)
  {  // NXR_GROUND_FOG_DEBUG=1 (a developer's, D231): what stands in the fog, seen from above, over the top left corner
    static const bool fog_debug = [] {
      const char* v = std::getenv("NXR_GROUND_FOG_DEBUG");
      return v && *v == '1';
    }();
    static DebugTextureView solid_view;
    if (fog_debug && g_ground_fog.Ready() && g_ground_fog.Solid())
      solid_view.Draw(g_device->device(), g_device->context(), g_ground_fog.Solid(), 2, 0.0f, g_scene_color->texture,
                      g_scene_color->scale.HostWidth(g_profile->output_width),
                      g_scene_color->scale.HostHeight(g_profile->output_height), 420, 16);
  }
  if (drawn || over) g_draw->TargetsChanged();
  static bool said = false;
  if (!said) {
    said = true;
    REXLOG_INFO("[native_x_renderer] fog: the first pass {}: distance fog {:.2f}, ground fog {:.2f}, weather {:.2f}; the "
                "eye at {:.0f}, {:.0f}, {:.0f}", drawn ? "drawn" : "not drawn", g_fog_in.fog, g_fog_in.ground_fog,
                g_fog_in.weather, g_fog_in.eye[0], g_fog_in.eye[1], g_fog_in.eye[2]);
  }
}

// The lens (rain drops, frost, the wind's sway, the edge, the cloud's buffet, a shove, the window glass's reflection)
// over the finished view, into `target` (the view's colour, or with a temporal upscaler its upscaled image, D826).
// The glass's mask and the depths come from the view's own colour and depth, read by normalized coordinates.
void ApplyLensPass(HostTarget* target) {
  if (!g_scene_color || !target) return;
  // Rain on the lens, over the finished view (once a frame: the fog's pass of this frame keeps how wet it is).
  const bool drops = REXCVAR_GET(native_x_renderer_rain_lens);
  // D191: the window glass's mask, drawn from this frame's kept glass draws, for its reflection with the lens.
  Sky::GlassInputs glass;
  bool glassy = false;
  if (g_lens_due && g_scene_color && g_scene_color->texture && g_draw && g_scene_depth && g_scene_depth->srv &&
      SeaReflection() && REXCVAR_GET(native_x_renderer_glass_reflections) && g_draw->glass_draw_count() > 0 && g_night_world &&
      g_night_world_frame == g_device->frames_presented()) {
    const TextureDesc& cd = g_scene_color->texture->GetDesc();
    if (!g_glass_mask || g_glass_mask->GetDesc().Width != cd.Width || g_glass_mask->GetDesc().Height != cd.Height) {
      g_glass_mask.Release();
      TextureDesc m;
      m.Name = "NativeXRenderer glass mask";
      m.Type = RESOURCE_DIM_TEX_2D;
      m.Width = cd.Width, m.Height = cd.Height;
      m.Format = TEX_FORMAT_R32_FLOAT;
      m.BindFlags = BIND_SHADER_RESOURCE | BIND_RENDER_TARGET;
      g_device->device()->CreateTexture(m, nullptr, &g_glass_mask);
    }
    if (g_glass_mask) {
      ITextureView* rtv = g_glass_mask->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET);
      const float zero[4] = {};
      g_device->context()->SetRenderTargets(1, &rtv, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
      g_device->context()->ClearRenderTarget(rtv, zero, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
      if (g_draw->DrawGlassMask(rtv) > 0) {
        const float view_w = float(g_scene_color->scale.HostWidth(g_profile->output_width));
        const float view_h = float(g_scene_color->scale.HostHeight(g_profile->output_height));
        const TextureDesc& dd = g_scene_depth->texture->GetDesc();
        glass.mask = g_glass_mask->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
        glass.world_depth = g_night_world->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
        glass.view_depth = g_scene_depth->srv;
        glass.world_uv[0] = view_w / float(g_night_world->GetDesc().Width);
        glass.world_uv[1] = view_h / float(g_night_world->GetDesc().Height);
        glass.view_uv[0] = view_w / float(dd.Width), glass.view_uv[1] = view_h / float(dd.Height);
        glassy = true;
      }
      g_draw->TargetsChanged();
    }
  }
  // D195: in a vehicle, the depths for the drops to keep to its glass.
  if (!glassy && g_night_vehicle_seated.load(std::memory_order_relaxed) && g_scene_color && g_scene_depth &&
      g_scene_depth->srv && g_night_world && g_night_world_frame == g_device->frames_presented()) {
    const float view_w = float(g_scene_color->scale.HostWidth(g_profile->output_width));
    const float view_h = float(g_scene_color->scale.HostHeight(g_profile->output_height));
    const TextureDesc& dd = g_scene_depth->texture->GetDesc();
    glass.world_depth = g_night_world->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
    glass.view_depth = g_scene_depth->srv;
    glass.world_uv[0] = view_w / float(g_night_world->GetDesc().Width);
    glass.world_uv[1] = view_h / float(g_night_world->GetDesc().Height);
    glass.view_uv[0] = view_w / float(dd.Width), glass.view_uv[1] = view_h / float(dd.Height);
  }
  glass.cockpit = g_night_vehicle_seated.load(std::memory_order_relaxed);
  if (g_lens_due && target->texture && g_draw &&
      ((drops && g_own_sky.lens_wet() >= 0.01f) || g_own_sky.sway() >= 0.005f || glassy || g_own_sky.shoving() ||
       (drops && g_own_sky.frost() >= 0.005f))) {
    g_lens_due = false;
    RendererTime time(&g_phase.effects);
    MsaaWrite(target);
    if (Timed(SectionTimers::kLens, [&] {
          return g_own_sky.Lens(g_device->context(), target->texture, target->scale.HostWidth(g_profile->output_width),
                                target->scale.HostHeight(g_profile->output_height), drops,
                                glassy || glass.world_depth ? &glass : nullptr);
        })) {
      g_draw->TargetsChanged();
    }
  }
}

void ExecuteResolve(const Command& c) {
  RendererTime time(&g_phase.resolves);
  uint32_t flags = c.r[1], level = c.r[5], slice = c.r[6];
  GuestSurface surface = Tiled(c.surfaces[0]);
  if (c.caller == g_profile->upscale_resolve_caller && surface && !surface.depth &&
      surface.width == g_profile->output_width && surface.height == g_profile->output_height) {
    // D825: the reactive mask, from what the game's blended draws changed since the opaque end, before our own passes.
    if (g_temporal && REXCVAR_GET(native_x_renderer_reactive_mask) && g_scene_view && g_scene_color &&
        g_scene_color->texture) {
      const bool world = g_night_world && g_night_world_frame == g_device->frames_presented() && g_scene_depth &&
                         g_scene_depth->srv;
      MsaaRead(g_scene_color);
      if (world) MsaaRead(g_scene_depth);
      const bool far_known = g_draw && g_draw->vote_z_min() != g_draw->vote_z_max();
      const float sky_depth = far_known ? g_draw->vote_z_max() : 0.0f;
      // D830: the first-person weapon by its distance (nearer than native_x_renderer_reactive_weapon metres).
      float near_test[5] = {};
      if (far_known) {
        float projection[4], weapon[4], weapon_z[2];
        g_draw->VoteProjection(projection, weapon, weapon_z);
        near_test[0] = g_draw->vote_z_min(), near_test[1] = g_draw->vote_z_max();
        near_test[2] = projection[0], near_test[3] = projection[1];
        near_test[4] = float(REXCVAR_GET(native_x_renderer_reactive_weapon));
      }
      g_upscaler.MarkReactive(g_device->context(), g_scene_color->texture,
                              world ? g_night_world->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE) : nullptr,
                              world ? g_scene_depth->srv : nullptr,
                              g_draw && g_draw->vote_z_min() > g_draw->vote_z_max(),
                              float(REXCVAR_GET(native_x_renderer_reactive_scale)), far_known ? &sky_depth : nullptr,
                              far_known && near_test[4] > 0.0f ? near_test : nullptr,
                              REXCVAR_GET(native_x_renderer_reactive_before_effects));
      if (g_draw) g_draw->TargetsChanged();
      // D837: the sea, its waves moving with no motion of their own.
      if (REXCVAR_GET(native_x_renderer_reactive_sea) > 0.0 && MakeSeaMask()) {
        g_upscaler.MarkSea(g_device->context(), g_sea_mask->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE),
                           float(REXCVAR_GET(native_x_renderer_reactive_sea)));
        g_draw->TargetsChanged();
      }
      g_device->DumpStage("reactive", g_upscaler.reactive_mask());  // NXR_STAGE_DUMP
      if (g_upscaler.effects_kept()) g_device->DumpStage("effects", g_upscaler.effects_kept());  // D834
      if (world) g_device->DumpStage("world", g_night_world);
      // NXR_STAGE_DUMP_VIEW=1 (tests): the view's depth here too, blitted into a float texture ("view").
      static const bool dump_view = std::getenv("NXR_STAGE_DUMP_VIEW") != nullptr;
      if (dump_view && g_scene_depth && g_scene_depth->srv && g_scene_depth->texture) {
        static RefCntAutoPtr<ITexture> view_copy;
        const TextureDesc& d = g_scene_depth->texture->GetDesc();
        if (!view_copy || view_copy->GetDesc().Width != d.Width || view_copy->GetDesc().Height != d.Height) {
          view_copy.Release();
          TextureDesc w;
          w.Name = "NativeXRenderer view depth dump";
          w.Type = RESOURCE_DIM_TEX_2D;
          w.Width = d.Width, w.Height = d.Height;
          w.Format = TEX_FORMAT_R32_FLOAT;
          w.BindFlags = BIND_SHADER_RESOURCE | BIND_RENDER_TARGET;
          g_device->device()->CreateTexture(w, nullptr, &view_copy);
        }
        if (view_copy) {
          Blitter::Options options;
          options.samples = g_scene_depth->samples;
          const Blitter::Rect all{0, 0, d.Width, d.Height};
          g_blit.Copy(g_device->context(), g_scene_depth->srv,
                      g_scene_depth->samples > 1 ? Blitter::Source::kDepthMsaa : Blitter::Source::kDepth, all,
                      view_copy->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET), all, options);
          g_device->DumpStage("view", view_copy);
          if (g_draw) g_draw->TargetsChanged();
        }
      }
    }
    if (g_sky_late) ApplyLateSky();
    if (g_fog_ready) ApplyFog();
    if (ApplyWeatherParticles()) g_draw->TargetsChanged();  // the parity plan: the weather's particles, before the lens
    // D826: with a temporal upscaler the lens goes over its result (UpscaleScene): drops and frost fixed to the screen
    // and the sway's moving picture are not the world's motion, and in its input they were dragged along as ghosts.
    if (g_temporal && g_scene_view) g_lens_after_upscale = true;
    else ApplyLensPass(g_scene_color);
  }
  // D229: the storm's clouds stepped once a frame (at the game's upscale point, as the test below).
  if (g_device && c.caller == g_profile->upscale_resolve_caller && surface && !surface.depth) {
    StepStormClouds(g_device->context());
    StepCloudMass(g_device->context());  // D232
    {  // NXR_CLOUD_MASS_DEBUG=1 (a developer's): the clouds' mass seen from above, over the picture's top left corner
      static const bool mass_debug = [] {
        const char* v = std::getenv("NXR_CLOUD_MASS_DEBUG");
        return v && *v == '1';
      }();
      static DebugTextureView mass_view;
      if (mass_debug && g_cloud_mass.Ready() && g_cloud_mass.View() && g_scene_color && g_scene_color->texture && g_draw) {
        MsaaWrite(g_scene_color);
        mass_view.Draw(g_device->device(), g_device->context(), g_cloud_mass.View(), 2, 0.0f, g_scene_color->texture,
                       g_scene_color->scale.HostWidth(g_profile->output_width),
                       g_scene_color->scale.HostHeight(g_profile->output_height), 520, 16);
        g_draw->TargetsChanged();
      }
    }
    // NXR_STORM_FLUID_DEBUG=1 (a developer's): the storm's fluid density over the picture's top left corner.
    static const bool storm_debug = [] {
      const char* v = std::getenv("NXR_STORM_FLUID_DEBUG");
      return v && *v == '1';
    }();
    if (storm_debug && g_storm_clouds.on && g_storm_clouds.sim.Ready() && g_scene_color && g_scene_color->texture && g_draw) {
      MsaaWrite(g_scene_color);
      g_storm_clouds.sim.DrawDebug(g_device->context(), g_scene_color->texture,
                                   g_scene_color->scale.HostWidth(g_profile->output_width),
                                   g_scene_color->scale.HostHeight(g_profile->output_height), 640);
      g_draw->TargetsChanged();
    }
  }
  // D227: the fluid core's test (NXR_FLUID_TEST=1, a developer's): a 2D storm of 16,384 particles drawn toward its low
  // and turned by the Coriolis term, tracers fed on a ring round it, 30 steps a second, its density over the
  // picture's top left corner and its GPU time in the log.
  {
    static const bool fluid_test = [] {
      const char* v = std::getenv("NXR_FLUID_TEST");
      return v && *v == '1';
    }();
    if (fluid_test && g_scene_color && g_scene_color->texture && g_device && g_draw &&
        c.caller == g_profile->upscale_resolve_caller && surface && !surface.depth) {
      static FluidSim sim;
      static bool tried = false, seeded = false;
      static auto last = std::chrono::steady_clock::now();
      static double owed = 0.0;
      if (!tried) {
        tried = true;
        FluidSim::Config config;
        config.spacing = 24.0f;
        sim.Initialize(g_device->device(), config, "test");
      }
      if (sim.Ready()) {
        IDeviceContext* context = g_device->context();
        const float centre[3] = {0.0f, 0.0f, 0.0f};
        if (!seeded) sim.Seed(context, centre, 0.0f), seeded = true;
        const auto now = std::chrono::steady_clock::now();
        owed = std::min(owed + std::chrono::duration<double>(now - last).count(), 0.25);
        last = now;
        constexpr float kStep = 1.0f / 30.0f;
        FluidSim::Forces forces;
        forces.pull = 0.5f, forces.reach = 2200.0f, forces.coriolis = 0.03f, forces.drag = 0.02f;
        forces.sink = 120.0f, forces.source = 1700.0f;
        forces.vorticity = 2.0f, forces.viscosity = 0.02f, forces.tracer_life = 60.0f, forces.splat_weight = 1.0f;
        FluidSim::Emitter ring[8];
        for (int e = 0; e < 8; ++e) {
          const float a = float(e) * 0.785398f;
          ring[e].position[0] = std::cos(a) * 1200.0f, ring[e].position[2] = std::sin(a) * 1200.0f;
          ring[e].radius = 80.0f;
        }
        while (owed >= kStep) {
          owed -= kStep;
          sim.Step(context, kStep, forces, ring, 8, 16);  // (32,768 slots: each tracer lives its 60 s)
          static uint32_t stepped = 0;
          if (++stepped % 300 == 1) sim.LogState(context);
        }
        MsaaWrite(g_scene_color);
        sim.DrawDebug(context, g_scene_color->texture, g_scene_color->scale.HostWidth(g_profile->output_width),
                      g_scene_color->scale.HostHeight(g_profile->output_height), 640);
        g_draw->TargetsChanged();
      }
    }
  }
  // D228: the storm's radar pattern over the picture's top left corner, its frames in turn a second each
  // (NXR_STORM_PATTERN_DEBUG=1, a developer's).
  {
    static const bool pattern_debug = [] {
      const char* v = std::getenv("NXR_STORM_PATTERN_DEBUG");
      return v && *v == '1';
    }();
    if (pattern_debug && g_scene_color && g_scene_color->texture && g_device && g_draw &&
        c.caller == g_profile->upscale_resolve_caller && surface && !surface.depth) {
      if (ITexture* pattern = StormPatternTexture()) {
        static DebugTextureView view;
        static const auto start = std::chrono::steady_clock::now();
        const uint32_t frames = pattern->GetDesc().ArraySize;
        const double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        MsaaWrite(g_scene_color);
        view.Draw(g_device->device(), g_device->context(), pattern->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE), true,
                  float(uint64_t(t) % std::max(frames, 1u)), g_scene_color->texture,
                  g_scene_color->scale.HostWidth(g_profile->output_width),
                  g_scene_color->scale.HostHeight(g_profile->output_height), 640, 680);
        g_draw->TargetsChanged();
      }
    }
  }
  // D119: the profile's upscale point, the copy of the finished 3D scene of the output size: DLSS or FSR 3.1 on the
  // view first, so that the copy takes their image. No view again until the next Present. Before the copy's source is
  // chosen: with reduced targets (D121) it is then the upscaled image's, at the render scale.
  if (g_auto_views && g_scene_view && c.caller == g_profile->upscale_resolve_caller && surface && !surface.depth &&
      surface.width == g_profile->output_width && surface.height == g_profile->output_height) {
    if (g_device) g_sections.End(g_device->context(), SectionTimers::kMainView);
    UpscaleScene();
    g_auto_view_done = true;
    g_auto_reduced = false;
  }
  // D132: the ambient occlusion, at the profile's depth copy that ends the view's opaque draws (once a frame).
  if ((g_gtao_on || g_ssgi_on) && g_scene_view && !g_gtao_done && c.caller == g_profile->ao_resolve_caller && surface.depth &&
      surface.width == g_profile->output_width && surface.height == g_profile->output_height) {
    g_gtao_done = true;
    ApplyOpaqueEffects();
  }
  // D825: the view's colour at the end of its opaque draws (after the occlusion), for the reactive mask (once a frame).
  if (g_temporal && REXCVAR_GET(native_x_renderer_reactive_mask) && g_scene_view && g_scene_color &&
      g_scene_color->texture && c.caller == g_profile->ao_resolve_caller && surface.depth &&
      surface.width == g_profile->output_width && surface.height == g_profile->output_height &&
      g_reactive_kept_frame != g_device->frames_presented()) {
    g_reactive_kept_frame = g_device->frames_presented();
    MsaaRead(g_scene_color);
    g_upscaler.KeepOpaque(g_device->context(), g_scene_color->texture);
    if (g_draw) g_draw->TargetsChanged();
  }
  HostTarget* source = TargetFor(surface);
  MsaaRead(source);  // host MSAA: the copy reads the one-sample texture
  // D168 research (NXR_SCOPE_RESEARCH): in a logged frame, each copy of an output size color target: from which target,
  // and four of its pixels (where the screen's picture comes from in a scoped frame).
  if (g_scope_research_frame && source && source->texture && !surface.depth &&
      surface.width == g_profile->output_width && surface.height == g_profile->output_height) {
    REXLOG_INFO("[native_x_renderer] scope research: a resolve from {} (caller {:08X}{})", fmt::ptr(source), c.caller,
                c.scene_caller ? ", the scene's copy" : "");
    ScopeProbe("the resolve's source", source->texture);
  }
  // D163: the night's camera from the terrain, if the opaque effects did not take it (they reset the terrain's frame).
  if (c.caller == g_profile->ao_resolve_caller && surface.depth) NoteNightCamera();
  // D162: the world's depth for the night's haze, at the same depth copy (once a frame): the first person weapon's
  // draws clear the depth after it, so on foot the view's depth at its end held only the weapon and the night took
  // everything else for the far sky (run nightzip1). Copied into a float texture's red channel.
  // D267, fourth step: the fog too (the fog pass's depth is the nearer of this and the view's: see ApplyFog).
  if ((NightLightsPass() || SeaReflection() || FogOn() || SunRaysOn() || REXCVAR_GET(native_x_renderer_particle_world_depth) ||
       (g_temporal && REXCVAR_GET(native_x_renderer_upscaler_world_depth)) ||
       (MotionBlurTaps() > 0 && REXCVAR_GET(native_x_renderer_motion_blur_world_depth))) &&
      c.caller == g_profile->ao_resolve_caller && surface.depth &&
      source &&
      source->srv && source->texture && surface.width == g_profile->output_width &&
      surface.height == g_profile->output_height && g_night_world_frame != g_device->frames_presented()) {
    const TextureDesc& d = source->texture->GetDesc();
    if (!g_night_world || g_night_world->GetDesc().Width != d.Width || g_night_world->GetDesc().Height != d.Height) {
      g_night_world.Release();
      TextureDesc w;
      w.Name = "NativeXRenderer night world depth";
      w.Type = RESOURCE_DIM_TEX_2D;
      w.Width = d.Width;
      w.Height = d.Height;
      w.Format = TEX_FORMAT_R32_FLOAT;
      w.Usage = USAGE_DEFAULT;
      w.BindFlags = BIND_SHADER_RESOURCE | BIND_RENDER_TARGET;
      g_device->device()->CreateTexture(w, nullptr, &g_night_world);
    }
    if (g_night_world) {
      Blitter::Options options;
      options.samples = source->samples;
      const Blitter::Rect all{0, 0, d.Width, d.Height};
      g_blit.Copy(g_device->context(), source->srv, source->samples > 1 ? Blitter::Source::kDepthMsaa : Blitter::Source::kDepth,
                  all, g_night_world->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET), all, options);
      g_night_world_frame = g_device->frames_presented();
      g_night_world_uv[0] = float(source->scale.HostWidth(g_profile->output_width)) / float(d.Width);
      g_night_world_uv[1] = float(source->scale.HostHeight(g_profile->output_height)) / float(d.Height);
      if (g_draw) g_draw->TargetsChanged();
    }
  }
  // The rectangle the copy reads, then narrowed to what it copied: the clears' rectangle, which they get however
  // the copy goes.
  Blitter::Rect copied{0, 0, surface.width, surface.height};
  if (c.has_source_rect) {
    copied = {c.source_rect[0], c.source_rect[1], uint32_t(std::max(0, c.source_rect[2] - c.source_rect[0])),
              uint32_t(std::max(0, c.source_rect[3] - c.source_rect[1]))};
  }
  struct Clears {
    const Command& c;
    HostTarget*& source;  // the target read, which a multisampled surface's alias can replace (D95)
    const Blitter::Rect& copied;
    ~Clears() {
      if (c.r[1] & 0x300) ResolveClears(c, source, copied);
    }
  } clears{c, source, copied};
  if (!source || !c.has_texture || level) {
    ++g_stats.skipped_resolves;
    return;
  }
  if (surface.depth) CarryColorIntoDepth(surface, source);
  // The destination texture's fetch constant: dword 1 base and format, dword 2 size, dword 5 the dimension. The
  // header holds the CPU address; draws sample the GPU address the device puts in the fetch constant.
  uint32_t fetch1 = c.fetch[1], fetch2 = c.fetch[2];
  uint32_t dimension = (c.fetch[5] >> 9) & 3;
  // A cube's faces are the slices of a host cube texture, `slice` the face (D51); its size is encoded as a
  // 2D texture's, with a stack depth of 6.
  bool cube = dimension == uint32_t(rex::graphics::xenos::DataDimension::kCube);
  if (dimension != uint32_t(rex::graphics::xenos::DataDimension::k2DOrStacked) && !cube) {
    // 1D and 3D destinations: not yet (a 3D texture's size is encoded differently, and it would need a host
    // texture of its dimension).
    static bool logged = false;
    if (!logged) {
      logged = true;
      REXLOG_WARN("[native_x_renderer] resolve to a texture of dimension {}: not supported yet", dimension);
    }
    ++g_stats.skipped_resolves;
    return;
  }
  uint32_t address = GpuAddress(fetch1 & 0xFFFFF000u), format = fetch1 & 0x3F;
  uint32_t width = (fetch2 & 0x1FFF) + 1, height = ((fetch2 >> 13) & 0x1FFF) + 1, slices = (fetch2 >> 26) + 1;
  // From a shadow map, into a texture at its scale (D92).
  ResolvedTexture* target = g_resolved.GetOrCreate(address, format, width, height, slices, cube, source->shadow);
  ITextureView* target_view = target ? target->SliceView(slice) : nullptr;
  if (!target_view) {
    ++g_stats.skipped_resolves;
    return;
  }

  Blitter::Rect from{0, 0, surface.width, surface.height};
  if (c.has_source_rect) {
    int32_t x1 = c.source_rect[0], y1 = c.source_rect[1], x2 = c.source_rect[2], y2 = c.source_rect[3];
    from = {x1, y1, uint32_t(std::max(0, x2 - x1)), uint32_t(std::max(0, y2 - y1))};
  }
  Blitter::Rect to{0, 0, from.width, from.height};
  if (c.has_dest_point) {
    to.x = c.dest_point[0];
    to.y = c.dest_point[1];
  }
  // Clip to both textures, in guest pixels.
  from.width = std::min({from.width, source->guest_width - std::min(source->guest_width, uint32_t(from.x)),
                         target->guest_width - std::min(target->guest_width, uint32_t(to.x))});
  from.height = std::min({from.height, source->guest_height - std::min(source->guest_height, uint32_t(from.y)),
                          target->guest_height - std::min(target->guest_height, uint32_t(to.y))});
  to.width = from.width;
  to.height = from.height;
  copied = from;
  // A multisampled color surface whose EDRAM was last written through a single-sampled one (D95): the copy reads
  // that target, its pixels averaged by the filtered copy at half the size (2x2 for 4x MSAA, 1x2 for 2x) as the
  // resolve averages the samples, and the resolve's clears go there too. A depth surface likewise (D112), with one
  // pixel of each block taken (the nearest copy), not the average, whichever sample the resolve asked for.
  uint32_t samples_x = 1, samples_y = 1;
  HostTarget* alias = g_targets.FindMsaaAlias(surface, samples_x, samples_y);
  bool aliased = alias && alias != source && alias->written > source->written;
  if (aliased) {
    Blitter::Rect a{from.x * int32_t(samples_x), from.y * int32_t(samples_y), from.width * samples_x,
                    from.height * samples_y};
    ClipToTarget(*alias, a);
    static bool logged[2] = {};
    if (!logged[surface.depth]) {
      logged[surface.depth] = true;
      REXLOG_INFO("[native_x_renderer] a {} resolve through a {}x{} surface with {}x MSAA reads the {}x{} target "
                  "drawn at the same EDRAM (base {}): {} ({})",
                  surface.depth ? "depth" : "color", surface.width, surface.height, surface.samples(),
                  alias->guest_width, alias->guest_height, surface.edram_base(),
                  surface.depth ? "one sample of each pixel" : "its samples averaged", surface.depth ? "D112" : "D95");
    }
    if (!surface.depth && ((flags >> 4) & 0xF) != 0) {
      static bool logged_fragment = false;
      if (!logged_fragment) {
        logged_fragment = true;
        REXLOG_WARN("[native_x_renderer] a resolve of one sample through an aliased MSAA surface: averaged instead");
      }
    }
    source = alias;
    MsaaRead(source);
    copied = from = a;
  }
  // Then on the host: the source at its scale (the render scale, D37; the reduced one in an upscaled view,
  // D49; a shadow map's, D92), the destination at its own (the render scale, or the shadow maps'). At one scale,
  // with a fractional scale the two rectangles' rounded sizes can differ by a pixel: the copy takes the smaller.
  // From a reduced target the copy scales.
  from = HostRect(source->scale, from);
  to = HostRect(target->scale, to);
  bool scaled = source->reduced || aliased;
  // Into a cube's face, which is square on the host whatever the render scale's axes (targets.cpp): the copy scales.
  if (cube && (source->scale.x != target->scale.x || source->scale.y != target->scale.y)) scaled = true;
  if (scaled && source->samples > 1) {
    ++g_stats.skipped_resolves;  // reduced targets have no MSAA (NativeXRenderer draws without it)
    return;
  }
  from.width = std::min(from.width, source->width - std::min(source->width, uint32_t(from.x)));
  from.height = std::min(from.height, source->height - std::min(source->height, uint32_t(from.y)));
  to.width = std::min(to.width, target->width - std::min(target->width, uint32_t(to.x)));
  to.height = std::min(to.height, target->height - std::min(target->height, uint32_t(to.y)));
  if (!scaled) {
    from.width = to.width = std::min(from.width, to.width);
    from.height = to.height = std::min(from.height, to.height);
  }

  // What the copy itself does, from the RB_COPY_DEST_INFO the call wrote.
  uint32_t dest_info = c.dest_info;
  Blitter::Options options;
  options.samples = source->samples;
  if (uint32_t fragments = (flags >> 4) & 0xF) {
    options.sample = int32_t(std::countr_zero(fragments));
  }
  options.swap_red_blue = (dest_info >> 24) & 1;
  // A 2_10_10_10_FLOAT target is RGBA16F on the host, which keeps what its format would not: an alpha above
  // 1 that a draw wrote, for one (POTCAWE's journal, D50). The copy takes the guest's range, as the EDRAM's
  // packing does on the Xenos path.
  namespace xenos = rex::graphics::xenos;
  options.float_7e3 =
      !source->depth && xenos::GetStorageColorFormat(xenos::ColorRenderTargetFormat(surface.format())) ==
                            xenos::ColorRenderTargetFormat::k_2_10_10_10_FLOAT;
  int32_t exp_bias = int32_t(dest_info << 10) >> 26;  // bits 16-21, signed
  // A 16-bit fixed-point source: its values within the guest's range before the copy (D139).
  {
    const auto storage = xenos::GetStorageColorFormat(xenos::ColorRenderTargetFormat(surface.format()));
    options.fixed16 = Fixed16Range() && !source->depth && (storage == xenos::ColorRenderTargetFormat::k_16_16 ||
                                                           storage == xenos::ColorRenderTargetFormat::k_16_16_16_16);
  }
  // A 16-bit fixed-point source holds the guest's -32 to 32 values (D130). Into a 16-bit fixed-point texture, whose
  // fetches read -1 to 1 for the same bits, a 32nd of them.
  const uint32_t dest_format = (dest_info >> 7) & 0x3F;
  const auto source_format = xenos::GetStorageColorFormat(xenos::ColorRenderTargetFormat(surface.format()));
  if (!source->depth &&
      (source_format == xenos::ColorRenderTargetFormat::k_16_16 ||
       source_format == xenos::ColorRenderTargetFormat::k_16_16_16_16) &&
      (dest_format == uint32_t(xenos::ColorFormat::k_16_16) || dest_format == uint32_t(xenos::ColorFormat::k_16_16_16_16)))
    exp_bias -= 5;
  options.scale = std::ldexp(1.0f, exp_bias);

  Blitter::Source kind = source->depth ? (source->samples > 1 ? Blitter::Source::kDepthMsaa : Blitter::Source::kDepth)
                                       : (source->samples > 1 ? Blitter::Source::kColorMsaa : Blitter::Source::kColor);
  if (scaled) kind = source->depth ? Blitter::Source::kDepthScaled : Blitter::Source::kColorScaled;
  g_device->recorder().Do([srv = source->srv, kind, from, target_view, to, options](IDeviceContext* context) {
    g_blit.Copy(context, srv, kind, from, target_view, to, options);
  });
  // D168 research (NXR_SCOPE_RESEARCH): in a logged frame, where each color resolve went, and four of its pixels there.
  if (g_scope_research_frame && !source->depth && target->texture) {
    REXLOG_INFO("[native_x_renderer] scope research: resolved {}x{} of {} (caller {:08X}) into {:08X}, {}x{} format {}{}",
                copied.width, copied.height, fmt::ptr(source), c.caller, address, width, height, format,
                aliased ? ", read through its MSAA alias" : "");
    ScopeProbe("the resolve's texture", target->texture);
  }
  // D163: the effects' layer for the night: a colour copy of half the output's size after the world's opaque draws (the
  // night's world depth taken this frame) whose last draw blended: Battlefield 1943's half size pass of its emissive
  // particles (muzzle flashes, tracers, fire, explosions: run nightrd2, its premultiplied draws then one draw over the
  // scene); its other half size pass, the sky's, draws without blending.
  // (Before the scene's copy: every copy goes through the scene copy's caller, the bloom chain's half size ones after it.)
  if (NightPassOn() && REXCVAR_GET(native_x_renderer_night_glow) > 0.0 && !source->depth &&
      !source->shadow && !scaled && source->samples == 1 && !g_night_pending && slice == 0 && !cube &&
      g_night_world_frame == g_device->frames_presented() && source->last_draw_blended &&
      copied.width * 2 == g_profile->output_width && copied.height * 2 == g_profile->output_height) {
    CopyNightGlow(source, from);
  }
  if (REXCVAR_GET(native_x_renderer_night_debug) == 3 && !source->depth && !source->shadow) {
    static uint32_t logged = 0;
    if (logged < 400 && copied.width * 4 >= g_profile->output_width && copied.width < g_profile->output_width) {
      ++logged;
      REXLOG_INFO("[native_x_renderer] night test: resolve {}x{} (surface {}x{}, target {}x{}) blended {} scene {} "
                  "after the world {} samples {} scaled {} caller {:08X} frame {}",
                  copied.width, copied.height, surface.width, surface.height, source->guest_width,
                  source->guest_height, source->last_draw_blended, c.scene_caller,
                  g_night_world_frame == g_device->frames_presented(), source->samples, scaled, c.caller,
                  g_device->frames_presented());
    }
  }
  // A depth resolve that a fetch reads as k_8_8_8_8 (for the stencil): the words too (D64).
  if (source->depth && target->read_packed && !scaled && !cube && source->stencil_srv) {
    if (ITextureView* packed = target->PackedSliceView(g_device->device(), slice)) {
      Blitter::Options packed_options;
      packed_options.stencil = source->stencil_srv;
      packed_options.depth_float24 = source->depth_float24;
      g_blit.Copy(g_device->context(), source->srv, Blitter::Source::kDepthStencilPacked, from, packed, to,
                  packed_options);
      target->packed_written = true;
    }
  }
  // Frame generation (D123): the finished scene, before the HUD, copied for the frame's HUD-less picture.
  if (g_frame_generation && !g_profile->overlay_motion && c.scene_caller && slice == 0 &&
      target->guest_width == g_profile->output_width &&
      target->guest_height == g_profile->output_height && target->texture) {
    const TextureDesc& resolved = target->texture->GetDesc();
    // D141: one copy per size and format, two kept (a frame can resolve two scenes of different formats; one copy made
    // again for each freed and allocated device memory twice a frame).
    static RefCntAutoPtr<ITexture> copies[2];
    static uint32_t next = 0;
    ITexture* found = nullptr;
    for (auto& t : copies) {
      if (t && t->GetDesc().Width == resolved.Width && t->GetDesc().Height == resolved.Height &&
          t->GetDesc().Format == resolved.Format) {
        found = t;
      }
    }
    if (!found) {
      RefCntAutoPtr<ITexture>& slot = copies[next];  // the one made longer ago
      next ^= 1;
      slot.Release();
      TextureDesc copy = resolved;
      copy.Name = "NativeXRenderer HUD-less scene";
      copy.BindFlags = BIND_SHADER_RESOURCE | BIND_RENDER_TARGET;
      copy.MipLevels = 1;
      copy.ArraySize = 1;
      copy.Type = RESOURCE_DIM_TEX_2D;
      copy.MiscFlags = MISC_TEXTURE_FLAG_NONE;
      g_device->device()->CreateTexture(copy, nullptr, &slot);
      found = slot;
    }
    g_hudless_copy = found;
    // Drawn, as the renderer's other copies are: with a transfer (CopyTexture) here, POTCAWE's frames came 60 ms apart
    // every few seconds, for a reason not found.
    if (g_hudless_copy && target->srv) {
      Blitter::Rect all{0, 0, resolved.Width, resolved.Height};
      g_blit.Copy(g_device->context(), target->srv, Blitter::Source::kColor, all,
                  g_hudless_copy->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET), all);
      g_hudless_this_frame = true;
    }
  }
  // The copy of the finished scene (the profile's scene_resolve_caller): antialiased in place (D41).
  // It is of the game's output size (D65).
  if (g_temporal && c.scene_caller && slice == 0) {
    Upscaler::sharpness = float(REXCVAR_GET(native_x_renderer_upscaler_sharpness));
    Upscaler::dlss_bias_mask = REXCVAR_GET(native_x_renderer_dlss_bias_mask);
    Upscaler::dlss_preset = DlssPreset();
  }
  if (g_aa_live && c.scene_caller && slice == 0) {  // the method changed in the settings: taken here, at once
    // (Read under the settings' lock, D814: the menu's thread writes it, and a copy taken during the write read freed
    // memory.)
    const std::string name = rex::cvar::GetFlagByName("native_x_renderer_antialiasing");
    const bool temporal = name == "dlaa" || name.rfind("dlss", 0) == 0 || name.rfind("fsr", 0) == 0 ||
                          name.rfind("xess", 0) == 0 || name.rfind("taa", 0) == 0;
    // D814: a temporal upscaler chosen is left to SwitchAntialiasing at the present, which starts it. Taken here as
    // before (its name kept as the one in use), it was never started: the present saw no change (a player's choice
    // of DLSS, FSR or XeSS in a match on plain antialiasing waited for the next start).
    if (name != g_aa_name && !temporal) {
      g_aa_name = name;
      g_aa.Initialize(g_device->device(), Antialiasing::ParseMode(name));
    }
  }
  if (g_aa.mode() != Antialiasing::Mode::kOff && c.scene_caller && slice == 0 &&
      target->guest_width == g_profile->output_width &&
      target->guest_height == g_profile->output_height &&
      !(g_profile->scene_resolve_once && g_scene_antialiased)) {
    g_sections.Begin(g_device->device(), g_device->context(), SectionTimers::kAa);
    g_aa.Apply(g_device->context(), target->texture, target_view);
    g_sections.End(g_device->context(), SectionTimers::kAa);
    g_scene_antialiased = true;
  }
  // Profile::box_2d_after_composite: the scene's copy; the composite comes next, then the HUD.
  if (g_profile->box_2d_after_composite && c.scene_caller && slice == 0 &&
      target->guest_width == g_profile->output_width && target->guest_height == g_profile->output_height) {
    g_hud_phase = 1;
    g_scene_copied_this_frame = true;
  }
  // Night (D162): the scene's copy arms it; it runs after the game's composite (ExecuteDraw). Graded here, before the
  // bloom chain, the game's automatic exposure (its 1x1 luminance) brightened it back (runs night_wake2, night_gc2).
  if (NightLightsPass() && c.scene_caller && slice == 0 &&
      target->guest_width == g_profile->output_width && target->guest_height == g_profile->output_height) {
    g_night_pending = true;
  }
  // D168: the scope's pass is armed the same way, while the game says it is on.
  if (c.scene_caller && slice == 0 && target->guest_width == g_profile->output_width &&
      target->guest_height == g_profile->output_height) {
    float r[3], u[3], b[3], t, zoom;
    g_scope_pending = ScopeView(r, u, b, t, zoom);
  }
  // D430: a destination the game reads on the CPU (the profile's cpu_read_resolves, marked at the capture): its texels
  // in the guest's layout, read back and written to guest memory now, before the memory is marked the resolve's
  // (Touch, which hashes what it holds). The command processor's next signal waits for this command (commands.h), so
  // the game's jobs, which wait for the GPU's signal as on the console, read the picture the console's resolve wrote.
  if (c.read_back && !cube && slice == 0 && g_resolved.memory()) ReadBackResolve(c, target, address, format, width, height, slices);
  if (g_draw) g_draw->TargetsChanged();
  g_resolved.Touch(target, ResolveGuestBytes(c.fetch[0], c.fetch[5], format, width, height, slices, cube));
  // (Hotfix 0.4.8.11: a read back queued just now belongs to this resolve of the texture.)
  if (c.read_back && !g_read_backs.empty() && g_read_backs.back().command == g_queue.running_index() &&
      !g_read_backs.back().resolve)
    g_read_backs.back().resolve = target->last_resolve, g_read_backs.back().guest_bytes = target->guest_bytes;
  // D140: memory a draw reads as vertices gets the resolve's texels too, as the guest's resolve writes them. The first
  // slice only (a stacked texture's others would need their slice's place in memory).
  if (!cube && slice == 0) {  // D155: kept for a first draw that reads it as vertices
    ResolvedTexture::GuestLayout& l = target->last_layout;
    l.address = address, l.width = width, l.height = height;
    l.pitch = ((c.fetch[0] >> 22) & 0x1FF) << 5;
    if (!l.pitch) l.pitch = width;
    l.guest_format = format, l.tiled = (c.fetch[0] >> 31) != 0, l.endian = (fetch1 >> 6) & 3;
    l.scale_x = target->scale.x, l.scale_y = target->scale.y, l.slice = slice, l.valid = true;
  }
  if (target->vertex_data && !cube && slice == 0 && g_resolved.memory()) {
    Blitter::MirrorWrite write;
    write.address = address;
    write.width = width, write.height = height;
    write.pitch = ((c.fetch[0] >> 22) & 0x1FF) << 5;
    if (!write.pitch) write.pitch = width;
    write.guest_format = format;
    write.tiled = (c.fetch[0] >> 31) != 0;
    write.endian = (fetch1 >> 6) & 3;
    write.scale_x = target->scale.x, write.scale_y = target->scale.y;
    write.slice = slice;
    GuestMemory* memory = g_resolved.memory();
    memory->EnsureMirror(write.address, uint32_t(std::min<uint64_t>(uint64_t((write.pitch + 31) & ~31u) * ((write.height + 31) & ~31u) * 16, 0x20000000u)));  // D174
    uint32_t write_base = 0;  // a window of the mirror where it is bound in parts (GuestMemory::WriteView)
    IBufferView* write_view = memory->WriteView(write.address, &write_base);
    write.address -= write_base;
    if (g_blit.WriteToMirror(g_device->context(), target->ArrayView(), memory->buffer(), write_view, write)) {
      ++g_stats.mirror_writes;
      static const bool log = std::getenv("NXR_D140_LOG") != nullptr;  // a diagnosis aid: each one
      if (log) REXLOG_INFO("[native_x_renderer] D140: resolve at {:#x} written to the mirror", address);
      // D530: the particles' light kept as one (the user, 13 Dec 2026: "I think it's mostly the smoke from explosion
      // that is flickering", from before that day's work). The game resolves it into three buffers in turn, and each
      // frame's light pass reads the buffer it is about to write (written three frames before) and steps each
      // particle's value from there: three chains of the same particles, apart by their spawning and stepping (run
      // boom11, NXR_D140_VALUES: means 0.237, 0.229 and 0.234 over 875, 868 and 874 particles in three frames in a
      // row), and the smoke's light took each in turn (an every-frame dump, boom8: the smoke's puffs lighter and
      // darker by which buffer the frame read, a three-frame beat). Each resolve is now copied into the other buffers
      // of the ring too (the same size and format, read as vertices, resolved in the last 8 frames), so that the next
      // frame's pass steps on from the newest: one chain (the pass reads the old values as vertices, from the
      // mirror, so they are written there as well as into the textures). NXR_D140_RING=0 (a diagnosis aid): as before.
      {
        struct RingBuffer {
          uint32_t address, width, height, format;
          uint64_t frame;
        };
        static std::array<RingBuffer, 6> ring{};
        static const bool ring_on = [] {
          const char* v = std::getenv("NXR_D140_RING");
          return !(v && *v == '0');
        }();
        const uint64_t now = g_device->frames_presented();
        RingBuffer* mine = nullptr;
        for (RingBuffer& r : ring)
          if (r.address == address) mine = &r;
        if (!mine) {
          mine = &ring[0];
          for (RingBuffer& r : ring)
            if (r.frame < mine->frame) mine = &r;
        }
        *mine = {address, width, height, format, now};
        using namespace Diligent;
        const TextureDesc& from = target->texture->GetDesc();
        for (const RingBuffer& r : ring) {
          if (!ring_on || &r == mine || !r.address || now - r.frame > 8 || r.width != width || r.height != height ||
              r.format != format)
            continue;
          ResolvedTexture* other = g_resolved.FindNewest(r.address, false);
          if (!other || other == target || !other->texture || !other->vertex_data) continue;
          const TextureDesc& to = other->texture->GetDesc();
          if (to.Width != from.Width || to.Height != from.Height || to.Format != from.Format) continue;
          CopyTextureAttribs copy{target->texture, RESOURCE_STATE_TRANSITION_MODE_TRANSITION, other->texture,
                                  RESOURCE_STATE_TRANSITION_MODE_TRANSITION};
          g_device->context()->CopyTexture(copy);
          // And into its memory in the mirror: the light pass reads the old values as vertices from there.
          Blitter::MirrorWrite also = write;
          also.address = r.address;
          memory->EnsureMirror(also.address, uint32_t(std::min<uint64_t>(uint64_t((also.pitch + 31) & ~31u) * ((also.height + 31) & ~31u) * 16, 0x20000000u)));
          uint32_t also_base = 0;
          IBufferView* also_view = memory->WriteView(also.address, &also_base);
          also.address -= also_base;
          g_blit.WriteToMirror(g_device->context(), target->ArrayView(), memory->buffer(), also_view, also);
          static bool said = false;
          if (!said) {
            said = true;
            REXLOG_INFO("[native_x_renderer] D530: a resolve read as vertices ({:#x}, {}x{}) copied into the other "
                        "buffers of its ring too ({:#x} first): one chain of the particles' light", address, width,
                        height, r.address);
          }
          if (g_draw) g_draw->TargetsChanged();  // (the compute pass bound its own)
        }
      }
      // NXR_D140_VALUES (a diagnosis aid, D530): each resolve's texels read back (waits for the GPU): how many are
      // not zero and their mean, by component.
      static const bool values = std::getenv("NXR_D140_VALUES") != nullptr;
      if (values && target->texture) {
        using namespace Diligent;
        static RefCntAutoPtr<ITexture> staging;
        const TextureDesc& have = target->texture->GetDesc();
        if (!staging || staging->GetDesc().Width != have.Width || staging->GetDesc().Height != have.Height ||
            staging->GetDesc().Format != have.Format) {
          staging.Release();
          TextureDesc t;
          t.Name = "NativeXRenderer D140 values";
          t.Type = RESOURCE_DIM_TEX_2D;
          t.Width = have.Width, t.Height = have.Height, t.Format = have.Format;
          t.Usage = USAGE_STAGING;
          t.CPUAccessFlags = CPU_ACCESS_READ;
          g_device->device()->CreateTexture(t, nullptr, &staging);
        }
        if (staging && have.Format == TEX_FORMAT_RGBA32_FLOAT) {
          CopyTextureAttribs copy{target->texture, RESOURCE_STATE_TRANSITION_MODE_TRANSITION, staging,
                                  RESOURCE_STATE_TRANSITION_MODE_TRANSITION};
          copy.SrcSlice = 0;
          g_device->context()->CopyTexture(copy);
          g_device->context()->WaitForIdle();
          MappedTextureSubresource m;
          g_device->context()->MapTextureSubresource(staging, 0, 0, MAP_READ, MAP_FLAG_NONE, nullptr, m);
          if (m.pData) {
            double sum[4] = {}, lo = 1e30, hi = -1e30;
            uint32_t set = 0;
            for (uint32_t y = 0; y < have.Height; ++y) {
              const float* row = reinterpret_cast<const float*>(static_cast<const uint8_t*>(m.pData) + size_t(y) * m.Stride);
              for (uint32_t x = 0; x < have.Width; ++x) {
                const float* p = row + x * 4;
                if (p[0] == 0.0f && p[1] == 0.0f && p[2] == 0.0f && p[3] == 0.0f) continue;
                ++set;
                for (int c = 0; c < 4; ++c) sum[c] += p[c];
                lo = std::min<double>(lo, p[0]), hi = std::max<double>(hi, p[0]);
              }
            }
            g_device->context()->UnmapTextureSubresource(staging, 0, 0);
            const double n = set ? double(set) : 1.0;
            REXLOG_INFO("[native_x_renderer] D140 values: frame {} resolve {:#x}: {} set, mean {:.4f} {:.4f} {:.4f} "
                        "{:.4f}, x {:.4f} to {:.4f}", g_device->frames_presented(), address, set, sum[0] / n,
                        sum[1] / n, sum[2] / n, sum[3] / n, set ? lo : 0.0, set ? hi : 0.0);
          }
        }
      }
    } else {
      static bool logged = false;
      if (!logged) {
        logged = true;
        REXLOG_WARN("[native_x_renderer] D140: a resolve read as vertices, guest format {}, is not written to the guest "
                    "memory mirror (only 32-bit float formats are)", format);
      }
    }
  }
  ++g_stats.resolves;
}

// BeginTiling(dev, flags, count, tileRects*, clearColor*, Z (f1), stencil). The tile rectangles are
// D3DRECTs (x1, y1, x2, y2) in the coordinates of the whole image. The GPU replays the pass once per tile
// into surfaces of one tile's size, and the game resolves each tile's rectangle (POTCAWE, GRAW). NativeXRenderer
// draws the pass once: the surfaces bound in it get host targets of the size the tiles cover together, and
// each tile's resolve copies its own rectangle from there (D60).
void ExecuteBeginTiling(const Command& c) {
  RendererTime time;
  g_tiling = true;
  g_tiled_width = c.width;
  g_tiled_height = c.height;
  static uint32_t logged_width = 0, logged_height = 0;
  if (g_tiled_width != logged_width || g_tiled_height != logged_height) {
    logged_width = g_tiled_width;
    logged_height = g_tiled_height;
    REXLOG_INFO("[native_x_renderer] a tiled pass of {} tiles: drawn once, into targets of {}x{}", c.count,
                g_tiled_width, g_tiled_height);
  }
}

// EndTiling(dev, resolveFlags, resolveRects*, destTexture, clearColor*, Z (f1), stencil, params): a game can
// let it resolve the tiles. POTCAWE and GRAW resolve each tile themselves and pass no destination.
void ExecuteEndTiling(const Command& c) {
  RendererTime time;
  g_tiling = false;
  static bool logged = false;
  if (c.on && !logged) {
    logged = true;
    REXLOG_WARN("[native_x_renderer] EndTiling with a resolve destination: not supported yet");
  }
}

// Query Issue(query, flags): D3DISSUE_BEGIN (2) or D3DISSUE_END (1). An occlusion query's Issue points an
// EVENT_WRITE_ZPD at its sample counts (RB_SAMPLE_COUNT_ADDR: a normal packet with one tile, one
// bin-predicated packet per tile with several; the last is the last tile's block, which the end marker
// is in); other query types write none.
void ExecuteQuery(const Command& c) {
  RendererTime time;
  uint32_t flags = c.r[1];
  if (flags & 2) {
    // Samples are reported at the game's scale: from the scale of the targets the query's draws go to, the
    // reduced one in an upscaled view (D49).
    const RenderScale& scale = g_reduced && (g_scene_view || g_auto_reduced) ? g_reduced_scale : g_scale;
    // With host MSAA the view's draws count every sample of a pixel.
    g_queries.SetSampleScale(double(scale.x) * double(scale.y) * double(MsaaSetting()));
    g_queries.Begin(g_device->context());
  } else if (flags & 1) {
    g_queries.End(g_device->context(), c.address);
  }
}

// The game's aspect box (D43) and its views (D47), in the order of its draws.
void ExecuteAspectBox(const Command& c) { g_aspect_box = c.on && g_aspect_factor != 1.0; }

// With the views found from the draws (D119) the hooks' are not followed; the matrix is kept for the log's comparison
// with the camera vote (D118).
void ExecuteBeginView(const Command& c) {
  if (g_auto_views) {
    if (c.has_matrix) g_scene_view_projection = c.matrix;
    return;
  }
  g_scene_view = c.has_matrix;
  if (g_scene_view) g_scene_view_projection = c.matrix;
  g_scene_color = g_scene_depth = nullptr;
  if (g_scene_view && g_device) g_sections.Begin(g_device->device(), g_device->context(), SectionTimers::kMainView);
}

// The main 3D view's end: DLSS or FSR 3.1 on its color and depth, before the game's post-processing reads them.
// D279: the sun's rays over the finished view (sun_rays.h), before the game's bloom and composite. Where the sun is in
// the view comes from the view's camera (NoteViewCamera, its terrain's) and the light's direction: the hour's sun,
// or at night its moon, with the day and night on, else the game's own. `soft`: the view's colour, as the depth of
// field's.
bool ApplySunRays(HostTarget* soft) {
  const int mode = REXCVAR_GET(native_x_renderer_sun_rays);
  static const bool log = [] {
    const char* v = std::getenv("NXR_SUN_RAYS_LOG");
    return v && *v == '1';
  }();
  static uint64_t said_at = 0;
  const bool say = log && (g_device->frames_presented() >= said_at + 600 || g_device->frames_presented() == said_at);
  if (say) said_at = g_device->frames_presented();
  const bool flare_on = REXCVAR_GET(native_x_renderer_sun_flare);
  if ((mode <= 0 && !flare_on) || !soft || !soft->texture || !g_scene_depth || !g_scene_depth->srv || !g_scene_depth->texture ||
      g_sun_rays_state < 0 || g_view_camera.frame != g_device->frames_presented()) {
    if (say)
      REXLOG_INFO("[native_x_renderer] sun rays: not drawn (mode {}, colour {}, depth {}, state {}, this frame's camera {})", mode,
                  soft && soft->texture ? "there" : "none", g_scene_depth && g_scene_depth->srv ? "there" : "none",
                  g_sun_rays_state, g_view_camera.frame == g_device->frames_presented() ? "taken" : "none");
    return false;
  }
  const WorldState world = World();
  float to_sun[3] = {0.0f, 1.0f, 0.0f}, tint[3] = {1.0f, 0.96f, 0.88f};
  // Of the sky's own light near the sun (the user, 30 Nov 2026: "Drop the strong option, just have off and on (0.95)
  // for sun, but the moon rays and moon's brightness should be softer at maybe 0.65").
  float strength = mode > 0 ? 0.95f : 0.0f;
  float flare = flare_on ? 1.0f : 0.0f;
  bool moon = false;
  if (world.day_night) {
    const SkyLight at = SkyLightAt(world.hour, world.weather);
    const float rad = 3.14159265f / 180.0f;
    const float el = at.sun_elevation * rad, az = (SkyNoonAzimuth() - at.sun_turn) * rad;
    to_sun[0] = std::cos(el) * std::sin(az), to_sun[1] = std::sin(el), to_sun[2] = std::cos(el) * std::cos(az);
    if (at.sun_elevation > -3.0f) {
      // None once the sun is down; the low sun's warmth from the hour's light (its largest part made 1).
      strength *= std::clamp((at.sun_elevation + 2.0f) / 6.0f, 0.0f, 1.0f);
      flare *= std::clamp((at.sun_elevation + 1.0f) / 4.0f, 0.0f, 1.0f);
      const float most = std::max({at.key[0], at.key[1], at.key[2], 1e-3f});
      for (int i = 0; i < 3; ++i) tint[i] = 0.35f + 0.65f * at.key[i] / most;
    } else {
      // The moon's (the user, 30 Nov 2026: "I'd also like to have rays for the moon light too"): it stands opposite
      // the sun (sky.cpp's moon_dir), its rays there from 4 degrees up, whole from 12, in its own pale blue. They are
      // of the night sky's own light, so as faint beside the day's as the night is.
      moon = true;
      flare = 0.0f;  // (the sun's only)
      for (int i = 0; i < 3; ++i) to_sun[i] = -to_sun[i];
      // 0.65, and little of it over the moon itself (SunRays::Inputs::disc): at 0.95 the glow hid its face (run
      // moonrays2).
      strength = 0.65f * std::clamp((-at.sun_elevation - 4.0f) / 8.0f, 0.0f, 1.0f);
      if (SkyDated()) {  // D662: from the moon where it is, none once it has set, less from a thin one
        float power = 1.0f;
        NightLightFrom(world.hour, to_sun, power);
        strength *= std::clamp((power - 0.45f) / 0.55f, 0.0f, 1.0f);
      }
      tint[0] = 0.72f, tint[1] = 0.84f, tint[2] = 1.0f;
    }
  } else {
    float dir[3];
    if (!g_draw || !g_draw->GameLightDir(dir)) return false;
    const float len = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
    if (!(len > 1e-3f)) return false;
    for (int i = 0; i < 3; ++i) to_sun[i] = dir[i] / len;
  }
  // Under an overcast there is no sun to throw them.
  const float cover = std::clamp((world.weather - 0.4f) / 0.45f, 0.0f, 1.0f);
  strength *= 1.0f - cover * cover * (3.0f - 2.0f * cover);
  flare *= 1.0f - cover * cover * (3.0f - 2.0f * cover);
  // The sun in the view: its direction through the camera (clip x, y and w), then to the view's 0 to 1.
  const NightCamera& cam = g_view_camera;
  float clip[3] = {};
  for (int i = 0; i < 3; ++i) {
    clip[0] += cam.wvp[0][i] * to_sun[i], clip[1] += cam.wvp[1][i] * to_sun[i], clip[2] += cam.wvp[3][i] * to_sun[i];
  }
  if (say)
    REXLOG_INFO("[native_x_renderer] sun rays: the {} toward {:.3f} {:.3f} {:.3f}, clip {:.3f} {:.3f} w {:.3f}{}", moon ? "moon" : "sun",
                to_sun[0], to_sun[1], to_sun[2], clip[0], clip[1], clip[2], clip[2] > 1e-4f ? "" : " (behind the camera)");
  if (say)
    REXLOG_INFO("[native_x_renderer] sun rays: camera rows x {:.3f} {:.3f} {:.3f} {:.1f}, y {:.3f} {:.3f} {:.3f} {:.1f}, w {:.3f} {:.3f} "
                "{:.3f} {:.1f}; view {:.0f}x{:.0f}, colour {}x{}, {} views' cameras this frame",
                cam.wvp[0][0], cam.wvp[0][1], cam.wvp[0][2], cam.wvp[0][3], cam.wvp[1][0], cam.wvp[1][1], cam.wvp[1][2],
                cam.wvp[1][3], cam.wvp[3][0], cam.wvp[3][1], cam.wvp[3][2], cam.wvp[3][3], cam.view_width, cam.view_height,
                soft->texture->GetDesc().Width, soft->texture->GetDesc().Height, g_view_camera_notes);
  float to_ndc[4];
  if (!(clip[2] > 1e-4f) ||
      !NightToNdc(to_ndc, 1.0f, 1.0f, cam.view_width, cam.view_height, cam.viewport, cam.ndc_scale, cam.ndc_offset) ||
      to_ndc[0] == 0.0f || to_ndc[1] == 0.0f)
    return false;  // (behind the camera)
  SunRays::Inputs in;
  in.sun[0] = (clip[0] / clip[2] - to_ndc[2]) / to_ndc[0];
  in.sun[1] = (clip[1] / clip[2] - to_ndc[3]) / to_ndc[1];
  // Off the screen the rays fade: none from half a view away.
  const float off = std::max({std::abs(in.sun[0] - 0.5f) - 0.5f, std::abs(in.sun[1] - 0.5f) - 0.5f, 0.0f});
  const float away = std::clamp(off / 0.5f, 0.0f, 1.0f);
  strength *= 1.0f - away * away * (3.0f - 2.0f * away);
  static const int show = [] {
    const char* v = std::getenv("NXR_SUN_RAYS_SHOW");
    return v && *v ? std::atoi(v) : 0;
  }();
  if (say)
    REXLOG_INFO("[native_x_renderer] sun rays: the sun at {:.3f} {:.3f} in the view, strength {:.2f}, the world's depth {}", in.sun[0],
                in.sun[1], strength, g_night_world && g_night_world_frame == g_device->frames_presented() ? "taken" : "none");
  if (strength <= 0.003f && flare <= 0.003f) return false;
  if (g_sun_rays_state == 0) g_sun_rays_state = g_sun_rays.Load(g_device->device()) ? 1 : -1;
  if (g_sun_rays_state != 1) return false;
  MsaaWrite(soft);
  MsaaRead(g_scene_depth);
  const TextureDesc& depth = g_scene_depth->texture->GetDesc();
  in.color = soft->texture;
  in.width = soft->scale.HostWidth(g_profile->output_width);
  in.height = soft->scale.HostHeight(g_profile->output_height);
  in.depth = g_scene_depth->srv;
  in.depth_uv[0] = float(g_scene_depth->scale.HostWidth(g_profile->output_width)) / float(depth.Width);
  in.depth_uv[1] = float(g_scene_depth->scale.HostHeight(g_profile->output_height)) / float(depth.Height);
  if (g_night_world && g_night_world_frame == g_device->frames_presented()) {
    in.world = g_night_world->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
    in.world_uv[0] = g_night_world_uv[0], in.world_uv[1] = g_night_world_uv[1];
  }
  in.strength = strength;
  in.flare = flare > 0.003f ? flare : 0.0f;
  in.disc = moon ? 0.03f : 0.0f;  // (the moon is 3 degrees across in a view some 75 high: 0.02 of its height in radius)
  for (int i = 0; i < 3; ++i) in.tint[i] = tint[i];
  in.show = show;
  // D284 (NXR_SUN_RAYS_OLD=1: all the sky's light alike, as before).
  static const bool old_rays = [] {
    const char* v = std::getenv("NXR_SUN_RAYS_OLD");
    return v && *v == '1';
  }();
  in.bright = !moon && world.day_night && SkyOn() && !old_rays ? g_own_sky.SunDiscLight() : 0.0f;
  return g_sun_rays.Apply(g_device->context(), in);
}

void UpscaleScene() {
  if (!g_scene_view) return;
  g_marks.Mark(g_device->device(), g_device->context(), kMarkViewEnd);
  g_scene_view = false;
  g_view_ended = true;
  RendererTime time(&g_phase.effects);
  // DLSS submits the command buffer (upscaler.cpp), which an open occlusion query forbids.
  bool upscaled = false;
  // With an upscaling mode, a view drawn at the render scale (the first after a frame without one, D121) is left as
  // drawn: the upscaler takes the reduced size.
  bool sized = !g_reduced || (g_scene_color && g_scene_color->reduced);
  if (!sized && g_camera_vote && g_draw) {
    Mat4d unused;
    uint32_t votes = 0, offers = 0;
    g_draw->TakeCameraVote(unused, votes, offers);  // its offers are not the next view's
  }
  if (g_temporal && sized && g_scene_color && g_scene_depth && g_scene_depth->srv &&
      !(g_queries_on && g_queries.open())) {
    // DLSS's result goes to the scene color at the render scale: the target itself, or for a reduced one the
    // surface's target at the render scale (D49).
    HostTarget* output = g_scene_color->reduced ? g_targets.Get(g_scene_color_surface) : g_scene_color;
    MsaaWrite(output);
    MsaaWrite(g_scene_color);
    MsaaRead(g_scene_depth);
    // The camera vote of this view's draws (D118).
    Mat4d vote;
    bool voted = false;
    if (g_camera_vote && g_draw) {
      uint32_t votes = 0, offers = 0;
      voted = g_draw->TakeCameraVote(vote, votes, offers);
      if (voted) g_blur_vote = vote, g_blur_voted = true;
      ++g_vote_stats.applications;
      if (voted) {
        ++g_vote_stats.voted;
        g_vote_stats.offers += offers;
        g_vote_stats.votes += votes;
      }
      // D811: a camera cut seen in the vote. Battlefield's views come without a camera matrix (the view hook's is never
      // there), so the camera's motion is the vote's; across a jump (the kill cam, a spawn, a scripted camera) the
      // new place's draws have no match in the last frame and the winner is the few that move with the camera (the
      // sky, the weapon), voting for a still camera. Hundreds of draws agree in a normal frame: the winner's votes
      // falling under an eighth of their recent average is a cut.
      // After a cut the average starts again from the new place's count (one cut per jump, not one a frame while the
      // average of the old place decays).
      static double vote_average = 0.0;
      if (voted) {
        if (vote_average >= 32.0 && double(votes) * 8.0 < vote_average) {
          g_upscaler.NoteCameraCut(votes, vote_average);
          vote_average = double(votes);
        } else {
          vote_average = vote_average == 0.0 ? double(votes) : vote_average * 0.9 + double(votes) * 0.1;
        }
      }
    }
    // D824: the world's depth from before the first-person weapon's draws cleared the view's (D162's copy, this
    // frame's), with the world's depth range (the camera vote's).
    Upscaler::WorldDepth world;
    if (REXCVAR_GET(native_x_renderer_upscaler_world_depth) && g_night_world && g_draw &&
        g_night_world_frame == g_device->frames_presented() && g_draw->vote_z_min() != g_draw->vote_z_max()) {
      world.srv = g_night_world->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
      world.z_min = g_draw->vote_z_min();
      world.z_max = g_draw->vote_z_max();
      g_draw->VoteProjection(world.projection, world.weapon_projection, world.weapon_z);  // D827
    }
    if (output) {  // NXR_STAGE_DUMP: what the upscaler is given, and its mask as given (D835's weather in it)
      g_device->DumpStage("input", g_scene_color->texture);
      g_device->DumpStage("mask", g_upscaler.reactive_mask());
    }
    upscaled = output && Timed(SectionTimers::kUpscale, [&] { return g_upscaler.Apply(g_device->context(), g_scene_color->texture, g_scene_depth->texture,
                                          g_scene_depth->srv, output->texture, g_scene_view_projection,
                                          g_draw ? g_draw->jittered_z_min() : 0.0f,
                                          g_draw ? g_draw->jittered_z_max() : 1.0f, [](ITextureView* motion, ITextureView* depth) {
                                            if (g_draw) g_draw->DrawObjectMotion(motion, depth ? depth : g_scene_depth->view);
                                          }, voted ? &vote : nullptr, world.srv ? &world : nullptr); });
    // Frame generation's inputs (D123), prepared at Present.
    if (upscaled && g_frame_generation && g_upscaler.frame_inputs().depth) {
      g_frame_inputs = g_upscaler.frame_inputs();
      g_frame_inputs_valid = true;
      // A view found from the draws has no view matrix: the camera from its first draw's (D124).
      if (g_auto_views && g_draw) {
        const Mat4d& m = g_draw->scene_start_matrix();
        std::array<float, 16> rows;
        for (int r = 0; r < 4; ++r) {
          for (int c = 0; c < 4; ++c) rows[r * 4 + c] = float(m[c * 4 + r]);
        }
        CameraFromViewProjection(rows, g_frame_inputs.camera_near, g_frame_inputs.camera_far, g_frame_inputs.fov_y);
        static bool logged = false;
        if (!logged) {
          logged = true;
          REXLOG_INFO("[native_x_renderer] frame generation: the camera from the view's first draw: near {:.3f}, far "
                      "{:.1f}, vertical field of view {:.1f} degrees (D124)",
                      g_frame_inputs.camera_near, g_frame_inputs.camera_far, g_frame_inputs.fov_y * 57.29578f);
        }
      }
    }
    if (upscaled) g_device->DumpStage("motion", g_upscaler.motion_vectors());  // NXR_STAGE_DUMP (D824)
    if (upscaled && g_upscaler.last_vote_difference_px() >= 0.0) {
      ++g_vote_stats.compared;
      g_vote_stats.difference += g_upscaler.last_vote_difference_px();
      g_vote_stats.max_difference = std::max(g_vote_stats.max_difference, g_upscaler.last_vote_difference_px());
    }
    if (g_draw) g_draw->TargetsChanged();
  }
  g_marks.Mark(g_device->device(), g_device->context(), kMarkUpscaled);
  // D826: the lens over the upscaled image (the view's colour itself when the upscale did not run), where it was
  // without an upscaler: before the motion blur.
  if (g_lens_after_upscale) {
    g_lens_after_upscale = false;
    ApplyLensPass(upscaled && g_scene_color && g_scene_color->reduced ? g_targets.Get(g_scene_color_surface) : g_scene_color);
  }
  // Motion blur (motion_blur.h): on the view's colour as the game's post-processing will read it (the upscaled image
  // with an upscaler), from the view's depth, the camera vote and the objects' own motion.
  if (const int taps = MotionBlurTaps(); taps > 0 && g_scene_color && g_scene_depth && g_scene_depth->srv && g_draw &&
                                         g_motion_blur_state >= 0 && !(g_queries_on && g_queries.open())) {
    if (g_motion_blur_state == 0) g_motion_blur_state = g_motion_blur.Load(g_device->device()) ? 1 : -1;
    // Without an upscaler or ambient occlusion nobody took the camera vote yet.
    if (!g_blur_voted && g_camera_vote && !g_temporal) {
      uint32_t votes = 0, offers = 0;
      g_blur_voted = g_draw->TakeCameraVote(g_blur_vote, votes, offers);
    }
    HostTarget* blurred = upscaled && g_scene_color->reduced ? g_targets.Get(g_scene_color_surface) : g_scene_color;
    const auto now = std::chrono::steady_clock::now();
    const float seconds = g_blur_last.time_since_epoch().count() ? std::chrono::duration<float>(now - g_blur_last).count() : 1.0f / 60.0f;
    g_blur_last = now;
    if (g_motion_blur_state == 1 && blurred && blurred->texture && seconds < 0.25f) {
      MsaaWrite(blurred);
      MsaaRead(g_scene_depth);
      MotionBlur::Inputs in;
      in.color = blurred->texture;
      in.depth = g_scene_depth->texture;
      in.depth_srv = g_scene_depth->srv;
      in.width = blurred->scale.HostWidth(g_profile->output_width);
      in.height = blurred->scale.HostHeight(g_profile->output_height);
      in.depth_width = g_scene_depth->scale.HostWidth(g_profile->output_width);
      in.depth_height = g_scene_depth->scale.HostHeight(g_profile->output_height);
      in.reprojection = g_blur_voted ? &g_blur_vote : nullptr;
      in.z_min = g_draw->vote_z_min();
      in.z_max = g_draw->vote_z_max();
      // D828: the world's depth from before the weapon's draws (D162's copy, this frame's, the depth's size).
      if (REXCVAR_GET(native_x_renderer_motion_blur_world_depth) && g_night_world &&
          g_night_world_frame == g_device->frames_presented() && in.z_min != in.z_max &&
          g_night_world->GetDesc().Width == g_scene_depth->texture->GetDesc().Width &&
          g_night_world->GetDesc().Height == g_scene_depth->texture->GetDesc().Height)
        in.world_srv = g_night_world->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
      // D828: the upscaler's motion vectors of this frame (the camera's with the world's depth, and the objects' own:
      // its object motion took this frame's motion draws, so the blur's own would have none).
      if (upscaled && REXCVAR_GET(native_x_renderer_motion_blur_world_depth)) in.motion = g_upscaler.motion_vectors();
      {
        static auto at = std::chrono::steady_clock::now() - std::chrono::seconds(60);
        if (now - at > std::chrono::seconds(10)) {
          at = now;
          REXLOG_INFO("[native_x_renderer] motion blur: camera vote {}, the world's depth range {:.5f} to {:.5f} (the last draw's {:.5f} to {:.5f}), frame {:.1f} ms; "
                      "the world's depth copy {}, the upscaler's motion vectors taken {} times since (D828)",
                      g_blur_voted ? "taken" : "none", in.z_min, in.z_max, g_draw->jittered_z_min(), g_draw->jittered_z_max(), seconds * 1000.0f,
                      in.world_srv ? "read" : "not read", g_motion_blur.TakeReused());
        }
      }
      // Not while the game says so (SetObjectMotionBlurPaused: a vehicle's outside view turned round it by free look).
      if (REXCVAR_GET(native_x_renderer_motion_blur_objects) && !ObjectMotionBlurPaused())
        in.object_motion = [](ITextureView* motion) {
          // D828: against the upscaler's combined depth (D824) when it was made this frame: the view's alone, on foot,
          // holds only the weapon, and no world object's motion passed its equal depth test.
          ITextureView* combined = g_temporal ? g_upscaler.combined_depth() : nullptr;
          if (g_draw) g_draw->DrawObjectMotion(motion, combined ? combined : g_scene_depth->view);
        };
      in.strength = float(std::clamp(REXCVAR_GET(native_x_renderer_motion_blur_strength), 0.0, 100.0) / 100.0);
      in.samples = taps;
      in.frame_seconds = seconds;
      if (Timed(SectionTimers::kMotionBlur, [&] { return g_motion_blur.Apply(g_device->context(), in); })) g_draw->TargetsChanged();
    }
  }
  g_blur_voted = false;
  // Depth of field (dof.h): while the player aims down the sights, after the motion blur.
  if (const float ads = REXCVAR_GET(native_x_renderer_ads_dof) ? AdsBlendNow() : 0.0f;
      ads > 0.01f && g_scene_color && g_scene_depth && g_scene_depth->srv && g_draw && g_dof_state >= 0 &&
      !(g_queries_on && g_queries.open())) {
    if (g_dof_state == 0) g_dof_state = g_dof.Load(g_device->device()) ? 1 : -1;
    HostTarget* soft = upscaled && g_scene_color->reduced ? g_targets.Get(g_scene_color_surface) : g_scene_color;
    if (g_dof_state == 1 && soft && soft->texture) {
      MsaaWrite(soft);
      MsaaRead(g_scene_depth);
      const std::string quality = REXCVAR_GET(native_x_renderer_dof_quality);
      DepthOfField::Inputs in;
      in.color = soft->texture;
      in.depth = g_scene_depth->texture;
      in.depth_srv = g_scene_depth->srv;
      in.width = soft->scale.HostWidth(g_profile->output_width);
      in.height = soft->scale.HostHeight(g_profile->output_height);
      in.depth_width = g_scene_depth->scale.HostWidth(g_profile->output_width);
      in.depth_height = g_scene_depth->scale.HostHeight(g_profile->output_height);
      in.blend = ads;
      in.taps = quality == "low" ? 24 : quality == "high" ? 80 : 48;
      if (Timed(SectionTimers::kDof, [&] { return g_dof.Apply(g_device->context(), in); })) g_draw->TargetsChanged();
    }
  }
  // D279: the sun's rays, after the depth of field (sharp shafts over a soft gun read better than shafts blurred
  // with it).
  if (SunRaysOn() && g_scene_color && g_scene_depth && g_draw && !(g_queries_on && g_queries.open())) {
    HostTarget* soft = upscaled && g_scene_color->reduced ? g_targets.Get(g_scene_color_surface) : g_scene_color;
    if (ApplySunRays(soft)) g_draw->TargetsChanged();
  }
  // A developer's weapon export (weapon_export.h): its textures read back here, where the context is used directly.
  if (WeaponExportOn()) WeaponExportFlush(g_device->device(), g_device->context());
  // The player's weapon skin's subtle blue bloom round its arcs (weapon_skin.h), after the depth of field.
  if (WeaponSkinNow() && g_scene_color && g_scene_depth && g_scene_depth->srv && !(g_queries_on && g_queries.open())) {
    HostTarget* soft = upscaled && g_scene_color->reduced ? g_targets.Get(g_scene_color_surface) : g_scene_color;
    if (soft && soft->texture) {
      MsaaWrite(soft);
      MsaaRead(g_scene_depth);
      WeaponSkinBloomInputs in;
      in.color = soft->texture;
      in.depth_srv = g_scene_depth->srv;
      in.width = soft->scale.HostWidth(g_profile->output_width);
      in.height = soft->scale.HostHeight(g_profile->output_height);
      in.depth_width = g_scene_depth->scale.HostWidth(g_profile->output_width);
      in.depth_height = g_scene_depth->scale.HostHeight(g_profile->output_height);
      in.ads = AdsBlendNow();
      in.dark = NightLightsAmount();
      if (g_draw) in.px = g_draw->weapon_px(), in.py = g_draw->weapon_py();
      // The storm's light on the gun's own mesh: the gun's draws again, into a target of the depth's size.
      if (g_draw && g_scene_depth->view && g_scene_depth->texture) {
        const TextureDesc& depth_size = g_scene_depth->texture->GetDesc();
        if (ITextureView* over = WeaponSkinOverTarget(g_device->device(), depth_size.Width, depth_size.Height))
          g_draw->DrawSkinOver(over, g_scene_depth->view);
      }
      // By night the overlay goes over the picture after the night pass instead (at the game's composite, below):
      // before it, the night's lamps lit the cloud as a surface, a tan haze brighter than the gun (run skin15_night).
      if (NightPassOn()) {
        in.color = nullptr;
        in.after_night = true;
        g_skin_overlay = in;
        g_skin_overlay_frame = g_device->frames_presented();
      } else if (Timed(SectionTimers::kSkinBloom, [&] { return WeaponSkinBloom(g_device->device(), g_device->context(), in); })) {
        g_draw->TargetsChanged();
      }
    }
  }
  PromoteReduced(upscaled ? g_scene_color : nullptr);
  g_marks.Mark(g_device->device(), g_device->context(), kMarkEffects);
  // D162: the view's depth for the night at the scene's copy, which follows in this frame.
  // D168: the picture in picture scope's too, to leave the first person weapon out of the view it remembers.
  if ((NightLightsPass() || g_scope_watch) && g_scene_depth && g_scene_depth->srv &&
      g_scene_depth->texture) {
    const TextureDesc& depth = g_scene_depth->texture->GetDesc();
    MsaaRead(g_scene_depth);
    g_night_depth = g_scene_depth->srv;
    g_night_depth_uv[0] = float(g_scene_depth->scale.HostWidth(g_profile->output_width)) / float(depth.Width);
    g_night_depth_uv[1] = float(g_scene_depth->scale.HostHeight(g_profile->output_height)) / float(depth.Height);
    g_night_depth_frame = g_device->frames_presented();
  }
  g_scene_color = g_scene_depth = nullptr;
}

void ExecuteEndViewGeometry() {
  if (g_device) g_sections.End(g_device->context(), SectionTimers::kMainView);
  if (!g_auto_views) UpscaleScene();
}

// Composes the frame into `back_buffer` (the swap chain's, or a frame image of its size, D86).
bool EnsureFrameImage(FrameImage& image);

// The guest's picture `srv` (`width` x `height`, of guest texture format `format`, read with `swizzle`) into `target`
// (the window's size): through the guest's gamma ramp at the picture's size (D36), then scaled into the window,
// letterboxed to its aspect ratio; the area it covers into g_present_area. Black alone without a picture.
// `measure`: the frame's own picture (false: frame generation's second picture of the frame, which takes the first's
// flash limiter gains, D1201).
void ComposePicture(ITextureView* srv, uint32_t width, uint32_t height, uint32_t format, uint32_t swizzle,
                    ITextureView* target, bool measure = true) {
  auto* context = g_device->context();
  Blitter::Options options;
  ITextureView* source = nullptr;
  bool gamma_applied = false;
  if (srv) {
    options.swizzle = swizzle;
    source = srv;
    if (ITextureView* gamma = g_gamma.Apply(context, g_blit, srv, width, height, format, options.swizzle)) {
      source = gamma;
      options.swizzle = Blitter::Options{}.swizzle;
      gamma_applied = true;
      // D1201, D1211: reduce flashing lights and the colour-blind filter, on the picture after the ramp (the game's HUD
      // included, our menus not). Nothing at all when both are off.
      if (measure) UpdateFlashLevel();
      if (ITextureView* comfort = g_comfort.Apply(g_device->device(), context, gamma, width, height, measure))
        source = comfort;
    }
  }
  const float black[4] = {0, 0, 0, 1};
  context->SetRenderTargets(1, &target, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  context->ClearRenderTarget(target, black, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  if (!srv) return;
  // Letterbox: keep the picture's aspect ratio in the window.
  const auto& desc = g_device->swap_chain()->GetDesc();
  float scale = std::min(float(desc.Width) / float(width), float(desc.Height) / float(height));
  uint32_t scaled_width = uint32_t(float(width) * scale), scaled_height = uint32_t(float(height) * scale);
  Blitter::Rect from{0, 0, width, height};
  Blitter::Rect to{int32_t((desc.Width - scaled_width) / 2), int32_t((desc.Height - scaled_height) / 2), scaled_width,
                   scaled_height};
  g_present_area[0] = to.x;
  g_present_area[1] = to.y;
  g_present_area[2] = int32_t(to.width);
  g_present_area[3] = int32_t(to.height);
  // FSR 1, NIS or CAS (D115) take the image after the gamma ramp, its swizzle applied; the stretch otherwise.
  if (gamma_applied && g_scaling.Apply(context, g_blit, source, width, height, target, to)) return;
  g_blit.Copy(context, source, Blitter::Source::kColorScaled, from, target, to, options);
}

void PresentFrontBuffer(const Command& c, ITextureView* back_buffer) {
  if (g_draw) g_draw->TargetsChanged();
  ResolvedTexture* front = nullptr;
  uint32_t fetch1 = 0;
  if (c.has_texture) {
    fetch1 = c.fetch[1];
    const uint32_t address = GpuAddress(fetch1 & 0xFFFFF000u);
    front = g_resolved.FindNewest(address);
    // Rendering plan stage 3 G (5 Dec 2026, issue 122: a black screen with the game running after a respawn, the
    // scaling step run 0 times in 1,800 frames): nothing resolved at the address the game presents gives black. Counted
    // and logged; after 30 frames in a row (a fade's short black stays), the newest picture at the last front buffer
    // address that had one is shown instead, until the game's own has one again.
    static uint32_t last_address = 0, missing_in_a_row = 0;
    static uint64_t missing = 0, fell_back = 0;
    if (front) {
      last_address = address;
      if (missing_in_a_row >= 30)
        REXLOG_INFO("[native_x_renderer] present: the front buffer {:08X} has a picture again after {} frames",
                    address, missing_in_a_row);
      missing_in_a_row = 0;
    } else {
      ++missing_in_a_row;
      if (++missing <= 8 || (missing & (missing - 1)) == 0)
        REXLOG_WARN("[native_x_renderer] present: nothing resolved at the front buffer {:08X} ({} frames so far, {} in "
                    "a row; stage 3 G)", address, missing, missing_in_a_row);
      if (missing_in_a_row >= 30 && last_address && last_address != address) {
        front = g_resolved.FindNewest(last_address);
        if (front && (++fell_back <= 8 || (fell_back & (fell_back - 1)) == 0))
          REXLOG_WARN("[native_x_renderer] present: the last front buffer {:08X} shown in place of {:08X} ({} frames "
                      "so far; stage 3 G)", last_address, address, fell_back);
      }
    }
    if (front) g_resolved.MarkUsed(front);
  }
  if (g_scope_research_present) {  // D168 research: the picture this present shows
    g_scope_research_present = false;
    REXLOG_INFO("[native_x_renderer] scope research: the present shows {:08X}{}", GpuAddress(fetch1 & 0xFFFFF000u),
                front ? fmt::format(", {}x{} format {}, its last resolve {} frames ago", front->width, front->height,
                                    front->guest_format, g_resolved.frame() - front->last_resolve_frame)
                      : ", nothing resolved there");
    if (front && front->texture) ScopeProbe("the front buffer", front->texture);
  }
  const auto& desc = g_device->swap_chain()->GetDesc();
  g_present_area[0] = g_present_area[1] = 0;
  g_present_area[2] = int32_t(desc.Width);
  g_present_area[3] = int32_t(desc.Height);
  // The front buffer is read through its fetch constant, swizzle included: a resolve with the red/blue swap
  // (RB_COPY_DEST_INFO) writes BGRA, and the front buffer's swizzle swaps it back.
  ComposePicture(front ? front->srv : nullptr, front ? front->width : 0, front ? front->height : 0, fetch1 & 0x3F,
                 (c.fetch[3] >> 1) & 0xFFF, back_buffer);
  // Frame generation (D123): the scene before the HUD, composed the same way.
  if (g_frame_generation && g_hudless_this_frame && front && g_hudless_copy && EnsureFrameImage(g_hudless_image)) {
    const TextureDesc& hudless = g_hudless_copy->GetDesc();
    ComposePicture(g_hudless_copy->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE), hudless.Width, hudless.Height,
                   fetch1 & 0x3F, (c.fetch[3] >> 1) & 0xFFF, g_hudless_image.rtv, false);
  } else {
    g_hudless_this_frame = false;
  }
}

// D150: a fixed GPU workload, timed on request (GpuBenchmarkStart), for the game's first start auto detect: a compute
// pass of 1920 x 1088 threads, each 256 dependent multiply adds and 32 texel reads, written to an image, four times
// between a duration query, six more before it untimed; sixteen times, a frame apart, the shortest kept (the GPU idles
// in the launcher, and its clock rises with the work: the first run was the slowest). A slower GPU takes longer in
// proportion.
class GpuBenchmark {
 public:
  void Request() { requested_.store(true); }
  bool Result(double* ms) const {
    if (!done_.load()) return false;
    *ms = result_ms_;
    return true;
  }
  void Run(IRenderDevice* device, IDeviceContext* context) {
    if (!requested_.load() || done_.load()) return;
    if (!started_) {
      started_ = true;
      began_ = std::chrono::steady_clock::now();
      if (!Start(device, context)) Finish(-1.0);
      return;
    }
    QueryDataDuration data;
    if (query_->GetData(&data, sizeof(data), true) && data.Frequency) {
      const double ms = double(data.Duration) * 1000.0 / double(data.Frequency);
      if (Plausible(ms)) best_ms_ = best_ms_ < 0 ? ms : std::min(best_ms_, ms);
      // The next run's work about 40 ms of this GPU's (four dispatches timed, the rest before them untimed): enough to
      // keep any GPU busy between frames, so its clock rises to its full (partly busy, an RTX 4070 Ti stayed at 1.3 to
      // 1.6 GHz of its 2.8, run ad3, and a slower GPU, busy throughout, would have looked faster than it is); never a
      // long wait in one frame on a slow one.
      burst_ = std::clamp(int(40.0 / std::max(ms / 4.0, 0.05)), 4, 64);
      // Runs for 3 s at least, sixteen at least: a GPU idling at the game's start takes a few seconds to reach its full
      // clock even fully busy (an RTX 4070 Ti, run ad4: 585 MHz, then 1,545, 1,800 and 2,100 MHz over 1.2 s, 2,805 in
      // play), and the shortest run is the one at its full clock.
      const double ran = std::chrono::duration<double>(std::chrono::steady_clock::now() - began_).count();
      if ((++runs_ >= 16 && ran >= 3.0) || runs_ >= 900) return Finish(best_ms_);
      Dispatch(context);
      frames_ = 0;
    } else if (++frames_ > 300) {
      Finish(best_ms_);
    }
  }

 private:
  bool Start(IRenderDevice* device, IDeviceContext* context) {
    if (device->GetDeviceInfo().Features.DurationQueries != DEVICE_FEATURE_STATE_ENABLED) return false;
    static const char* kSource = R"GLSL(#version 450
layout(local_size_x = 8, local_size_y = 8) in;
layout(set = 0, binding = 0) uniform sampler2D g_src;
layout(set = 0, binding = 1, rgba8) uniform writeonly image2D g_dst;
void main() {
  ivec2 p = ivec2(gl_GlobalInvocationID.xy);
  vec4 v = vec4(p.xyxy) * 0.001 + vec4(0.1, 0.2, 0.3, 0.4);
  vec4 acc = vec4(0.0);
  for (int i = 0; i < 256; ++i) {
    v = fract(fma(v, vec4(1.0001, 0.9997, 1.0003, 0.9999), vec4(0.37, 0.11, 0.53, 0.29)));
    if ((i & 7) == 0) acc += texelFetch(g_src, (p * 7 + ivec2(i * 13, i * 29)) & 511, 0);
  }
  imageStore(g_dst, p, v * 0.5 + acc * 0.002);
}
)GLSL";
    std::vector<uint32_t> spirv = CompileGlsl(GlslStage::kCompute, kSource, "NativeXRenderer GPU benchmark");
    if (spirv.empty()) return false;
    ShaderCreateInfo si;
    si.Desc.Name = "NativeXRenderer GPU benchmark";
    si.Desc.ShaderType = SHADER_TYPE_COMPUTE;
    si.Desc.UseCombinedTextureSamplers = true;
    si.ByteCode = spirv.data();
    si.ByteCodeSize = spirv.size() * sizeof(uint32_t);
    RefCntAutoPtr<IShader> cs;
    device->CreateShader(si, &cs);
    if (!cs) return false;
    ComputePipelineStateCreateInfo pi;
    pi.PSODesc.Name = "NativeXRenderer GPU benchmark";
    pi.PSODesc.PipelineType = PIPELINE_TYPE_COMPUTE;
    pi.pCS = cs;
    pi.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE;
    SamplerDesc point;
    point.MinFilter = point.MagFilter = point.MipFilter = FILTER_TYPE_POINT;
    ImmutableSamplerDesc samplers[] = {{SHADER_TYPE_COMPUTE, "g_src", point}};
    pi.PSODesc.ResourceLayout.ImmutableSamplers = samplers;
    pi.PSODesc.ResourceLayout.NumImmutableSamplers = 1;
    device->CreateComputePipelineState(pi, &pso_);
    if (!pso_) return false;
    std::vector<uint8_t> noise(512 * 512 * 4);
    uint32_t seed = 12345;
    for (uint8_t& b : noise) seed = seed * 1664525u + 1013904223u, b = uint8_t(seed >> 24);
    TextureDesc src;
    src.Name = "NativeXRenderer GPU benchmark source";
    src.Type = RESOURCE_DIM_TEX_2D;
    src.Width = src.Height = 512;
    src.Format = TEX_FORMAT_RGBA8_UNORM;
    src.Usage = USAGE_IMMUTABLE;
    src.BindFlags = BIND_SHADER_RESOURCE;
    TextureSubResData sub{noise.data(), 512 * 4};
    TextureData init{&sub, 1};
    device->CreateTexture(src, &init, &src_);
    TextureDesc dst;
    dst.Name = "NativeXRenderer GPU benchmark output";
    dst.Type = RESOURCE_DIM_TEX_2D;
    dst.Width = 1920, dst.Height = 1088;
    dst.Format = TEX_FORMAT_RGBA8_UNORM;
    dst.Usage = USAGE_DEFAULT;
    dst.BindFlags = BIND_UNORDERED_ACCESS;
    device->CreateTexture(dst, nullptr, &dst_);
    QueryDesc qd;
    qd.Name = "NativeXRenderer GPU benchmark";
    qd.Type = QUERY_TYPE_DURATION;
    device->CreateQuery(qd, &query_);
    if (!src_ || !dst_ || !query_) return false;
#if defined(__APPLE__)
    BufferDesc mark;
    mark.Name = "NativeXRenderer GPU benchmark encoder break";
    mark.Size = 16;
    mark.Usage = USAGE_DEFAULT;
    mark.BindFlags = BIND_UNORDERED_ACCESS;
    mark.Mode = BUFFER_MODE_RAW;
    device->CreateBuffer(mark, nullptr, &mark_);
    if (!mark_) return false;
#endif
    pso_->CreateShaderResourceBinding(&srb_, true);
    if (!srb_) return false;
    if (auto* v = srb_->GetVariableByName(SHADER_TYPE_COMPUTE, "g_src")) v->Set(src_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
    if (auto* v = srb_->GetVariableByName(SHADER_TYPE_COMPUTE, "g_dst")) v->Set(dst_->GetDefaultView(TEXTURE_VIEW_UNORDERED_ACCESS));
    Dispatch(context);
    return true;
  }
  void Dispatch(IDeviceContext* context) {
    context->SetPipelineState(pso_);
    context->CommitShaderResources(srb_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    DispatchComputeAttribs groups(1920 / 8, 1088 / 8, 1);
    // Outside the timing first, the rest of the run's burst (the caches, and the clock rising: with one, on a GPU idling
    // in the game's start, a run read 5.85 ms on one start and 11.45 on the next, run smoke123).
    for (int i = 4; i < burst_; ++i) context->DispatchCompute(groups);
    EncoderBreak(context);
    context->BeginQuery(query_);
    for (int i = 0; i < 4; ++i) context->DispatchCompute(groups);
    context->EndQuery(query_);
    EncoderBreak(context);
  }
  // D261 (macOS): a run that read less than any GPU takes is a timestamp out of place, not a time, and the shortest run
  // is the result (two of four starts on an M4 Max each had one run of 0.002 ms among sixteen of 8.3). 0.25 ms would
  // be a GPU twenty times an RTX 4070 Ti's speed.
  static bool Plausible([[maybe_unused]] double ms) {
#if defined(__APPLE__)
    return ms >= 0.25;
#else
    return true;
#endif
  }
  // D261: Apple GPUs take a timestamp only where a Metal encoder ends, and MoltenVK writes one at the end of the encoder open
  // when it was asked for: the query's start and end fell in the dispatches' one compute encoder and read the same
  // moment (0.002 ms; an RTX 4070 Ti takes 5.58). A copy is an encoder of its own (a blit), so one on each side puts
  // the start before the timed dispatches and the end after them. Elsewhere nothing.
  void EncoderBreak([[maybe_unused]] IDeviceContext* context) {
#if defined(__APPLE__)
    static constexpr uint32_t kZero[4] = {};
    context->UpdateBuffer(mark_, 0, sizeof(kZero), kZero, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
#endif
  }
  void Finish(double ms) {
    result_ms_ = ms;
    done_.store(true);
    REXLOG_INFO("[native_x_renderer] GPU benchmark (D150): {:.3f} ms (an RTX 4070 Ti takes about {:.3f})", ms,
                kReferenceMs);
    pso_.Release(), srb_.Release(), src_.Release(), dst_.Release(), query_.Release(), mark_.Release();
  }

 public:
  static constexpr double kReferenceMs = 5.58;  // runs ad5, ad6: 5.576 and 5.575 ms at its full clock (D153)

 private:
  std::atomic<bool> requested_{false}, done_{false};
  bool started_ = false;
  std::chrono::steady_clock::time_point began_{};
  int frames_ = 0, runs_ = 0;
  double result_ms_ = -1.0, best_ms_ = -1.0;
  int burst_ = 10;  // dispatches a run: four timed, the rest before them
  RefCntAutoPtr<IPipelineState> pso_;
  RefCntAutoPtr<IShaderResourceBinding> srb_;
  RefCntAutoPtr<ITexture> src_, dst_;
  RefCntAutoPtr<IQuery> query_;
  RefCntAutoPtr<IBuffer> mark_;  // EncoderBreak's (macOS)
} g_gpu_benchmark;

// Shows the composed frame: the swap chain's Present, the frame fence, the pacing. Present ends DiligentCore's
// command buffer: the draw path binds its state again (D86: this may come between the next frame's draws).
FrameCapture g_capture;  // NXR_CAPTURE (D803): frame bursts for tests

void FinishPresent() {
  g_marks.Mark(g_device->device(), g_device->context(), kMarkPresent);
  g_marks.EndFrame();
  if (g_capture.enabled())
    g_capture.OnPresent(g_device->context(), g_device->BackBuffer(), g_device->frames_presented() + 1,
                        g_device->frames_completed());
  g_gpu_benchmark.Run(g_device->device(), g_device->context());
  g_timer.End(g_device->context());
  const auto swap_start = Pacing::Clock::now();
  double submit_ms = 0;
  double wait_ms = g_device->Present(&submit_ms);
  g_frames_shown_shared.fetch_add(1, std::memory_order_release);  // D1702
  g_pacing.swap_ms += Pacing::Ms(Pacing::Clock::now() - swap_start) - wait_ms;
  g_pacing.submit_ms += submit_ms;
  g_timer.Begin(g_device->context());
  g_marks.SetOn(g_marks_always || g_temporal);
  g_marks.Mark(g_device->device(), g_device->context(), kMarkFrame);
  if (g_draw) g_draw->TargetsChanged();
  g_pacing.wait_ms += wait_ms;
  g_pacing.renderer_ms -= wait_ms;
  g_pacing.last_wait_ms = wait_ms;
  g_pacing.max_wait_ms = std::max(g_pacing.max_wait_ms, wait_ms);
  auto now = Pacing::Clock::now();
  if (g_pacing.last_present != Pacing::Clock::time_point{}) {
    double interval = Pacing::Ms(now - g_pacing.last_present);
    g_pacing.last_interval_ms = interval;
    g_pacing.interval_ms += interval;
    g_pacing.max_interval_ms = std::max(g_pacing.max_interval_ms, interval);
    ++g_pacing.frames;
  }
  g_pacing.last_present = now;
}

// A frame image at the swap chain's size and format (created again when it changes).
bool EnsureFrameImage(FrameImage& image) {
  const auto& desc = g_device->swap_chain()->GetDesc();
  if (!image.texture || image.texture->GetDesc().Width != desc.Width ||
      image.texture->GetDesc().Height != desc.Height) {
    TextureDesc texture;
    texture.Name = "NativeXRenderer frame image";
    texture.Type = RESOURCE_DIM_TEX_2D;
    texture.Width = desc.Width;
    texture.Height = desc.Height;
    texture.Format = desc.ColorBufferFormat;
    texture.BindFlags = BIND_RENDER_TARGET | BIND_SHADER_RESOURCE;
    image = {};
    g_device->device()->CreateTexture(texture, nullptr, &image.texture);
    if (!image.texture) return false;
    image.rtv = image.texture->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET);
    image.srv = image.texture->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
  }
  return true;
}

// The frame image to compose into (D86).
FrameImage* NextFrameImage() {
  FrameImage& image = g_frame_images[g_next_frame_image];
  g_next_frame_image = (g_next_frame_image + 1) % g_frame_images.size();
  return EnsureFrameImage(image) ? &image : nullptr;
}

// Frame generation (D123): the frame composed into g_frame_generation_image, a frame generated between the last
// one and it, both copied into the swap chain's back buffer and presented, the generated one first: with V-Sync,
// which frame generation turns on, the swap chain shows them a refresh apart. False when there is no image to
// compose into.
bool PresentWithGeneratedFrame(const Command& c) {
  if (!EnsureFrameImage(g_frame_generation_image)) return false;
  auto* context = g_device->context();
  const auto& swap_desc = g_device->swap_chain()->GetDesc();
  if (g_frame_inputs_valid) {
    // The 2D layer's motion over the view's (D124), then FidelityFX's prepare pass on them.
    if (g_profile->overlay_motion) {
      g_overlay_motion.Draw(g_device->device(), context, g_frame_inputs.motion, g_frame_inputs.depth,
                            g_profile->output_width, g_profile->output_height, g_profile->overlay_motion_adjust);
    }
    FrameGeneration::View view;
    view.depth = g_frame_inputs.depth;
    view.motion = g_frame_inputs.motion;
    view.jitter_x = g_frame_inputs.jitter_x;
    view.jitter_y = g_frame_inputs.jitter_y;
    view.camera_near = g_frame_inputs.camera_near;
    view.camera_far = g_frame_inputs.camera_far;
    view.fov_y = g_frame_inputs.fov_y;
    view.reset = g_frame_inputs.reset;
    g_framegen.Prepare(context, view, swap_desc.Width, swap_desc.Height);
  } else {
    g_overlay_motion.Clear();
  }
  g_frame_inputs_valid = false;
  PresentFrontBuffer(c, g_frame_generation_image.rtv);
  auto now = std::chrono::steady_clock::now();
  if (g_last_game_frame != std::chrono::steady_clock::time_point{}) {
    double ms = std::chrono::duration<double, std::milli>(now - g_last_game_frame).count();
    if (ms < 100.0) g_game_frame_ms += (ms - g_game_frame_ms) * 0.1;
  }
  g_last_game_frame = now;
  bool generated = g_framegen.Generate(context, g_frame_generation_image.texture,
                                       g_hudless_this_frame ? g_hudless_image.texture.RawPtr() : nullptr,
                                       g_present_area);
  g_hudless_this_frame = false;
  auto show = [&](ITextureView* srv) {
    ITextureView* back_buffer = g_device->BackBuffer();  // first: a new swap chain replaces the description (issue 26)
    const auto& desc = g_device->swap_chain()->GetDesc();
    Blitter::Rect all{0, 0, desc.Width, desc.Height};
    g_blit.Copy(context, srv, Blitter::Source::kColor, all, back_buffer, all);
    g_overlay.Present(context, back_buffer, desc.Width, desc.Height, g_window);
    FinishPresent();
  };
  if (generated) show(g_framegen.output_srv());
  show(g_frame_generation_image.srv);
  g_framegen.EndFrame();
  return true;
}

// Shows the waiting frame `index` (D86): its image copied into the back buffer, then FinishPresent. The frames
// before it are dropped.
void ShowPendingFrame(uint32_t index) {
  RendererTime time(&g_phase.present);
  FrameImage& image = g_frame_images[g_pending_frames[index].image];
  if (image.srv) {
    auto* context = g_device->context();
    auto* back_buffer = g_device->BackBuffer();  // first: a new swap chain replaces the description (issue 26)
    const auto& desc = g_device->swap_chain()->GetDesc();
    const auto& from_desc = image.texture->GetDesc();
    Blitter::Rect from{0, 0, from_desc.Width, from_desc.Height}, to{0, 0, desc.Width, desc.Height};
    g_blit.Copy(context, image.srv,
                from_desc.Width == desc.Width && from_desc.Height == desc.Height ? Blitter::Source::kColor
                                                                                 : Blitter::Source::kColorScaled,
                from, back_buffer, to);
  }
  FinishPresent();
  for (uint32_t i = index + 1; i < g_pending_count; ++i) g_pending_frames[i - index - 1] = g_pending_frames[i];
  g_pending_count -= index + 1;
  g_pending_swap.store(g_pending_count ? g_pending_frames[0].tag : 0, std::memory_order_relaxed);
}

// The waiting frames (D86): the newest whose swap has executed is shown (older ones are skipped); with `room`,
// the oldest is shown anyway if the queue is full; one that waited kSwapTimeout is shown. On the renderer's
// thread: before every command, at Present, and when the queue wakes it (the swap observer, or every few
// milliseconds while it waits).
void PresentPending(bool room = false) {
  if (!g_pending_count) return;
  uint64_t executed = g_swaps_executed.load(std::memory_order_acquire);
  int ready = -1;
  for (uint32_t i = 0; i < g_pending_count; ++i) {
    if (executed >= g_pending_frames[i].tag) ready = int(i);
  }
  if (ready >= 0) {
    ++g_pacing.at_swap;
    g_pacing.skipped += uint32_t(ready);
    ShowPendingFrame(uint32_t(ready));
  } else if (room && g_pending_count == kMaxPendingFrames) {
    ++g_pacing.before_swap;
    ShowPendingFrame(0);
  } else if (std::chrono::steady_clock::now() - g_pending_frames[0].since > kSwapTimeout) {
    ++g_pacing.timed_out;
    ShowPendingFrame(0);
  }
}

void SwitchAntialiasing();  // D804, below
void SwitchLiveSettings();  // D951 to D953, below
uint64_t g_aa_switch_frame = UINT64_MAX;  // the frame D804 last switched in (SwitchAntialiasing)

void ExecutePresent(const Command& c) {
  if (g_device) g_sections.End(g_device->context(), SectionTimers::kWholeFrame);  // the frame's GPU work, to its present
  // Host MSAA: what it copies in a frame, said now and then.
  if (MsaaSetting() > 1) {
    static uint64_t frames = 0, downs = 0, ups = 0;
    if (++frames % 1800 == 0) {
      REXLOG_INFO("[native_x_renderer] MSAA {}x: {:.2f} copies down and {:.2f} up per frame over the last 1800",
                  MsaaSetting(), double(g_msaa_downs - downs) / 1800.0, double(g_msaa_ups - ups) / 1800.0);
      downs = g_msaa_downs, ups = g_msaa_ups;
    }
    if (g_msaa_trace)
      REXLOG_INFO("[native_x_renderer] MSAA trace: present (after {} multisampled views, {} one-sample)",
                  g_msaa_trace_ms, g_msaa_trace_single);
    static const bool trace = std::getenv("NXR_MSAA_TRACE") != nullptr;  // a developer's: one frame in 1800 logged
    g_msaa_trace = trace && frames % 1800 == 900;
    g_msaa_trace_ms = g_msaa_trace_single = 0;
  }
  bool with_swap = g_present_with_swaps && c.swap_tag;
  if (with_swap) PresentPending(true);  // room for this frame
  RendererTime time(&g_phase.present);
  g_marks.Mark(g_device->device(), g_device->context(), kMarkPost);
  g_aspect_box = false;
  g_hud_phase = 0;
  LogHudStats();
  if (g_draw) g_draw->EndHudFrame();
  g_scene_copied_last_frame = g_scene_copied_this_frame;
  g_scene_copied_this_frame = false;
  // D432: the draws kept out of the ambient occlusion, kept in the next frame while it is on (and the switch).
  if (g_draw) {
    g_draw->ClearAoKeepOut();
    g_draw->SetAoKeepOut(g_gtao_on && GtaoKeepOutOn());
    // D447 to D450: the surface weather's mask, while snow lies at the eye and any of its users is on.
    // D475: and its alpha alone (fences, trees, palms, the undergrowth: no run-off) while it rains or the ground is
    // wet without snow.
    const bool snow_mask = SurfaceMaskWanted() && g_own_sky.SnowGrassTarget() > 0.001f;
    // D481: and the vehicles' draws in that alpha too (no puddles on them).
    const bool wet_here = g_own_sky.RainOrWetHere() > 0.001f;
    const bool puddle_mask = REXCVAR_GET(native_x_renderer_puddle_ground_only) && wet_here;
    // D485: and the cloth's half alpha (the sandbags: the wet's darkening only).
    const bool cloth_mask = REXCVAR_GET(native_x_renderer_wet_darken_only_cloth) && wet_here;
    const bool runoff_mask = (REXCVAR_GET(native_x_renderer_runoff_keep_out) && wet_here) || puddle_mask;
    // D504: and the vehicles' bodies at 0.8 in its alpha while snow lies (no lying snow on them).
    const bool snow_vehicles = REXCVAR_GET(native_x_renderer_snow_off_vehicles) && g_own_sky.SnowGrassTarget() > 0.001f;
    const bool snow_deck = REXCVAR_GET(native_x_renderer_snow_deck_light) && g_own_sky.SnowGrassTarget() > 0.001f;  // D642
    g_draw->SetSurfaceMaskSnowLight(snow_deck);
    g_draw->SetSnowInWorld(REXCVAR_GET(native_x_renderer_snow_in_world) && snow_mask);  // D668
    g_draw->SetBlockerSkipGrass(REXCVAR_GET(native_x_renderer_snow_open_above) && g_own_sky.SnowGrassTarget() > 0.001f);  // D647
    g_draw->SetSurfaceMask(snow_mask || runoff_mask || cloth_mask || snow_vehicles || snow_deck,
                           uint8_t((snow_mask ? 7 : 0) | (runoff_mask ? 8 : 0) | (cloth_mask ? 16 : 0) |
                                   (snow_vehicles ? 32 : 0) | (snow_deck ? 64 : 0)));
    g_draw->SetSurfaceMaskVehicles(puddle_mask);
    g_draw->SetSurfaceMaskSnowVehicles(snow_vehicles);
    g_draw->SetSurfaceMaskNear(REXCVAR_GET(native_x_renderer_surface_mask_near));  // D527
    g_draw->SetBlockerByPlace(REXCVAR_GET(native_x_renderer_snow_steady_tops));  // D641
    // D507: no vehicle in the blocker map while snow falls or lies (no bare lee behind a tank, no flakes ended in it).
    g_draw->SetBlockerSkipVehicles(REXCVAR_GET(native_x_renderer_snow_no_vehicle_lee) &&
                                   (g_own_sky.SnowGrassTarget() > 0.001f || g_own_sky.SnowFallingHere() > 0.001f));
  }
  PromoteReduced(nullptr);  // a view without EndViewGeometry (D49)
  g_scene_view = false;
  g_auto_upscaled_last_frame = g_auto_view_done;
  g_auto_reduced = g_reduced && g_auto_view_done;
  g_view_ended = false;
  g_auto_view_done = false;
  g_gtao_done = false;
  g_fog_ready = g_fog_dome = g_lens_due = g_sky_late = g_lens_after_upscale = false;
  g_terrain.Reset();
  g_scene_antialiased = false;
  g_night_pending = false;  // a frame whose composite never came
  g_night_glow_dome_into = nullptr;
  g_scope_pending = false;
  g_scope_research_present = g_scope_research_frame;  // PresentFrontBuffer logs what it shows
  g_scope_draw_probes = 0;
  if (g_scope_research_frame && g_scope_probe_texture) ScopeProbe("at the present", g_scope_probe_texture);
  g_scope_probe_texture = nullptr;
  // A research frame's present: the draws after it until the next composite are logged too.
  // D168: the next frame's draws watched for the game's scope mask pass while the game reports its view (the picture in
  // picture on, in a match), whatever the zoom: the pass is drawn only at a sniper scope's (Apply's test). Armed at the
  // composite only, the pass was missed in most scoped frames (run v41scope12: drawn in 9 of about 470; there the
  // composite came before the mask pass only while the scope was being raised).
  {
    float right[3], up[3], back[3], tan_half_v, zoom;
    const bool watch = ScopeView(right, up, back, tan_half_v, zoom);
    g_scope_watch = watch;
    if (g_draw) {
      g_draw->SetScopeFrame(watch, g_scope_research_frame ? 3 : 0);
      g_draw->SetScopeClip(0, 0, 0, 0);
    }
  }
  if (g_scope_research_frame)
    REXLOG_INFO("[native_x_renderer] scope research: present (the scope's pass {})", g_scope_mask_seen ? "drawn" : "not drawn");
  g_scope_research_frame = false;
  g_scope_mask_seen = false;
  g_scope.EndFrame();
  // D163: this frame's model draws are used; the models the game gave, taken for the next frames.
  g_night_model_draws.clear();
  {
    std::lock_guard lock(g_night_lamps_mutex);
    if (g_night_models_render_version != g_night_models_version) {
      g_night_models_render_version = g_night_models_version;
      g_night_models_render = g_night_models;
      g_night_model_counts.clear();
      g_wet_model_clears.clear();
      for (const NightModelLamps& m : g_night_models_render) {
        // D486: the models listed with no lamps (the landing boat, the planes) only with the switch.
        if (!m.lamp_count && !REXCVAR_GET(native_x_renderer_wet_unlit_models)) continue;
        g_night_model_counts.push_back(m.index_count);
        g_night_model_counts.push_back(m.matrix_register);
        WetModelClear clear;
        clear.parts = m.clear_parts, clear.box_part = m.box_part;
        std::copy(m.clear_box, m.clear_box + 6, clear.box);
        g_wet_model_clears.push_back(clear);
      }
    }
    // D222: the rooms, and their buildings' standing parts for the draw path (D528: and the lamps' standing parts and
    // bases).
    const bool rooms_new = g_night_rooms_render_version != g_night_rooms_version;
    const bool lamps_new = g_night_lamps_render_version != g_night_lamps_version;
    if (rooms_new) {
      g_night_rooms_render_version = g_night_rooms_version;
      g_night_rooms_render = g_night_rooms;
      g_room_seen.assign(g_night_rooms_render.size(), 0);
      g_room_weight.assign(g_night_rooms_render.size(), 0.0f);
      g_room_missing.assign(g_night_rooms_render.size(), kRoomMissing);
    }
    if (lamps_new) {
      g_night_lamps_render_version = g_night_lamps_version;
      g_night_lamps_render = g_night_lamps;
      g_lamp_intact_seen.assign(g_night_lamps_render.size(), 0);
      g_lamp_base_seen.assign(g_night_lamps_render.size(), 0);
      g_lamp_missing.assign(g_night_lamps_render.size(), 0);  // lit until seen broken (one far off is never seen)
      g_lamp_weight.assign(g_night_lamps_render.size(), 1.0f);
    }
    if (rooms_new || lamps_new) {
      g_room_intact_counts.clear();
      for (const NightRoom& r : g_night_rooms_render)
        for (uint32_t c : r.intact)
          if (c) g_room_intact_counts.push_back(c);
      for (const NightLamp& l : g_night_lamps_render)
        for (uint32_t c : {l.intact[0], l.intact[1], l.base[0], l.base[1]})
          if (c) g_room_intact_counts.push_back(c);
      std::sort(g_room_intact_counts.begin(), g_room_intact_counts.end());
      g_room_intact_counts.erase(std::unique(g_room_intact_counts.begin(), g_room_intact_counts.end()), g_room_intact_counts.end());
      g_xmas_hut_places.clear();
      for (const NightRoom& r : g_night_rooms_render) {
        bool known = false;
        for (size_t i = 0; i + 2 < g_xmas_hut_places.size() && !known; i += 3)
          known = g_xmas_hut_places[i] == r.building[0] && g_xmas_hut_places[i + 1] == r.building[1] &&
                  g_xmas_hut_places[i + 2] == r.building[2];
        if (!known) g_xmas_hut_places.insert(g_xmas_hut_places.end(), r.building, r.building + 3);
      }
    }
  }
  // D528: a lamp on a breakable object goes out once its standing part has been missing on kLampMissing frames on which
  // its object's base was drawn there (the game draws the whole object or none of it: out of view, hidden or too far,
  // neither is drawn and nothing is counted); seen standing again, it comes back.
  for (size_t i = 0; i < g_night_lamps_render.size() && i < g_lamp_weight.size(); ++i) {
    const NightLamp& l = g_night_lamps_render[i];
    if (!l.intact[0] && !l.intact[1]) continue;
    uint32_t& missing = g_lamp_missing[i];
    const uint32_t before = missing;
    if (g_lamp_intact_seen[i] == g_room_frame) missing = 0;
    else if (g_lamp_base_seen[i] == g_room_frame && missing < kLampMissing) ++missing;
    const bool live = missing < kLampMissing;
    if ((before < kLampMissing) != live) {
      static uint32_t said = 0;
      if (said++ < 200)
        REXLOG_INFO("[native_x_renderer] night lamps (D528): lamp {} at {:.1f} {:.1f} {:.1f} {} (its standing part {})", i,
                    l.object[0], l.object[1], l.object[2], live ? "on again" : "out", live ? "drawn again" : "gone");
    }
    float& w = g_lamp_weight[i];
    w = std::clamp(w + (live ? 1.0f / 8.0f : -1.0f / 15.0f), 0.0f, 1.0f);
  }
  {  // (a line every 3600 frames while any is checked: how many were seen standing, their bases seen, out)
    static uint64_t said_at = 0;
    if (g_room_frame >= said_at + 3600 && !g_lamp_weight.empty() && g_cycle_dark.load(std::memory_order_relaxed) > 0.0f) {
      said_at = g_room_frame;
      uint32_t checked = 0, standing = 0, bases = 0, out = 0;
      for (size_t i = 0; i < g_night_lamps_render.size() && i < g_lamp_weight.size(); ++i) {
        const NightLamp& l = g_night_lamps_render[i];
        if (!l.intact[0] && !l.intact[1]) continue;
        ++checked;
        standing += g_lamp_intact_seen[i] && g_room_frame - g_lamp_intact_seen[i] <= 3600;
        bases += g_lamp_base_seen[i] && g_room_frame - g_lamp_base_seen[i] <= 3600;
        out += g_lamp_missing[i] >= kLampMissing;
      }
      if (checked)
        REXLOG_INFO("[native_x_renderer] night lamps (D528): {} on breakable objects, in the last 3600 frames {} seen "
                    "standing and {} bases seen; {} out", checked, standing, bases, out);
    }
  }
  g_room_frame = g_device->frames_presented() + 1;  // (the next frame's draws come with this number)
  // D804: a change of the antialiasing or the temporal upscaler in the settings, applied between two frames.
  SwitchAntialiasing();
  SwitchLiveSettings();  // D951 to D953: transparent edges, the scaling filter and sharpness, the shadow maps' scale
  if (g_temporal) g_upscaler.NextFrame();
  if (!g_device->UpdateSize()) {
    // Minimized: the frame drawn but not shown is still ended (D125). Returning without it left every frame's work
    // unsubmitted and its uploads held, and after Alt+Tab from exclusive fullscreen DiligentCore's dynamic heap ran
    // out within seconds in a song (16 MB host-visible pages created every 30-80 ms, ~1 GB; then a crash in memcpy).
    g_timer.End(g_device->context());
    g_device->FinishHiddenFrame();
    g_frames_shown_shared.fetch_add(1, std::memory_order_release);  // D1702
    g_timer.Begin(g_device->context());
    if (g_draw) g_draw->TargetsChanged();
    return;
  }
  // With the guest's swaps (D86): composed into a frame image now, shown when the command processor executes the
  // frame's swap, which comes after this command has run (the swap passes the signal gate).
  // Frame generation (D123); not with the guest's swaps (D86) for now.
  if (g_frame_generation && !with_swap && PresentWithGeneratedFrame(c)) return;
  FrameImage* image = with_swap ? NextFrameImage() : nullptr;
  // The back buffer before the swap chain's description: a new swap chain replaces it (issue 26).
  ITextureView* target = image ? image->rtv : g_device->BackBuffer();
  const auto& desc = g_device->swap_chain()->GetDesc();
  PresentFrontBuffer(c, target);
  g_overlay.Present(g_device->context(), target, desc.Width, desc.Height, g_window);
  if (!image) {
    FinishPresent();
    return;
  }
  g_pending_frames[g_pending_count++] = {c.swap_tag, uint32_t(image - g_frame_images.data()),
                                         std::chrono::steady_clock::now()};
  g_pending_swap.store(g_pending_frames[0].tag, std::memory_order_relaxed);
  PresentPending();
}

// Runs a command on the renderer's thread (or right away without it).
void Execute(Command& c);

// ---------------------------------------------------------------------------------------------------
// Capturing, on the game's render thread (D71): what each call needs from guest memory and the tracker, read
// before the call returns to the game.

enum ReplayState : uint32_t { kReplayIdle, kReplayQueued, kReplayRunning };
struct ReplaySlot {
  explicit ReplaySlot(const Profile& profile) : tracker(profile) {}
  StateTracker tracker;
  StateTracker::ReplayJob job;
  std::array<GuestSurface, 5> bound{};
  std::atomic<uint64_t> seq{0};
  std::atomic<uint32_t> state{kReplayIdle}, pending{0};
  std::atomic<bool> credited{false};
};
// What the replay workers use is never destroyed: they are detached and run until the process ends, and at an exit
// that runs the static destructors (a quit by signal) a worker waking locked a destroyed mutex, which macOS reports
// (std::system_error from mutex::lock: the program aborted).
std::vector<ReplaySlot*>& g_replay_slots = *new std::vector<ReplaySlot*>;
std::atomic<uint64_t> g_replays_dispatched{0}, g_replays_enqueued{0};
std::atomic<uint32_t> g_replay_burst{0}, g_replay_sleepers{0}, g_replay_wake{0};
std::mutex& g_replay_mutex = *new std::mutex;
std::condition_variable& g_replay_cv = *new std::condition_variable;
std::vector<uint32_t> g_replay_carry;
const StateTracker::Program* g_replay_programs[2] = {};
const uint8_t* g_replay_base = nullptr;
thread_local bool t_replay_enqueuing = false;

void EnqueueReplay(ReplaySlot& s);

bool CreditReplay(ReplaySlot& s) {
  return !s.credited.exchange(true) && s.pending.fetch_sub(1) == 1;
}

// Enqueues slot i, whose last pending unit the caller just took, then each next slot whose credit this gives last.
void EnqueueReplayChain(uint32_t i) {
  t_replay_enqueuing = true;
  for (;;) {
    ReplaySlot& s = *g_replay_slots[i];
    const uint64_t seq = s.seq.load();
    EnqueueReplay(s);
    s.state.store(kReplayIdle);
    g_replays_enqueued.store(seq);
    if (++i >= g_replay_burst.load() || g_replay_slots[i]->seq.load() != seq + 1 || !CreditReplay(*g_replay_slots[i])) break;
  }
  t_replay_enqueuing = false;
}

void FinishReplay(uint32_t i) {
  if (g_replay_slots[i]->pending.fetch_sub(1) != 1) return;
  EnqueueReplayChain(i);
}

bool RunOneReplay() {
  const uint32_t burst = g_replay_burst.load();
  for (uint32_t i = 0; i < burst; ++i) {
    ReplaySlot& s = *g_replay_slots[i];
    uint32_t queued = kReplayQueued;
    if (!s.state.compare_exchange_strong(queued, kReplayRunning)) continue;
    s.tracker.RunReplay(s.job, g_replay_base);
    FinishReplay(i);
    return true;
  }
  return false;
}

std::mutex& WaitReplays() {
  if (!t_replay_enqueuing) {
    const uint64_t target = g_replays_dispatched.load();
    const bool spin = SpinWaitsAllowed();
    while (g_replays_enqueued.load() < target) {
      if (RunOneReplay()) continue;
      if (spin) {
        Pause();
      } else {
        std::this_thread::yield();
      }
    }
  }
  return g_capture_mutex;
}

// One command: filled, then published when it goes out of scope.
class Capture {
 public:
  explicit Capture(Command::Type type) : lock_(WaitReplays()), command(g_queue.Next()) {
    command.type = type;
    ++g_captured;
  }
  ~Capture() { g_queue.Publish(); }
  Capture(const Capture&) = delete;
  Capture& operator=(const Capture&) = delete;

 private:
  std::lock_guard<std::mutex> lock_;

 public:
  Command& command;
};


void CaptureClear(PPCContext& ctx, const uint8_t* base) {
  uint32_t device = ctx.r3.u32, flags = ctx.r4.u32, rect = ctx.r5.u32, color = ctx.r6.u32;
  Capture capture(Command::Type::kClear);
  Command& c = capture.command;
  c.r = {ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32, ctx.r8.u32, ctx.r9.u32, ctx.r10.u32};
  c.f1 = ctx.f1.f64;
  c.has_rect = rect != 0;
  if (c.has_rect) {
    for (uint32_t i = 0; i < 4; ++i) c.rect[i] = int32_t(Load32(base, rect + 4 * i));
  }
  for (uint32_t i = 0; i < 4; ++i) {
    if (flags & (1u << i)) c.surfaces[i] = ReadBoundSurface(base, device, i);
  }
  if (flags & 0x30) c.surfaces[4] = ReadBoundSurface(base, device, 4);
  if (color) {
    c.has_color = true;
    for (uint32_t i = 0; i < 4; ++i) c.color[i] = GuestFloat(base, color + 4 * i);
  }
}

// An inline draw's vertices and indices are in the command buffer, which the library reuses on its own
// schedule: they are copied into the command. Its stream is vertex fetch constant 95 (fetch slot 31, rule 3 of
// xdk-d3d-reference.md); DMA indices are at VGT_DMA_BASE. The draw's own packets write both, and the draw
// initiator (rule 11): they are read from its scan, the register file being on the renderer's thread (D73).
void CaptureInlineData(const StateTracker& tracker, const uint8_t* base, Command& c) {
  namespace rg = rex::graphics;
  auto copy = [&](uint32_t address, uint32_t size) {
    constexpr uint32_t kMaxSize = 1u << 20;
    if (!size || size > kMaxSize || c.copy_count >= c.copies.size()) return;
    const uint8_t* source = base + (0xA0000000u | (address & 0x1FFFFFFFu));
    c.copies[c.copy_count++] = {address, uint32_t(c.data.size()), size};
    c.data.insert(c.data.end(), source, source + size);
  };
  uint32_t fetch0, fetch1;
  if (tracker.LastWrite(rg::XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0 + 31 * 6 + 4, fetch0) &&
      tracker.LastWrite(rg::XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0 + 31 * 6 + 5, fetch1) &&
      (fetch0 & 3) == uint32_t(rg::xenos::FetchConstantType::kVertex)) {
    copy(fetch0 & ~3u, ((fetch1 >> 2) & 0xFFFFFF) * 4);
  }
  uint32_t initiator, dma_base;
  if (tracker.LastWrite(rg::XE_GPU_REG_VGT_DRAW_INITIATOR, initiator) && ((initiator >> 6) & 3) == 0 &&
      tracker.LastWrite(rg::XE_GPU_REG_VGT_DMA_BASE, dma_base)) {  // DMA indices: 16 or 32 bits each
    copy(dma_base, (initiator >> 16) * ((initiator >> 11) & 1 ? 4 : 2));
  }
}

// A draw replayed from a recorded command buffer renders into the surfaces bound on the device that runs the
// buffer, as on the console, where the buffer holds draws and their state but not the render targets (D131). Only
// when that device has none bound, the ones the recording device had (D129's snapshot).
void UseRecordedSurfaces(const TrackedCall& tracked, std::array<GuestSurface, 5>& surfaces) {
  if (!tracked.replayed) return;
  const bool recorded_targets = REXCVAR_GET(native_x_renderer_replay_recorded_targets);
  for (const GuestSurface& s : surfaces) {
    if (s.object && !recorded_targets) return;
  }
  std::array<SurfaceSnapshot, 5> recorded;
  if (!FindRecordedDraw(tracked.begin, recorded)) return;
  // The surfaces the recording device had bound for it.
  for (uint32_t i = 0; i < 5; ++i) {
    const SurfaceSnapshot& r = recorded[i];
    GuestSurface& s = surfaces[i];
    s = {};
    if (!r.object) continue;
    s.object = r.object;
    s.surface_info = r.surface_info;
    s.info = r.info;
    s.width = r.width;
    s.height = r.height;
    s.depth = i == 4;
  }
}

void CaptureDraw(const TrackedCall& tracked, StateTracker& tracker, const uint8_t* base) {
  Capture capture(Command::Type::kDraw);
  Command& c = capture.command;
  c.call = tracked.call;
  tracker.TakeRecord(c.registers);
  for (uint32_t i = 0; i < 5; ++i) c.surfaces[i] = ReadBoundSurface(base, tracked.device, i);
  UseRecordedSurfaces(tracked, c.surfaces);
  c.programs[0] = tracker.vertex_program_ptr();
  c.programs[1] = tracker.pixel_program_ptr();
  if ((Info(tracked.call).flags & kInlineEnd) || tracked.call == Call::kDrawVerticesUP) {
    CaptureInlineData(tracker, base, c);
  }
}

void EnqueueReplay(ReplaySlot& w) {
  StateTracker::ReplayJob& job = w.job;
  TrackedCall draw{.call = job.call, .draw = true, .device = job.device, .replayed = true};
  for (size_t i = 0; i < job.draw_count; ++i) {
    StateTracker::ReplayDraw& d = job.draws[i];
    d.record.insert(d.record.begin(), g_replay_carry.begin(), g_replay_carry.end());
    g_replay_carry.clear();
    for (int t = 0; t < 2; ++t) g_replay_programs[t] = d.programs[t] ? d.programs[t] : g_replay_programs[t];
    draw.begin = d.begin;
    Capture capture(Command::Type::kDraw);
    Command& c = capture.command;
    c.call = job.call;
    std::swap(c.registers, d.record);
    c.surfaces = w.bound;
    UseRecordedSurfaces(draw, c.surfaces);
    c.programs[0] = g_replay_programs[0];
    c.programs[1] = g_replay_programs[1];
  }
  g_replay_carry.insert(g_replay_carry.end(), job.record.begin(), job.record.end());
  if (w.tracker.vertex_program_ptr()) g_replay_programs[0] = w.tracker.vertex_program_ptr();
  if (w.tracker.pixel_program_ptr()) g_replay_programs[1] = w.tracker.pixel_program_ptr();
}

bool ReplayQueued() {
  const uint32_t burst = g_replay_burst.load();
  for (uint32_t i = 0; i < burst; ++i) {
    if (g_replay_slots[i]->state.load() == kReplayQueued) return true;
  }
  return false;
}

void RunReplayWorker() {
  rex::thread::set_current_thread_name("NXRReplay");
  for (;;) {
    const uint32_t wake = g_replay_wake.load();
    // perf-1219 (D2101): the spin's allowance asked once a wait, not once a pause (each ask read the clock: three
    // workers' RtlQueryPerformanceCounter + AvailableCores + SpinWaitsAllowed were 6% of their samples, run pf_reborn).
    const uint32_t spins = SpinWaitsAllowed() ? 4096 : 0;
    for (uint32_t i = 0; i < spins && !ReplayQueued(); ++i) Pause();
    if (RunOneReplay()) continue;
    std::unique_lock lock(g_replay_mutex);
    g_replay_sleepers.fetch_add(1);
    g_replay_cv.wait_for(lock, std::chrono::milliseconds(5), [&] { return ReplayQueued() || g_replay_wake.load() != wake; });
    g_replay_sleepers.fetch_sub(1);
  }
}

void WakeReplayWorkers(bool all) {
  if (!g_replay_sleepers.load()) return;
  std::lock_guard lock(g_replay_mutex);
  if (all) {
    g_replay_wake.fetch_add(1);
    g_replay_cv.notify_all();
  } else {
    g_replay_cv.notify_one();
  }
}

void SyncReplays(StateTracker& tracker) {
  const uint32_t burst = g_replay_burst.load();
  if (!burst) return;
  WaitReplays();
  for (uint32_t i = 0; i < burst; ++i) tracker.MergeReplay(g_replay_slots[i]->tracker);
  tracker.GiveRecord(g_replay_carry);
  g_replay_burst.store(0);
}

void CaptureResolve(const uint8_t* base, const Arguments& a, const PacketScan& scan) {
  uint32_t device = a.r[0], flags = a.r[1], source_rect = a.r[2], texture = a.r[3], dest_point = a.r[4];
  Capture capture(Command::Type::kResolve);
  Command& c = capture.command;
  c.r = a.r;
  c.f1 = a.f1;
  c.surfaces[0] = ReadBoundSurface(base, device, std::min(flags & 7u, 4u));
  if (texture) {
    // The destination texture's fetch constant (ObjectLayout::texture_fetch).
    c.has_texture = true;
    uint32_t fetch = texture + g_profile->objects.texture_fetch;
    for (uint32_t i = 0; i < 6; ++i) c.fetch[i] = Load32(base, fetch + 4 * i);
  }
  if (source_rect) {
    c.has_source_rect = true;
    for (uint32_t i = 0; i < 4; ++i) c.source_rect[i] = int32_t(Load32(base, source_rect + 4 * i));
  }
  if (dest_point) {
    c.has_dest_point = true;
    c.dest_point = {int32_t(Load32(base, dest_point)), int32_t(Load32(base, dest_point + 4))};
  }
  // The RB_COPY_DEST_INFO the call wrote: its last non-zero value (the library resets the copy registers
  // afterwards); the stencil a depth clear writes, from RB_DEPTH_CLEAR (D80).
  for (const auto& [reg, value] : scan.writes) {
    if (reg == kRbCopyDestInfo && value) c.dest_info = value;
    if (reg == kRbDepthClear) c.clear_stencil = value & 0xFF;
  }
  // The clears after the copy (D80): the color (a D3DVECTOR4 at r10) and the depth surface.
  if ((flags & 0x100) && a.r[7]) {
    c.has_color = true;
    for (uint32_t i = 0; i < 4; ++i) c.color[i] = GuestFloat(base, a.r[7] + 4 * i);
  }
  if (flags & 0x200) c.surfaces[4] = ReadBoundSurface(base, device, 4);
  c.scene_caller = a.lr == g_profile->scene_resolve_caller &&
                   (!g_profile->scene_resolve_outer_caller || a.outer_lr == g_profile->scene_resolve_outer_caller);
  c.caller = a.lr;
  // D165: a destination the game reads on the CPU gets defined guest bytes (zeros) now, on the game's thread, before
  // the game can read them; D430 writes the resolve's texels there when it runs. NXR_RESOLVE_LOG (a diagnosis aid): each caller's resolves by destination size and format,
  // once, and for the small ones how many found guest bytes that were not zero (what a CPU reader would have got).
  if (texture) {
    const uint32_t fetch1 = c.fetch[1], fetch2 = c.fetch[2];
    const uint32_t format = fetch1 & 0x3F, width = (fetch2 & 0x1FFF) + 1, height = ((fetch2 >> 13) & 0x1FFF) + 1;
    bool zero = false;
    for (const Profile::CpuReadResolve& z : g_profile->cpu_read_resolves) {
      zero |= z.caller && z.caller == a.lr && (!z.outer_caller || z.outer_caller == a.outer_lr) &&
              (!z.width || z.width == width) && (!z.height || z.height == height) &&
              (z.format < 0 || uint32_t(z.format) == format);
    }
    static const bool log = std::getenv("NXR_RESOLVE_LOG") != nullptr;
    static const bool off = std::getenv("NXR_D165_OFF") != nullptr;  // a diagnosis aid: the game reads what is there
    // D430: the renderer's thread writes the texels there as it runs the resolve. NXR_D430_OFF (a diagnosis aid): it
    // does not, and the game reads the zeros (no game undergrowth, as before D430).
    static const bool no_read_back = std::getenv("NXR_D430_OFF") != nullptr;
    c.read_back = zero && !no_read_back;
    if (off) zero = false;
    if (zero || log) {
      const uint32_t dimension = (c.fetch[5] >> 9) & 3;
      const bool cube = dimension == uint32_t(rex::graphics::xenos::DataDimension::kCube);
      const uint32_t slices = (fetch2 >> 26) + 1, address = GpuAddress(fetch1 & 0xFFFFF000u);
      const bool flat = dimension == uint32_t(rex::graphics::xenos::DataDimension::k2DOrStacked) || cube;
      const uint32_t bytes = flat ? ResolveGuestBytes(c.fetch[0], c.fetch[5], format, width, height, slices, cube) : 0;
      GuestMemory* memory = g_resolved.memory();
      uint8_t* data = memory && bytes && bytes <= (1u << 20) ? memory->memory().TranslatePhysical<uint8_t*>(address) : nullptr;
      size_t set = 0;
      if (data)
        for (uint32_t i = 0; i < bytes; ++i) set += data[i] != 0;
      if (log) {
        struct Seen {
          uint64_t calls = 0, dirty = 0;
        };
        static std::mutex mutex;
        static std::map<uint64_t, Seen> seen;
        std::lock_guard lock(mutex);
        Seen& s = seen[uint64_t(a.lr) << 32 | uint64_t(width & 0xFFF) << 20 | uint64_t(height & 0xFFF) << 8 | format];
        ++s.calls;
        s.dirty += set != 0;
        // Each kind once, then the small ones (what a game would read on the CPU) every 200th call and whenever one
        // is the first of its kind to hold something.
        if (s.calls == 1 || (data && width <= 256 && height <= 256 && (s.calls % 200 == 0 || (set && s.dirty == 1))))
          REXLOG_INFO("[native_x_renderer] resolve from {:#x} < {:#x} to {}x{} guest format {} at {:#x}: call {} of this "
                      "kind, {} of them found guest bytes not zero (this one {} of {}){}",
                      a.lr, a.outer_lr, width, height, format, address, s.calls, s.dirty, set, bytes,
                      zero ? ", zeroed (D165)" : "");
      }
      if (zero && data && set) {
        std::memset(data, 0, bytes);
        static std::atomic<uint32_t> zeroed{0};
        if (zeroed.fetch_add(1, std::memory_order_relaxed) == 0)
          REXLOG_INFO("[native_x_renderer] D165: a resolve destination the game reads on the CPU ({}x{} guest format {} "
                      "from {:#x}) held {} bytes of another use: set to zero before the game reads it",
                      width, height, format, a.lr, set);
      }
    }
  }
}

// BeginTiling(dev, flags, count, tileRects*, clearColor*, Z (f1), stencil): the size of the image the tiles
// cover together.
void CaptureBeginTiling(const uint8_t* base, const Arguments& a) {
  constexpr uint32_t kMaxTiles = 32;  // EDRAM holds 2048 of its own tiles; games use two or three
  constexpr int32_t kMaxSize = 8192;  // the largest guest surface
  uint32_t count = a.r[2], rects = a.r[3];
  Capture capture(Command::Type::kBeginTiling);
  Command& c = capture.command;
  c.count = count;
  for (uint32_t i = 0; rects && i < std::min(count, kMaxTiles); ++i) {
    int32_t x2 = int32_t(Load32(base, rects + 16 * i + 8)), y2 = int32_t(Load32(base, rects + 16 * i + 12));
    c.width = std::max(c.width, uint32_t(std::clamp(x2, 0, kMaxSize)));
    c.height = std::max(c.height, uint32_t(std::clamp(y2, 0, kMaxSize)));
  }
}

// Query Issue(query, flags): the address its EVENT_WRITE_ZPD points at (see ExecuteQuery).
void CaptureQuery(const Arguments& a, const PacketScan& scan) {
  constexpr uint32_t kRbSampleCountAddr = 0x2325;
  uint32_t address = 0;
  for (const auto* writes : {&scan.writes, &scan.predicated_writes}) {
    for (const auto& [reg, value] : *writes) {
      if (reg == kRbSampleCountAddr) address = value;
    }
  }
  if (!address) return;
  Capture capture(Command::Type::kQuery);
  capture.command.r = a.r;
  capture.command.address = address;
}

// Present: the front buffer's fetch constant. The tracker's record goes too, so that it stays short in
// frames without draws.
void CapturePresent(StateTracker& tracker, const uint8_t* base) {
  Capture capture(Command::Type::kPresent);
  Command& c = capture.command;
  // The swap that shows this frame (D86): the game's Present has called VdSwap by now; one that calls it later
  // gets the next number all the same.
  if (g_present_with_swaps) {
    uint64_t issued = 0, executed = 0;
    g_graphics->GetSwapCounts(issued, executed);
    c.swap_tag = std::max(issued, g_last_swap_tag + 1);
    g_last_swap_tag = c.swap_tag;
  }
  tracker.TakeRecord(c.registers);
  if (g_front_buffer) {
    c.has_texture = true;
    uint32_t fetch = g_front_buffer + g_profile->objects.texture_fetch;
    for (uint32_t i = 0; i < 6; ++i) c.fetch[i] = Load32(base, fetch + 4 * i);
  }
}

}  // namespace

// D440 (sky.h): a measured strike's place in the world (latched as its bolt's) and the eye it was placed from; false
// while no view has been seen.
bool ParityStrikeAt(const WsParityStrike& st, float place[3], float eye[3]) {
  ParityView v;
  {
    std::lock_guard lock(g_parity_places_mutex);
    v = g_parity_view;
  }
  if (!v.known) return false;
  if (!ParityStrikePlace(st.start, place)) LatchParityPlace(st, v.eye, v.forward, v.base, place);
  std::copy(v.eye, v.eye + 3, eye);
  return true;
}

#if !defined(_WIN32)
namespace {
// Linux: the game window's Wayland display and surface, or its X11 display and window, from its SDL window (the
// SDK's only window on Linux), for DiligentCore's swap chain; its size in pixels as the SDK tracks it.
rex::ui::Window* g_host_window = nullptr;
uint32_t HostPixelSize(bool height) {
  SDL_Window* sdl = g_host_window ? g_host_window->sdl_window() : nullptr;
  int width = 0, pixel_height = 0;
  if (!sdl || !SDL_GetWindowSizeInPixels(sdl, &width, &pixel_height)) return 0;
  return uint32_t(std::max(height ? pixel_height : width, 0));
}
// D159: the window's real size (its X11 surface's) when the SDK's is out of date: an SDL pixel size event of our
// own, which the SDK takes on its UI thread as it takes SDL's (its SDL UI driver's event loop), so its size, ImGui's
// and ours agree again. SDL_PushEvent is safe from the renderer's thread.
void HostRealPixelSize(uint32_t width, uint32_t height) {
  if (!g_host_window || !width || !height) return;
  SDL_Window* sdl = g_host_window->sdl_window();
  if (!sdl) return;
  SDL_Event event{};
  event.type = SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED;
  event.window.windowID = SDL_GetWindowID(sdl);
  event.window.data1 = int32_t(width);
  event.window.data2 = int32_t(height);
  if (!SDL_PushEvent(&event)) REXLOG_WARN("[native_x_renderer] the window's real size not sent: {}", SDL_GetError());
}
void WaitForFullscreenSize(rex::ui::Window* window, Device& device) {
  SDL_Window* sdl = window->sdl_window();
  if (!sdl || !window->IsFullscreen()) return;
  const bool synced = SDL_SyncWindow(sdl);
  int width = 0, height = 0;
  if (!SDL_GetWindowSizeInPixels(sdl, &width, &height) || width <= 0 || height <= 0) return;
  REXLOG_INFO("[native_x_renderer] the window at {}x{} for the render scale ({})", width, height,
              synced ? "synced" : "SDL_SyncWindow timed out");
  device.swap_chain()->Resize(uint32_t(width), uint32_t(height));
}
#if defined(__APPLE__)
SDL_MetalView g_metal_view = nullptr;
#endif
void* LinuxHostWindow(rex::ui::Window* window) {
  static HostWindow host;
  SDL_Window* sdl = window ? window->sdl_window() : nullptr;
  if (!sdl) return nullptr;
#if defined(__APPLE__)
  // macOS: MoltenVK draws to the CAMetalLayer of a Metal view on the window, made once and kept for the run: the
  // pages' presenter before the game (PreGameHostWindow) and the renderer after it draw to the same one.
  host = HostWindow{};
  if (!g_metal_view) g_metal_view = SDL_Metal_CreateView(sdl);
  if (!g_metal_view) {
    REXLOG_ERROR("[native_x_renderer] no Metal view on the game window: {}", SDL_GetError());
    return nullptr;
  }
  host.metal_view = g_metal_view;
#else
  const SDL_PropertiesID props = SDL_GetWindowProperties(sdl);
  host = HostWindow{};
  host.display = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER, nullptr);
  host.wayland_surface = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WAYLAND_SURFACE_POINTER, nullptr);
  if (!host.display || !host.wayland_surface) {
    host.wayland_surface = nullptr;
    host.display = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_X11_DISPLAY_POINTER, nullptr);
    host.x11_window = uint32_t(SDL_GetNumberProperty(props, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0));
    if (!host.display || !host.x11_window) return nullptr;
  }
#endif
  g_host_window = window;
  host.pixel_size = HostPixelSize;
  host.real_pixel_size = HostRealPixelSize;
  REXLOG_INFO("[native_x_renderer] the game window is on {}",
              host.metal_view ? "Metal" : host.wayland_surface ? "Wayland" : "X11");
  return &host;
}
}  // namespace
// The same for the pages' presenter before the renderer starts (pregame.cpp).
void* PreGameHostWindow(rex::ui::Window* window) { return LinuxHostWindow(window); }
#endif

// SDK v0.11+: the title detaches (the bfnative driver's detach observer), its command processor stopped. The renderer
// lets go of the title's memory: its write listeners (the guest memory mirror's, the primitive processor's, the
// resolved textures') hold the title context, whose release waits for them. Without this, quitting the game hung in
// TitleContext's destructor until the process was killed (the port's smoke runs, 25 Nov 2026).
void OnTitleDetached(void*) {
  g_queue.WaitIdle();  // what the command processor sent before it stopped
  if (g_draw) {
    g_draw->DetachTitle();
  } else {
    g_resolved.Watch(nullptr);
  }
  REXLOG_INFO("[native_x_renderer] the title detached: its memory let go");
  // The window's swap chain released now, while the window exists (Device::ReleaseSwapChain: on Linux, released by the
  // static destructor after the UI system closed the window's X connection, it aborted the exit). The renderer's
  // threads first: a thread that did not stop (stuck in the driver) may still use the swap chain, which is then left.
  g_window_released.store(true, std::memory_order_seq_cst);
  if (!g_device) return;
  const bool stopped = g_queue.Stop();
  g_device->recorder().Stop();
  // The game is leaving: pipelines still waiting to compile are not compiled (each one's release would wait for it).
  // NXR_QUIT_KEEP_COMPILES=1 (tests): as before, every waiting compilation run to its end first.
  static const bool keep = [] {
    const char* v = std::getenv("NXR_QUIT_KEEP_COMPILES");
    return v && *v == '1';
  }();
  if (const uint32_t cancelled = keep ? 0 : CancelQueuedCompiles())
    REXLOG_INFO("[native_x_renderer] {} pipeline compilations still waiting were dropped at the quit", cancelled);
  if (stopped) {
    g_device->ReleaseSwapChain();
    REXLOG_INFO("[native_x_renderer] the window's swap chain released");
  } else {
    REXLOG_WARN("[native_x_renderer] the renderer's thread did not stop: the window's swap chain is left");
  }
}

namespace {

// The antialiasing as `name` asks (native_x_renderer_antialiasing): a temporal upscaler on the main 3D view before the
// game's post-processing (DLSS, FSR 3.1, XeSS or our TAA: D46 to D53, D116, D119 to D121), else the finished scene's
// (SMAA, FXAA, CMAA or off: D41). At the start, and live when the setting changes (D804, SwitchAntialiasing, with the GPU
// idle and the last provider's state let go).
void ConfigureAntialiasing(IRenderDevice* device, const std::string& name, bool at_start) {
  const Profile& profile = *g_profile;
  g_temporal = g_reduced = g_object_motion = false;
  g_reduced_scale = RenderScale{};
  if (!at_start) g_camera_vote = g_auto_views = false;
  using Provider = Upscaler::Provider;
  static constexpr struct {
    const char* name;
    Upscaler::Mode mode;
    Provider provider;
  } kTemporalModes[] = {{"dlaa", Upscaler::Mode::kDlaa, Provider::kDlss},
                        {"dlss_quality", Upscaler::Mode::kQuality, Provider::kDlss},
                        {"dlss_balanced", Upscaler::Mode::kBalanced, Provider::kDlss},
                        {"dlss_performance", Upscaler::Mode::kPerformance, Provider::kDlss},
                        {"dlss_ultra_performance", Upscaler::Mode::kUltraPerformance, Provider::kDlss},
                        // 13 Nov 2026: AMD FSR 4.1 (FSR SDK 2.4.0, the first with Vulkan); fsr_* stays FSR 3.1,
                        // from the same SDK. 17 Nov 2026: Battlefield 1943 Reborn offers FSR 3 only.
                        {"fsr4_native", Upscaler::Mode::kDlaa, Provider::kFsr},
                        {"fsr4_quality", Upscaler::Mode::kQuality, Provider::kFsr},
                        {"fsr4_balanced", Upscaler::Mode::kBalanced, Provider::kFsr},
                        {"fsr4_performance", Upscaler::Mode::kPerformance, Provider::kFsr},
                        {"fsr4_ultra_performance", Upscaler::Mode::kUltraPerformance, Provider::kFsr},
                        {"fsr_native", Upscaler::Mode::kDlaa, Provider::kFsr},
                        {"fsr_quality", Upscaler::Mode::kQuality, Provider::kFsr},
                        {"fsr_balanced", Upscaler::Mode::kBalanced, Provider::kFsr},
                        {"fsr_performance", Upscaler::Mode::kPerformance, Provider::kFsr},
                        {"fsr_ultra_performance", Upscaler::Mode::kUltraPerformance, Provider::kFsr},
                        // 13 Nov 2026: Intel XeSS 3 (xess.h), on FSR's path.
                        {"taa", Upscaler::Mode::kDlaa, Provider::kTaa},  // our own (taa.h)
                        {"xess_native", Upscaler::Mode::kDlaa, Provider::kXess},
                        {"xess_quality", Upscaler::Mode::kQuality, Provider::kXess},
                        {"xess_balanced", Upscaler::Mode::kBalanced, Provider::kXess},
                        {"xess_performance", Upscaler::Mode::kPerformance, Provider::kXess},
                        {"xess_ultra_performance", Upscaler::Mode::kUltraPerformance, Provider::kXess},
                        // D807: Intel's two modes above Quality.
                        {"xess_ultra_quality_plus", Upscaler::Mode::kUltraQualityPlus, Provider::kXess},
                        {"xess_ultra_quality", Upscaler::Mode::kUltraQuality, Provider::kXess}};
  bool temporal_asked = false;
  for (const auto& entry : kTemporalModes) {
    if (name != entry.name) continue;
    temporal_asked = true;
    uint32_t guest_width = std::max(profile.output_width, 1u), guest_height = std::max(profile.output_height, 1u);
    uint32_t width = g_scale.HostWidth(guest_width), height = g_scale.HostHeight(guest_height);
    if (at_start) g_upscaler.SetFrameGenerationInputs(REXCVAR_GET(native_x_renderer_frame_generation));
    Upscaler::fsr_generation = name.rfind("fsr4", 0) == 0 ? 4 : 3;
    Upscaler::sharpness = float(REXCVAR_GET(native_x_renderer_upscaler_sharpness));
    Upscaler::dlss_preset = DlssPreset();
    g_temporal = g_upscaler.Initialize(device, width, height, entry.mode, entry.provider);
    const char* provider = entry.provider == Provider::kTaa    ? "TAA"
                           : entry.provider == Provider::kXess ? "XeSS"
                           : entry.provider != Provider::kFsr  ? "DLSS"
                           : Upscaler::fsr_generation >= 4     ? "FSR 4"
                                                               : "FSR 3.1";
    g_object_motion = g_temporal && REXCVAR_GET(native_x_renderer_object_motion);
    g_camera_vote = g_temporal && REXCVAR_GET(native_x_renderer_camera_vote);
    // D119: the main 3D view from the game's hooks, or found from the draws up to the profile's upscale point (with
    // the camera vote; an upscaling mode's reduced targets from the frame's start, D121). Neither: SMAA, as DLSS
    // would never run.
    std::string views = REXCVAR_GET(native_x_renderer_views);
    bool hooks = views == "hooks" || (views != "auto" && profile.view_hooks);
    g_auto_views = g_temporal && !hooks && profile.upscale_resolve_caller;
    if (g_auto_views) {
      g_camera_vote = true;
    } else if (g_temporal && !hooks) {
      REXLOG_WARN("[native_x_renderer] {}: the game marks no views and its profile names no upscale point (D119): "
                  "SMAA instead", g_upscaler.Name());
      g_temporal = false;
    }
    g_object_motion = g_object_motion && g_temporal;
    g_camera_vote = g_camera_vote && g_temporal;
    if (g_temporal && g_upscaler.upscales()) {
      g_reduced = true;
      g_reduced_scale.x = float(g_upscaler.input_width()) / float(guest_width);
      g_reduced_scale.y = float(g_upscaler.input_height()) / float(guest_height);
      g_targets.SetReducedScale(g_reduced_scale);
    }
    std::string what = !g_temporal ? fmt::format("{} not available, SMAA instead", provider)
                       : g_reduced ? fmt::format("{}: the 3D view drawn at {}x{} (scale {:.3f}x{:.3f}), upscaled to "
                                                 "{}x{} by {}",
                                                 g_upscaler.Name(), g_upscaler.input_width(),
                                                 g_upscaler.input_height(), g_reduced_scale.x, g_reduced_scale.y,
                                                 width, height, provider)
                       : entry.provider != Provider::kDlss
                           ? fmt::format("{0} at the render resolution", provider)
                           : std::string("DLAA (NVIDIA DLSS at the render resolution)");
    REXLOG_INFO("[native_x_renderer] antialiasing: {}{}{}", what,
                g_temporal ? (g_object_motion ? ", with the motion of objects that move on their own"
                                              : ", with the camera's motion only")
                           : "",
                g_auto_views    ? "; the main 3D view and the camera's motion found from the draws (D118, D119)"
                : g_camera_vote ? "; the camera's motion from a vote of the main view's draws (D118)"
                                : "");
  }
  if (!g_temporal) g_upscaler.Release();
  // The finished scene's antialiasing: none with a temporal upscaler, SMAA where one was asked for and does not run.
  const std::string aa = g_temporal ? std::string("off") : temporal_asked ? std::string("smaa") : name;
  Antialiasing::Mode mode = Antialiasing::ParseMode(aa);
  if (mode != Antialiasing::Mode::kOff && !profile.scene_resolve_caller) {
    REXLOG_INFO("[native_x_renderer] antialiasing: off, the game's profile names no scene resolve");
    mode = Antialiasing::Mode::kOff;
  }
  if (!temporal_asked && !at_start)
    REXLOG_INFO("[native_x_renderer] antialiasing: {} on the finished scene", Antialiasing::ModeName(mode));
  g_aa.Initialize(device, mode);
  g_aa_name = name;
  g_aa_live = !g_temporal && profile.scene_resolve_caller != 0;
  // Ambient occlusion and global illumination find the view from the draws too (D132, D133).
  if (g_gtao_on || g_ssgi_on) g_auto_views = true, g_camera_vote = true;
}

// D804: the antialiasing or temporal upscaler changed in the settings: applied at once, between two frames (at the
// present, the frame's 3D view done and its reduced targets brought back). The GPU goes idle first, so nothing the
// last choice made is in use when it is let go: the provider's own state, the reduced targets (made again at the new
// scale by the next view). The vendors' libraries stay loaded. Without a temporal upscaler before or after, only the
// finished scene's antialiasing changes (no wait).
void SwitchAntialiasing() {
  // NXR_SWITCH_TEST="<s>:<name>,..." (tests): the setting changed to <name> that many seconds after the renderer
  // started, as the game's menu would change it.
  static const auto test_began = std::chrono::steady_clock::now();
  static std::vector<std::pair<double, std::string>> test = [] {
    std::vector<std::pair<double, std::string>> out;
    const char* v = std::getenv("NXR_SWITCH_TEST");
    std::string spec = v ? v : "";
    for (size_t at = 0; at < spec.size();) {
      size_t end = spec.find(',', at);
      if (end == std::string::npos) end = spec.size();
      const std::string item = spec.substr(at, end - at);
      const size_t colon = item.find(':');
      if (colon != std::string::npos) out.emplace_back(std::atof(item.c_str()), item.substr(colon + 1));
      at = end + 1;
    }
    return out;
  }();
  if (!test.empty() &&
      std::chrono::duration<double>(std::chrono::steady_clock::now() - test_began).count() >= test.front().first) {
    REXLOG_INFO("[native_x_renderer] D804 test: the setting changed to {}", test.front().second);
    rex::cvar::SetFlagByName("native_x_renderer_antialiasing", test.front().second);
    test.erase(test.begin());
  }
  const std::string name = rex::cvar::GetFlagByName("native_x_renderer_antialiasing");  // (under its lock, D814)
  if (name == g_aa_name) return;
  g_aa_switch_frame = g_frames_presented;  // (D951 to D953 wait for the next frame: SwitchLiveSettings)
  const auto began = std::chrono::steady_clock::now();
  const std::string was = g_temporal ? std::string(g_upscaler.Name()) : g_aa_name;
  const bool temporal_before = g_temporal || g_reduced;
  IRenderDevice* device = g_device->device();
  if (temporal_before) {
    g_device->context();  // the recorder's calls done
    device->IdleGPU();
    g_upscaler.Release();
    const Freed dropped = g_targets.DropReduced();
    g_scene_color = g_scene_depth = nullptr;  // (they may be reduced ones: the next view finds them again, D817)
    REXLOG_INFO("[native_x_renderer] D804: {} let go ({} reduced targets, {} MB)", was, dropped.count,
                dropped.bytes >> 20);
  }
  ConfigureAntialiasing(device, name, false);
  // The next view starts afresh: drawn at the render scale once, then at the new reduced scale (D121).
  g_auto_reduced = false;
  g_auto_upscaled_last_frame = false;
  g_reduced_used.clear();
  g_frame_inputs_valid = false;
  if (g_draw) g_draw->TargetsChanged();
  const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count();
  REXLOG_INFO("[native_x_renderer] D804: antialiasing switched live from {} to {} in {:.1f} ms",
              was, g_temporal ? std::string(g_upscaler.Name()) : name, ms);
}

// The shadow maps' scale (D92): at least native_x_renderer_shadow_scale (`asked`) on both axes, when that is above the
// render scale; at most what the largest texture allows for a 2048x2048 map. At the start, and live (D953).
void ConfigureShadowScale(IRenderDevice* device, double asked) {
  uint32_t max_dimension = device->GetAdapterInfo().Texture.MaxTexture2DDimension;
  double highest = max_dimension ? double(max_dimension) / 2048.0 : 1.0;
  double shadow = std::min(asked, highest);
  g_shadow_scaled = shadow > double(std::max(g_scale.x, g_scale.y));
  g_shadow_scale = g_shadow_scaled ? RenderScale{float(shadow), float(shadow)} : g_scale;
  g_targets.SetShadowScale(g_shadow_scale);
  g_resolved.SetShadowScale(g_shadow_scale);
  if (g_shadow_scaled)
    REXLOG_INFO("[native_x_renderer] shadow maps at scale {:.4f} (native_x_renderer_shadow_scale; the render scale is "
                "{:.4f} x {:.4f}): a 1024x1024 map is {}x{} on the host",
                shadow, g_scale.x, g_scale.y, g_shadow_scale.HostWidth(1024), g_shadow_scale.HostHeight(1024));
  else
    REXLOG_INFO("[native_x_renderer] shadow maps at the render scale (native_x_renderer_shadow_scale {:.2f})", asked);
}

// D951 to D953 (the settings cleanup, 16 Dec 2026; TekRantGaming: "a lot of settings require a total game restart. I
// don't believe that all of these settings require a game restart"): settings read only at the start until now,
// applied between two frames when they change, as D804 does for the antialiasing. Each is read under the cvars' lock
// (D814). What changes the render scale still waits for the next start: the translated shaders carry it (D37).
void SwitchLiveSettings() {
  // NXR_LIVE_SETTINGS=0 (tests): none of the three, as before them (an A/B aid).
  static const bool off = [] {
    const char* v = std::getenv("NXR_LIVE_SETTINGS");
    return v && *v == '0';
  }();
  if (off) return;
  // Never in the frame D804 switched the antialiasing in: its switch with one of these after it in one present hung
  // the read backs (D430's signal gate waited 2 s at every signal; runs pf_tmp3 and pf_hang_on, FXAA to FSR 3.1 with
  // the shadow scale 0 to 2 in one step, each time; pf_hang_off with these off, and pf_flip02 with the shadow scale
  // alone, never). The next frame takes them.
  if (g_aa_switch_frame == g_frames_presented) return;
  auto flag = [](const char* name) { return rex::cvar::GetFlagByName(name); };
  // D951: Transparent edges, read by each draw.
  static std::string alpha_to_coverage = flag("native_x_renderer_alpha_to_coverage");
  if (std::string now = flag("native_x_renderer_alpha_to_coverage"); now != alpha_to_coverage) {
    alpha_to_coverage = now;
    if (g_draw) g_draw->SetAlphaToCoverage(now);
    REXLOG_INFO("[native_x_renderer] D951: alpha to coverage switched live to {}", now);
  }
  IRenderDevice* device = g_device->device();
  // D952: the filter that scales the picture into the window and its sharpness (D115), at the present. Not while the
  // render scale it was chosen with waits for the next start (native_x_renderer_upscale_ratio changed with it: FSR 1
  // switched on or off, or its mode): the old scale with the new filter would be neither.
  static const std::string ratio_at_start = flag("native_x_renderer_upscale_ratio");
  static std::string filter_name = flag("native_x_renderer_scaling"), sharpness = flag("native_x_renderer_sharpness");
  static bool told_waits = false;
  const std::string filter_now = flag("native_x_renderer_scaling"), sharpness_now = flag("native_x_renderer_sharpness");
  if (filter_now != filter_name || sharpness_now != sharpness) {
    const std::string ratio = flag("native_x_renderer_upscale_ratio");
    if (std::atof(ratio.c_str()) != std::atof(ratio_at_start.c_str())) {
      if (!told_waits)
        REXLOG_INFO("[native_x_renderer] D952: scaling {} (sharpness {}) waits for the next start: the render scale "
                    "changes with it (upscale ratio {} from {})",
                    filter_now, sharpness_now, ratio, ratio_at_start);
      told_waits = true;
    } else {
      const auto began = std::chrono::steady_clock::now();
      filter_name = filter_now, sharpness = sharpness_now, told_waits = false;
      g_device->context();  // the recorder's calls done
      device->IdleGPU();
      const Scaling::Filter filter = Scaling::ParseFilter(filter_now);
      const float sharp = float(std::atof(sharpness_now.c_str()));
      g_scaling = Scaling();
      if (!g_scaling.Initialize(device, filter, sharp) && filter == Scaling::Filter::kNis) {
        REXLOG_WARN("[native_x_renderer] NVIDIA Image Scaling cannot run on this GPU: AMD FSR 1 instead (D158)");
        g_scaling = Scaling();
        g_scaling.Initialize(device, Scaling::Filter::kFsr, sharp);
      }
      REXLOG_INFO("[native_x_renderer] D952: scaling switched live to {} (sharpness {}) in {:.1f} ms", filter_now,
                  sharpness_now,
                  std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count());
    }
  }
  // D953: the shadow maps' scale (D92). Their targets and the textures resolved from them are let go, with the GPU
  // idle; the game draws its shadow maps every frame, so the next frame makes them at the new scale.
  static std::string shadow = flag("native_x_renderer_shadow_scale");
  if (std::string now = flag("native_x_renderer_shadow_scale"); now != shadow) {
    shadow = now;
    const auto began = std::chrono::steady_clock::now();
    g_device->context();
    device->IdleGPU();
    const Freed targets = g_targets.DropKind(RenderTargets::Kind::kShadow);
    const Freed resolved = g_resolved.DropShadow();
    ConfigureShadowScale(device, std::atof(now.c_str()));
    if (g_draw) g_draw->TargetsChanged();
    REXLOG_INFO("[native_x_renderer] D953: shadow scale switched live to {} in {:.1f} ms ({} targets and {} resolved "
                "textures let go, {} MB)",
                now, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count(),
                targets.count, resolved.count, (targets.bytes + resolved.bytes) >> 20);
  }
}

}  // namespace

bool Initialize(const Profile& profile, rex::system::IGraphicsSystem* graphics, rex::ui::Window* window,
                const std::filesystem::path& cache_root) {
  g_profile = &profile;
  g_cache_root = cache_root;
  if (!REXCVAR_GET(native_x_renderer)) {
    return false;
  }
  // Before taking the window's swap chain: if the profile is incomplete, the Xenos path draws.
  if (!DeviceLayoutComplete(profile.device, "renderer")) {
    return false;
  }
  const ObjectLayout& o = profile.objects;
  if (o.texture_fetch == kUnknown || o.surface_info == kUnknown || o.surface_color_depth_info == kUnknown ||
      o.surface_size == kUnknown || !o.surface_width_minus_one.bits || !o.surface_height_minus_one.bits) {
    REXLOG_WARN("[native_x_renderer] renderer: the profile's object layout lacks the texture or surface fields; off");
    return false;
  }
#if defined(_WIN32)
  void* native_window = window ? window->GetNativeWindowHandle() : nullptr;
#else
  void* native_window = LinuxHostWindow(window);
#endif
  // SDK v0.11+: the graphics system is the bfnative driver's hooks (rex/system/interfaces/graphics.h), there once the
  // title is attached (Bf1943App::OnTitleLaunch).
  if (!graphics) graphics = rex::system::bfnative_graphics();
  if (!graphics || !native_window) {
    REXLOG_ERROR("[native_x_renderer] renderer: needs the bfnative driver and the game's window; nothing draws");
    return false;
  }

  // The window's swap chain is NativeXRenderer's: the bfnative driver has no presenter (SDK v0.11+). It draws
  // nothing either, so without NativeXRenderer nothing draws (under v0.10 the Xenos path did, D56).
  auto device = std::make_unique<Device>();
  auto fall_back = [&](const char* reason) {
    g_blit = Blitter();
    device.reset();
    REXLOG_ERROR("[native_x_renderer] renderer: {}; nothing draws", reason);
    return false;
  };
  // FSR 3.1 picks 16-bit shaders where the GPU has them: the device enables them then (D116).
  bool fsr = REXCVAR_GET(native_x_renderer_antialiasing).rfind("fsr", 0) == 0;
  if (!device->Create(native_window, fsr) || !g_blit.Initialize(device->device())) {
    return fall_back("no host device");
  }
  graphics->SetDetachObserver(&OnTitleDetached, nullptr);
  if (!graphics->SetHostRendering(false)) {
    return fall_back("the graphics system cannot turn host rendering off (SDK patch missing?)");
  }
  // (Under v0.10 store_shaders was turned off here, D60: the bfnative driver builds no pipelines to store.)
  // The render scale (D37): the largest at which the game's image fits the output, which is the swap chain
  // (the monitor in fullscreen, the window's client area otherwise), at least 1, at most what the largest
  // texture allows; or the native_x_renderer_resolution_scale override.
  // Filling the output (D43): when the game widens its cameras, the scale is per axis, so that the image
  // has the output's aspect ratio; the vertical scale is the one computed or forced, and the horizontal one
  // follows from the output's aspect ratio. native_x_renderer_aspect (D104) asks for another ratio than the
  // output's: the image has that one, as large as fits the output, and the presentation centers it with bars.
#if !defined(_WIN32)
  if (static_cast<const HostWindow*>(native_window)->wayland_surface) WaitForFullscreenSize(window, *device);
#endif
  {
    const auto& output = device->swap_chain()->GetDesc();
    uint32_t guest_width = std::max(profile.output_width, 1u), guest_height = std::max(profile.output_height, 1u);
    double guest_aspect = double(guest_width) / guest_height;
    double output_aspect = output.Height ? double(output.Width) / output.Height : guest_aspect;
    double asked_aspect = REXCVAR_GET(native_x_renderer_aspect);
    double image_aspect = asked_aspect > 0.0 ? asked_aspect : output_aspect;
    bool fill = profile.widens_cameras && REXCVAR_GET(native_x_renderer_fill_screen) &&
                std::abs(image_aspect / guest_aspect - 1.0) > 0.01;
    double fit = fill ? std::min(double(output.Height) / guest_height,
                                 double(output.Width) / (guest_width * image_aspect / guest_aspect))
                      : std::min(double(output.Width) / guest_width, double(output.Height) / guest_height);
    double forced = REXCVAR_GET(native_x_renderer_resolution_scale);
    // D157: a spatial upscaler's mode, the scale from the screen divided by its ratio (never below 1, below).
    double ratio = REXCVAR_GET(native_x_renderer_upscale_ratio);
    // Under 1 too (13 Nov 2026, Battlefield 1943's Render resolution above 100%): the image larger than the output,
    // brought down to it when presenting (supersampling).
    bool divided = forced <= 0.0 && ratio > 0.0 && std::abs(ratio - 1.0) > 1e-3;
    double from_output = divided ? fit / ratio : fit;
    uint32_t max_dimension = device->device()->GetAdapterInfo().Texture.MaxTexture2DDimension;
    double factor = fill ? image_aspect / guest_aspect : 1.0;
    double max_scale =
        max_dimension ? double(max_dimension) / std::max(guest_width * std::max(factor, 1.0), double(guest_height))
                      : 1.0;
    double highest = std::max(max_scale, 1.0);
    double scale =
        std::clamp(forced > 0.0 ? forced : from_output, std::min(1.0 / std::min(factor, 1.0), highest), highest);
    // A taller output keeps the horizontal scale at least 1 (the vertical one grows instead).
    g_scale.y = float(scale);
    g_scale.x = float(scale * factor);
    g_aspect_factor = double(g_scale.x) / double(g_scale.y);
    REXLOG_INFO("[native_x_renderer] render scale {:.4f} x {:.4f} ({}{}): the game's {}x{} rendered at {}x{}, for a {}x{} "
                "output",
                g_scale.x, g_scale.y,
                forced > 0.0 ? std::string("native_x_renderer_resolution_scale")
                : divided    ? fmt::format("from the output divided by {:.2f}, native_x_renderer_upscale_ratio", ratio)
                             : std::string("from the output"),
                fill ? fmt::format(", filling it: the game's cameras widened by {:.4f}", g_aspect_factor) : "",
                guest_width, guest_height, g_scale.HostWidth(guest_width), g_scale.HostHeight(guest_height),
                output.Width, output.Height);
  }
  g_targets.Initialize(device->device(), g_scale);
  g_resolved.Initialize(device->device(), g_scale);
  ConfigureShadowScale(device->device(), REXCVAR_GET(native_x_renderer_shadow_scale));
  // Occlusion queries measured here and answered to the command processor (D32); without them it
  // reports its fake sample count. The SDK's occlusion_query_enable (on by default) decides, as on the Xenos
  // path: a game that turns it off keeps the fake count (D67). Unregistered (no GPU plugin): on.
  bool measure_queries = rex::cvar::GetFlagByName("occlusion_query_enable").empty() ||
                         rex::cvar::Query<bool>("occlusion_query_enable");
  g_queries_on = measure_queries && g_queries.Initialize(device->device()) &&
                 graphics->SetOcclusionQueryResolver(&OcclusionQueries::Resolve, &g_queries);
  // Samples are counted at the render scale and reported at the game's (D32, D37).
  g_queries.SetSampleScale(double(g_scale.x) * double(g_scale.y));
  if (!measure_queries) {
    REXLOG_INFO("[native_x_renderer] occlusion queries not measured (occlusion_query_enable = false): the command "
                "processor's fake sample count, as on the Xenos path");
  } else if (!g_queries_on) {
    REXLOG_WARN("[native_x_renderer] occlusion queries not measured (SDK patch 0003 missing, or no device support)");
  }
  // The guest's display gamma ramp (D36); without it the front buffer is presented as it is.
  g_gamma.Initialize(device->device(), graphics);
  // The filter that scales the image into the window, and sharpens it (D115). D158: NIS that cannot run on this GPU
  // gives AMD FSR 1 (as King Kong's presenters without NIS do), and with native_x_renderer_check_nis the GPU is asked
  // whether NIS runs when another filter is chosen (NisSupport), so a game's menu offers NIS only where it does.
  {
    const Scaling::Filter filter = Scaling::ParseFilter(REXCVAR_GET(native_x_renderer_scaling));
    const float sharpness = float(REXCVAR_GET(native_x_renderer_sharpness));
    const bool ok = g_scaling.Initialize(device->device(), filter, sharpness);
    g_gpu_name = device->device()->GetAdapterInfo().Description;
    if (filter == Scaling::Filter::kNis) {
      if (!ok) {
        REXLOG_WARN("[native_x_renderer] NVIDIA Image Scaling cannot run on this GPU: AMD FSR 1 instead (D158)");
        g_scaling.Initialize(device->device(), Scaling::Filter::kFsr, sharpness);
      }
      g_nis_support = ok ? 1 : 0;
    } else if (REXCVAR_GET(native_x_renderer_check_nis)) {
      g_nis_support = Scaling::Supported(device->device(), Scaling::Filter::kNis) ? 1 : 0;
    }
  }
  // Which temporal upscalers this GPU runs, for the game's menus (TemporalSupport): FSR as AMD's library lists it for
  // this GPU (FSR 4 on a Radeon RX 9000 only), XeSS as Intel's library answers for it, DLSS on an NVIDIA GeForce RTX
  // (NGX runs on RTX cards only). Not asked when the game offers none (native_x_renderer_check_temporal, D171).
  if (!REXCVAR_GET(native_x_renderer_check_temporal)) {
    // Not asked: TemporalSupport answers "not known" (false), so a game keeps the answer of the start that asked (D801).
    g_temporal_support = -1;
    REXLOG_INFO("[native_x_renderer] temporal upscalers: not checked (native_x_renderer_check_temporal off)");
  } else {
    bool fsr4 = false, fsr3 = false;
    Fsr probe;
    probe.Generations(device->device(), &fsr4, &fsr3);
    const bool xess = Xess::Runs(device->device());
    const GraphicsAdapterInfo& adapter = device->device()->GetAdapterInfo();
    const std::string name = adapter.Description;
    const bool dlss = adapter.Vendor == ADAPTER_VENDOR_NVIDIA && name.find("RTX") != std::string::npos;
    g_temporal_support = (fsr4 ? 1 : 0) | (fsr3 ? 2 : 0) | (xess ? 4 : 0) | (dlss ? 8 : 0);
    REXLOG_INFO("[native_x_renderer] temporal upscalers on {}: FSR 4 {}, FSR 3.1 {}, XeSS {}, DLSS {}", name,
                fsr4 ? "yes" : "no", fsr3 ? "yes" : "no", xess ? "yes" : "no", dlss ? "yes" : "no");
  }
  // The SDK's dialogs (D75): without them a game that asks for text (GRAW's new game) waits on a black screen.
  g_window = window;
  if (!g_overlay.Initialize(device->device(), device->swap_chain()->GetDesc().ColorBufferFormat)) {
    REXLOG_WARN("[native_x_renderer] the SDK's dialogs cannot be drawn (no overlay pipeline)");
  }
  // Antialiasing (D41), where the profile names the finished scene's resolve, or a temporal upscaler (D46 to D53,
  // D116, D119 to D121); chosen again live when the setting changes (D804: SwitchAntialiasing).
  ConfigureAntialiasing(device->device(), REXCVAR_GET(native_x_renderer_antialiasing), true);
  // Frame generation (D123): the temporal upscaler's view and motion vectors are its inputs (at the start only).
  if (REXCVAR_GET(native_x_renderer_frame_generation)) {
    if (!g_temporal) {
      REXLOG_WARN("[native_x_renderer] frame generation needs DLSS or FSR 3.1 on (their 3D view and motion vectors): "
                  "off");
    } else if (g_framegen.Load(device->device())) {
      g_frame_generation = true;
      device->ForceVsync(true);
      REXLOG_INFO("[native_x_renderer] frame generation: AMD FSR 3.1's, a frame between each two of the game's, with "
                  "V-Sync (D123)");
    }
  }
  // D132: ambient occlusion where the profile names its moment and the main view is found from the draws.
  // Started whatever native_ao_mode says, so that the menu can turn it on and off at once.
  if (profile.ao_resolve_caller && profile.upscale_resolve_caller && !profile.view_hooks) {
    g_gtao_on = g_gtao.Initialize(device->device());
    g_ssgi_on = g_ssgi.Initialize(device->device());
    g_opaque_moment = g_gtao_on || g_ssgi_on;
    // The view is found from the draws (D119) with the camera vote's registers, as with an upscaler.
    if (g_gtao_on || g_ssgi_on) g_auto_views = true, g_camera_vote = true;
    REXLOG_INFO("[native_x_renderer] ambient occlusion (GTAO, D132): {}", g_gtao_on ? "on" : "could not start");
    REXLOG_INFO("[native_x_renderer] global illumination (SSGI, D133): {}", g_ssgi_on ? "on" : "could not start");
  }
  g_timer.Initialize(device->device());
  g_capture.Initialize(device->device());
  // NXR_GPU_FRAME_TIMES=<file> (D808, tests): each frame's GPU start and end, for the frames' pacing on the GPU.
  if (const char* path = std::getenv("NXR_GPU_FRAME_TIMES"); path && *path) {
    if (std::FILE* log = std::fopen(path, "w")) g_marks.SetLog(log);
    g_marks_always = true;
  }
  if (const char* v = std::getenv("NXR_GPU_MARKS"); v && *v == '1') g_marks_always = true;
  g_marks.SetOn(g_marks_always || g_temporal);
  g_timer.Begin(device->context());
  g_device = std::move(device);
  g_device_for_queries.store(g_device.get(), std::memory_order_release);
  g_registers = std::make_unique<rex::graphics::RegisterFile>();
  // The renderer's thread (D71), only where the command processor can wait for it before it signals the game
  // (SetSignalGate(nullptr) answers whether it can, and sets nothing).
  bool threaded = REXCVAR_GET(native_x_renderer_thread);
  if (threaded && !graphics->SetSignalGate(nullptr, nullptr)) {
    REXLOG_WARN("[native_x_renderer] the command processor has no signal gate (SDK patch 0006 missing): the renderer "
                "runs on the game's render thread");
    threaded = false;
  }
  // Presenting with the guest's swaps (D86): the renderer's thread, and the command processor's swap counts
  // (SDK patch 0008).
  g_graphics = graphics;
  if (REXCVAR_GET(native_x_renderer_present_with_swaps)) {
    uint64_t issued = 0, executed = 0;
    if (!threaded) {
      REXLOG_WARN("[native_x_renderer] native_x_renderer_present_with_swaps needs the renderer's own thread: frames "
                  "are shown when the game calls Present");
    } else if (!graphics->GetSwapCounts(issued, executed)) {
      REXLOG_WARN("[native_x_renderer] the command processor does not count the guest's swaps (SDK patch 0008 "
                  "missing): frames are shown when the game calls Present");
    } else {
      g_present_with_swaps = true;
      g_last_swap_tag = issued;
      g_swaps_executed.store(executed, std::memory_order_relaxed);
    }
  }
  CommandQueue::Poller poller = nullptr;
  if (g_present_with_swaps) poller = [] {
    g_device->recorder().BeginInline();
    PresentPending();
    g_device->recorder().EndInline();
  };
  const bool raise = REXCVAR_GET(native_x_renderer_raise_priority);
  g_queue.SetRaisePriority(raise);
  if (threaded && REXCVAR_GET(native_x_renderer_record_thread)) {
    const uint32_t cores = AvailableCores(), need = uint32_t(std::max(0, REXCVAR_GET(native_x_renderer_record_thread_cores)));
    if (cores >= need) g_device->recorder().Start();
    // D229: the race check's self-test (NXR_RACE_SELFTEST=1, with NXR_RACE_CHECK=1).
    if (const char* t = std::getenv("NXR_RACE_SELFTEST"); t && *t == '1') g_device->RaceSelfTest();
    REXLOG_INFO("[native_x_renderer] recorder thread {} ({} cores, at least {} for it); waits {}",
                cores >= need ? "on" : "off", cores, need, SpinWaitsAllowed() ? "spin, then sleep" : "sleep at once");
  }
  // Hotfix 0.4.8.11: D430's read backs queued (with the renderer on its own thread, whose signals wait for them).
  g_read_back_queued = threaded && REXCVAR_GET(native_x_renderer_read_back_queued);
  if (g_read_back_queued) g_queue.SetIdleWork([] { return CompleteReadBacks(false); });
  // D630: with the read backs queued, the GPU kept at most this many frames behind while they come.
  if (g_read_back_queued) {
    const int32_t depth = REXCVAR_GET(native_x_renderer_read_back_frames_in_flight);
    if (depth > 0) g_device->SetReadBackDepth(uint64_t(depth), 120);
    REXLOG_INFO("[native_x_renderer] D430 read backs queued; while they come the GPU at most {} (D630)",
                depth > 0 ? std::to_string(depth) + " frames behind" : std::string("2 frames behind, as always (off)"));
  }
  g_queue.Start(threaded, &Execute, poller);
  if (threaded) {
    // The gate is called on the command processor's thread: its priority raised there, the first time (D136).
    static bool raise_gate = false;
    raise_gate = raise;
    graphics->SetSignalGate(
        [](void*, uint64_t tag) {
          static thread_local bool raised = false;
          if (raise_gate && !raised) raised = true, RaiseCurrentThreadPriority();
          g_queue.WaitIdle(tag);
          WaitReadBacks(tag);  // hotfix 0.4.8.11
        },
        nullptr, [](void*) {
          WaitReplays();
          return g_queue.Produced();
        });
    const int32_t replay_threads = REXCVAR_GET(native_x_renderer_replay_threads);
    for (int32_t i = 0; replay_threads > 0 && i <= replay_threads; ++i) g_replay_slots.push_back(new ReplaySlot(*g_profile));
    for (int32_t i = 0; i < replay_threads; ++i) std::thread(RunReplayWorker).detach();
    std::atexit([] {
      g_queue.Stop();
      if (g_device) g_device->recorder().Stop();
    });
  }
  if (g_present_with_swaps) {
    graphics->SetSwapObserver(
        [](void*, uint64_t executed) {
          g_swaps_executed.store(executed, std::memory_order_release);
          uint64_t pending = g_pending_swap.load(std::memory_order_relaxed);
          if (pending && executed >= pending) g_queue.Wake();
        },
        nullptr);
  }
  REXLOG_INFO("[native_x_renderer] renderer on: the SDK runs the command buffer for synchronization only; the "
              "renderer runs {}; frames are shown {}",
              threaded ? "on a thread of its own (D71)" : "on the game's render thread",
              g_present_with_swaps ? "when the command processor executes their swaps (D86)"
                                   : "when the game calls Present");
  return true;
}

void OnEnter(Call call, PPCContext& ctx, uint8_t* base, bool nested) {
  if (g_window_released.load(std::memory_order_relaxed)) return;
  if (call == Call::kClearF) {
    // Captured right away (ClearF is also called from inside Clear): the bound targets are the ones to clear.
    CaptureClear(ctx, base);
    return;
  }
  if (nested) return;
  if ((Info(call).flags & kReplay) && !g_replay_burst.load()) WakeReplayWorkers(true);
  // The arguments of the calls the renderer acts on; the setters' are not needed (D72).
  switch (call) {
    case Call::kResolve:
    case Call::kPresent:
    case Call::kBeginTiling:
    case Call::kEndTiling:
    case Call::kQueryIssue:
      break;
    default:
      // A recorded command buffer's run (kReplay) hands on the draws it replays (StateTracker::LeaveReplay).
      if (!(Info(call).flags & (kDraw | kReplay))) return;
      break;
  }
  g_call.call = call;
  g_call.r = {ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32, ctx.r8.u32, ctx.r9.u32, ctx.r10.u32};
  g_call.f1 = ctx.f1.f64;
  g_call.lr = uint32_t(ctx.lr);
  static const bool resolve_log = std::getenv("NXR_RESOLVE_LOG") != nullptr;
  bool outer = g_profile->scene_resolve_outer_caller != 0 || resolve_log;
  for (const Profile::CpuReadResolve& z : g_profile->cpu_read_resolves) outer |= z.caller && z.outer_caller;  // D165, D430
  g_call.outer_lr = call == Call::kResolve && outer ? OuterReturnAddress(base, ctx.r1.u32) : 0;
  if (call == Call::kPresent) g_front_buffer = ctx.r4.u32;
}

void OnLeave(const TrackedCall& tracked, StateTracker& tracker, PPCContext& ctx, uint8_t* base) {
  (void)ctx;
  if (g_window_released.load(std::memory_order_relaxed)) return;
  if (tracked.call != g_call.call) return;
  if (tracked.draw) {
    CaptureDraw(tracked, tracker, base);
    return;
  }
  switch (tracked.call) {
    case Call::kBeginTiling:
      CaptureBeginTiling(base, g_call);
      break;
    case Call::kEndTiling: {
      Capture capture(Command::Type::kEndTiling);
      capture.command.on = g_call.r[3] != 0;
      break;
    }
    case Call::kResolve:
      CaptureResolve(base, g_call, *tracked.scan);
      break;
    case Call::kQueryIssue:
      if (g_queries_on) CaptureQuery(g_call, *tracked.scan);
      break;
    case Call::kPresent:
      CapturePresent(tracker, base);
      break;
    default:
      break;  // the call's state is in the tracker; nothing to do here
  }
}

bool DispatchReplay(Call call, StateTracker& tracker, const uint8_t* base) {
  if (g_replay_slots.empty()) return false;
  tracker.set_sync(&SyncReplays);
  if (g_replay_burst.load() == g_replay_slots.size()) SyncReplays(tracker);
  const uint32_t i = g_replay_burst.load();
  ReplaySlot& s = *g_replay_slots[i];
  if (!tracker.TakeReplay(call, base, s.job)) return false;
  if (!i) {
    g_replay_programs[0] = tracker.vertex_program_ptr();
    g_replay_programs[1] = tracker.pixel_program_ptr();
  }
  g_replay_base = base;
  for (uint32_t k = 0; k < 5; ++k) s.bound[k] = ReadBoundSurface(base, s.job.device, k);
  const uint64_t seq = g_replays_dispatched.load() + 1;
  s.seq.store(seq);
  s.pending.store(i ? 2 : 1);
  s.credited.store(i == 0);
  s.state.store(kReplayQueued);
  g_replay_burst.store(i + 1);
  g_replays_dispatched.store(seq);
  // The slot before is enqueued already: this slot's credit is given here. A worker may have run and finished it in the
  // meantime (it could take it once its state was Queued); this credit is then its last pending unit and it is enqueued
  // here, or no one ever would and every later wait for it spun for good (perf-0486, 30 Nov 2026: two hang dumps, the
  // render job thread in WaitReplays with no slot queued or running; the result was ignored since 17 Nov, 0.4.8 too).
  if (i && g_replays_enqueued.load() >= seq - 1 && CreditReplay(s)) EnqueueReplayChain(i);
  WakeReplayWorkers(false);
  return true;
}

void OnFrameEnd(uint32_t frame) {
  if (!g_device || g_window_released.load(std::memory_order_relaxed)) return;
  Capture capture(Command::Type::kFrameEnd);
  capture.command.frame = frame;
  capture.command.captured = g_captured;
  g_captured = 0;
  g_frames_captured.fetch_add(1, std::memory_order_relaxed);
}

double AspectFactor() { return g_aspect_factor; }

void GpuBenchmarkStart() { g_gpu_benchmark.Request(); }
bool GpuBenchmarkResult(double* ms) { return g_gpu_benchmark.Result(ms); }
bool TemporalSupport(bool* fsr4, bool* fsr3, bool* xess, bool* dlss) {
  const int support = g_temporal_support.load();
  if (support < 0) return false;
  *fsr4 = (support & 1) != 0, *fsr3 = (support & 2) != 0, *xess = (support & 4) != 0, *dlss = (support & 8) != 0;
  return true;
}
bool NisSupport(bool* runs, std::string* gpu) {
  const int support = g_nis_support.load();
  if (support < 0) return false;
  if (runs) *runs = support == 1;
  if (gpu) *gpu = g_gpu_name;
  return true;
}

void NightVehicleSeated(bool seated) { g_night_vehicle_seated.store(seated, std::memory_order_relaxed); }
void SetStormPattern(const StormPattern& pattern) {
  if (!pattern.frames || !pattern.width || !pattern.height || !pattern.count || pattern.count > 256) return;
  std::lock_guard lock(g_storm_pattern_mutex);
  const size_t bytes = size_t(pattern.width) * pattern.height * pattern.count;
  g_storm_pattern_bytes.assign(pattern.frames, pattern.frames + bytes);
  g_storm_pattern_meta = pattern;
  g_storm_pattern_meta.frames = nullptr;
  g_storm_pattern_new = true;
}
void SetMapArea(float x, float z, float reach) {
  g_map_x.store(x, std::memory_order_relaxed), g_map_z.store(z, std::memory_order_relaxed);
  if (reach > 0.0f) g_map_reach.store(reach, std::memory_order_relaxed);
  g_map_known.store(true, std::memory_order_relaxed);
}
void SetPlayerGroups(const float* xz, uint32_t count) { SetStrikeGroups(xz, count); }
void SetFogMovers(const FogMover* movers, uint32_t count) {  // D231
  std::lock_guard lock(g_fog_push.mutex);
  g_fog_push.movers.clear();
  for (uint32_t i = 0; movers && i < count && i < uint32_t(GroundFog::kMaxPushers); ++i) {
    GroundFog::Pusher p;
    std::memcpy(p.position, movers[i].position, sizeof(p.position));
    std::memcpy(p.velocity, movers[i].velocity, sizeof(p.velocity));
    p.radius = movers[i].radius;
    if (movers[i].half[0] > 0.0f && movers[i].half[1] > 0.0f) {  // D267, third step: a box (a vehicle's parts' footprint)
      std::memcpy(p.axis, movers[i].axis, sizeof(p.axis));
      std::memcpy(p.half, movers[i].half, sizeof(p.half));
    }
    g_fog_push.movers.push_back(p);
  }
  g_fog_push.movers_at = std::chrono::steady_clock::now();
}
void FogBlast(const float position[3], float radius, float strength) {
  GroundFog::Pusher p;
  p.kind = 1, p.radius = radius, p.strength = strength;
  std::memcpy(p.position, position, sizeof(p.position));
  ChristmasBlast(position, radius);  // D318: the snow it clears, while the Christmas event is on
  std::lock_guard lock(g_fog_push.mutex);
  if (g_fog_push.once.size() < 16) g_fog_push.once.push_back(p);
}
void FogShot(const float from[3], const float to[3], float strength) {
  GroundFog::Pusher p;
  p.kind = 2, p.radius = 0.8f, p.strength = strength;
  std::memcpy(p.position, from, sizeof(p.position));
  std::memcpy(p.velocity, to, sizeof(p.velocity));
  std::lock_guard lock(g_fog_push.mutex);
  if (g_fog_push.once.size() < 16) g_fog_push.once.push_back(p);
}
void NightModels(const NightModelLamps* models, uint32_t count) {
  std::lock_guard lock(g_night_lamps_mutex);
  if (models && count) g_night_models.assign(models, models + count);
  else g_night_models.clear();
  ++g_night_models_version;
  REXLOG_INFO("[native_x_renderer] night: {} models with lamps (D163)", g_night_models.size());
}
void NightRooms(const NightRoom* rooms, uint32_t count) {
  std::lock_guard lock(g_night_lamps_mutex);
  if (rooms && count) g_night_rooms.assign(rooms, rooms + count);
  else g_night_rooms.clear();
  ++g_night_rooms_version;
  REXLOG_INFO("[native_x_renderer] night: {} rooms of the level's buildings (D222)", g_night_rooms.size());
}

void SetWorldState(const WorldState& state) {
  std::lock_guard lock(g_world_mutex);
  g_world_set = state, g_world_set_at = std::chrono::steady_clock::now();
}
void SnapWorld(double seconds) {
  const auto until = std::chrono::steady_clock::now() + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                                             std::chrono::duration<double>(std::max(seconds, 0.0)));
  g_world_snap_until.store(until.time_since_epoch().count(), std::memory_order_relaxed);
  g_world_snaps.fetch_add(1, std::memory_order_relaxed);
}
void ClearGroundWeather(const char* why) {
  g_ground_clears.fetch_add(1, std::memory_order_relaxed);
  REXLOG_INFO("[native_x_renderer] weather (D640): what it left on the ground cleared ({})", why ? why : "");
}
WorldState CurrentWorldState() { return World(); }

void NightLamps(const NightLamp* lamps, uint32_t count) {
  std::lock_guard lock(g_night_lamps_mutex);
  if (lamps && count) g_night_lamps.assign(lamps, lamps + count);
  else g_night_lamps.clear();
  ++g_night_lamps_version;
  g_night_lamps_present.store(!g_night_lamps.empty());
  REXLOG_INFO("[native_x_renderer] night: {} lamps of the level (D163)", g_night_lamps.size());
}

void StorageProgress(uint32_t* queued, uint32_t* done, uint32_t* loading, uint32_t* finished) {
  StoredPipelineProgress(queued, done, loading, finished);
}

void SetGameAspectBox(bool on) {
  Capture capture(Command::Type::kAspectBox);
  capture.command.on = on;
}

void BeginView(const float* scene_view_projection) {
  Capture capture(Command::Type::kBeginView);
  capture.command.has_matrix = scene_view_projection != nullptr;
  if (scene_view_projection) std::memcpy(capture.command.matrix.data(), scene_view_projection, 16 * sizeof(float));
}

void EndViewGeometry() { Capture capture(Command::Type::kEndViewGeometry); }

namespace {

// A lost device (TekRantGaming, 21 Nov 2026: "it froze my game when i loaded into the server"; NVIDIA's driver reset
// the GPU, nvlddmkm event 153). DiligentCore ignores Vulkan's VK_ERROR_DEVICE_LOST in release builds: its waits return
// at once, so frames look complete and the game runs on, while nothing new is drawn (a frozen picture) and the command
// queue's fence stops. Checked every 30 frames: the queue's completed fence has not moved for 3 s while 60 or more
// frames were presented and more than 64 submissions wait. The game reads DeviceLost() and tells the player.
// NXR_TEST_DEVICE_LOST=<s>: taken as lost that many seconds after the renderer's first frame (tests).
std::atomic<bool> g_device_lost{false};

void WatchDeviceLoss() {
  using Clock = std::chrono::steady_clock;
  static const Clock::time_point start = Clock::now();
  static const double test_after = [] {
    const char* v = std::getenv("NXR_TEST_DEVICE_LOST");
    return v && *v ? std::atof(v) : -1.0;
  }();
  if (g_device_lost.load(std::memory_order_relaxed) || !g_device) return;
  const Clock::time_point now = Clock::now();
  if (test_after >= 0 && std::chrono::duration<double>(now - start).count() >= test_after) {
    REXLOG_ERROR("[native_x_renderer] the Vulkan device taken as lost (NXR_TEST_DEVICE_LOST={:.0f})", test_after);
    g_device_lost.store(true, std::memory_order_relaxed);
    return;
  }
  static uint64_t last_completed = 0, presented_then = 0;
  static Clock::time_point moved_at = now;
  const Device::FenceState fences = g_device->GetFenceState();
  if (fences.queue_completed != last_completed) {
    last_completed = fences.queue_completed, presented_then = fences.frames_presented, moved_at = now;
    return;
  }
  const double still = std::chrono::duration<double>(now - moved_at).count();
  if (still >= 3.0 && fences.frames_presented >= presented_then + 60 && fences.queue_next > fences.queue_completed + 64) {
    REXLOG_ERROR("[native_x_renderer] the Vulkan device is lost: the command queue's fence has stood at {} for {:.1f} s "
                 "({} submissions waiting) while {} frames were presented (the graphics driver reset the GPU?)",
                 fences.queue_completed, still, fences.queue_next - fences.queue_completed,
                 fences.frames_presented - presented_then);
    g_device_lost.store(true, std::memory_order_relaxed);
  }
}

void ExecuteFrameEnd(const Command& c) {
  uint32_t frame = c.frame;
  ++g_frames_presented;
  g_frames_presented_shared.store(g_frames_presented, std::memory_order_release);  // D1702
  if (frame % 30 == 0) {
    diag::ScopedSlice slice(kSliceFrameEndDeviceCheck);
    WatchDeviceLoss();
  }
  g_timer.SetFrame(frame, REXCVAR_GET(native_x_renderer_hitch_ms));
  {
    // NXR_TEX_LOADS=1: how many frames the game has ended that this thread has not (each 600 frames: average, most).
    static const bool on = [] {
      const char* v = std::getenv("NXR_TEX_LOADS");
      return v && *v == '1';
    }();
    static uint64_t sum = 0;
    static uint32_t most = 0, n = 0;
    if (on) {
      const uint32_t behind = g_frames_captured.load(std::memory_order_relaxed) - g_frames_presented;
      sum += behind;
      most = std::max(most, behind);
      if (++n == 600) {
        REXLOG_INFO("[native_x_renderer] frames the game has ended ahead of the renderer: {:.2f} average, {} most",
                    double(sum) / n, most);
        sum = 0, most = 0, n = 0;
      }
    }
  }
  g_upload_ahead = REXCVAR_GET(native_x_renderer_upload_ahead);
  {
    diag::ScopedSlice slice(kSliceFrameEndSdk);
    sdk::NextFrame();
  }
  // Render targets and resolved textures unused for a minute are freed (D52): 3600 frames at 60 FPS, and as many
  // more as the frame rate since the last log is above that (D74; at 120 FPS 3600 frames were half a minute). The
  // resolved textures that still hold their resolve, only above native_x_renderer_resolved_memory_mb (D96).
  {
    diag::ScopedSlice slice(kSliceFrameEndFreeTargets);
    uint64_t unused_frames = 3600;
    if (g_pacing.frames && g_pacing.interval_ms > 0) {
      unused_frames = std::max<uint64_t>(unused_frames, uint64_t(60000.0 * g_pacing.frames / g_pacing.interval_ms));
    }
    uint64_t keep_bytes = uint64_t(std::max(0, REXCVAR_GET(native_x_renderer_resolved_memory_mb))) << 20;
    Freed targets = g_targets.EndFrame(unused_frames), resolved = g_resolved.EndFrame(unused_frames, keep_bytes);
    if (targets.count || resolved.count) {
      if (g_draw) g_draw->TargetsChanged();
      if (targets.count) g_gtao.ForgetTargets(), g_ssgi.ForgetTargets();
      REXLOG_INFO("[native_x_renderer] renderer: frame {}: freed after a minute unused: {} render targets ({} MB), {} "
                  "resolved textures ({} MB); {} and {} left",
                  frame, targets.count, targets.bytes >> 20, resolved.count, resolved.bytes >> 20, g_targets.count(),
                  g_resolved.count());
    }
  }
  // The frame was submitted at Present: collect the occlusion query results that arrived.
  if (g_queries_on) {
    diag::ScopedSlice slice(kSliceFrameEndQueries);
    g_queries.Poll();
  }
  std::optional<diag::ScopedSlice> stats_slice(std::in_place, kSliceFrameEndStats);
  DrawPath::Stats draws = g_draw ? g_draw->TakeStats() : DrawPath::Stats{};
  diag::NoteDrawFrame(draws.translating, draws.compiling, draws.failed, draws.waited, draws.waited_ms,
                      draws.pipelines.count - std::min(draws.pipelines.count, draws.stored_prepared));  // stage 1b, D406
  {
    // NXR_DRAW_DROPS=1 (a bring-up aid): a frame with under 80% of the last frame's draws is logged with the recorded
    // command buffer runs since the last frame (objects flickering out).
    static const int drops = [] {
      const char* v = std::getenv("NXR_DRAW_DROPS");
      return v && *v ? std::atoi(v) : 0;
    }();
    static uint32_t last_draws = 0;
    static ReplayStats last_replay{};
    // NXR_DRAW_DROPS=2: also every frame that skipped any draw (still translating, its pipeline compiling, failed, or
    // no targets), the first 400: what shows as a flash of a missing object or effect.
    if (drops >= 2 && (draws.translating || draws.compiling || draws.failed || draws.no_targets)) {
      static uint32_t logged = 0;
      if (logged < 400) {
        ++logged;
        REXLOG_INFO("[native_x_renderer] skipped draws: frame {}: {} drawn; skipped {} translating, {} compiling, {} "
                    "failed, {} without targets",
                    frame, draws.draws, draws.translating, draws.compiling, draws.failed, draws.no_targets);
      }
    }
    if (drops) {
      const ReplayStats r = GetReplayStats();
      if (last_draws > 200 && draws.draws * 5 < last_draws * 4) {
        REXLOG_INFO("[native_x_renderer] draw drop: frame {}: {} draws after {}; replays this frame {} ({} unread), their "
                    "draws {} ({} without recorded surfaces); skipped {} translating, {} compiling, {} failed, {} without "
                    "targets",
                    frame, draws.draws, last_draws, r.calls - last_replay.calls, r.unread - last_replay.unread,
                    r.draws - last_replay.draws, r.unmatched - last_replay.unmatched, draws.translating, draws.compiling,
                    draws.failed, draws.no_targets);
      }
      last_replay = r;
    }
    last_draws = draws.draws;
  }
  {
    // native_x_renderer_hitch_ms: a long frame, with what this frame did (for play tests: shader stutter, texture
    // streaming, pacing).
    static uint64_t last_loads = 0, last_loaded_bytes = 0;
    static double last_renderer_ms = 0;
    const uint64_t loads = g_draw ? g_draw->texture_loads() : 0;
    const uint64_t loaded_bytes = g_draw ? g_draw->texture_loaded_bytes() : 0;
    double renderer_ms = g_pacing.renderer_ms - last_renderer_ms;
    if (renderer_ms < 0) renderer_ms = g_pacing.renderer_ms;  // the log's reset, every 600 frames
    const double hitch_ms = REXCVAR_GET(native_x_renderer_hitch_ms);
    // win-0486: this frame's pipelines readied for first use and binding sets made (count, ms).
    static internal::CreationTime last_ready{}, last_sets{};
    internal::CreationTime ready{}, sets{};
    if (const PipelineCache* cache = g_draw ? g_draw->pipeline_cache() : nullptr) {
      ready = cache->ready_total(), sets = cache->set_total();
    }
    const uint64_t ready_n = ready.count - last_ready.count, sets_n = sets.count - last_sets.count;
    const double ready_ms = ready.ms - last_ready.ms, sets_ms = sets.ms - last_sets.ms;
    last_ready = ready, last_sets = sets;
    if (hitch_ms > 0 && g_pacing.last_interval_ms > hitch_ms) {
      REXLOG_INFO("[native_x_renderer] hitch: frame {}: first use: {} pipelines readied ({:.1f} ms), {} binding "
                  "sets made ({:.1f} ms)",
                  frame, ready_n, ready_ms, sets_n, sets_ms);
      REXLOG_INFO("[native_x_renderer] hitch: frame {}: {:.1f} ms since the last present (GPU wait {:.1f} ms, renderer "
                  "{:.1f} ms); {} draws ({} drawn); created: {} pipelines ({:.1f} ms, max {:.1f}), {} shader analyses "
                  "({:.1f} ms), {} translations done ({:.1f} ms on workers); draws skipped: {} translating, {} "
                  "compiling; {} waited ({:.1f} ms); texture loads {} ({} KB); uploaded {} KB in {} copies; renderer by "
                  "phase: draws {:.1f} ms, clears {:.1f}, resolves {:.1f}, effects {:.1f}, present {:.1f} (swap chain "
                  "{:.1f}, submit {:.1f})",
                  frame, g_pacing.last_interval_ms, g_pacing.last_wait_ms, renderer_ms, draws.draws, draws.drawn,
                  draws.pipelines.count, draws.pipelines.ms, draws.pipelines.max_ms, draws.analyses.count,
                  draws.analyses.ms, draws.translations.count, draws.translations.ms, draws.translating,
                  draws.compiling, draws.waited, draws.waited_ms, loads - last_loads,
                  (loaded_bytes - last_loaded_bytes) >> 10, draws.uploaded_bytes >> 10, draws.copies, g_phase.draws,
                  g_phase.clears, g_phase.resolves, g_phase.effects, g_phase.present, g_pacing.swap_ms, g_pacing.submit_ms);
    }
    {
      // The frame's record for a game's diagnostics (its black box: native_x_renderer.h SetFrameDiagnostics).
      FrameDiagnostics f;
      f.frame = frame;
      f.interval_ms = float(g_pacing.last_interval_ms);
      f.gpu_wait_ms = float(g_pacing.last_wait_ms);
      f.renderer_ms = float(renderer_ms);
      g_recent_renderer_ms.Add(renderer_ms);  // D1701
      f.swap_ms = float(g_pacing.swap_ms), f.submit_ms = float(g_pacing.submit_ms);
      f.draws = draws.draws, f.drawn = draws.drawn;
      f.skipped_translating = draws.translating, f.skipped_compiling = draws.compiling, f.failed_draws = draws.failed;
      f.waited_draws = draws.waited, f.waited_ms = float(draws.waited_ms);
      f.pipelines = draws.pipelines.count, f.pipelines_ms = float(draws.pipelines.ms);
      f.analyses = draws.analyses.count, f.analyses_ms = float(draws.analyses.ms);
      f.translations = draws.translations.count, f.translations_ms = float(draws.translations.ms);
      f.uploaded_kb = uint32_t(draws.uploaded_bytes >> 10);
      static uint64_t last_producer_ns = 0, last_gate_ns = 0;
      const uint64_t producer_ns = g_queue.producer_total_ns(), gate_ns = g_queue.gate_total_ns();
      f.game_waited_ms = float((producer_ns - last_producer_ns) / 1e6);
      f.gate_waited_ms = float((gate_ns - last_gate_ns) / 1e6);
      last_producer_ns = producer_ns, last_gate_ns = gate_ns;
      f.frames_behind = uint16_t(std::min<uint32_t>(
          g_frames_captured.load(std::memory_order_relaxed) - uint32_t(g_frames_presented), 65535));
      f.draws_ms = float(g_phase.draws), f.resolves_ms = float(g_phase.resolves + g_phase.clears);
      f.effects_ms = float(g_phase.effects), f.present_ms = float(g_phase.present);
      static double last_cpu_ms = -1;
      const double cpu_ms = diag::ThreadCpuMs();
      if (cpu_ms >= 0 && last_cpu_ms >= 0) f.thread_cpu_ms = float(cpu_ms - last_cpu_ms);
      last_cpu_ms = cpu_ms;
      diag::DeliverFrame(f);
    }
    // NXR_FRAME_LOG=<file> (D808, tests): every frame's numbers of the hitch line, one line a frame (interval since
    // the last present, GPU wait, renderer, its phases, swap chain and submit, motion draws): to compare the slow frames
    // of a run with the others.
    static std::FILE* const frame_log = [] {
      const char* path = std::getenv("NXR_FRAME_LOG");
      std::FILE* f = path && *path ? std::fopen(path, "w") : nullptr;
      if (f)
        std::fprintf(f, "interval wait renderer draws clears resolves effects present swap submit motion_draws "
                        "draw_count pipelines pipelines_ms waited uploaded_kb texture_loads game_waited_ms\n");
      return f;
    }();
    // (perf-1219: and the frame's draws, pipelines made, draws that waited, bytes uploaded, texture loads and the
    // game's wait for the queue, to tell what a slow frame had more of.)
    if (frame_log) {
      static uint64_t last_logged_producer_ns = 0;
      const uint64_t producer_now_ns = g_queue.producer_total_ns();
      std::fprintf(frame_log, "%.3f %.3f %.3f %.3f %.3f %.3f %.3f %.3f %.3f %.3f %u %u %u %.3f %u %u %u %.3f\n",
                   g_pacing.last_interval_ms, g_pacing.last_wait_ms, renderer_ms, g_phase.draws, g_phase.clears,
                   g_phase.resolves, g_phase.effects, g_phase.present, g_pacing.swap_ms, g_pacing.submit_ms,
                   unsigned(draws.motion_drawn), unsigned(draws.draws), unsigned(draws.pipelines.count),
                   draws.pipelines.ms, unsigned(draws.waited), unsigned(draws.uploaded_bytes >> 10),
                   unsigned(loads - last_loads), (producer_now_ns - last_logged_producer_ns) / 1e6);
      last_logged_producer_ns = producer_now_ns;
    }
    // D808: the phases summed for the periodic log.
    g_phase_sum.draws += g_phase.draws, g_phase_sum.clears += g_phase.clears, g_phase_sum.resolves += g_phase.resolves;
    g_phase_sum.effects += g_phase.effects, g_phase_sum.present += g_phase.present;
    ++g_phase_frames;
    g_phase = {};
    g_pacing.swap_ms = g_pacing.submit_ms = 0;
    last_loads = loads;
    last_loaded_bytes = loaded_bytes;
    last_renderer_ms = g_pacing.renderer_ms;
  }
  g_creation.analyses.Merge(draws.analyses);
  g_creation.translations.Merge(draws.translations);
  g_creation.pipelines.Merge(draws.pipelines);
  g_creation.translating_draws += draws.translating;
  g_creation.compiling_draws += draws.compiling;
  g_creation.waited_draws += draws.waited;
  g_creation.waited_ms += draws.waited_ms;
  g_creation.max_waited_ms = std::max(g_creation.max_waited_ms, draws.max_waited_ms);
  ++g_uploads.frames;
  g_uploads.copies += draws.copies;
  g_uploads.max_copies = std::max<uint64_t>(g_uploads.max_copies, draws.copies);
  g_uploads.uploaded_bytes += draws.uploaded_bytes;
  g_uploads.unchanged_bytes += draws.unchanged_bytes;
  g_uploads.unwatched_hashed_bytes += draws.unwatched_hashed_bytes;
  g_uploads.unwatched_pages = draws.unwatched_pages;
  g_uploads.unwatched_copy_bytes = draws.unwatched_copy_bytes;
  g_uploads.ahead_batches += draws.ahead_batches;
  g_uploads.ahead_draws += draws.ahead_draws;
  g_motion.matched += draws.motion_matched;
  g_motion.moved += draws.motion_moved;
  g_motion.drawn += draws.motion_drawn;
  g_motion.camera += draws.motion_camera;
  g_motion.no_matrix += draws.motion_no_matrix;
  g_motion.small_change += draws.motion_small_change;
  g_motion.other_registers += draws.motion_other_registers;
  g_motion.not_camera += draws.motion_not_camera;
  g_motion.max_drawn = std::max<uint64_t>(g_motion.max_drawn, draws.motion_drawn);
  g_motion.candidates += draws.motion_candidates;
  g_motion.summarized += draws.motion_summarized;
  g_motion.crowded += draws.motion_crowded;
  g_motion.queued += draws.motion_queued;
  g_motion.queued_crowded += draws.motion_queued_crowded;
  g_motion.queue_bytes += draws.motion_queue_bytes;
  g_motion.match_ns += draws.motion_match_ns;
  g_motion.draw_ns += draws.motion_draw_ns;
  g_motion.wait_ns += draws.motion_wait_ns;
  g_motion.keep_ns += draws.motion_keep_ns;
  g_motion.longest_key = std::max<uint64_t>(g_motion.longest_key, draws.motion_longest_key);
  stats_slice.reset();
  std::optional<diag::ScopedSlice> logs_slice(std::in_place, kSliceFrameEndLogs);
  {  // Tests (NXR_GPU_SECTIONS_TEST=<frames>, D425): the GPU sections every that many frames, in place of every 600
    static const uint64_t test_every = [] {
      const char* v = std::getenv("NXR_GPU_SECTIONS_TEST");
      return v ? uint64_t(std::clamp(std::atoi(v), 0, 600)) : 0u;
    }();
    static uint64_t test_from = 0;
    if (test_every && (g_frames_presented % test_every == 0 || g_frames_presented % 600 == 0)) {
      if (const std::string sections = g_sections.Take(g_frames_presented - test_from); !sections.empty())
        REXLOG_INFO("[native_x_renderer] renderer: frame {}: GPU ms a frame by pass (test, {} frames): {}", frame,
                    g_frames_presented - test_from, sections);
      test_from = g_frames_presented;
    }
  }
  // NXR_AB_STEPS (tests, hotfix 0.4.8.11: the Christmas look's costs in one run, one scene): settings set by turns,
  // a step every 600 frames, so each of these 600-frame lines is one step's: "name=value,name=value;name=value;..."
  // (step k sets the k-th list). Each step starts the frame after those lines and is logged then; the lines at the next
  // 600th frame are its.
  {
    static const std::vector<std::vector<std::pair<std::string, std::string>>> steps = [] {
      std::vector<std::vector<std::pair<std::string, std::string>>> out;
      const char* v = std::getenv("NXR_AB_STEPS");
      std::string all = v ? v : "";
      for (size_t at = 0; at < all.size();) {
        const size_t end = std::min(all.find(';', at), all.size());
        std::vector<std::pair<std::string, std::string>> step;
        const std::string one = all.substr(at, end - at);
        for (size_t p = 0; p < one.size();) {
          const size_t e = std::min(one.find(',', p), one.size());
          const std::string kv = one.substr(p, e - p);
          if (const size_t eq = kv.find('='); eq != std::string::npos) step.emplace_back(kv.substr(0, eq), kv.substr(eq + 1));
          p = e + 1;
        }
        out.push_back(std::move(step));
        at = end + 1;
      }
      return out;
    }();
    if (!steps.empty() && g_frames_presented % 600 == 1) {
      const size_t k = size_t(g_frames_presented / 600) % steps.size();
      for (const auto& [name, value] : steps[k]) rex::cvar::SetFlagByName(name, value);
      REXLOG_INFO("[native_x_renderer] renderer: frame {}: A/B step {} of {} from here (NXR_AB_STEPS)", frame, k,
                  steps.size());
    }
  }
  if (g_frames_presented == 1 || g_frames_presented % 600 == 0) {
    REXLOG_INFO("[native_x_renderer] renderer: frame {}: {} clears, {} resolves ({} skipped, {} also written to the guest "
                "memory mirror for vertex reads, D140); {} render targets, {} "
                "resolve targets ({} invalidated by guest memory changes, {} kept with their memory unchanged; {} fetches in "
                "600 frames read guest memory a resolve had written)",
                frame, g_stats.clears, g_stats.resolves, g_stats.skipped_resolves, g_stats.mirror_writes, g_targets.count(),
                g_resolved.count(), g_resolved.TakeInvalidated(), g_resolved.TakeKept(), g_resolved.TakeGoneReads());
    FrameTimer::Result gpu = g_timer.Take();
    if (const std::string sections = g_sections.Take(g_uploads.frames); !sections.empty())
      REXLOG_INFO("[native_x_renderer] renderer: frame {}: GPU ms a frame by pass: {}", frame, sections);
    if (g_phase_frames) {
      const double n = double(g_phase_frames);
      REXLOG_INFO("[native_x_renderer] renderer: frame {}: renderer CPU by phase (D808), per frame: draws {:.2f} ms, "
                  "clears {:.2f}, resolves {:.2f}, effects (the upscaler, ambient occlusion, motion blur) {:.2f}, "
                  "present {:.2f}",
                  frame, g_phase_sum.draws / n, g_phase_sum.clears / n, g_phase_sum.resolves / n, g_phase_sum.effects / n,
                  g_phase_sum.present / n);
      g_phase_sum = {};
      g_phase_frames = 0;
    }
    {
      const GpuMarks::Result m = g_marks.Take();
      if (m.frames)  // (none without a temporal upscaler: D815)
        REXLOG_INFO("[native_x_renderer] renderer: frame {}: GPU by part (D803, {} frames, {} late): before the 3D view "
                  "{:.2f} ms, the view {:.2f}, the upscaler {:.2f}, the view's effects {:.2f}, the post-processing and "
                  "HUD {:.2f}, presenting {:.2f}",
                  frame, m.frames, m.late, m.ms[kMarkView], m.ms[kMarkViewEnd], m.ms[kMarkUpscaled], m.ms[kMarkEffects],
                  m.ms[kMarkPost], m.ms[kMarkPresent]);
    }
    REXLOG_INFO("[native_x_renderer] renderer: frame {}: {} draw calls, {} drawn, {} without targets, {} failed, {} waiting for "
                "their pipeline; "
                "{} KB uploaded in {} copies; textures: {} resolved, {} guest, {} placeholders (and {} for the "
                "other dimension); {} texture and sampler bindings set, shader resources committed in {} draws "
                "(binding sets: {} created, {} kept, D111); {} "
                "shaders, {} pipelines; GPU {:.2f} ms average, {:.2f} ms max over {} frames ({} more than 32 frames "
                "late)",
                frame, draws.draws, draws.drawn, draws.no_targets, draws.failed, draws.compiling,
                draws.uploaded_bytes >> 10,
                draws.copies, draws.textures_resolved, draws.textures_guest, draws.textures_placeholder,
                draws.textures_other_dimension, draws.bindings_set, draws.committed, draws.binding_sets_created,
                draws.binding_sets_kept,
                g_draw ? g_draw->shader_count() : 0, g_draw ? g_draw->pipeline_count() : 0, gpu.average_ms,
                gpu.max_ms, gpu.frames, gpu.late);
    if (g_aa.mode() != Antialiasing::Mode::kOff) {
      REXLOG_INFO("[native_x_renderer] renderer: frame {}: antialiasing ({}) applied {} times in {} frames ({} sets of "
                  "its image sized textures made, D141)",
                  frame, Antialiasing::ModeName(g_aa.mode()), g_aa.TakeApplied(), g_uploads.frames, g_aa.TakeMade());
    }
    if (const uint64_t scoped = g_scope.TakeApplied(); scoped || g_scope_unzoomed) {
      REXLOG_INFO("[native_x_renderer] renderer: frame {}: the picture in picture scope drawn in {} of {} frames, the "
                  "game's scoped picture {} times without a scope's zoom (D168)",
                  frame, scoped, g_uploads.frames, g_scope_unzoomed);
      g_scope_unzoomed = 0;
    }
    if (NightLightsPass()) {  // (hotfix 0.4.8.11: also by day for the Christmas bulbs, whose pass this times)
      uint64_t world = 0, glow = 0, lights = 0, sprites = 0;
      const uint64_t applied = g_night.TakeApplied();
      g_night.TakeCounts(world, glow, lights, sprites);
      REXLOG_INFO("[native_x_renderer] renderer: frame {}: night applied {} times in {} frames, {} with the world's "
                  "depth from before the weapon (D162); the effects' light in {} ({} copies of their layer), {} lights "
                  "and {} lamp glows drawn in all, {} models' lamps placed (D163)", frame, applied, g_uploads.frames,
                  world, glow, g_night_glow_frames, lights, sprites, g_night_models_placed);
      g_night_glow_frames = 0;
      g_night_models_placed = 0;
      double night_ms = 0.0, night_max_ms = 0.0;
      uint64_t night_timed = 0, night_seen = 0;
      double night_lights_ms = 0.0;
      uint64_t night_compute = 0;
      g_night.TakeGpu(night_ms, night_max_ms, night_timed, night_seen, night_lights_ms, night_compute);
      REXLOG_INFO("[native_x_renderer] renderer: frame {}: night pass GPU {:.3f} ms average, {:.3f} ms max over {} "
                  "frames (the effects' lights' search {:.3f} ms of it, by compute in {}); the lamps' visibility "
                  "found once a frame in {}",
                  frame, night_ms, night_max_ms, night_timed, night_lights_ms, night_compute, night_seen);
    }
    if (g_gtao_on) {
      REXLOG_INFO("[native_x_renderer] renderer: frame {}: ambient occlusion (GTAO) applied {} times in {} frames",
                  frame, g_gtao.TakeApplied(), g_uploads.frames);
    }
    if (g_ssgi_on) {
      REXLOG_INFO("[native_x_renderer] renderer: frame {}: global illumination (SSGI) applied {} times in {} frames",
                  frame, g_ssgi.TakeApplied(), g_uploads.frames);
    }
    if (g_scaling.active()) {
      REXLOG_INFO("[native_x_renderer] renderer: frame {}: scaling into the window applied {} times in {} frames",
                  frame, g_scaling.TakeApplied(), g_uploads.frames);
    }
    if (g_temporal) {
      uint32_t applied = g_upscaler.TakeApplied();
      double n = std::max(double(applied), 1.0);
      {
        const Upscaler::Stats u = g_upscaler.TakeStats();
        const double un = std::max(double(u.cpu_count), 1.0);
        REXLOG_INFO("[native_x_renderer] renderer: frame {}: {} CPU (D808): {:.3f} ms an upscale on the renderer's "
                    "thread, of it the provider's own call {:.3f} ms ({:.3f} ms the longest)",
                    frame, g_upscaler.Name(), u.cpu_total_ms / un, u.cpu_provider_ms / un, u.cpu_provider_max_ms);
        if (u.parts[0].spans || u.parts[2].spans)  // NXR_UPSCALE_PARTS (tests)
          REXLOG_INFO("[native_x_renderer] renderer: frame {}: upscaler parts (NXR_UPSCALE_PARTS): combine and motion "
                      "{:.3f} ms, objects {:.3f} ms, copy out {:.3f} ms ({} {} {} spans)",
                      frame, u.parts[0].average_ms, u.parts[1].average_ms, u.parts[2].average_ms, u.parts[0].spans,
                      u.parts[1].spans, u.parts[2].spans);
        REXLOG_INFO("[native_x_renderer] renderer: frame {}: {} (D803): GPU {:.3f} ms average, {:.3f} ms max over {} "
                    "upscales (the provider's own {:.3f} ms, D820); its history started again {} times ({} at camera cuts, D811; the largest move {:.3f}), the "
                    "world's depth put back in {} (D824), reactive masks {} (D825; the weather's particles in {}, D835; the sea in {}, D837), its image sized resources made {} times, its own "
                    "state (DLSS feature, FSR or XeSS context) made {} times, the depth direction turned {} times; the "
                    "view drawn at {}x{} (the render scale's {}x{}); the depth range now: the last jittered draw's "
                    "{:.4f} to {:.4f}, the world's (the camera vote's) {:.4f} to {:.4f}",
                    frame, g_upscaler.Name(), u.gpu.average_ms, u.gpu.max_ms, u.gpu.spans, u.provider_gpu.average_ms, u.resets,
                    u.cuts, u.max_move, u.combined, u.reactive, u.reactive_weather, u.reactive_sea,
                    u.resources_made, u.provider_made, u.depth_flips, g_upscaler.input_width(),
                    g_upscaler.input_height(), g_scale.HostWidth(g_profile->output_width),
                    g_scale.HostHeight(g_profile->output_height), g_draw ? g_draw->jittered_z_min() : -1.0f,
                    g_draw ? g_draw->jittered_z_max() : -1.0f, g_draw ? g_draw->vote_z_min() : -1.0f,
                    g_draw ? g_draw->vote_z_max() : -1.0f);
      }
      REXLOG_INFO("[native_x_renderer] renderer: frame {}: {} applied {} times in {} frames; object motion (D48), "
                  "per application: {:.0f} draws matched with the last frame's, {:.0f} moved, {:.0f} motion draws "
                  "({} max), {:.0f} with the camera's motion (D120)",
                  frame, g_upscaler.Name(), applied, g_uploads.frames, g_motion.matched / n,
                  g_motion.moved / n, g_motion.drawn / n, g_motion.max_drawn, g_motion.camera / n);
      REXLOG_INFO("[native_x_renderer] renderer: frame {}: object motion's cost per application: matching {:.2f} ms "
                  "({:.0f} of the last frame's draws compared, {:.0f} of them ruled out by their summary (D143), at most {} of "
                  "one key), the motion draws {:.2f} ms; {:.0f} draws of keys drawn more than 16 times left to the "
                  "camera's motion (D812); the render thread waited {:.2f} ms for the motion thread and made the motion "
                  "draws in {:.2f} ms (D820); {:.0f} draws queued for the motion thread, {:.0f} KB copied for it, {:.0f} "
                  "of them queued without their constants (D1004)",
                  frame, g_motion.match_ns / n / 1e6, g_motion.candidates / n, g_motion.summarized / n, g_motion.longest_key,
                  g_motion.draw_ns / n / 1e6, g_motion.crowded / n, g_motion.wait_ns / n / 1e6, g_motion.keep_ns / n / 1e6,
                  g_motion.queued / n, g_motion.queue_bytes / n / 1024.0, g_motion.queued_crowded / n);
      {
        std::array<uint32_t, 256> regs = g_draw ? g_draw->TakeMotionRegisterCounts() : std::array<uint32_t, 256>{};
        std::string top;
        for (int k = 0; k < 8; ++k) {
          const auto it = std::max_element(regs.begin(), regs.end());
          if (*it == 0) break;
          top += fmt::format(" c{} {:.0f}", it - regs.begin(), *it / n);
          *it = 0;
        }
        REXLOG_INFO("[native_x_renderer] renderer: frame {}: motion draws' reasons (D806), per application: {:.0f} no "
                    "perspective matrix, {:.0f} other registers changed (the first:{}), {:.0f} not the camera's motion; "
                    "{:.0f} without a matrix changed in 1 or 2 registers left to the camera's motion (D813)",
                    frame, g_motion.no_matrix / n, g_motion.other_registers / n, top.empty() ? " none" : top,
                    g_motion.not_camera / n, g_motion.small_change / n);
      }
      g_motion = {};
      if (g_frame_generation) {
        FrameGeneration::Stats generation = g_framegen.TakeStats();
        OverlayMotion::Stats overlay = g_overlay_motion.TakeStats();
        REXLOG_INFO("[native_x_renderer] renderer: frame {}: frame generation (D123): {} frames generated, {} game "
                    "frames without one; the game's frames {:.2f} ms apart; the 2D layer's motion (D124): {} draws, "
                    "{} matched with the last frame's",
                    frame, generation.generated, generation.skipped, g_game_frame_ms, overlay.draws, overlay.matched);
      }
      if (g_camera_vote) {
        double voted = std::max(double(g_vote_stats.voted), 1.0);
        REXLOG_INFO("[native_x_renderer] renderer: frame {}: camera vote (D118): {} of {} views voted, {:.0f} offers "
                    "and {:.0f} votes for the winner per view; its difference from the view hook's: {:.3f} px average, "
                    "{:.3f} px max ({} views compared)",
                    frame, g_vote_stats.voted, g_vote_stats.applications, g_vote_stats.offers / voted,
                    g_vote_stats.votes / voted,
                    g_vote_stats.compared ? g_vote_stats.difference / g_vote_stats.compared : 0.0,
                    g_vote_stats.max_difference, g_vote_stats.compared);
        g_vote_stats = {};
      }
    }
    if (g_uploads.frames) {
      double n = double(g_uploads.frames);
      REXLOG_INFO("[native_x_renderer] renderer: frame {}: per frame, {:.1f} buffer copies average, {} max; guest memory "
                  "{:.0f} KB copied, {:.0f} KB requested again but unchanged (not copied); {} pages rewritten every "
                  "frame left unwatched (D97), {:.0f} KB of them compared per frame (their copy on the CPU {} MB, "
                  "D110); uploads ahead (D98): {:.1f} batches per frame, {:.1f} draws each",
                  frame, g_uploads.copies / n, g_uploads.max_copies, g_uploads.uploaded_bytes / n / 1024,
                  g_uploads.unchanged_bytes / n / 1024, g_uploads.unwatched_pages,
                  g_uploads.unwatched_hashed_bytes / n / 1024, g_uploads.unwatched_copy_bytes >> 20,
                  g_uploads.ahead_batches / n,
                  g_uploads.ahead_batches ? double(g_uploads.ahead_draws) / g_uploads.ahead_batches : 0.0);
      g_uploads = {};
    }
    if (g_draw) {
      REXLOG_INFO("[native_x_renderer] renderer: frame {}: since the start, {} guest texture loads ({} MB), {} skipped "
                  "(data unchanged), {} textures not created (unsupported format); {} guest textures on the host "
                  "({} MB)",
                  frame, g_draw->texture_loads(), g_draw->texture_loaded_bytes() >> 20, g_draw->texture_loads_unchanged(),
                  g_draw->textures_unsupported(), g_draw->texture_count(), g_draw->texture_host_bytes() >> 20);
    }
    // Device memory (D55): what DiligentCore's memory manager has in use and in its pages, next to what
    // NativeXRenderer knows it holds. Used below allocated is memory kept in partly empty pages; used above
    // the parts is memory held by something else (released resources still referenced, among others).
    if (RefCntAutoPtr<IRenderDeviceVk> vulkan{g_device->device(), IID_RenderDeviceVk}) {
      Uint64 used = 0, allocated = 0, host_used = 0, host_allocated = 0;
      Uint32 pages = 0;
      vulkan->GetMemoryUsage(&used, &allocated, &host_used, &host_allocated, &pages);
      REXLOG_INFO("[native_x_renderer] renderer: frame {}: device memory {} MB used in {} MB of pages ({} pages), "
                  "host-visible {} MB in {} MB; of it: guest textures {} MB, render targets {} MB ({}), resolved "
                  "textures {} MB ({})",
                  frame, used >> 20, allocated >> 20, pages, host_used >> 20, host_allocated >> 20,
                  g_draw ? g_draw->texture_host_bytes() >> 20 : 0, g_targets.bytes() >> 20, g_targets.count(),
                  g_resolved.bytes() >> 20, g_resolved.count());
    }
    if (g_pacing.frames) {
      double n = g_pacing.frames;
      REXLOG_INFO("[native_x_renderer] renderer: frame {}: frame interval {:.2f} ms average, {:.2f} ms max; renderer "
                  "CPU {:.2f} ms per frame; waiting for the GPU {:.2f} ms per frame, {:.2f} ms max; {} frames with "
                  "the GPU kept closer behind for the game's read backs (D630)",
                  frame, g_pacing.interval_ms / n, g_pacing.max_interval_ms, g_pacing.renderer_ms / n,
                  g_pacing.wait_ms / n, g_pacing.max_wait_ms, g_device ? g_device->TakeReadBackDepthFrames() : 0);
      if (g_present_with_swaps) {
        REXLOG_INFO("[native_x_renderer] renderer: frame {}: shown with the guest's swaps (D86): {} at their swap, {} "
                    "before it (two newer frames waiting), {} after waiting {} ms for it; {} skipped (a newer one's "
                    "swap had executed too)",
                    frame, g_pacing.at_swap, g_pacing.before_swap, g_pacing.timed_out, kSwapTimeout.count(),
                    g_pacing.skipped);
      }
      if (g_queue.threaded()) {
        CommandQueue::Waits producer = g_queue.TakeProducerWaits(), gate = g_queue.TakeGateWaits();
        REXLOG_INFO("[native_x_renderer] renderer: frame {}: on its own thread (D71): {} commands in the last frame; "
                    "per frame, the game's thread waited {:.2f} ms for room in the queue ({:.1f} times), the command "
                    "processor {:.2f} ms at its signals ({:.1f} times); {} inline draws' data restored",
                    frame, c.captured, producer.ms / n, producer.count / n, gate.ms / n, gate.count / n,
                    draws.inline_restored);
      }
      // win-0486: how often the renderer's thread waited for the recorder thread (Recorder::context(), BeginInline):
      // each such wait stops the two threads overlapping.
      if (g_device->recorder().threaded()) {
        const Recorder::DrainWaits d = g_device->recorder().TakeDrainWaits();
        REXLOG_INFO("[native_x_renderer] renderer: frame {}: per frame, the render thread drained the recorder {:.1f} "
                    "times, {:.1f} of them waiting, {:.3f} ms in all (the longest {:.2f} ms)",
                    frame, d.all / n, d.count / n, d.ms / n, d.max_ms);
      }
    }
    REXLOG_INFO("[native_x_renderer] renderer: frame {}: created on the render thread: {} shader analyses ({:.1f} ms, "
                "max {:.1f}), {} pipelines ({:.1f} ms, max {:.1f}); on worker threads: {} translations ({:.1f} ms, "
                "max {:.1f}); draws skipped: {} while a shader was translated, {} while their pipeline compiled; "
                "draws that waited for theirs (D101, D266): {} ({:.1f} ms, max {:.1f})",
                frame, g_creation.analyses.count, g_creation.analyses.ms, g_creation.analyses.max_ms,
                g_creation.pipelines.count, g_creation.pipelines.ms, g_creation.pipelines.max_ms,
                g_creation.translations.count, g_creation.translations.ms, g_creation.translations.max_ms,
                g_creation.translating_draws, g_creation.compiling_draws, g_creation.waited_draws,
                g_creation.waited_ms, g_creation.max_waited_ms);
    g_creation = {};
    if (g_queries_on) {
      OcclusionQueries::Stats q = g_queries.TakeStats();
      // The first few addresses (GRAW has hundreds).
      std::string max;
      size_t listed = 0;
      for (const auto& [address, samples] : q.max_samples) {
        if (listed++ == 8) break;
        max += fmt::format(" {:#x}: {}", address, samples);
      }
      REXLOG_INFO("[native_x_renderer] renderer: frame {}: occlusion queries: {} begun ({} most in a frame, {} over the "
                  "frame's budget), {} ended, {} results arrived for {} addresses (most samples per query:{}{}); {} "
                  "answered to the command processor, {} before any result",
                  frame, q.begun, q.most_in_a_frame, q.over_budget, q.ended, q.arrived, q.max_samples.size(),
                  max.empty() ? " none" : max, q.max_samples.size() > 8 ? " ..." : "", q.answered, q.unanswered);
    }
    {
      // Recorded command buffer runs (Battlefield 1943's job threads record most of its scene): their draws, and those
      // whose recording was not found (D129, D131: drawn into the device's bound surfaces, which may not be the ones
      // they were recorded for: an object or shadow caster in the wrong target for that frame).
      static ReplayStats last{};
      static uint64_t last_recorded = 0;
      const ReplayStats r = GetReplayStats();
      const RecordedDrawsSize kept = GetRecordedDrawsSize();
      REXLOG_INFO("[native_x_renderer] renderer: frame {}: recorded command buffers in the last 600 frames: {} runs ({} "
                  "unread), {} draws, {} of them without recorded surfaces; {} draws recorded, {} kept (at most {})",
                  frame, r.calls - last.calls, r.unread - last.unread, r.draws - last.draws, r.unmatched - last.unmatched,
                  kept.recorded - last_recorded, kept.kept, kept.most);
      last = r;
      last_recorded = kept.recorded;
    }
    Device::FenceState fences = g_device->GetFenceState();
    REXLOG_INFO("[native_x_renderer] renderer: frame {}: frames presented {}, completed {}; DiligentCore queue fence "
                "next {}, completed {}",
                frame, fences.frames_presented, fences.frames_completed, fences.queue_next, fences.queue_completed);
    // DiligentCore ignores Vulkan errors in release builds: after VK_ERROR_DEVICE_LOST, waits return at once
    // (frames look complete) while the queue fence stops advancing (it only reads fence status).
    static bool reported_loss = false;
    if (!reported_loss && fences.queue_next - fences.queue_completed > 64) {
      reported_loss = true;
      REXLOG_ERROR("[native_x_renderer] DiligentCore's command queue is {} submissions behind while frames complete: "
                   "the Vulkan device is probably lost (DiligentCore does not report it in release builds)",
                   fences.queue_next - fences.queue_completed);
    }
    auto last_present = g_pacing.last_present;
    g_pacing = {};
    g_pacing.last_present = last_present;
  }
  logs_slice.reset();
  if (g_draw) {
    diag::ScopedSlice slice(kSliceFrameEndDrawPath);
    g_draw->EndFrame();
  }
  g_stats = {};
  // The next frame's GPU time from here to its present (SectionTimers kWholeFrame; its view ended at the latest there).
  if (g_device) {
    g_sections.End(g_device->context(), SectionTimers::kMainView);
    g_sections.Begin(g_device->device(), g_device->context(), SectionTimers::kWholeFrame);
  }
}

// A draw's context calls are recorded for the recorder's thread; any other command, and a draw that presents
// first, makes its own at once, after the recorded ones. A command counts as run once this thread is past it: a
// recorded call holds copies of what it uploads, and a draw changes nothing the game reads.
void ExecuteCommand(Command& c);

// The diagnostics' slice of a command (FrameSlice): the renderer's thread's time, every command named by kind.
int SliceOf(Command::Type type) {
  switch (type) {
    case Command::Type::kDraw: return kSliceDraws;
    case Command::Type::kClear: return kSliceClears;
    case Command::Type::kResolve: return kSliceResolves;
    case Command::Type::kBeginTiling:
    case Command::Type::kEndTiling: return kSliceTiling;
    case Command::Type::kQuery: return kSliceQueries;
    case Command::Type::kPresent: return kSlicePresents;
    case Command::Type::kFrameEnd: return kSliceFrameEnd;
    case Command::Type::kBeginView: return kSliceBeginView;
    case Command::Type::kEndViewGeometry: return kSliceEndViewGeometry;
    case Command::Type::kAspectBox:
    case Command::Type::kNone: return kSliceAspectBox;
  }
  return kSliceAspectBox;
}

void ExecuteRecorded(Command& c) {
  Recorder* recorder = g_device && g_device->recorder().threaded() ? &g_device->recorder() : nullptr;
  if (!recorder) return ExecuteCommand(c);
  const bool record = c.type == Command::Type::kDraw && !g_pending_count;
  if (!record) recorder->BeginInline();
  ExecuteCommand(c);
  if (record) recorder->Publish();
  else recorder->EndInline();
}

void Execute(Command& c) {
  const Command::Type type = c.type;
  {
    diag::ScopedSlice slice(SliceOf(type));
    ExecuteRecorded(c);
  }
  if (!g_read_backs.empty()) CompleteReadBacks(false);  // hotfix 0.4.8.11
  // The frame's record goes out after its frame end ran (its time in it too).
  if (type == Command::Type::kFrameEnd) diag::FlushFrame();
}

void ExecuteCommand(Command& c) {
  if (g_pending_count) PresentPending();
  // A command past the last uploads-ahead window (D98): its data is no longer known to be as the window found it.
  if (g_draw && g_queue.running_index() >= g_ahead_until) g_draw->EndAheadWindow();
  ApplyRecord(c.registers.data(), c.registers.size(), g_registers->values);
  switch (c.type) {
    case Command::Type::kDraw:
      ExecuteDraw(c);
      break;
    case Command::Type::kClear:
      ExecuteClear(c);
      break;
    case Command::Type::kResolve:
      ExecuteResolve(c);
      break;
    case Command::Type::kBeginTiling:
      ExecuteBeginTiling(c);
      break;
    case Command::Type::kEndTiling:
      ExecuteEndTiling(c);
      break;
    case Command::Type::kQuery:
      ExecuteQuery(c);
      break;
    case Command::Type::kPresent:
      ExecutePresent(c);
      break;
    case Command::Type::kFrameEnd:
      ExecuteFrameEnd(c);
      break;
    case Command::Type::kBeginView:
      ExecuteBeginView(c);
      break;
    case Command::Type::kEndViewGeometry:
      ExecuteEndViewGeometry();
      break;
    case Command::Type::kAspectBox:
      ExecuteAspectBox(c);
      break;
    case Command::Type::kNone:
      break;
  }
}

}  // namespace

}  // namespace native_x_renderer::renderer

namespace native_x_renderer {
Diligent::ITextureView* HostMsaaDrawView(HostTarget* target, bool multisampled, bool writes) {
  return renderer::MsaaDrawView(target, multisampled, writes);
}
bool DeviceLost() { return renderer::g_device_lost.load(std::memory_order_relaxed); }
bool QueryVideoMemory(VideoMemory* out) {
  Device* device = renderer::g_device_for_queries.load(std::memory_order_acquire);
  return device && !DeviceLost() && device->QueryVideoMemory(out);
}
uint32_t FramesAheadOfRenderer(bool to_the_gpu) {
  return renderer::g_frames_captured.load(std::memory_order_relaxed) -
         (to_the_gpu ? renderer::g_frames_shown_shared : renderer::g_frames_presented_shared)
             .load(std::memory_order_acquire);
}
bool RecentFrameCosts(float* gpu_ms, float* renderer_ms) {
  float g = 0, r = 0;
  if (!renderer::g_recent_gpu_ms.Get(&g) || !renderer::g_recent_renderer_ms.Get(&r)) return false;
  *gpu_ms = g, *renderer_ms = r;
  return true;
}
}  // namespace native_x_renderer
