"""The shader programs of the sky, the weather and the night, as SPIR-V in one C++ file. A build step.

  python -I port/renderer/features/weather/shaders.py --out <folder of the build> [--third-party <folder>]
      [--glslang <glslangValidator>] [--check] [--extra <folder>]

It also puts WeatherSphere's pictures (its data folder: CC0, and the night sky's in the public domain) into a C++ file:
weather_pictures.cpp.

The GLSL of the weather is WeatherSphere's (Copyright (c) 2026 Bryan J. Amrein (ZALIAS), MIT or Apache 2.0; NOTICE and
LICENSE-WeatherSphere beside this file). It is read from Reborn 0.4.8.14's tree (`bf/third_party` of the main checkout's
local/reborn-0814) and is not in this repository, and neither is what is made of it: all of it goes to the build folder.
The lines of the game's own inside it (the show, the night rooms, the speed ups) are in shaders/reborn, from
NativeXRenderer (MIT).

A constant of WeatherSphere's `shaders/manifest.txt` is its files one after another, with the licence header dropped, the
extension points filled and the notice's mark put in front, as its cmake/embed_glsl.cmake does. A program is constants
one after another, as sky.cpp and the other passes of 0.4.8.14 put them together (WeatherSphere's programs.txt, and the
fog with the show's functions in it).

What differs from NativeXRenderer, which compiles the text while the game runs: the parts a frame can leave out (FV_ and
CV_, its fog and cloud variants) and the fog's flags (FOG_FLAGS, D2212) are specialization constants here, so no text is
compiled in the game and a variant is only a pipeline. The snow's two programs of the fog have other outputs and
bindings, so they are modules of their own.
The clouds have two things that the original has not, both to make the march cheaper: an eighth switch, CV_STORM, and a
question to a map before a sample is read (QUICKER_CLOUDS, CLOUD_REACH; docs/r2d/sky.md, "What the clouds cost").
The fog is here twice: as the original's, for the whole pass, and for the variants with more switches and its heavy parts
in another order (LEAN_FOG, FOG_FIRST; docs/r2d/sky.md, "What the fog costs").

--check compares the constants with the header the reference's own build made (weathersphere_glsl.h).
"""
import argparse
import concurrent.futures
import hashlib
import json
import math
import os
import re
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[3]
FLAGS = ['-V', '--target-env', 'vulkan1.1']
STAGE = {'vert': 'VERTEX', 'frag': 'PIXEL', 'comp': 'COMPUTE'}

FOG_PARTS = ['FV_SURF', 'FV_SHAFTS', 'FV_RAIN', 'FV_FLAKES', 'FV_SNOW_LYING', 'FV_WET', 'FV_SEA', 'FV_BOLT',
             'FV_WIND_FOG', 'FV_DEBUG']
CLOUD_PARTS = ['CV_MASS', 'CV_HURRICANE', 'CV_RAIN_CELL', 'CV_WAKES', 'CV_FLASH', 'CV_MAPS', 'CV_CUBE', 'CV_STORM', 'CV_SHORT', 'CV_SOUND']
# Switches of ours in the fog's variants, after the original's and the flags. FogVariantKey in sky/sky.cpp says when a frame
# has none of a part. The clouds are in the fog too, for their shade far out, and have their parts from these.
FOG_PARTS_OURS = ['FV_LAYER', 'FV_SNOW_AIR', 'FV_ROOMS', 'FV_GLOW', 'FV_STORM', 'FV_RAIN_CELLS', 'FV_SHOW',
                  'FV_RARE', 'FV_SOUND',  # (off in a test that wants to see the comparison fail)
                  'FV_WHOLE_SNOW',  # (off: the lying snow in half of the pixels, HALF_SNOW)
                  'FV_FALLS',  # (off: nothing can fall anywhere, the ground may still be wet)
                  'FV_BLENDED']  # (off: it writes what the scene becomes, BESIDE)
FOG_CLOUDS = ('#define CV_STORM FV_STORM\n#define CV_HURRICANE FV_STORM\n#define CV_RAIN_CELL FV_RAIN_CELLS\n'
              '#define CV_MASS FV_RARE\n')
# D2212: the fog's flags (bolt.w) as a constant of a variant. Under 0, as in the whole pass: read from the block.
FOG_FLAGS = ('layout(constant_id = %d) const int SC_FOG_FLAGS = -1;\n'
             '#define FOG_FLAGS (SC_FOG_FLAGS >= 0 ? SC_FOG_FLAGS : int(bolt.w + 0.5))\n' % len(FOG_PARTS))

# The fluid's neighbour lists by column: entry k of every particle's list side by side, so that the 64 threads of a group
# read one run of memory for each k. The lists are the same. fluid.cpp's NbrLayout: the writer once, four readers once
# each.
NEIGHBOUR_LISTS = [('g_nbr[i * MAXN + k]', 'g_nbr[k * particle_count() + i]'),
                   ('g_nbr[i * MAXN + cnt++]', 'g_nbr[(cnt++) * particle_count() + i]')]
# The clouds, quicker and the same (docs/r2d/sky.md, "What the clouds cost"). In every program that reads them: the second
# read of the shape carves heaps out of the first; where the first is already under what the cover leaves, there is no
# cloud to carve. (Its billows over 0.8333 fill the deck in without a storm too: read there.)
QUICKER_CLOUDS = [('    if (!cheap || light_fine > 0.5) {  // (D274',
                   '    if ((!cheap || light_fine > 0.5) && (storm > 0.0 || s.r > 0.8333 || base * shape_most > 1.0 - cover)) {  // (D274'),
                  # The storm's part of a sample, the layer's three bands and the developer's old ways: a part a variant can
                  # leave out (CV_STORM). Without a storm all of it comes to nothing, and it was half of the march.
                  ('#ifndef CV_MASS\n', '#ifndef CV_STORM\n#define CV_STORM true\n#endif\n#ifndef CV_LONG\n#define CV_LONG true\n#endif\n#ifndef CV_MASS\n'),
                  ('  float lay = layer_amount(coverage, thickness) * (1.0 - smoothstep(0.15, 0.4, cloud_type));\n',
                   '  float lay = CV_STORM ? layer_amount(coverage, thickness) * (1.0 - smoothstep(0.15, 0.4, cloud_type)) : 0.0;\n'),
                  ('  float storm = storm_look(storm_p, storm_a, storm_b);\n',
                   '  float storm = CV_STORM && (CV_LONG || !(storm_c.x > 0.5)) ? storm_look(storm_p, storm_a, storm_b) : 0.0;\n'),
                  ('  if (storm_c.x > 0.5) {\n    vec2 suv', '  if (CV_STORM && storm_c.x > 0.5) {\n    vec2 suv'),
                  ('  float eye_clear = 1.0 - storm_eye(storm_p, storm_a, storm_b)',
                   '  float eye_clear = !CV_STORM ? 1.0 : 1.0 - storm_eye(storm_p, storm_a, storm_b)'),
                  ('  if (lay > 0.0 || gale.w > 0.5) {\n', '  if (CV_STORM && (lay > 0.0 || gale.w > 0.5)) {\n'),
                  ('  if (gale.z > 0.5 || (above', '  if ((CV_STORM && gale.z > 0.5) || (above'),
                  (' || storm > 0.3 || gale.y > 0.5;\n', ' || (CV_STORM && (storm > 0.3 || gale.y > 0.5));\n'),
                  ('  if (storm_b.w > 0.0 && storm_b.z > 0.5 && storm_b.z < 1.5) {\n',
                   '  if (roll_on) {\n'),
                  # What a sample need not work out (CV_LONG: it does, the old way). The storm's drawn shape where the fluid's
                  # field takes its place. The roll cloud far from it: it wanders 550 off its ring and 120 up or down, and is
                  # 576 wide and 384 high at the most.
                  ('  float lay = CV_STORM ?', '''  bool roll_on = CV_STORM && storm_b.w > 0.0 && storm_b.z > 0.5 && storm_b.z < 1.5;
  if (!CV_LONG && roll_on) {
    float ws = max(misc.z, 1e-3);
    roll_on = abs(alt - base_altitude - 300.0) < 505.0 && abs(length(p.xz * ws - storm_a.xy) / ws - (storm_a.w * 1.05) / ws) < 1127.0;
  }
  float lay = CV_STORM ?'''),
                  # (Neither the rain's cells nor the high deck where the storm is whole.)
                  ('  if (CV_RAIN_CELL && cloud_kinds.y < 1.5) {\n', '  if (CV_RAIN_CELL && cloud_kinds.y < 1.5 && (CV_LONG || storm_type < 1.0)) {\n'),
                  ('  if (cloud_deck.x > 0.0) low = max(low, deck', '  if (cloud_deck.x > 0.0 && (CV_LONG || storm_type < 1.0)) low = max(low, deck')]
# And in the march and the light's cache: they ask where the clouds can be (sky/cloud_reach.h) before they read a
# sample's.
# The planes' wakes in the clouds' march: a ray that passes a piece anywhere looked at every piece at each of its steps, with
# two reads of a noise a piece. A piece does nothing further off than 2.33 times its radius: the hole ends at 1.61, and of
# the tongue a hundredth or less is not drawn. So only the steps between the first and the last piece's reach look, only
# at the pieces they are in reach of, and the noise, which is the place's own, is read once. Where there is no cloud a piece
# can only draw one out from behind it: the map of where the clouds can be says whether there is any.
WAKE_REACH = [
    ('uint wake_mask(vec3 cam, vec3 rd, float world_scale) {\n  uint mask = 0u;\n',
     'float wake_from = 1e30, wake_to = -1e30;  // (the part of the ray that a piece can reach)\n'
     'uint wake_mask(vec3 cam, vec3 rd, float world_scale) {\n  uint mask = 0u;\n'),
    ('      mask |= 1u << uint(i);\n',
     '      mask |= 1u << uint(i);\n'
     '      float far_off = 2.4 * wake_radius(max(wa.w, wb.w)) / world_scale, ta = -dd, tb = ta + bb;\n'
     '      wake_from = min(wake_from, min(ta, tb) - far_off), wake_to = max(wake_to, max(ta, tb) + far_off);\n'),
    ('float wake_density(vec3 p, vec3 cam, uint mask, float world_scale) {\n',
     'bool wake_finds(vec3 q, vec3 cam) {  // (cloud_density\'s own way there)\n'
     '  float alt = altitude(q, cam);\n  vec2 wp = q.xz + drift.xy;\n'
     '#ifndef OLD_CLOUD_TYPES\n  wp += vec2(0.894427, 0.447214) * (cloud_kinds.x * max(alt - cloud.z, 0.0));\n#endif\n'
     '  return alt - cloud.z <= cloud.w + 400.0 && (!reach_test || (CV_SOUND && cloud_reaches(wp, alt)));\n}\n'
     'float wake_density(vec3 p, vec3 cam, uint mask, float world_scale) {\n'
     '  float d = cloud_density(p, cam, false);\n'
     '  if (d <= 0.0) {\n    bool any = false;\n'
     '    for (uint left = mask; left != 0u && !any; left &= left - 1u) {\n'
     '      int i = findLSB(left);\n      vec4 wa = wake_seg[i * 2], wb = wake_seg[i * 2 + 1];\n'
     '      vec3 sea = vec3(0.0, eye_world.w, 0.0);\n'
     '      vec3 a = (wa.xyz - sea) / world_scale, ab = (wb.xyz - sea) / world_scale - a;\n'
     '      float aa = max(dot(ab, ab), 1e-6), s = clamp(dot(p - a, ab) / aa, 0.0, 1.0), age = mix(wa.w, wb.w, s);\n'
     '      if (age < 30.0 && length(p - a - ab * s) * world_scale <= 2.4 * wake_radius(age))\n'
     '        any = wake_finds(p - ab * inversesqrt(aa) * (40.0 + 3.0 * age) / world_scale, cam);\n    }\n'
     '    if (!any) return 0.0;\n  }\n'),
    ('  float d = cloud_density(p, cam, false);\n  float here = d * keep;\n', '  float here = d * keep;\n'),
    ('  vec3 pull = vec3(0.0);\n  int n = min(int(wake_n.x + 0.5), 24);\n',
     '  vec3 pull = vec3(0.0);\n  float torn = -1.0;\n  int n = min(int(wake_n.x + 0.5), 24);\n'),
    ('    float age = mix(wa.w, wb.w, s);\n', '    float age = mix(wa.w, wb.w, s);\n    if (r > 2.4 * wake_radius(age) || age >= 45.0) continue;\n'),
    ('    vec3 q = p * world_scale;\n    float torn = textureLod(', '    vec3 q = p * world_scale;\n    if (torn < 0.0) torn = textureLod('),
    ('    float d = wakes != 0u ? wake_density(', '    float d = wakes != 0u && t > wake_from && t < wake_to ? wake_density(')]
CLOUD_REACH = [('  wp += vec2(0.894427, 0.447214) * (cloud_kinds.x * max(alt - base_altitude, 0.0));\n#endif\n',
                '  wp += vec2(0.894427, 0.447214) * (cloud_kinds.x * max(alt - base_altitude, 0.0));\n#endif\n'
                '  if (reach_test && (!CV_SOUND || !cloud_reaches(wp, alt))) return 0.0;\n')]
REACH_IN_LIGHT = [('    light_fine = CLOUD_LIGHT_FINE;\n', '    light_fine = CLOUD_LIGHT_FINE;\n    reach_test = true;\n')]
REACH_IN_MARCH = [('  float near_d = max(', '  reach_test = true;\n  float near_d = max('),
                  ('  float inside = smoothstep(0.0, 0.08, near_d);\n', '  reach_test = false;\n  float inside = smoothstep(0.0, 0.08, near_d);\n'),
                  ('    column_out = true;  // (D293', '    reach_test = true;\n    column_out = true;  // (D293'),
                  ('    column_out = false;\n    float col_h', '    column_out = reach_test = false;\n    float col_h'),
                  ('      float st = storm_look(p.xz * world_scale, storm_a, storm_b);',
                   '      float st = CV_STORM ? storm_look(p.xz * world_scale, storm_a, storm_b) : 0.0;'),
                  # (The world's light probe and the clouds' shadow map: rays down through the layer.)
                  ('    light_fine = 1.0;  // (the heaps too, as the shadow map has them)\n',
                   '    light_fine = 1.0;  // (the heaps too, as the shadow map has them)\n    reach_test = true;\n'),
                  ('    light_fine = 0.0;\n    out_color = vec4(exp(-sod', '    light_fine = 0.0;\n    reach_test = false;\n    out_color = vec4(exp(-sod'),
                  ('    float sod = 0.0, front = -1.0, back = 0.0;\n    light_fine = 1.0;\n',
                   '    float sod = 0.0, front = -1.0, back = 0.0;\n    light_fine = 1.0;\n    reach_test = true;\n'),
                  ('    light_fine = 0.0;\n    out_color = vec4(front < 0.0', '    light_fine = 0.0;\n    reach_test = false;\n    out_color = vec4(front < 0.0')]
# The clouds' blend over frames. Half of the texels are marched in a frame, the other half in the next, like a checkerboard. For
# each of the nine places round a texel the original asks which of the two marches has it, and beside each other two texels
# answer differently, so the card went both ways for all of them. But it is always the same: the four at the corners come from
# the texel's own march and the four beside it from the other one. And where none of them has any cloud there is nothing to blend.
CLOUD_BLEND = [
    ('  for (int y = -1; y <= 1; ++y)\n    for (int x = -1; x <= 1; ++x) {\n      vec4 s, sw;\n      if (checker) {\n',
     '  if (checker) {\n'
     '    const ivec2 corner[4] = ivec2[4](ivec2(-1, -1), ivec2(1, -1), ivec2(-1, 1), ivec2(1, 1));\n'
     '    const ivec2 beside[4] = ivec2[4](ivec2(0, -1), ivec2(-1, 0), ivec2(1, 0), ivec2(0, 1));\n'
     '    bool use_last = have_last && ((last_shift.x + last_shift.y) & 1) == 0;\n'
     '    for (int k = 0; k < 4; ++k) {\n'
     '      ivec2 q = me + (marched ? corner[k] : beside[k]), at = clamp(q, ivec2(0), size - 1);\n'
     '      vec4 s = texelFetchOffset(cloudTex, ivec2(at.x >> 1, at.y), 0, ivec2(0)), sw = texelFetchOffset(whereTex, ivec2(at.x >> 1, at.y), 0, ivec2(0));\n'
     '      bool there = at == q;\n'
     '      s = there ? s : now, sw = there ? sw : now_w;\n'
     '      if (now_w.z <= min_w && sw.z > min_w && (nearest_w.z <= min_w || sw.x * nearest_w.z < nearest_w.x * sw.z)) nearest_w = sw;\n'
     '      lo = min(lo, s), hi = max(hi, s), lo_w = min(lo_w, sw), hi_w = max(hi_w, sw);\n'
     '      q = me + last_shift + (marched ? beside[k] : corner[k]), at = clamp(q, ivec2(0), size - 1);\n'
     '      s = texelFetchOffset(cloudPrevTex, ivec2(at.x >> 1, at.y), 0, ivec2(0)), sw = texelFetchOffset(wherePrevTex, ivec2(at.x >> 1, at.y), 0, ivec2(0));\n'
     '      there = use_last && at == q;\n'
     '      s = there ? s : now, sw = there ? sw : now_w;\n'
     '      if (now_w.z <= min_w && sw.z > min_w && (nearest_w.z <= min_w || sw.x * nearest_w.z < nearest_w.x * sw.z)) nearest_w = sw;\n'
     '      lo = min(lo, s), hi = max(hi, s), lo_w = min(lo_w, sw), hi_w = max(hi_w, sw);\n'
     '    }\n'
     '    if (lo == vec4(0.0, 0.0, 0.0, 1.0) && hi == lo && lo_w == vec4(0.0) && hi_w == vec4(0.0)) return;\n'
     '  } else\n'
     '  for (int y = -1; y <= 1; ++y)\n    for (int x = -1; x <= 1; ++x) {\n      vec4 s, sw;\n      if (false) {\n')]
# Under a low sun a sample of the march looks at the light's store another way, with two more looks at the clouds (the
# original's D652, against stripes). Once the sun is down that way fades out as a storm closes the sky, whose clouds no light
# reaches then, and at 0 the looks are left out. Sky::PrepareCloudLight has how much is gone in cloud_light.x, 4 for each
# thousandth.
LEAN_LOW_SUN = [('  float slant = CloudLightSlant(ls);  // (D652)\n',
                 '  float slant = CloudLightSlant(ls) * (1.0 - float(int(cloud_light.x + 0.5) >> 2) / 1000.0);  // (D652)\n')]
# A ray whose clouds stand behind thick haze is marched in fewer steps: all of them where a thirtieth of the light comes
# through, a quarter of them from where less than two thousandths do (bolt.w's 32, Sky::Inputs::cloud_haze_steps). Not left
# out: the haze's glow takes a blurred look at the sky behind it, and in a bright fog
# the fewer steps showed at the edges of what stands before the sky. So it is for closed storms alone. The haze as the fog's
# program has it (haze_depth).
HAZE_STEPS = [('  float dt = len_low / float(n);\n  reach_test = true;\n',
               '''  if ((cloud_flags & 32) != 0 && !cube && fog_a.x > 0.0) {
    float x = rd.y / fog_a.y * 60000.0, b = -max(eye_world.y - eye_world.w, 0.0) / fog_a.y;
    float hid = fog_a.x * (abs(x) < 1e-3 ? exp(b) : (exp(b) - exp(min(b - x, 88.72))) / x) * 60000.0;
    n = max(int(float(n) * mix(1.0, 0.25, smoothstep(3.4, 6.5, hid))), 6);
  }
  float dt = len_low / float(n);
  reach_test = true;
''')]
# The empty steps of a ray, by tiles (shaders/cloud_tiles.glsl; reach_map.w 2: they are there). Not from near the layer, whose
# steps are not even, nor beside a plane's wake. The steps left out are counted on one by one, so that the samples after them
# stay where they are to the bit.
TILES_DECL = 'layout(set = 0, binding = 16) uniform usampler2D cloudTilesTex;\n'
TILES_IN_MARCH = [('  float night_amount = sun_color.w;\n  bool moon_key = night_amount > 0.5;\n  vec3 ls = normalize(moon_key',
                   '''  uvec4 way = reach_map.w > 1.5 && !cube && !aloft && wakes == 0u && inside <= 0.01 ? texelFetch(cloudTilesTex, texel >> 3, 0) : uvec4(0u);
  vec2 way_at = unpackHalf2x16(way.w);
  float night_amount = sun_color.w;
  bool moon_key = night_amount > 0.5;
  vec3 ls = normalize(moon_key'''),
                  ('    if (t > t1) break;\n    vec3 p = cam + rd * t;\n', '''    if (t > t1) break;
    if (way.w != 0u) {
      int on = int(max((t - way_at.x) / way_at.y, 0.0));
      if (on < 96 && (way[on >> 5] & (1u << (on & 31))) == 0u) {
        int word = on >> 5;
        uint left = way[word] & (~0u << (on & 31));
        while (left == 0u && word < 2) left = way[++word];
        if (left == 0u) break;
        float to = way_at.x + float(word * 32 + findLSB(left)) * way_at.y;
        // (One step at the least, and none past the ray's end: so it always ends. The step's number is asked for below.)
        do t += dt, ++i; while (t < to && t <= t1);
        --i;
        continue;
      }
    }
    vec3 p = cam + rd * t;
''')]
# The rain map looks for the columns of cloud that rain, nine looks a texel: none where none can (rain_cloud.w, by
# Sky::PrepareRainMap).
NO_RAIN = [('  for (int j = 0; j < 3; ++j)\n    for (int i = 0; i < 3; ++i) {\n      vec2 at = mid + ',
            '  for (int j = rain_cloud.w > 0.5 ? 3 : 0; j < 3; ++j)\n    for (int i = 0; i < 3; ++i) {\n      vec2 at = mid + ')]
# The fog's variants, leaner (docs/r2d/sky.md, "What the fog costs"). Where our switches stand:
LEAN_FOG = [
    # (The rain map is asked for by the wet look and what goes with it. A frame without it has none of that.)
    ('  rain_map_on = mod(rain_map.w, 2.0) > 0.5 && mass_w.w < 0.5;\n',
     '  rain_map_on = %s && mod(rain_map.w, 2.0) > 0.5 && mass_w.w < 0.5;\n'),
    ('  if (b.z < 0.5) return 0.0;\n  vec2 d = p - a.xy;\n  float r = length(d);\n  if (r >= a.w) return 0.0;\n',
     '  if (!FV_STORM || b.z < 0.5) return 0.0;\n  vec2 d = p - a.xy;\n  float r = length(d);\n  if (r >= a.w) return 0.0;\n'),
    ('  rain_now -= snow_now;\n', '  rain_now -= snow_now;\n  if (!FV_FALLS) rain_now = snow_now = 0.0;\n'),
    # (The far rain's curtains hang behind the haze. They thin out where hardly a hundredth of the light comes through it, and
    # where a thousandth does they are not marched: terr.w, Sky::Inputs::shafts_in_haze.)
    ('  if (FV_SHAFTS && shafts_now > 0.0 && (fog_off & 16) == 0) {\n',
     '  float shaft_shows = terr.w > 0.5 ? 1.0 - smoothstep(4.5, 7.0, tau) : 1.0;\n'
     '  if (FV_SHAFTS && shafts_now > 0.0 && shaft_shows > 0.0 && (fog_off & 16) == 0) {\n'),
    ("  // The fog's own light: the horizon's haze, the sun's glow through it, and the lightning's.\n",
     "  tau_rain *= shaft_shows, tau_cells *= shaft_shows;\n"
     "  // The fog's own light: the horizon's haze, the sun's glow through it, and the lightning's.\n"),
    ('  if (room_info.z > 0.5) {\n', '  if (FV_ROOMS && room_info.z > 0.5) {\n'),
    ('  float room = !nothing && room_info.x > 0.5 ?', '  float room = FV_ROOMS && !nothing && room_info.x > 0.5 ?'),
    ('  vec3 room_tint = room_info.y > 0.5 ?', '  vec3 room_tint = FV_ROOMS && room_info.y > 0.5 ?'),
    ('  if (!FV_SNOW_OUT && fog_a.z > 0.0', '  if (FV_LAYER && !FV_SNOW_OUT && fog_a.z > 0.0'),
    ('  if (snow.z > 0.5 && (fog_off & 32) == 0 && (snow_now', '  if (FV_SNOW_AIR && snow.z > 0.5 && (fog_off & 32) == 0 && (snow_now'),
    ('  if (glow.x > 0.0 && shows < 0.9999) {\n', '  if (FV_GLOW && glow.x > 0.0 && shows < 0.9999) {\n'),
    # The shows' lights, the disco's colours far out.
    ('    if (show_a.x > 1.5 && show_a.x < 3.5)', '    if (FV_SHOW && show_a.x > 1.5 && show_a.x < 3.5)'),
    ('  if (show_a.x > 0.5 && show_a.y > 0.001) {\n', '  if (FV_SHOW && show_a.x > 0.5 && show_a.y > 0.001) {\n'),
    ('  if (disco.w > 0.0 && !nothing) {\n', '  if (FV_SHOW && disco.w > 0.0 && !nothing) {\n'),
    # What hardly a frame has: the clouds' mass, the far blur, no volume of air, the developer's marks.
    ('  if (mass_w.w > 0.5) {\n    rain_now', '  if (FV_RARE && mass_w.w > 0.5) {\n    rain_now'),
    ('    if (mass_w.w > 0.5 && storm_b.z > 0.5) {\n', '    if (FV_RARE && mass_w.w > 0.5 && storm_b.z > 0.5) {\n'),
    ('      bool patches = mass_w.w > 0.5 ? false', '      bool patches = FV_RARE && mass_w.w > 0.5 ? false'),
    ('        if (mass_w.w > 0.5) cell = ', '        if (FV_RARE && mass_w.w > 0.5) cell = '),
    ('  bool air_world = air_a.x > 0.5 && frox.x > 0.5;\n', '  bool air_world = !FV_RARE || (air_a.x > 0.5 && frox.x > 0.5);\n'),
    ('  if (air_b.z > 0.0 && air_world && !nothing) {\n', '  if (FV_RARE && air_b.z > 0.0 && air_world && !nothing) {\n'),
    ("  // D291 (NXR_SKY_CUBE_AB, a developer's): which way the sea's sky is drawn now",
     "  if (FV_RARE) {\n  // D291 (NXR_SKY_CUBE_AB, a developer's): which way the sea's sky is drawn now"),
    ('    out_color = vec4(mod(precip_c.z, 2.0) > 0.5 ? vec3(0.0, 1.0, 1.0) : vec3(1.0, 0.5, 0.0), 0.0);\n}',
     '    out_color = vec4(mod(precip_c.z, 2.0) > 0.5 ? vec3(0.0, 1.0, 1.0) : vec3(1.0, 0.5, 0.0), 0.0);\n  }\n}')]


# The terrain's height from the plain copy (terrain_plain_cs, Sky::DrawPlainHeights): one filtered look in place of four
# texels decoded and blended by hand. The card filters in steps of 1/256 of a texel, a few millimetres of height.
PLAIN_HEIGHTS = [
    ('float TerrainTexel(ivec2 p) {\n', 'layout(set = 0, binding = 61) uniform sampler2D heightPlainTex;\nfloat TerrainTexel(ivec2 p) {\n'),
    ('float TerrainHeight(vec2 xz) {\n  vec2 g = (xz - terr_offset.xz) / terr_scale.xz;\n',
     'float TerrainHeight(vec2 xz) {\n  vec2 g = (xz - terr_offset.xz) / terr_scale.xz;\n'
     '  return textureLod(heightPlainTex, g * terr_uv.xy + terr_uv.zw, 0.0).r * terr_scale.y + terr_offset.y;\n'),
    ('float TerrainHeightGather(vec2 xz) {\n  vec2 g = (xz - terr_offset.xz) / terr_scale.xz;\n',
     'float TerrainHeightGather(vec2 xz) {\n  vec2 g = (xz - terr_offset.xz) / terr_scale.xz;\n'
     '  return textureLod(heightPlainTex, g * terr_uv.xy + terr_uv.zw, 0.0).r * terr_scale.y + terr_offset.y;\n')]
# What the haze's two marches need not read (docs/r2d/reborn-ops-speed.md, "The haze's marches"): the same picture.
# The fog on the ground: a place holds none, whatever is not read yet, when what is read leaves none even with the most of the
# rest. The patches first, two flat reads; then the clumps; then the billows; the wisps only wear off what these leave.
SHORT_GROUND_FOG = [
    ('        vec2 guv = (X.xz - ground_w.xy) * ground_w.z;\n        vec2 gedge',
     '''        vec2 at = X.xz + slow;
        float lumps = textureLod(weatherTex, at / 260.0, 0.0).r * 0.7 + textureLod(weatherTex, at / 41.0 + 0.37, 0.0).g * 0.3;
        float sparse = smoothstep(surf.z, surf.z + 0.22, lumps);
        if (sparse * low_ground * 2.0 * smoothstep(0.3, 2.5, t) * (1.0 - smoothstep(110.0, far_end, t)) < 0.0019) continue;
        vec2 guv = (X.xz - ground_w.xy) * ground_w.z;
        vec2 gedge'''),
    ('        vec2 at = X.xz + slow;\n        float lumps = textureLod(weatherTex, at / 260.0, 0.0).r * 0.7 + textureLod(weatherTex, at / 41.0 + 0.37, 0.0).g * 0.3;\n'
     '        float sparse = smoothstep(surf.z, surf.z + 0.22, lumps);\n        // (Thin', '        // (Thin'),
    ('        const mat2 kTurnB = mat2(',
     '''        float stands = mix(0.3, 1.0, smoothstep(0.38, 0.72, clump));  // how high the fog stands here, of the layer
        float hl = hn / stands;
        if ((0.75 + clump * 0.55) * 1.9 - 0.88 - hl * 0.75 <= 0.0) continue;
        const mat2 kTurnB = mat2('''),
    ('          vec2 qb0 = kTurnB * p0, qb1 = kTurnB * p1, qw0 = kTurnW * p0, qw1 = kTurnW * p1;\n',
     '          vec2 qb0 = kTurnB * p0, qb1 = kTurnB * p1;\n'),
    ('          wisp = 0.5 + ((textureLod(detailTex, vec3(qw0.x, q.y, qw0.y) / 1.9 + vec3(0.0, turn, 0.0), coarse).r - 0.5) * fw0 +\n'
     '                        (textureLod(detailTex, vec3(qw1.x, q.y, qw1.y) / 1.9 + vec3(0.0, turn, 0.0), coarse).r - 0.5) * fw1) * fnorm;\n'
     '          wisp = mix(0.5, wisp, near_w);\n', ''),
    ('          billow = mix(textureLod(shapeTex, vec3(qb.x, q.y, qb.y) / 8.0, coarse).r, billow, near_w);\n          if (ground_f0.w < 0.5 && t < 70.0) {\n',
     '''          billow = mix(textureLod(shapeTex, vec3(qb.x, q.y, qb.y) / 8.0, coarse).r, billow, near_w);
        }
        if ((clamp(billow, 0.0, 1.0) * 0.75 + clump * 0.55) * 1.9 - 0.88 - hl * 0.75 <= 0.0) continue;
        if (near_w > 0.0) {
          vec2 qw0 = kTurnW * (X.xz + go.xy + ground_f1.xy), qw1 = kTurnW * (X.xz + go.zw + ground_f1.zw);
          wisp = 0.5 + ((textureLod(detailTex, vec3(qw0.x, q.y, qw0.y) / 1.9 + vec3(0.0, turn, 0.0), coarse).r - 0.5) * fw0 +
                        (textureLod(detailTex, vec3(qw1.x, q.y, qw1.y) / 1.9 + vec3(0.0, turn, 0.0), coarse).r - 0.5) * fw1) * fnorm;
          wisp = mix(0.5, wisp, near_w);
        }
        if (near_w < 1.0) {
          if (ground_f0.w < 0.5 && t < 70.0) {
'''),
    ('        float stands = mix(0.3, 1.0, smoothstep(0.38, 0.72, clump));  // how high the fog stands here, of the layer\n        float hl = hn / stands;\n        float d = ',
     '        float d = ')]
# The rain's far shafts: none hangs over 1.1 times the height of the clouds' foot, though the march goes on to 200 m over it,
# and under a storm alone none outside its rain shield, though the steps go 16 km. A step there added nothing. (The steps
# keep their numbers: the level of the noise a step reads comes from the four pixels side by side, all at one step.)
SHORT_SHAFTS = [
    ('      for (int i = 0; i < n; ++i) {\n        float a = eye_h + rd.y * t;\n        vec2 wp = ',
     '''      int shaft_from = 0;
      if (rd.y > 1e-4) n = min(n, int(ceil(max((1.1 * base - eye_h) / rd.y - t, 0.0) / dt)) + 1);
      if (FV_STORM && rain_map_on && storm_b.z > 0.5 && rain_map.w < 3.5 && rain_map_b.x <= 0.55) {
        float leant = 0.1 + rain.x;
        vec2 o = eye_world.xz + rd.xz * t - along * (base - (eye_h + rd.y * t)) * leant - storm_a.xy;
        vec2 stride = (rd.xz + along * rd.y * leant) * dt;
        float aa = max(dot(stride, stride), 1e-6), bb = dot(o, stride), disc = bb * bb - aa * (dot(o, o) - storm_a.w * storm_a.w);
        float root = sqrt(max(disc, 0.0));
        shaft_from = int(clamp(floor((-bb - root) / aa), 0.0, 32.0));
        n = disc > 0.0 ? min(n, int(clamp(ceil((-bb + root) / aa) + 1.0, 0.0, 32.0))) : 0;
      }
      for (int i = 0; i < n; ++i) {
        if (i < shaft_from) {
          t += dt;
          continue;
        }
        float a = eye_h + rd.y * t;
        vec2 wp = ''')]

# The ground fog's prediction asks for the wind's slow noise at four places 60 cm from its texel, in squares of 13.7 and 38 m:
# nearly always the same square. So a square's eight corners, the dear part, are worked out once for the four of them, and
# again only where one lies in another square. The same numbers.
SHARED_CORNERS = [
    ('vec2 curl_noise(vec2 w) {\n  const float e = 0.6;\n'
     '  float dz = stream(w + vec2(0.0, e)) - stream(w - vec2(0.0, e));\n  float dx = stream(w + vec2(e, 0.0)) - stream(w - vec2(e, 0.0));\n',
     '''struct Corners { ivec3 at; vec3 s[8]; };
void corners_of(ivec3 i, out Corners c) {
  c.at = i;
  for (int k = 0; k < 8; ++k) c.s[k] = lattice_slope(i + ivec3(k & 1, (k >> 1) & 1, k >> 2));
}
float noise_in(inout Corners c, vec3 p) {
  vec3 fl = floor(p);
  ivec3 i = ivec3(fl);
  if (any(notEqual(i, c.at))) corners_of(i, c);
  vec3 f = p - fl;
  vec3 u = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
  float n000 = dot(c.s[0], f), n100 = dot(c.s[1], f - vec3(1.0, 0.0, 0.0));
  float n010 = dot(c.s[2], f - vec3(0.0, 1.0, 0.0)), n110 = dot(c.s[3], f - vec3(1.0, 1.0, 0.0));
  float n001 = dot(c.s[4], f - vec3(0.0, 0.0, 1.0)), n101 = dot(c.s[5], f - vec3(1.0, 0.0, 1.0));
  float n011 = dot(c.s[6], f - vec3(0.0, 1.0, 1.0)), n111 = dot(c.s[7], f - vec3(1.0, 1.0, 1.0));
  return mix(mix(mix(n000, n100, u.x), mix(n010, n110, u.x), u.y), mix(mix(n001, n101, u.x), mix(n011, n111, u.x), u.y), u.z);
}
Corners g_wide, g_narrow;
float stream_near(vec2 w) {
  float r = 1.0 - clamp(solid_at(w) * 1.5, 0.0, 1.0);
  return r * (g_noise0.w * noise_in(g_wide, vec3(w / 38.0 + g_noise0.xy, g_noise0.z)) +
              g_noise1.w * noise_in(g_narrow, vec3(w / 13.7 + g_noise1.xy, g_noise1.z)));
}
vec2 curl_noise(vec2 w) {
  const float e = 0.6;
  corners_of(ivec3(floor(vec3(w / 38.0 + g_noise0.xy, g_noise0.z))), g_wide);
  corners_of(ivec3(floor(vec3(w / 13.7 + g_noise1.xy, g_noise1.z))), g_narrow);
  float dz = stream_near(w + vec2(0.0, e)) - stream_near(w - vec2(0.0, e));
  float dx = stream_near(w + vec2(e, 0.0)) - stream_near(w - vec2(e, 0.0));
''')]

UNSEEN_PICTURE = '  imageStore(g_picture, t, vec4(clamp(d, 0.0, 1.5) / 1.5 * (0.55 + 0.45 * check) * (1.0 - room)));\n'

# The lying snow's own pass in half of the pixels, off unless asked for, since the picture is another one then
# (docs/r2d/sky.md, "The lying snow in half of the pixels"). Its target is half as wide, and a pixel of it stands for every
# second one of the picture, in the next row for the others. Which way a surface faces comes from the nearer of its two
# sides. The whole pass has it from the card, two pixels by two, so at an edge it is often wrong: a thin line there, that
# would be a dotted one with half of the pixels.
HALF_SNOW_AT = '''vec4 SnowAt() {
  return FV_WHOLE_SNOW ? gl_FragCoord : vec4(2.0 * floor(gl_FragCoord.x) + mod(floor(gl_FragCoord.y), 2.0) + 0.5, gl_FragCoord.yzw);
}
'''
HALF_SNOW_OUT = [
    ('  vec3 facing_c = cross(dFdx(P), dFdy(P));\n',
     '''  vec3 facing_c;
  if (FV_WHOLE_SNOW) {
    facing_c = cross(dFdx(P), dFdy(P));
  } else {
    facing_c = cross(SnowAlong(P, vec2(1.0, 0.0)), SnowAlong(P, vec2(0.0, 1.0)));
  }
'''),
    ('void main() {\n', '''vec3 SnowBeside(vec2 px) {
  float d = max(texelFetch(depthTex, ivec2(px), 0).r, texelFetch(worldDepthTex, ivec2(px), 0).r);
  return eye_world.xyz + ViewRay(px) * (fog_b.x / max(d, 1e-7));
}
vec3 SnowAlong(vec3 P, vec2 way) {
  vec3 a = SnowBeside(gl_FragCoord.xy + way) - P, b = P - SnowBeside(gl_FragCoord.xy - way);
  return dot(a, a) < dot(b, b) ? a : b;
}
void main() {
''')]
# The pass that reads it takes what is drawn as it is, and works out the other half from the four round it, each by how near
# its depth is. (The stored depth is a straight line over a flat surface, so on a slope its two sides count the same.) What
# has nothing of its own round it, a wire, takes no snow from what is behind it.
HALF_SNOW_READ = [
    ('    vec4 s0 = texelFetch(snowOut0Tex, ivec2(gl_FragCoord.xy), 0), s1 = texelFetch(snowOut1Tex, ivec2(gl_FragCoord.xy), 0);\n',
     '    vec4 s0, s1;\n    SnowRead(depth, s0, s1);\n'),
    ('void main() {\n', '''void SnowRead(float depth, out vec4 s0, out vec4 s1) {
  ivec2 at = ivec2(gl_FragCoord.xy);
  if (FV_WHOLE_SNOW || ((at.x ^ at.y) & 1) == 0) {
    ivec2 to = FV_WHOLE_SNOW ? at : ivec2(at.x >> 1, at.y);
    s0 = texelFetch(snowOut0Tex, to, 0), s1 = texelFetch(snowOut1Tex, to, 0);
    return;
  }
  // (A gather at a texel's corner has the four round that corner: left and up in one, right and down in the other.)
  const ivec2 kBeside[4] = ivec2[4](ivec2(-1, 0), ivec2(0, -1), ivec2(1, 0), ivec2(0, 1));
  vec2 size = vec2(textureSize(depthTex, 0)), world = vec2(textureSize(worldDepthTex, 0));
  vec4 beside = vec4(textureGather(depthTex, vec2(at) / size).xz, textureGather(depthTex, vec2(at + 1) / size).zx);
  if (world == size) beside = max(beside, vec4(textureGather(worldDepthTex, vec2(at) / world).xz, textureGather(worldDepthTex, vec2(at + 1) / world).zx));
  s0 = vec4(0.0);
  vec4 sum = vec4(0.0);
  vec2 set = vec2(0.0);
  float all = 0.0;
  for (int i = 0; i < 4; ++i) {
    ivec2 p = at + kBeside[i];
    if (any(lessThan(p, ivec2(0))) || any(greaterThanEqual(p, ivec2(view.xy)))) continue;
    float off = abs(beside[i] - depth) / depth;
    if (off > 0.1) continue;
    float w = 1.0 / (0.002 + off);
    vec4 a = texelFetch(snowOut0Tex, ivec2(p.x >> 1, p.y), 0), b = texelFetch(snowOut1Tex, ivec2(p.x >> 1, p.y), 0);
    s0 += a * w, all += w;
    vec2 has = vec2(greaterThanEqual(b.rg, vec2(0.0))) * w;
    sum += vec4(b.rg * has, b.ba * w), set += has;
  }
  s1 = vec4(-1.0, -1.0, 0.0, 0.0);
  if (all <= 0.0) return;
  s0 /= all;
  s1 = vec4(set.x > 0.5 * all ? sum.r / set.x : -1.0, set.y > 0.5 * all ? sum.g / set.y : -1.0, sum.b / all, sum.a / all);
}
void main() {
''')]


# The sides of the sun's rays go apart with the way from what throws them, as in the air: the bright sky round the sun is
# wide. The pass smeared the sky away from one point, so behind a hill's edge a straight line stood in the sky as far as it
# goes (docs/r2d/sky.md, "The sides of the sun's rays"). The first of its three passes takes each tap three times now, side
# by side about the sun, and farther apart the farther the tap lies along the ray: where a ray begins its side stays sharp.
# flare.z: how far at the ray's end, as a share of the way to the sun there. 0: none, as WeatherSphere has it.
# Where the three lie differs from pixel to pixel, which the two passes after it make even.
SOFT_RAYS = [('  vec2 to_sun = sun.xy - v;\n',
              '  vec2 to_sun = sun.xy - v;\n'
              '  const vec2 side = vec2(-to_sun.y / sun.w, to_sun.x * sun.w) * (flare.z / smear.w);\n'),
             ('  to_sun *= smear.x * min(1.0, smear.z / max(len, 1e-5));\n',
              '  const float way = smear.x * min(1.0, smear.z / max(len, 1e-5));\n  to_sun *= way;\n'
              '  const float here = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715)))) - 1.5;\n'),
             ('    // Past the view\'s edge there is nothing known: no light from there.\n'
              '    if (all(greaterThanEqual(at, vec2(0.0))) && all(lessThanEqual(at, vec2(1.0))))\n',
              '    // Past the view\'s edge there is nothing known: no light from there.\n'
              '    if (flare.z > 0.0 && i > 0) {\n'
              '      const float gone = way * float(i) / 8.0;\n'
              '      for (int k = 0; k < 3; ++k) {\n'
              '        const vec2 by = at + side * (gone * (1.0 - gone) * (float(k) + here));\n'
              '        if (all(greaterThanEqual(by, vec2(0.0))) && all(lessThanEqual(by, vec2(1.0))))\n'
              '          sum += textureLod(raysTex, by, 0.0).rgb * (weight * (k == 1 ? 0.5 : 0.25));\n'
              '      }\n'
              '    } else if (all(greaterThanEqual(at, vec2(0.0))) && all(lessThanEqual(at, vec2(1.0))))\n')]


def disc(n):
    """The places of a golden spiral's disc of n (as its loops work them out one by one), of radius 1."""
    way = [(math.sqrt((k + 0.5) / n), 2.3999632 * k) for k in range(n)]
    return 'vec2[%d](%s)' % (n, ', '.join('vec2(%.9g, %.9g)' % (r * math.cos(a), r * math.sin(a)) for r, a in way))


# The looks at the map of tops round one place, 8 or 12 of them: how open to the rain or the snow a place is. Each worked
# out its angle, its place in the map and whether the map has it, one by one. Here once for all: the place counted in the
# map's texels, and whether the whole disc is on it. At the map's edge the old way stays.
TOPS = """const vec2 kDisc8[8] = %s;
const vec2 kDisc12[12] = %s;
bool TopsRound(vec3 p, float reach, float dy, out vec2 t) {
  float n = block_b.w;
  t = (vec2(p.x + block_a.x * (p.y - block_a.z), p.z + block_a.y * (p.y - block_a.z)) - block_b.xy) / max(block_b.z, 1e-4) + 0.5 * n;
  return mod(block_a.w, 2.0) >= 0.5 && all(greaterThanEqual(t, vec2(1.0 + reach))) && all(lessThan(t, vec2(n - 1.0 - reach))) &&
         p.y - dy >= block_c.x && p.y + dy <= block_c.x + block_c.y;
}
float TopAt(vec2 t) {
  float z = texelFetch(blockTex, ivec2(t), 0).r;
  return z > 0.0 ? block_c.x + z * block_c.y : -1e9;
}
""" % (disc(8), disc(12))
LEAN_FOG += [
    # (Spoiled for a test, FV_SOUND: a comparison that has these programs on one side only must fail then.)
    ('    out_snow1 = vec4(snow_wet_set ? snow_wet : -1.0, road_wet_set ? road_wet : -1.0, foliage_wet ? 1.0 : 0.0, surf_w);\n',
     '    out_snow1 = vec4(snow_wet_set ? snow_wet : -1.0, road_wet_set ? road_wet : -1.0, foliage_wet ? 1.0 : 0.0, surf_w);\n'
     '    if (!FV_SOUND) out_color.rgb *= 0.5;\n'),
    ('    out_color = vec4(mod(precip_c.z, 2.0) > 0.5 ? vec3(0.0, 1.0, 1.0) : vec3(1.0, 0.5, 0.0), 0.0);\n  }\n',
     '    out_color = vec4(mod(precip_c.z, 2.0) > 0.5 ? vec3(0.0, 1.0, 1.0) : vec3(1.0, 0.5, 0.0), 0.0);\n  }\n'
     '  if (!FV_SOUND) out_color.rgb += 0.1;\n'),
    ('float CoveredSoft(vec3 p) {\n', TOPS + 'float CoveredSoft(vec3 p) {\n'),
    ('  float a0 = vnoise(p.xz / 2.3 + vec2(1.7, 8.1)) * 6.2831853, sum = 0.0;\n',
     """  float a0 = vnoise(p.xz / 2.3 + vec2(1.7, 8.1)) * 6.2831853, sum = 0.0;
  vec2 t0;
  float r_t = 0.45 / max(block_b.z, 1e-4);
  if (TopsRound(c, r_t + 0.01, 0.0, t0)) {
    vec2 u = vec2(cos(a0), sin(a0)) * r_t;
    for (int k = 0; k < 8; ++k)
      if (TopAt(t0 + kDisc8[k].x * u + kDisc8[k].y * vec2(-u.y, u.x)) > c.y + 0.4) sum += 1.0;
    return smoothstep(0.1, 0.9, sum / 8.0);
  }
"""),
    ('  float sum = 0.0, wsum = 0.0;\n  for (int k = 0; k < 12; ++k) {\n    float s = ((float(k) + j)',
     """  float sum = 0.0, wsum = 0.0;
  vec2 t0;
  vec3 q0 = P + vec3(nh.x, 0.0, nh.y) * out_by + vec3(0.0, 0.3, 0.0);
  float per = 1.0 / max(block_b.z, 1e-4);
  if (TopsRound(q0, (1.2 + 0.4 * max(abs(block_a.x), abs(block_a.y))) * per + 0.01, 0.41, t0)) {
    for (int k = 0; k < 12; ++k) {
      float s = ((float(k) + j) / 12.0 * 2.0 - 1.0) * 1.2;
      float h = (fract(float(k) * 0.618034 + jh) - 0.5) * 0.8;
      float wk = 1.0 - 0.6 * abs(s) / 1.2;
      if (TopAt(t0 + (tg * s + block_a.xy * h) * per) > q0.y + h + 0.4) sum += wk;
      wsum += wk;
    }
    return 1.0 - smoothstep(0.15, 0.85, sum / max(wsum, 1e-4));
  }
  for (int k = 0; k < 12; ++k) {
    float s = ((float(k) + j)"""),
    ('  float a0 = vnoise(t / 2.3 + vec2(1.7, 8.1)) * 6.2831853, kept = 0.0;\n',
     """  float a0 = vnoise(t / 2.3 + vec2(1.7, 8.1)) * 6.2831853, kept = 0.0;
  vec2 t0;
  float r_t = radius / max(block_b.z, 1e-4);
  if (TopsRound(q, r_t + 0.01, 0.0, t0)) {
    vec2 u = vec2(cos(a0), sin(a0)) * r_t;
    for (int k = 0; k < 12; ++k)
      if (!(TopAt(t0 + kDisc12[k].x * u + kDisc12[k].y * vec2(-u.y, u.x)) - q.y > 0.9)) kept += 1.0;
  } else
"""),
    # The terrain's sixteen texels by four gathers, and what they mean asked once (TerrainDecode asks for each).
    ('  float hv = 0.0, hx = 0.0, hy = 0.0, hxx = 0.0, hyy = 0.0;\n  int last = int(terr.x) - 1;\n',
     """  float hv = 0.0, hx = 0.0, hy = 0.0, hxx = 0.0, hyy = 0.0;
  vec2 c0 = i / terr.x, c1 = (i + 2.0) / terr.x;
  vec4 g00 = textureGather(heightTex, vec3(c0, 0.0), 0), g10 = textureGather(heightTex, vec3(c1.x, c0.y, 0.0), 0);
  vec4 g01 = textureGather(heightTex, vec3(c0.x, c1.y, 0.0), 0), g11 = textureGather(heightTex, vec3(c1, 0.0), 0);
  mat4 rows = mat4(g00.wz, g10.wz, g00.xy, g10.xy, g01.wz, g11.wz, g01.xy, g11.xy);
  if (terr.y == 1.0) {
    for (int b = 0; b < 4; ++b)
      for (int a = 0; a < 4; ++a) rows[b][a] = float(packHalf2x16(vec2(rows[b][a], 0.0)) & 0xFFFFu) / 65535.0;
  } else if (terr.y == 2.0) {
    for (int b = 0; b < 4; ++b)
      for (int a = 0; a < 4; ++a) {
        float r = round(rows[b][a] * 32767.0);
        rows[b][a] = (r < 0.0 ? r + 65536.0 : r) / 65535.0;
      }
  }
"""),
    ('      ivec2 q = clamp(ivec2(i) + ivec2(a - 1, b - 1), ivec2(0), ivec2(last));\n', ''),
    ('      float v = TerrainDecode(textureLod(heightTex, vec3((vec2(q) + 0.5) / terr.x, 0.0), 0.0).r);\n', '      float v = rows[b][a];\n'),
    # The rings only where there is water for them, and no puddle on a slope or a leaf before its noise.
    ('        if ((fog_off & 131072) != 0 && open_here > 0.0 && rain_now > 0.01 && seen < 30.0 && !darken_only) {\n',
     '        if ((fog_off & 131072) != 0 && open_here > 0.0 && rain_now > 0.01 && seen < 30.0 && !darken_only && pud.x > 0.05) {\n'),
    ('  if (soak <= 0.45) return vec2(0.0);\n',
     '  if (soak <= 0.45) return vec2(0.0);\n'
     '  if (sqrt(max(1.0 - up.y * up.y, 0.0)) / max(up.y, 1e-3) >= 1.25 * WET_PUDDLE_SLOPE || leafy >= 1.0) return vec2(0.0);\n')]
# And the order. What a card must hold at once decides how many pixels it works on at a time: the wet look, the sea and
# the clouds' shade need little of what the pass has worked out before them, so they come first, while there is little to
# hold. (The first line of each piece, and the first line after it. The lying snow comes from its own pass there: with
# it in the same program the wet look has to wait for it, so that is the original's program.)
FOG_FIRST = [
    ('  float snow_wet = 0.0, road_wet = 1.0;\n', '  // D302: the snow lying on what the view holds'),
    ('  float snow_c = 0.0;\n', '#ifndef OLD_SNOW\n'),
    ('  vec3 surf_rgb = vec3(0.0);\n', '  if ('),
    ("  vec3 snow_mix = vec3(0.0);  // (D637: FV_SNOW_READ's", '#ifndef OLD_SNOW_WET_LATE\n'),
    ('#ifdef FV_SNOW_READ_DECL\n  if (FV_SNOW_READ && snow.z > 0.5', '  // D298, D315, D433 to D485: the wet look'),
    ('  float wet = 1.0, streaks = 0.0;\n', "  // D305: the streaks' and the flakes' fall from the clocks"),
    ('#ifndef WET_DARK\n', '  // D622: the wet look is worked out after the lying snow'),
    ('  // D298, D315, D433 to D485: the wet look (moved here by D622).', '  if (snow_wet_set) {\n    wet = mix(wet, 1.0, snow_wet);'),
    ('  vec3 sea_refl = vec3(0.0);\n', '  float t_fog = exp(-tau), t_low'),
    ('  float cloud_shade = 1.0;\n', '  // D278: the shafts (the user, 30 Nov 2026')]
# The fog on what the sea mirrors (docs/r2d/sky.md, "The brown wall in the sea"; BF_FEATURES_SEA_MIRROR_FOG). What the
# reflected ray finds is the scene from before the fog, and the original lays only the fog up to the water over it: in a
# storm the sea shows the island brown and sharp that the haze has long hidden. So the fog of the reflected way, from the
# water to what was found, is laid over that here, in closed forms of the pass's own sums and with their light. The sky that
# is mirrored has its fog, and the way to the water comes later, as before. Not in it: the far rain's curtains and the
# billows on the ground, which are marched. Without fog nothing is worked out.
SEA_FOG = [
    ('      vec3 found = vec3(0.0);\n', '      vec3 found = vec3(0.0), found_way = vec3(0.0);\n'),
    ('          got = smoothstep(0.0, 0.08, min(edge.x, edge.y));\n',
     '          got = smoothstep(0.0, 0.08, min(edge.x, edge.y));\n          found_way = hi - S;\n'),
    ('      sea_refl = mix(sky_way, found, got);\n', '''      if ((fog_off & 2) != 0 && got > 0.0) {
        float way = max(length(found_way), 1e-3), climb = max(found_way.y / way, 1e-4), from_h = max(S.y - sea, 0.0);
        float in_haze = fog_a.x > 0.0 ? haze_depth(fog_a.x, fog_a.y, from_h, climb, way) : 0.0, in_low = 0.0, in_snow = 0.0;
        if (fog_a.z > 0.0 && (fog_off & 8) == 0) {
          // (The ground layer: its patches' mean, and in a storm from the ground under what is seen, as the pass has it.)
          float deep = fog_a.w * 0.3, start = from_h - max(from_h + climb * way - 2.0, 0.0) * gale.x;
          float a = max(start, 0.0), b = min(start + climb * way, fog_a.w);
          if (b > a) in_low = fog_a.z * mix(0.5, 0.775, gale.x) * (exp(-a / deep) - exp(-b / deep)) * deep / climb;
        }
        if (snow_now > 0.0 && (fog_off & 32) == 0) in_snow = 0.0025 * snow_now * min(way, 4000.0);  // (SNOW_FALL_EXT)
        if (in_haze + in_low + in_snow > 0.0) {
          float to_sun = dot(found_way / way, normalize(sun_dir.xyz)), day = sun_dir.w * (1.0 - night_amount);
          vec3 glow = sun_color.rgb * day * 0.3 * pow(max(to_sun, 0.0), 8.0);
          vec3 haze_there = fog_color.rgb + glow + moon_light.rgb * 2.0;
          vec3 air = haze_there * (1.0 - exp(-in_haze));
          if (in_haze > 0.0 && night_amount < 0.5) {
            // (The clouds' shade in it: the volume goes on under the water as the reflected way does over it.)
            float share = FroxelShade((ts + way) / rl).x - FroxelShade(ts / rl).x;
            if (share > 0.0)
              air = max(air - SunInHaze(fog_color.rgb, glow, to_sun) * min(share * exp(haze_depth(fog_a.x, fog_a.y, eye_h, rd.y, ts)), 1.0), vec3(0.0));
          }
          float t_there = exp(-in_low);
          air = mix(haze_there, vec3(dot(haze_there, vec3(0.333))) * 1.08, 0.5) * (1.0 - t_there) + t_there * air;
          if (in_snow > 0.0) {
            float t_flakes = exp(-in_snow);
            vec3 white = mix(haze_there, vec3(dot(haze_there, vec3(0.2126, 0.7152, 0.0722))), 0.6) * vec3(0.99, 1.02, 1.07) +
                         sun_color.rgb * day * clamp(world_light.x, 0.0, 1.0) * 0.35 * pow(max(to_sun, 0.0), 4.0);
            air = white * (1.0 - t_flakes) + t_flakes * air;
          }
          found = found * exp(-(in_haze + in_low + in_snow)) + air * view.z;
        }
      }
      sea_refl = mix(sky_way, found, got);
''')]
# The sea's ripples (docs/r2d/sky.md, "The lines on the sea"). The original takes them from a noise of squares whose corners are
# worked out by fractions of large numbers. A card's compiler may fold those in two ways, so two squares side by side had two
# numbers for the corner they share: the reflection stood in straight lines and squares. And its ripples lie flat along every
# edge of a square. Ours takes the corners by whole numbers, the same on every card, is as steep at the edges as elsewhere, and
# gives a place's slope in one look for the original's three. Its squares lie turned, so no line of theirs follows the map's.
SEA_NOISE = """#define SEA_CALM (ssr.x > 1.0005)
#define SEA_FAR (ssr.x > 1.5)
#define SEA_CLOUDS (SEA_FAR && ssr.x < 3.5)  // and the clouds before the view are known
// The sea past the game's own: its depth in this pixel, 0 where it is not. The water's own colour out there, and what lies
// before the sea and is no part of it.
float sea_far = 0.0;
vec3 sea_body = vec3(0.0), sea_over = vec3(0.0), sea_smoke = vec3(0.0);
float sea_through = 1.0;  // how much of the sea far off shows through the smoke before it, which comes after its air
// The sea's depth where it is drawn, or goes on.
float sea_at() { return max(textureLod(seaMaskTex, gl_FragCoord.xy / view.xy * ssr.w, 0.0).r, sea_far); }
// The water's own colour, without what lies over it.
vec3 sea_own(ivec2 p) {
  if (sea_far > 0.0) return sea_body;
  return SEA_CALM && mod(ssr.z, 10.0) > 1.5 ? texelFetch(seaAfterTex, p, 0).rgb : texelFetch(sceneTex, p, 0).rgb;
}
// The clouds before what stands so many kilometres off, as sky_clouds_over_ps lays them: their light, and what they let through.
vec4 sea_clouds(float km) {
  vec2 uv = gl_FragCoord.xy / view.xy;
  vec4 oc = textureLod(overCloudTex, uv, 0.0), ow = textureLod(overWhereTex, uv, 0.0);
  if (sea_far > 0.0) return vec4(oc.rgb * view.z, oc.a);  // (all of them: the sky's pass laid them so)
  if (1.0 - oc.a < 0.004 || ow.z < 1e-3) return vec4(0.0, 0.0, 0.0, 1.0);
  float mean = ow.x / ow.z, half_km = ow.y / ow.z, first = ow.w / ow.z;
  float before = km <= first ? 0.0 : smoothstep(max(mean - half_km, first), mean + half_km, km);
  return vec4(oc.rgb * before * view.z, 1.0 - (1.0 - oc.a) * before);
}
// The sea's noise: whole numbers for each corner.
uint sea_corner(ivec2 c) {
  uvec2 q = uvec2(c) * uvec2(1597334673u, 3812015801u);
  uint n = (q.x ^ q.y) * 1597334673u;
  n = (n ^ (n >> 15)) * 2246822519u;
  return n ^ (n >> 13);
}
vec2 sea_two(ivec2 c) {
  uint n = sea_corner(c);
  return vec2(n & 65535u, n >> 16) / 65535.0;
}
// Two smooth values of 0 to 1.
vec2 sea_value(vec2 p) {
  ivec2 i = ivec2(floor(p));
  vec2 f = fract(p);
  f = f * f * (3.0 - 2.0 * f);
  return mix(mix(sea_two(i), sea_two(i + ivec2(1, 0)), f.x), mix(sea_two(i + ivec2(0, 1)), sea_two(i + ivec2(1, 1)), f.x), f.y);
}
// Past the square of the ground's heights.
bool sea_past_ground(vec2 xz) {
  vec2 at = (xz - terr_offset.xz) / terr_scale.xz * terr_uv.xy + terr_uv.zw;
  return terr.z > 0.5 && any(greaterThan(abs(at - 0.5), vec2(0.5)));
}
// The slope of a noise of slopes, as steep as the original's.
vec2 sea_slope(vec2 p) {
  ivec2 i = ivec2(floor(p));
  vec2 f = fract(p);
  vec2 u = f * f * f * (f * (f * 6.0 - 15.0) + 10.0), du = 30.0 * f * f * (f * (f - 2.0) + 1.0);
  vec2 a = sea_two(i) * 2.0 - 1.0, b = sea_two(i + ivec2(1, 0)) * 2.0 - 1.0;
  vec2 c = sea_two(i + ivec2(0, 1)) * 2.0 - 1.0, d = sea_two(i + ivec2(1, 1)) * 2.0 - 1.0;
  float na = dot(a, f), nb = dot(b, f - vec2(1.0, 0.0)), nc = dot(c, f - vec2(0.0, 1.0)), nd = dot(d, f - vec2(1.0, 1.0));
  vec2 across = vec2(mix(nb - na, nd - nc, u.y), mix(nc - na, nd - nb, u.x));
  return 0.75 * (mix(mix(a, b, u.x), mix(c, d, u.x), u.y) + du * across);
}
"""
# All of the changes of the sea's look hang on SEA_CALM. Sky::Inputs::sea_calm says it with a strength of the mirror just over 1
# (BF_FEATURES_SEA_CALM=0: the original's sea).
SEA_CALM = [
    ('      vec2 warp = vec2(vnoise(S.xz * 0.045 + tsec * 0.02), vnoise(S.xz * 0.045 + 7.3 - tsec * 0.017)) * 6.0;\n', """
      const mat2 turn_a = mat2(0.8, 0.6, -0.6, 0.8), turn_b = mat2(0.3846154, 0.9230769, -0.9230769, 0.3846154);  // (37 and 67 degrees)
      vec2 warp = vec2(0.0), at_sea = S.xz;
      vec4 groups = vec4(1.0);
      if (SEA_CALM) {
        at_sea += (sea_value(turn_a * S.xz / 40.0 + tsec * vec2(0.010, -0.008)) - 0.5) * 10.0 + (sea_value(turn_b * S.xz / 170.0) - 0.5) * 36.0;
        groups = 0.2 + 1.6 * vec4(sea_value(turn_b * S.xz / 75.0 - tsec * 0.012), sea_value(turn_a * S.zx / 48.0 + tsec * 0.017));
      } else {
        warp = vec2(vnoise(S.xz * 0.045 + tsec * 0.02), vnoise(S.xz * 0.045 + 7.3 - tsec * 0.017)) * 6.0;
      }
"""),
    # The original shifts the phase of each wave by a noise, so that they do not lie in even bands. For the long waves that shift
    # is steeper than the wave itself, and round its tops and hollows the wave closes to rings, like the grain of wood
    # (TekRantGaming, 27 December, from a plane). Ours moves the place instead, by less than a metre for each metre: no ring can
    # close. Against the even bands the waves come in groups, some of the swell comes from about one way, and two noises, long
    # across it, stand between them.
    ('dot(dir, S.xz) * freq - tsec * sqrt(9.81 * freq) * 0.6 + fk * 1.7 +', 'dot(dir, at_sea) * freq - tsec * sqrt(9.81 * freq) * 0.6 + fk * 1.7 +'),
    ('        g += dir * (cos(ph) / (1.0 + fk * 0.6));\n', '        g += dir * (cos(ph) / (1.0 + fk * 0.6)) * groups[(k + 2) & 3];\n'),
    ('          float a = fk * 2.03 + 2.6 + warp.y * 0.04;\n', '          float a = SEA_CALM ? 2.6 + (k == 0 ? 0.0 : k == 1 ? 0.9 : -0.72) : fk * 2.03 + 2.6 + warp.y * 0.04;\n'),
    ('dot(dir, S.xz) * freq - tsec * sqrt(9.81 * freq) * 0.6 + fk * 2.3 +', 'dot(dir, at_sea) * freq - tsec * sqrt(9.81 * freq) * 0.6 + fk * 2.3 +'),
    # (Far off the long swell alone is left, and from high up it lay in rows like ploughed land: there most of it is roughness.)
    ('          sw += dir * (cos(ph) * s * seen);\n', '          if (SEA_CALM) seen *= 1.0 - 0.85 * smoothstep(600.0, 2500.0, ts);\n          sw += dir * (cos(ph) * s * seen) * groups[k];\n'),
    ('        // The fine waves\' slope (their sum\'s spread', """        if (SEA_CALM) {
          const vec2 along = vec2(-0.8568888, 0.5155014), across = vec2(-0.5155014, -0.8568888);  // (the first wave's way)
          for (int k = 0; k < 2; ++k) {
            float size = k == 0 ? 9.0 : 21.0, s = (0.022 + 0.04 * wind) * (k == 0 ? 1.8 : 1.4);
            float seen = 1.0 - smoothstep(0.25 * size, 0.8 * size, foot);
            var += 0.06 * s * s * (1.0 - seen);
            if (seen <= 0.0) continue;
            vec2 q = vec2(dot(S.xz, along) - tsec * (k == 0 ? 2.6 : 3.9), dot(S.xz, across) / 2.2) / size + size;
            vec2 v = sea_slope(q);
            sw += (along * v.x + across * v.y / 2.2) * s * seen;
          }
        }
        // The fine waves\' slope (their sum\'s spread"""),
    ('        const float e = 0.15;\n        float n0 = vnoise(q);\n', """        if (SEA_CALM) {  // (the slope is turned back)
          g += (k == 0 ? sea_slope(turn_a * q) * turn_a * 0.9 : sea_slope(turn_b * q) * turn_b * 0.5);
          continue;
        }
        const float e = 0.15;
        float n0 = vnoise(q);
"""),
    # The white flecks of the game's own foam. Its picture repeats every few metres, so from above they lay in rows over all of
    # the sea, as bright far off as near by. They thin out with the distance and stand in fields of some 70 m and more, as wind
    # makes them, larger in more wind. A fleck is what is brighter than the darkest water beside it, and it takes that water's
    # colour (made darker it was a brown spot). Only its own few pixels look for it.
    ('        sea_refl += max(own - round_it, vec3(0.0)) * 1.3;\n', """        float fleck = 0.0, near = SEA_FAR ? 1.0 - smoothstep(700.0, 2200.0, ts) : 1.0;  // (where the game's own water is seen)
        if (SEA_CALM && ts > 25.0 && sea_far <= 0.0) {
          float field = sea_value(turn_a * S.xz / 70.0 + tsec * 0.004).x + 0.35 * (sea_value(S.zx / 23.0).y - 0.5);
          fleck = (1.0 - smoothstep(0.62 - 0.35 * ssr.y, 0.92 - 0.35 * ssr.y, field)) * smoothstep(25.0, 90.0, ts);
          fleck = max(fleck, 0.85 * smoothstep(150.0, 700.0, ts)) * sea_deep;
          sea_f *= (1.0 - 0.9 * foam * (1.0 - fleck)) / (1.0 - 0.9 * foam);
        }
        sea_refl += max(own - round_it, vec3(0.0)) * 1.3 * (1.0 - fleck) * near;
        const vec3 lum = vec3(0.2126, 0.7152, 0.0722);
        if (fleck * near > 0.0 && least > 0.1 * most) {  // (deep water is bluer than that)
          vec3 water = own;
          for (int k = 0; k < 8; ++k) {
            float a = float(k) * 2.399 + 0.4;
            vec2 p = clamp(at0 + vec2(cos(a), sin(a)) * o * (1.0 + 0.6 * float(k)), vec2(0.0), last_px);
            if (masked && textureLod(seaMaskTex, p / view.xy * ssr.w, 0.0).r <= 0.0) continue;  // (a ship is no water)
            vec3 there = sea_own(ivec2(p));
            if (dot(there, lum) < dot(water, lum)) water = max(there, vec3(0.0));
          }
          float k = fleck * near * smoothstep(1.05, 1.35, dot(own, lum) / max(dot(water, lum), 1e-4)), f = 1.0 - (1.0 - k) * (1.0 - sea_f);
          sea_refl = (water * k * (1.0 - sea_f) + sea_refl * sea_f) / max(f, 1e-4);
          sea_f = f;
        }
"""),
    ('  float sea_f = 0.0;\n', '  float sea_f = 0.0, sea_deep = 1.0;  // (ours: 0 in the shallows, whose light ground is no fleck)\n'),
    # The mirror gives way in the shallows, by the ground's height under the water. Past the ground's square there is none, so the
    # sea out there mirrored nothing and stood as a dark band behind a straight edge, seen from a plane. It is deep.
    ('          sea_f *= smoothstep(0.1, 0.6, under);', '          if (!(SEA_CALM && sea_past_ground(S.xz))) sea_f *= smoothstep(0.1, 0.6, under), sea_deep = smoothstep(1.5, 5.0, under);'),
    ('          sea_f *= smoothstep(0.1, 0.6, S.y - TerrainHeight(S.xz));\n',
     """          float under = S.y - TerrainHeight(S.xz);
          if (!(SEA_CALM && sea_past_ground(S.xz))) sea_f *= smoothstep(0.1, 0.6, under), sea_deep = smoothstep(1.5, 5.0, under);
"""),
    # The game's own sea ends some 3 km out. From a plane its end stood as an edge, and past it the sky's pass drew a sea as
    # smooth as glass, with the high clouds in it as sharp as above (TekRantGaming, 27 December: "the sky rendered below the
    # render distance of the water"). Out there a pixel under the horizon now lies on the sea's plane like any other of the sea,
    # with its waves, its mirror, its air and its shade. It has no colour of its own in the picture: that is the
    # map's (sky.cpp, sea_water), and the game's own water goes over into it before it ends.
    ('  bool nothing = depth <= 1e-6;  // the sky\n', """  bool nothing = depth <= 1e-6;  // the sky
  sea_body = surf_b.yzw;
  if (nothing && SEA_FAR && fog_b.z > 0.5 && rd.y < -1e-5 && eye_world.y - eye_world.w > 0.05) {
    float w = (eye_world.y - eye_world.w) / (-rd.y * rl);
    if (w * rl < 150000.0) depth = sea_far = fog_b.x / w, nothing = false;
  }
"""),
    ('      for (int i = 0; i < 40 && (fog_off & 256) == 0; ++i) {\n', '      for (int i = 0; i < 40 && (fog_off & 256) == 0 && sea_far <= 0.0; ++i) {\n'),
    ('        vec3 own = texelFetch(sceneTex, ivec2(gl_FragCoord.xy), 0).rgb;\n        float most', '        vec3 own = sea_own(ivec2(gl_FragCoord.xy));\n        float most'),
    ('normalize(ViewRay(p)).y < -1e-4 ? texelFetch(sceneTex, ivec2(p), 0).rgb : own;', 'normalize(ViewRay(p)).y < -1e-4 ? sea_own(ivec2(p)) : own;'),
    ('      dbg_own = texelFetch(sceneTex, ivec2(gl_FragCoord.xy), 0).rgb;\n', '      dbg_own = sea_own(ivec2(gl_FragCoord.xy));\n'),
    ('      sea_f *= ssr.x;\n', '      sea_f *= SEA_CALM ? 1.0 : ssr.x;\n'),
    # (The clouds' shade on it goes out with the distance: at the horizon it was thin dark lines.)
    ('  if (!nothing && layers.z > 0.5 && sun_dir.w > 0.0 && sun_color.w < 0.5) {\n    vec3 ls', '  if (!nothing && layers.z > 0.5 && sun_dir.w > 0.0 && sun_color.w < 0.5 && (sea_far <= 0.0 || L < 12000.0)) {\n    vec3 ls'),
    ('      cloud_shade = mix(1.0, through, 0.445 * direct * smoothstep(0.05, 0.12, ls.y));\n', '      cloud_shade = mix(1.0, through, 0.445 * direct * smoothstep(0.05, 0.12, ls.y));\n      if (sea_far > 0.0) cloud_shade = mix(cloud_shade, 1.0, smoothstep(4000.0, 12000.0, L));\n'),
    # The original leaves the mirror out where the picture is no longer what the sea left: in thin smoke the game's blue water
    # stood with a hard edge in the golden one (TekRantGaming, 27 December), and so it did round every cloud seen from above.
    # Now the mask says how much of the sea shows through what the game drew over it (ReflectMasks::draw), the clouds say it of
    # themselves, and the mirror shows through by as much.
    ('      if (mod(ssr.z, 10.0) > 1.5) {\n', """      if (SEA_FAR) {
        float w = sea_far > 0.0 ? 1.0 : smoothstep(700.0, 2200.0, ts), f = 1.0 - (1.0 - sea_f) * (1.0 - w);
        sea_refl = (sea_refl * sea_f + sea_body * w * (1.0 - sea_f)) / max(f, 1e-4);
        // (The glitter under the map's sun, by the lean of the waves that show it. The game's own goes out in the same measure.)
        float glitter = length(mass_b.yzw);
        if (glitter > 1e-4 && w > 0.0) {
          vec3 lean = mass_b.yzw / glitter - rd;
          sea_refl += vec3(1.0, 0.85, 0.6) * (4.0 * w * glitter * exp(-dot(lean.xz, lean.xz) / max(lean.y * lean.y, 1e-4) / 0.008));
        }
        sea_f = f;
      }
      bool covered = mod(ssr.z, 10.0) > 2.5;
      if (sea_far > 0.0 || (SEA_CALM && mod(ssr.z, 10.0) > 1.5 && (covered || SEA_CLOUDS))) {
        vec4 clouds = SEA_CLOUDS ? sea_clouds(seen * 1e-3) : vec4(0.0, 0.0, 0.0, 1.0);
        vec3 now = texelFetch(sceneTex, ivec2(gl_FragCoord.xy), 0).rgb, then = now;
        if (mod(ssr.z, 10.0) > 1.5) then = texelFetch(seaAfterTex, ivec2(gl_FragCoord.xy), 0).rgb;
        float through;
        if (covered) {
          through = clamp(textureLod(seaMaskTex, gl_FragCoord.xy / view.xy * ssr.w, 0.0).g, 0.0, 1.0);
        } else {  // (over the sea that goes on, the sky's pass has laid the clouds already)
          vec3 with = sea_far > 0.0 ? then : then * clouds.a + clouds.rgb;
          through = 1.0 - smoothstep(0.03, 0.12, length(now - with) / (0.03 + max(max(with.r, with.g), with.b)));
        }
        // What is drawn over the sea stands nearer than the sea. Close by it takes the air of the water behind it, like the
        // smoke before any ground; far off that air is nearly all there is, and the smoke came out as a stripe under the
        // horizon. So from 250 m on it comes after the sea's air, with that of 250 m (at the end, by sea_through).
        float late = sea_far > 0.0 ? 1.0 : SEA_FAR ? smoothstep(150.0, 250.0, ts) : 0.0;
        vec3 smoke = now - then * through;
        float early = pow(max(through, 1e-4), 1.0 - late);
        sea_through = pow(max(through, 1e-4), late), sea_smoke = smoke * late;
        if (sea_far > 0.0) {  // (its mirror stands for all of the water, sea_f is 1)
          sea_refl *= clouds.a, sea_over = clouds.rgb;
        } else {
          sea_f *= early * clouds.a;
          sea_over = then * (early - sea_f) + smoke * (1.0 - late) - now * (1.0 - sea_f);
        }
      } else if (mod(ssr.z, 10.0) > 1.5) {
"""),
    ('sea_refl * sea_f * shows * sea_shade + cloud_back', 'sea_refl * sea_f * shows * sea_shade + sea_over * shows * (sea_far > 0.0 ? 1.0 : wet * cloud_shade) + cloud_back'),
    # (The smoke before the far sea: with the air of a place some 250 m off, for how far it is nobody knows here.)
    ('  if (flakes > 0.0) {\n    float f = clamp(flakes, 0.0, 1.0);\n', '  if (SEA_FAR && (sea_through < 1.0 || sea_smoke != vec3(0.0))) {\n    float clear_to = pow(clamp(shows, 1e-6, 1.0), min(250.0 / max(L, 1.0), 1.0));\n    vec3 before = (light + rain_light + bolt_light) * view.z * ((1.0 - clear_to) / max(1.0 - shows, 1e-3));\n    out_color.rgb = mix(before, out_color.rgb, sea_through) + sea_smoke * clear_to;\n    out_color.a *= sea_through;\n  }\n  if (flakes > 0.0) {\n    float f = clamp(flakes, 0.0, 1.0);\n')]
SEA_AT = 'textureLod(seaMaskTex, gl_FragCoord.xy / view.xy * ssr.w, 0.0).r'
# The drops on the lens (docs/r2d/temporal.md, "What rain and snow cost"). Most of the view is in cells and columns that have
# none, which their own number says at the start. There the rest gives nothing. No panes, no reflection to work out.
# The high clouds' noise with fewer products (docs/r2d/reborn-ops-speed.md, "The high clouds"). The first round of its hash is
# linear in the corner, so three of the four corners come from the first one by adding constants. All in whole numbers: the
# same to the bit.
LAYER_NOISE = [('''  ivec2 c = ivec2(i);
  return mix(mix(layer_hash(c), layer_hash(c + ivec2(1, 0)), f.x), mix(layer_hash(c + ivec2(0, 1)), layer_hash(c + ivec2(1, 1)), f.x), f.y);
''', '''  const uint M = 1664525u, A = 1013904223u;
  uvec2 c = uvec2(ivec2(i));
  uint y = c.y * M + A, x = c.x * M + A + y * M;
  y += x * M;
  uvec4 vx = x + uvec4(0u, M, M * M, M + M * M), vy = y + uvec4(0u, M * M, M + M * M * M, M + M * M + M * M * M);
  vx ^= vx >> 16u;
  vy ^= vy >> 16u;
  vx += vy * M;
  vx ^= vx >> 16u;
  vec4 v = vec4(vx >> 8u) * (1.0 / 16777216.0);
  return mix(mix(v.x, v.y, f.x), mix(v.z, v.w, f.x), f.y);
''')]
# The sky's own pass asks that noise up to 14 times in every pixel of the open sky, so there the hashes come from a table of 1024 x 1024
# cells (Sky::MakeTextures) and one gather brings all four corners: the same to the bit up to 512 cells from the world's middle, and
# farther out the cells of the other side, without a seam (the table goes round).
LAYER_TABLE = [(LAYER_NOISE[0][1], '  vec4 v = textureGather(layerHashTex, (i + 1.0) / 1024.0);\n  return mix(mix(v.w, v.z, f.x), mix(v.x, v.y, f.x), f.y);\n'),
               ('float layer_noise(vec2 p) {\n', 'layout(set = 0, binding = 63) uniform sampler2D layerHashTex;\nfloat layer_noise(vec2 p) {\n')]
# And none of the high clouds behind a low cloud that lets nothing through: their share there is under a hundredth of theirs.
HIGH_CLOUDS_SEEN = [('vec3 g_open_sky = vec3(0.0);\n', 'vec3 g_open_sky = vec3(0.0);\nfloat g_high_seen = 1.0;\n'),
                    ('  if (rd.y > 0.01 && moon_dir.w > 0.0 && eye.y < 10000.0) {\n    float gap = 10000.0 - eye.y, veil = cloud_high.y, far',
                     '  if (g_high_seen > 0.0 && rd.y > 0.01 && moon_dir.w > 0.0 && eye.y < 10000.0) {\n    float gap = 10000.0 - eye.y, veil = cloud_high.y, far'),
                    ('    if (c > 0.0) {\n      // Ice throws', '    c *= g_high_seen;\n    if (c > 0.0) {\n      // Ice throws'),
                    ('    if (c > 0.0) {\n      // (Bent by smooth', '    c *= g_high_seen;\n    if (c > 0.0) {\n      // (Bent by smooth')]
HIGH_CLOUDS_SEEN_BY = [('  vec3 sky = sky_color(rd);\n  vec3 open_sky', '  if (!cube) g_high_seen = smoothstep(0.01, 0.03, clouds.a);\n  vec3 sky = sky_color(rd);\n  vec3 open_sky')]
LEAN_LENS = [
    ('  float show = step(1.0 - amount * 0.07, pick) * view.z;', '  float show = step(1.0 - amount * 0.07, pick) * view.z;\n'
     '  if (LENS_LEAN && show <= 0.0) return vec3(0.0);'),
    ('  float clock = t * (0.06 + 0.1 * r1)', '  if (LENS_LEAN && show <= 0.0) return vec3(0.0);\n  float clock = t * (0.06 + 0.1 * r1)'),
    ('  {\n    vec2 g_uv = from / view.xy;\n', '  if (!LENS_LEAN || ssr.x > 0.5 || ssr.w > 0.5) {\n    vec2 g_uv = from / view.xy;\n')]
# The wet copies of the textures (docs/r2d/temporal.md, "The wet guns and vehicles"). A copy that knows its mesh has its drops
# and runs in metres, and the original works them out by the texture's size too and drops these. Most texels lie in a cell
# without a drop, or outside its one, and there is nothing to work out. And a vehicle's copy is four times as wide as its mesh's
# map: where the texel two further on lies in the same one of the map's, the original finds no metre there and draws no drop.
LEAN_WET = [
    ('  if (misc.y < 0.5) return w;\n  vec4 a0 = ', '''  if (misc.y < 0.5) return w;
  if (WET_LEAN) {
    vec2 each = view.xy / vec2(textureSize(meshA, 0)), at = mod(px, each);
    if (((each.x == 4.0 || each.x == 8.0) && at.x < each.x - 2.0) || ((each.y == 4.0 || each.y == 8.0) && at.y < each.y - 2.0)) return w;
  }
  vec4 a0 = '''),
    ('  if (eye_world.w > 0.5 && misc.y > 0.5 && misc.z < 0.5) controls = ', '  if (eye_world.w > 0.5 && misc.y > 0.5 && misc.z < 0.5 && (wm.ok || !WET_LEAN || !metric_on)) controls = '),
    ('  if (misc.x > 0.5 && !metric_on) {\n', '  bool by_texels = !WET_LEAN || !metric_on || misc.y < 0.5;\n  if (misc.x > 0.5 && !metric_on) {\n'),
    ('    vec4 na = Bead(px, 30.0 * n_scale, n_count, 30.0), nb = Bead(px + 7.0 * n_scale, 15.0 * n_scale, n_count, 15.0);\n'
     '    vec4 nrun = Run(px, 30.0 * n_scale, n_count, eye.w);\n',
     '    vec4 na = vec4(0.0), nb = vec4(0.0), nrun = vec4(0.0);\n    if (by_texels) {\n'
     '      na = Bead(px, 30.0 * n_scale, n_count, 30.0), nb = Bead(px + 7.0 * n_scale, 15.0 * n_scale, n_count, 15.0);\n'
     '      nrun = Run(px, 30.0 * n_scale, n_count, eye.w);\n    }\n'),
    ('  vec4 a = Bead(px, 30.0 * scale, count, 30.0), b = Bead(px + 7.0 * scale, 15.0 * scale, count, 15.0);\n'
     '  vec4 run = Run(px, 30.0 * scale, count, eye.w);',
     '  vec4 a = vec4(0.0), b = vec4(0.0), run = vec4(0.0);\n  if (by_texels)\n'
     '    a = Bead(px, 30.0 * scale, count, 30.0), b = Bead(px + 7.0 * scale, 15.0 * scale, count, 15.0), run = Run(px, 30.0 * scale, count, eye.w);'),
    ('  vec3 through = textureLod(srcTex, (px - n * m * 8.0 * scale)', '''  if (WET_LEAN && m <= 0.0 && shadow <= 0.0 && trail <= 0.0) {
    out_color = vec4(min(mix(c.rgb, c.rgb * darker, show), vec3(max(max(c.r, c.g), max(c.b, 1.0)))), c.a);
    return;
  }
  vec3 through = textureLod(srcTex, (px - n * m * 8.0 * scale)'''),
]
# (In both kinds of drops, whose texts are the same there: no drop in this cell, or none that reaches here.)
LEAN_DROPS = ('  float turn = rnd.x * 6.2832;\n', '  if (WET_LEAN && (on <= 0.0 || dot(d, d) > 3.0 * size * size)) return vec4(0.0);\n  float turn = rnd.x * 6.2832;\n')
# Three numbers say of a column whether a run is in it, how fast and from where. The hash that gives them is a wild one: where a
# card fuses a product and a sum in one program and not in another, a run can lie elsewhere. So a table has them (Sky::WetColumns),
# and all who ask for a column have the same.
WET_COLUMN = '''layout(set = 0, binding = 7) uniform sampler2D columnsTex;
const float kColumns = 1024.0;  // to each side of the first
vec3 WetColumn(float id) {
  if (KNOWN && abs(id) < kColumns) return texelFetch(columnsTex, ivec2(int(id + kColumns), 0), 0).xyz;
  return vec3(h21(vec2(id, 3.0)), h21(vec2(id, 7.0)), h21(vec2(id, 11.0)));
}
'''
WET_COLUMNS = '''void main() { out_color = vec4(WetColumn(floor(gl_FragCoord.x) - kColumns), 1.0); }
'''
# And only the runs move. While the image still has the copy's last picture, the squares of it are drawn again that a run lies in
# now or lay in then (shaders/wet_squares.glsl, behind the functions of sky_wet_ps). fog_b.y: the runs' clock then, fog_b.z:
# the rain then, fog_b.w: a square's side, sun_dir: the mesh's down then. A place that is just not flat enough for a run in that program may be just flat
# enough here.
WET_SQUARES = [
    ('  vec2 down;     // the world\'s down across the texture', '  vec2 before;   // (the same when the image was drawn last)\n  vec2 down;     // the world\'s down across the texture'),
    ('WetMetric WetMetricAt(vec2 px) {\n  WetMetric w;\n', 'WetMetric WetMetricOf(vec4 a0, vec4 ax, vec4 ay) {\n  WetMetric w;\n'),
    ('  w.ok = false, w.m = vec2(0.0), w.down = vec2(0.0);\n  if (misc.y < 0.5) return w;\n'
     '  vec4 a0 = textureLod(meshA, px / view.xy, 0.0);\n'
     '  vec4 ax = textureLod(meshA, (px + vec2(2.0, 0.0)) / view.xy, 0.0);\n'
     '  vec4 ay = textureLod(meshA, (px + vec2(0.0, 2.0)) / view.xy, 0.0);\n', '  w.ok = false, w.m = vec2(0.0), w.down = vec2(0.0), w.before = vec2(0.0);\n'),
    ('w.m.x < 1e-6 || w.m.y < 1e-6 || w.m.x > 0.025 || w.m.y > 0.025', 'w.m.x < 0.9e-6 || w.m.y < 0.9e-6 || w.m.x > 0.0251 || w.m.y > 0.0251'),
    ('  w.down = dot(t, t) > 0.04 ? normalize(t) : vec2(0.0);\n', '''  w.down = dot(t, t) > 0.0399 ? normalize(t) : vec2(0.0);
  down = normalize(sun_dir.xyz + vec3(0.0, -1e-6, 0.0));
  t = vec2(dot(down, dx / w.m.x), dot(down, dy / w.m.y));
  w.before = dot(t, t) > 0.0399 ? normalize(t) : vec2(0.0);
'''),
]
# The squares of a wet copy that wet_squares.glsl said yes to, a strip of four corners each. The others have no area.
WET_SQUARES_VS = '''layout(set = 0, binding = 1) uniform sampler2D squaresTex;
layout(location = 0) out vec2 v_uv;  // (as sky_vs gives it: the copy's program declares it, and does not read it)
void main() {
  int across = int(view.x / fog_b.w);
  ivec2 at = ivec2(gl_InstanceIndex % across, gl_InstanceIndex / across);
  vec2 corner = vec2(at + ivec2(gl_VertexIndex & 1, gl_VertexIndex >> 1)) * fog_b.w / view.xy;
  bool moves = texelFetch(squaresTex, at, 0).r > 0.5;
  v_uv = corner;
  gl_Position = moves ? vec4(corner.x * 2.0 - 1.0, 1.0 - corner.y * 2.0, 0.0, 1.0) : vec4(-2.0, -2.0, 0.0, 1.0);
}
'''
# The first small levels of a wet copy, only where a square was drawn again (sky/sky.cpp, WetLevels): the linear blit of the
# level above, drawn by the card as its driver draws a blit, so that halves are rounded the same way. A strip of four corners
# for each 16 x 16 texels of the copy.
WET_LEVELS_VS = '''layout(set = 0, binding = 1) uniform sampler2D squaresTex;
void main() {
  int across = int(view.x) / 16, each = 16 / int(fog_b.w);
  ivec2 at = ivec2(gl_InstanceIndex % across, gl_InstanceIndex / across);
  float moves = 0.0;
  for (int i = 0; i < each * each; ++i) moves += texelFetch(squaresTex, at * each + ivec2(i % each, i / each), 0).r;
  vec2 corner = vec2(at + ivec2(gl_VertexIndex & 1, gl_VertexIndex >> 1)) * 16.0 / view.xy;
  gl_Position = moves > 0.5 ? vec4(corner.x * 2.0 - 1.0, 1.0 - corner.y * 2.0, 0.0, 1.0) : vec4(-2.0, -2.0, 0.0, 1.0);
}
'''
WET_LEVELS_PS = '''#version 450
layout(set = 0, binding = 2) uniform sampler2D aboveTex;
layout(location = 0) out vec4 out_color;
void main() { out_color = textureLod(aboveTex, 2.0 * gl_FragCoord.xy / vec2(textureSize(aboveTex, 0)), 0.0); }
'''
# A program that draws one kind of falling weather (docs/r2d/temporal.md). The original's one program draws all sixteen, and
# asks for each corner and each point again which kind it is. With SC_KIND the emitter is known when the pipeline is made, and
# so are those of its numbers that never change with the weather. The rest is the same text.
# Those of KIND_ASKED are known only where the text compares them. In a sum they stay what they were: a compiler makes a
# product of a division by a number that it knows, and that rounds otherwise. particles.cpp has the same list, in this order.
# KIND_OPEN is asked for each corner still: with its answer known, NVIDIA's compiler puts the sums of the corner's place
# together in another order, and six numbers of a picture of snow were another by a last digit.
KIND_FIXED = [('look', 'xyzw'), ('spawn', 'x'), ('spawn2', 'w'), ('bubble', 'w'), ('fade', 'w'), ('shape', 'w'), ('grow', 'zw')]
KIND_ASKED = ('bubble', 'shape', 'grow')
KIND_OPEN = '  bool crown_up = '
KIND_FLAGS = [('p_sun_color.w', 'SC_FLAGS'), ('p_snow_fog.w', 'SC_FLAGS_SNOW')]  # (but the last one's first bit)
# An empty slot that nothing is born in stays as it is. The original's program reads all of it and writes it back.
EMPTY_SLOT = [
    ('  vec4 a = g_particles[i * 4u + 0u], b = g_particles[i * 4u + 1u], c = g_particles[i * 4u + 2u], d = g_particles[i * 4u + 3u];\n'
     '  float shape = e_spawn[e].x;\n',
     '  float shape = e_spawn[e].x;\n  vec4 b = g_particles[i * 4u + 1u];\n'
     '  if (!(shape > 1.5 && shape < 2.5) && !(b.w > 0.0) && !pt_spawns(i, e)) return;\n'
     '  vec4 a = g_particles[i * 4u + 0u], c = g_particles[i * 4u + 2u], d = g_particles[i * 4u + 3u];\n')]
KIND_ASKS = {'particles_draw_vs': '  int e = int(d.z);\n', 'particles_draw_ps': '  int e = v_emitter;\n'}
FOG_START = '  float dither = ign(gl_FragCoord.xy);\n'
FOG_FLAGS_AT = '  int fog_off = FOG_FLAGS;'
NEIGHBOUR_PASSES = ['neighbours', 'lambda', 'delta', 'curl', 'gradient']
# The storm's air with less work (shaders/fluid_lean.glsl): its programs, each with its word there, and the two that keep the
# original's body and have only other buffers.
LEAN_AIR = {'scan': 'SCAN', 'sort': 'SORT', 'near': 'NEAR', 'pressure': 'PRESSURE', 'push': 'PUSH', 'arrive': 'ARRIVE',
            'curl': 'CURL', 'turn': 'TURN'}
LEAN_AIR_PREDICT = [
    ('layout(local_size_x = 64) in;\n', ''),
    ('vec3 x = g_pos[i].xyz, v = g_vel[i].xyz;', 'vec3 x = place(a_x[i]), v = vec3(a_v[i].x, 0.0, a_v[i].y);'),
    ('uint n = i * 747796405u', 'uint n = a_id[i] * 747796405u'),
    ('    g_pos[i] = vec4(back, 0.0);\n    g_pred[i] = vec4(back, 0.0);\n    g_vel[i] = vec4(0.0);\n', '    a_x[i] = back.xz;\n    ahead(i, back);\n'),
    ('  g_vel[i] = vec4(v, 0.0);\n  g_pred[i] = vec4(keep_in(x + v * dt()), 0.0);\n', '  ahead(i, keep_in(x + v * dt()));\n')]
# The air's speeds on the grid: particles that lie together share most of the grid's points, so a group sums them up in its own
# memory first, and only the sums go to the buffer (they are whole numbers, the same in any order). A slot is the point's that
# came first; what finds its slot taken goes to the buffer itself.
LEAN_AIR_GRID = [
    ('layout(local_size_x = 64) in;\n', '''layout(std430, set = 0, binding = 1) readonly buffer AirPlaces { vec2 a_x[]; };
layout(std430, set = 0, binding = 2) readonly buffer AirSpeeds { vec2 a_v[]; };
layout(std430, set = 0, binding = 21) buffer FluidGridSum { int g_gsum[]; };
layout(local_size_x = 64) in;
const uint kSlots = 512u;
shared uint s_point[kSlots];  // a point's number and one, 0: nobody's
shared int s_sum[kSlots * 3u];
void give(uvec2 at, uint point, int weight, int x, int z) {
  uint slot = (at.x & 15u) | (at.y & 31u) << 4u, had = atomicCompSwap(s_point[slot], 0u, point + 1u);
  if (had == 0u || had == point + 1u) {
    atomicAdd(s_sum[slot * 3u], weight), atomicAdd(s_sum[slot * 3u + 1u], x), atomicAdd(s_sum[slot * 3u + 2u], z);
  } else {
    atomicAdd(g_gsum[point * 3u], weight), atomicAdd(g_gsum[point * 3u + 1u], x), atomicAdd(g_gsum[point * 3u + 2u], z);
  }
}
'''),
    ('void main() {\n', 'void add_one() {\n'),
    ('vec3 x = g_pos[i].xyz, v = g_vel[i].xyz;', 'vec3 x = vec3(a_x[i].x, f_domain_min.y, a_x[i].y), v = vec3(a_v[i].x, 0.0, a_v[i].y);'),
    ('uint c = (uint(q.x) + uint(q.y) * dims.x) * 3u;', 'uint c = uint(q.x) + uint(q.y) * dims.x;'),
    ('      atomicAdd(g_gsum[c], int(w * 1024.0 + 0.5));\n      atomicAdd(g_gsum[c + 1u], int(round(w * v.x * 64.0)));\n'
     '      atomicAdd(g_gsum[c + 2u], int(round(w * v.z * 64.0)));\n',
     '      give(uvec2(q), c, int(w * 1024.0 + 0.5), int(round(w * v.x * 64.0)), int(round(w * v.z * 64.0)));\n')]
LEAN_AIR_GRID_MAIN = '''void main() {
  for (uint k = gl_LocalInvocationID.x; k < kSlots; k += 64u)
    s_point[k] = 0u, s_sum[k * 3u] = 0, s_sum[k * 3u + 1u] = 0, s_sum[k * 3u + 2u] = 0;
  barrier();
  add_one();
  barrier();
  for (uint k = gl_LocalInvocationID.x; k < kSlots; k += 64u) {
    if (s_point[k] == 0u) continue;
    uint c = (s_point[k] - 1u) * 3u;
    atomicAdd(g_gsum[c], s_sum[k * 3u]);
    atomicAdd(g_gsum[c + 1u], s_sum[k * 3u + 1u]);
    atomicAdd(g_gsum[c + 2u], s_sum[k * 3u + 2u]);
  }
}
'''
# The air's volume (Sky::DrawFroxels) keeps what somebody reads: how much of the haze's light was scattered in shade, and the
# sun let through, two numbers a cell in place of four. The share of the horizon's haze was for a sky without the air's
# own light, and that is always on. No fog over the ground and no shade in a cell: nothing to work out for the first.
LEAN_VOLUME = [
    ('binding = 23, rgba16f) uniform writeonly image3D froxelOut', 'binding = 23, rg16f) uniform writeonly image3D froxelOut'),
    ('textureLod(froxelLastTex, clamp(tc, lo, hi), 0.0).b;', 'textureLod(froxelLastTex, clamp(tc, lo, hi), 0.0).g;'),
    ('  float t_f = 0.0, t_h = 0.0, s_f = 0.0, s_h = 0.0;\n', '  float t_f = 0.0, s_f = 0.0;\n'),
    ('  bool air_on = air_a.x > 0.5;\n  if (air_on)\n', ''), ('  float s_a = 0.0;\n', ''),
    ('    float dt_f = fog_a.x > 0.0 ? fog_a.x * exp(-hm / max(fog_a.y, 1.0)) * (d1 - d0) : 0.0;\n'
     '    float dt_h = exp(-hm / 1200.0) / 6000.0 * max(d1 - max(d0, 400.0), 0.0);\n'
     '    s_f += exp(-t_f) * (1.0 - exp(-dt_f)) * (1.0 - vis);\n'
     '    s_h += exp(-t_h) * (1.0 - exp(-dt_h)) * (1.0 - vis);\n'
     '    t_f += dt_f, t_h += dt_h;\n    if (air_on) {\n',
     '    if (fog_a.x > 0.0) {\n      float dt_f = fog_a.x * exp(-hm / max(fog_a.y, 1.0)) * (d1 - d0);\n'
     '      if (vis < 1.0) s_f += exp(-t_f) * (1.0 - exp(-dt_f)) * (1.0 - vis);\n      t_f += dt_f;\n    }\n    {\n'),
    ('      float t_lum = dot(a_t, kLum);\n', ''), ('      s_a += t_lum * (1.0 - dot(step_t, kLum)) * (1.0 - lit);\n', ''),
    ('vec4(s_f, air_on ? s_a : s_h, vis, 1.0)', 'vec4(s_f, vis, 0.0, 0.0)')]
# For a test: a bucket's particles in the order of their numbers, not as the card's threads come. Then two runs are the same.
SORTED_BY_NUMBER = [
    ('layout(local_size_x = 64) in;\n', 'layout(constant_id = 0) const bool BY_ID = false;\nlayout(local_size_x = 64) in;\n'),
    ('  g_sorted[atomicAdd(g_cursor[g_key[i]], 1u)] = i;\n', '''  if (BY_ID) {
    uint to = g_starts[g_key[i]];
    for (uint j = 0u; j < i; ++j) to += uint(g_key[j] == g_key[i]);
    g_sorted[to] = i;
    return;
  }
  g_sorted[atomicAdd(g_cursor[g_key[i]], 1u)] = i;
''')]

PICTURES = ['puddles/puddle_noise', 'puddles/puddle_ripples', 'particles/weather_sprites', 'particles/drip_noise',
            'particles/snow_scatter', 'particles/snow_normal', 'particles/snow_swept', 'lens/lens_droplets',
            'lens/lens_drips', 'lens/frost_normal', 'lens/frost_scatter', 'sky/moon.jpg', 'sky/stars.bin']

# A read of a texel outside the image is not defined in Vulkan without robust access. sky.cpp's WithSafeFetch.
SAFE_FETCH = '#define texelFetch(t, p, l) texelFetch(t, clamp(ivec2(p), ivec2(0), textureSize(t, l) - 1), l)\n'


def fail(text):
    sys.exit('shaders.py: ' + text)


def read(path):
    if not path.exists():
        fail(f'no file {path}')
    return path.read_text(encoding='utf-8').replace('\r\n', '\n')


def inserts(paths):
    """The pieces for the extension points: '//@insert <name>' up to '//@end'."""
    pieces = {}
    for path in paths:
        text = '\n' + read(path)
        for m in re.finditer(r'\n//@insert ([^ \t\n]+)[^\n]*\n(.*?)(?<=\n)//@end(?=\n|$)', text, re.S):
            if m.group(1) in pieces:
                fail(f'the piece {m.group(1)} is given twice')
            pieces[m.group(1)] = m.group(2)
    return pieces


class Sources:
    def __init__(self, third_party):
        self.sphere = third_party / 'weathersphere'
        self.own = HERE / 'shaders' / 'reborn'
        self.pieces = inserts([self.own / 'weathersphere_ext.glsl', self.own / 'community_show_ext.glsl',
                               self.own / 'night_rooms_ext.glsl'])
        self.used = set()
        notice = read(self.sphere / 'NOTICE')
        line = next((x.rstrip(' \t') for x in notice.split('\n') if x.startswith('Permission: ')), None)
        if not line or '\nCopyright (c) 2026 Bryan J. Amrein' not in '\n' + notice:
            fail("WeatherSphere's NOTICE is missing or altered")
        self.mark = '// WeatherSphere WS-NOTICE-BF1943-%s \u2014 see NOTICE\n' % \
            hashlib.sha256(line.encode('utf-8')).hexdigest()[:8]
        self.parts = {'version450': '#version 450\n'}
        self.manifest(self.sphere / 'shaders' / 'manifest.txt', True)
        for piece in self.pieces:
            if piece not in self.used:
                fail(f'the piece {piece} is asked for by no extension point')
        self.manifest(self.own / 'manifest.txt', False)

    def source(self, path):
        """A file as a program compiles it."""
        text = read(path)
        if text.startswith('// SPDX-License-Identifier:'):
            text = text[text.index('\n\n') + 2:]
        out = []
        lines = text.split('\n')
        i = 0
        while i < len(lines):
            line = lines[i]
            i += 1
            if not line.startswith('//@ext '):
                out.append(line + ('\n' if i < len(lines) else ''))
                continue
            words = line[7:]
            name = re.split(r'[ \t]', words)[0]
            default = ''
            if words == name + ' begin':
                end = lines.index('//@ext end', i)
                default = ''.join(x + '\n' for x in lines[i:end])
                i = end + 1
            elif words.startswith(name + ' else '):
                default = words[len(name) + 6:] + '\n'
            if name in self.pieces:
                self.used.add(name)
                out.append(self.pieces[name])
            else:
                out.append(default)
        return ''.join(out)

    def manifest(self, path, marked):
        for line in read(path).split('\n'):
            words = line.split('#')[0].split()
            if not words:
                continue
            text = ''.join(self.source(path.parent / f) for f in words[2:])
            if marked and text:
                head = re.match(r'#version[^\n]*\n', text)
                cut = head.end() if head else 0
                text = text[:cut] + self.mark + text[cut:]
            self.parts[words[0] + '.' + words[1]] = text


def after_version(text, lines):
    """Lines of ours after the #version line."""
    cut = text.index('\n') + 1
    return text[:cut] + lines + text[cut:]


def in_front_of_main(name, text, lines):
    """Functions of ours before the program's main."""
    if text.count('\nvoid main() {\n') != 1:
        fail(f'{name} has its main in another way')
    return text.replace('\nvoid main() {\n', '\n' + lines + 'void main() {\n')


def changed(name, text, pairs):
    """The text with each piece replaced, found exactly once: a change of the original is noticed."""
    for old, new in pairs:
        if text.count(old) != 1:
            fail(f'{name} has {text.count(old)} times: {old.strip()[:70]}')
        text = text.replace(old, new)
    return text


def switches(names, first=0):
    """The parts of a program as specialization constants, from `first` up in the order of the names."""
    return ''.join(f'layout(constant_id = {i}) const bool SC_{n} = true;\n#define {n} SC_{n}\n' for i, n in enumerate(names, first))


def wet_columns(name, text, known):
    """The numbers of the runs' columns out of the table, where `known` is so."""
    for old, new in (('  float r1 = h21(vec2(id, 3.0)), r2 = h21(vec2(id, 7.0));\n', '  vec3 column = WetColumn(id);\n  float r1 = column.x, r2 = column.y;\n'),
                     (', h21(vec2(id, 11.0)));\n', ', column.z);\n')):
        if text.count(old) != 2:
            fail(f'{name} has its two kinds of runs in another way')
        text = text.replace(old, new)
    return changed(name, text, [('vec4 Run(vec2 px, ', WET_COLUMN.replace('KNOWN', known) + 'vec4 Run(vec2 px, ')])


def by_kind(name, text):
    """A program of the particles that can be made for one emitter alone."""
    names = [n for _, n in KIND_FLAGS]
    head, body = text.split('uint pt_hash(uint x) {', 1)
    kept = re.search(re.escape(KIND_OPEN) + '[^;]*;', body)
    if kept:
        body = body.replace(kept[0], KIND_OPEN)
    for number, n in KIND_FLAGS:
        body = re.sub(re.escape(number) + (r'(?!, 2\.0\))' if n == 'SC_FLAGS_SNOW' else ''), f'OF_KIND({number}, {n})', body)
    for field, parts in KIND_FIXED:
        for c in parts:
            n = f'SC_{field.upper()}_{c.upper()}'
            names.append(n)
            compared = r'(?= *(?:[<>]=?|[!=]=) )' if field in KIND_ASKED else ''
            body = re.sub(r'\be_%s\[e\]\.%s(?![xyzw])%s' % (field, c, compared), f'OF_KIND(e_{field}[e].{c}, {n})', body)
    if kept:
        body = body.replace(KIND_OPEN, kept[0])
    ask = KIND_ASKS[name]
    body = changed(name, body, [(ask, ask.replace(' = ', ' = SC_KIND >= 0 ? SC_KIND : '))])
    lines = 'layout(constant_id = 0) const int SC_KIND = -1;\n#define OF_KIND(asked, fixed) (SC_KIND >= 0 ? (fixed) : (asked))\n'
    lines += ''.join(f'layout(constant_id = {i}) const float {n} = 0.0;\n' for i, n in enumerate(names, 1))
    return after_version(head + 'uint pt_hash(uint x) {' + body, lines)


# The haze drawn beside the scene (docs/r2d/temporal.md, "The haze without a copy of the scene"): it writes what the card's
# blend would have made of the scene's pixel, rounded as the blend of an AMD card rounds: both factors cut, and the exact
# sum. A sum here is rounded to 24 bits first, now and then up to the next half: then its last bit is taken back.
BESIDE = '''
vec3 Cut(vec3 v) {
  return mix(uintBitsToFloat(floatBitsToUint(v) & 0xFFFFE000u), trunc(v * 16777216.0) / 16777216.0, lessThan(abs(v), vec3(6.103515625e-05)));
}
vec3 CutSum(vec3 a, vec3 b) {
  precise vec3 sum = a + b, less = sum - max(a, b);
  return Cut(uintBitsToFloat(floatBitsToUint(sum) - uvec3(greaterThan(less, min(a, b)))));
}
void main() {
  fog_main();
  if (FV_BLENDED) return;
  // (Nothing here is "precise": the compiler would make all that the haze is worked out from so too, and draw it otherwise.)
  vec4 scene = texelFetch(sceneTex, ivec2(gl_FragCoord.xy), 0);
  vec3 haze = Cut(out_color.rgb), behind = scene.rgb * Cut(out_color.aaa).x;
  out_color = vec4(CutSum(haze, behind), scene.a);
}
'''


# The haze in half of the pixels: a slightly softer picture than the original's (docs/r2d/reborn-ops-speed.md,
# "The haze in half of the pixels"). Two programs of their own: the haze, and the one that reads the lying snow. They write what
# the haze adds and what it keeps of the scene, the wet look's colours apart, and sky_fog_fill_ps lays both over all of the
# picture. A pixel stands where HAZE_AT puts it. What was asked of the pixels beside it on the card is worked out here.
HALF_HAZE = [
    # (The fine grain that shifts where a march starts is made for whole rows of pixels: over every second one it runs in slanting
    # lines, and a thin wisp of fog got stripes. So it counts along the chess board's own two ways here, by the two steps that
    # leave the least that is wider than a pixel of all that were tried, 24,000 pairs. Where the sea is all pixels are drawn.)
    ('float ign(vec2 px) { return', 'vec2 haze_grain = vec2(-1.0);\nfloat ign(vec2 px) { return haze_grain.x >= 0.0 ? fract(dot(haze_grain, vec2(0.4182725, 0.2509525))) :'),
    ('  vec3 r_down = dFdy(r);\n', '  vec3 r_down = ViewRay(gl_FragCoord.xy + vec2(0.0, 1.0)) - r;\n'),
    ('  vec3 rd_dy = dFdy(rd);', '  vec3 rd_dy = normalize(ViewRay(gl_FragCoord.xy + vec2(0.0, 1.0))) - rd;'),
    ('  vec3 facing_c = cross(dFdx(P), dFdy(P));\n', '  vec3 facing_c = cross(HazeAlong(P, vec2(1.0, 0.0)), HazeAlong(P, vec2(0.0, 1.0)));\n'),
    ('      float wpx = max(fwidth(u), 1e-4);\n', '      float wpx = max(HazeWidth(u), 1e-4);\n'),
    ('float u_w = fwidth((fall_new ? sh_ang : ang)', 'float u_w = HazeWidth((fall_new ? sh_ang : ang)'),
    ('  vec2 lower = -vec2(dFdx(rd.y), dFdy(rd.y));\n',
     '  vec2 lower = rd.y - vec2(normalize(ViewRay(gl_FragCoord.xy + vec2(1.0, 0.0))).y, normalize(ViewRay(gl_FragCoord.xy + vec2(0.0, 1.0))).y);\n'),
    ('  if (any(notEqual(wet_tint, vec3(0.0)))) {\n', '  haze_tint = wet_tint / max(wet, 1e-3);\n  if (false) {\n'),
    # (The far rain's streaks are thinner than a pixel is wide here: the pass that fills draws them, FAR_STREAKS. It is told how
    # bright one is.)
    ('      if (i == 5 && heavy < 0.01) break;\n', '      if (HALF_STREAKS || (i == 5 && heavy < 0.01)) break;\n'),
    ('    rain_light = streak * streaks * (0.45 + 0.45 * heavy);\n',
     '    rain_light = streak * streaks * (0.45 + 0.45 * heavy);\n    haze_streak = dot(streak, vec3(0.2126, 0.7152, 0.0722)) * (0.45 + 0.45 * heavy) * view.z;\n'),
    ('void main() {\n', '''layout(location = 1) out vec4 out_tint;
vec3 haze_tint = vec3(0.0);
float haze_streak = 0.0;
#define HALF_STREAKS true
vec3 HazeBeside(vec2 px) {
  float d = max(texelFetch(depthTex, ivec2(px), 0).r, texelFetch(worldDepthTex, ivec2(px), 0).r);
  return eye_world.xyz + ViewRay(px) * (fog_b.x / max(d, 1e-7));
}
vec3 HazeAlong(vec3 P, vec2 way) {
  vec2 on = gl_FragCoord.xy + way, back = gl_FragCoord.xy - way;
  vec3 a = HazeBeside(on) - P, b = P - HazeBeside(back);
  if (min(back.x, back.y) < 0.0) return a;
  return any(greaterThan(on, view.xy)) || dot(a, a) >= dot(b, b) ? b : a;
}
// (The pixel beside it on the card is two to the side in the picture, the one under it one down and one to the side.)
float HazeWidth(float v) {
  float side = 0.5 * abs(dFdx(v));
  return side + max(abs(dFdy(v)) - side, 0.0);
}
void main() {
''')]
# (Where the sea mirrors, all pixels are drawn: its mirror is worked out by a pattern of dots, which half of the pixels make a
# coarser one of. The target has a second part under the first for them, and a kept share of -1 says that nothing is there.)
HALF_HAZE_MAIN = '''
void main() {
  vec2 px = gl_FragCoord.xy;
  bool mirrors = FV_SEA && ssr.x > 0.0 && fog_b.z > 0.5 && mod(ssr.z, 10.0) > 0.5;
  float sea = mirrors ? sign(textureLod(seaMaskTex, px / view.xy * ssr.w, 0.0).r) : 0.0;
  if (HazeRest()) {
    sea += abs(dFdx(sea));
    sea += abs(dFdy(sea));  // (one of the four that the card draws together)
    if (sea <= 0.0) {
      out_color = vec4(0.0, 0.0, 0.0, -1.0), out_tint = vec4(0.0);
      return;
    }
  }
  if (sea <= 0.0) haze_grain = floor(vec2(px.x + px.y, px.x - px.y + 4096.0) * 0.5);
  fog_main();
  out_tint = vec4(haze_tint * out_color.a, haze_streak);
}
'''
HAZE_AT = '''bool HazeRest() { return gl_FragCoord.y > view.y; }
vec4 HazeAt() {
  float rest = HazeRest() ? 1.0 : 0.0, y = gl_FragCoord.y - rest * view.y;
  return vec4(2.0 * floor(gl_FragCoord.x) + mod(floor(y) + rest, 2.0) + 0.5, y, gl_FragCoord.zw);
}
'''


# The pass that fills the half haze, with the far rain's streaks in it: the haze's own functions, and of its body how hard it
# rains here and the loop over the cylinders of rain, before shaders/sky_fog_fill_ps.frag.glsl.
FAR_STREAKS = '''float FarStreaks(vec2 px, float depth, out float more) {
  vec3 r = ViewRay(px);
  float rl = length(r), streaks = 0.0;
  vec3 rd = r / rl;
  float seen = depth <= 1e-6 ? 60000.0 : fog_b.x / depth * rl;
  int fog_off = FOG_FLAGS;
%s  }
  more = 0.45 + 0.35 * smoothstep(0.75, 1.0, rain_now);
  return streaks;
}
'''
def fill_with_streaks(name, lean, fill):
    start = lean.index('void fog_main() {\n' if 'void fog_main() {\n' in lean else 'void main() {\n')
    def piece(a, b):
        i = lean.index(a, start)
        return lean[i:lean.index(b, i)]
    how_hard = piece('  float rain_now = fog_b.w, shafts_now = fog_b.y;\n', '  if (debug == 4) {')
    loop = changed(name, piece('#ifndef OLD_PRECIP_FALL\n  bool fall_new', '    // (Not what faces down, a roof'),
                   [('    vec3 streak = mix(calm, haze, 0.7) * 0.6 + vec3(0.015);\n', ''),
                    ('    rain_light = streak * streaks * (0.45 + 0.45 * heavy);\n', '')])
    return lean[:start] + FAR_STREAKS % (how_hard + loop) + '#define STREAKS 1\n' + changed(name, fill, [('#version 450\n', '')])


def beside(name, text):
    return changed(name, text, [('void main() {\n', 'void fog_main() {\n')]) + BESIDE


def in_order(name, text):
    """The fog with the pieces of FOG_FIRST at its start."""
    first = ''
    for start, end in FOG_FIRST:
        at = text.find(start)
        after = text.find(end, at)
        if text.count(start) != 1 or after < 0:
            fail(f'{name} has not its piece: {start.strip()[:70]}')
        first += text[at:after]
        text = text[:at] + text[after:]
    return changed(name, text, [(FOG_FLAGS_AT, ' '), (FOG_START, f'{FOG_START}{FOG_FLAGS_AT}\n{first}')])


def without_buffers(text):
    """The fluid's common part without the buffers of the original's layout."""
    return re.sub(r'^layout\(std430, set = 0, binding = \d+\) buffer \w+ \{[^}]*\};\n', '', text, flags=re.M)


def programs(sources):
    """The programs: (name, stage, text)."""
    out = []
    for line in read(sources.sphere / 'shaders' / 'programs.txt').split('\n'):
        words = line.split('#')[0].split()
        if not words:
            continue
        stage, name, parts = words[0], words[1], words[2:]
        if name == 'sky_fog_ps':
            # The functions an extension puts together when the game runs: the show's.
            parts.insert(parts.index('sky.kFogPS'), 'sky.kShowGlsl')
        text = ''.join(sources.parts[p] for p in parts)
        if name.startswith('sky_') and stage == 'frag':
            text = after_version(text, SAFE_FETCH)
        if 'sky.kCloudShared' in parts:
            text = changed(name, text, QUICKER_CLOUDS)
        if LAYER_NOISE[0][0] in text:
            text = changed(name, text, LAYER_NOISE)
        if name == 'sky_ps':
            text = changed(name, text, HIGH_CLOUDS_SEEN + HIGH_CLOUDS_SEEN_BY + LAYER_TABLE)
        if name == 'sky_fog_ps':
            if '#ifndef FOG_FLAGS\n' not in text:
                fail('the fog does not take its flags from outside')
            text = changed(name, text, SEA_FOG)
            text = changed(name, text, SEA_CALM)
            if text.count(SEA_AT) != 5:
                fail(f'{name} asks for the sea in {text.count(SEA_AT)} places')
            text = in_front_of_main(name, text.replace(SEA_AT, 'sea_at()'), SEA_NOISE)
            lines = switches(FOG_PARTS) + FOG_FLAGS
            last = switches(FOG_PARTS_OURS[-1:], len(FOG_PARTS) + len(FOG_PARTS_OURS))
            out.append((name, stage, after_version(beside(name, text), lines + last)))
            lines += switches(FOG_PARTS_OURS, len(FOG_PARTS) + 1) + FOG_CLOUDS
            for way in ('lean', 'snow_out', 'snow_read'):
                here = lines + (f'#define FV_{way.upper()} true\n#define FV_{way.upper()}_DECL 1\n' if way != 'lean' else '')
                # (The lying snow's own pass has the switch of the wet look out, and needs the rain map.)
                lean = changed(name, text, [(a, b.replace('%s', 'true' if way == 'snow_out' else 'FV_WET')) for a, b in LEAN_FOG])
                lean = changed(name, lean, PLAIN_HEIGHTS + SHORT_GROUND_FOG + SHORT_SHAFTS)
                if way == 'snow_out':
                    lean = changed(name, lean, HALF_SNOW_OUT).replace('gl_FragCoord', 'SnowAt()')
                    here += HALF_SNOW_AT
                else:
                    lean = in_order(name, lean)
                    if way == 'snow_read':
                        lean = changed(name, lean, HALF_SNOW_READ)
                    half = changed(name, changed(name, lean, HALF_HAZE), [('void main() {\n', 'void fog_main() {\n')])
                    half = (half + HALF_HAZE_MAIN).replace('gl_FragCoord', 'HazeAt()') + HAZE_AT
                    if way == 'lean':
                        out.append(('sky_fog_fill_rain_ps', stage, after_version(fill_with_streaks(name, lean, read(HERE / 'shaders' / 'sky_fog_fill_ps.frag.glsl')), here)))
                    out.append(('sky_fog_half_ps' if way == 'lean' else 'sky_fog_half_read_ps', stage, after_version(half, here + 'bool HazeRest();\nvec4 HazeAt();\n')))
                    lean = beside(name, lean)
                out.append((f'sky_fog_{way}_ps', stage, after_version(lean, here)))
            continue
        if name in ('sky_clouds_ps', 'sky_cloud_light_cs'):
            ask = read(HERE / 'shaders' / 'cloud_reach_ask.glsl')
            density = 'float cloud_density(vec3 p, vec3 cam, bool cheap) {\n'
            here = REACH_IN_MARCH + LEAN_LOW_SUN + WAKE_REACH + HAZE_STEPS + TILES_IN_MARCH if name == 'sky_clouds_ps' else REACH_IN_LIGHT
            if name == 'sky_clouds_ps':
                ask += TILES_DECL
            text = changed(name, text, CLOUD_REACH + here + [(density, ask + density)])
            text = after_version(text, switches(CLOUD_PARTS) + '#define CV_LONG (!CV_SHORT)\n')
        if name == 'sky_clouds_resolve_ps':
            text = changed(name, text, CLOUD_BLEND)
        if name == 'sun_rays_smear_ps':
            text = changed(name, text, SOFT_RAYS)
        if name == 'sky_lens_ps':
            text = after_version(changed(name, text, LEAN_LENS), switches(['LENS_LEAN']))
        if name == 'sky_wet_ps':
            if text.count(LEAN_DROPS[0]) != 2:
                fail(f'{name} has its drops in another way')
            block = re.search(r'layout\(std140[^\n]* uniform SkyConstants \{\n.*?\n\};\n', text, re.S)
            if not block or text.count('void main() {\n') != 1:
                fail(f'{name} has its constants or its main in another way')
            head = text[:text.index('void main() {\n')]
            out.append(('sky_wet_columns_ps', 'frag', wet_columns(name, head, 'false') + WET_COLUMNS))
            squares = wet_columns(name, changed(name, head, WET_SQUARES), 'true') + read(HERE / 'shaders' / 'wet_squares.glsl')
            out.append(('sky_wet_squares_ps', 'frag', squares))
            out.append(('sky_wet_squares_vs', 'vert', '#version 450\n' + block[0] + WET_SQUARES_VS))
            out.append(('sky_wet_levels_vs', 'vert', '#version 450\n' + block[0] + WET_LEVELS_VS))
            out.append(('sky_wet_levels_ps', 'frag', WET_LEVELS_PS))
            text = after_version(changed(name, text, LEAN_WET).replace(*LEAN_DROPS), switches(['WET_LEAN']))
            text = wet_columns(name, text, 'WET_LEAN')
        if name == 'ground_fog_jacobi_cs':  # four rounds in one, of our own
            head = changed(name, sources.parts['ground_fog.kHead'], [('layout(local_size_x = 8, local_size_y = 8) in;\n', '')])
            text = head + read(HERE / 'shaders' / 'ground_fog_pressure.glsl')
        if name == 'ground_fog_predict_cs':
            text = changed(name, text, SHARED_CORNERS)
        if name == 'ground_fog_correct_cs':  # the developer's view, which nobody asks for
            text = changed(name, text, [(UNSEEN_PICTURE, '')])
        if name == 'particles_sim_cs':
            text = changed(name, text, EMPTY_SLOT)
        if name in KIND_ASKS:
            text = by_kind(name, text)
        if name == 'sky_rain_map_cs':
            text = changed(name, text, NO_RAIN)
        if name == 'sky_cloud_light_cs':
            head = ''.join(sources.parts[p] for p in parts if p != 'sky.kCloudLightCS')
            out.append(('cloud_reach_cs', stage, head + read(HERE / 'shaders' / 'cloud_reach.glsl')))
            out.append(('cloud_reach_wide_cs', stage, '#version 450\n' + read(HERE / 'shaders' / 'cloud_reach_wide.glsl')))
            out.append(('cloud_tiles_cs', stage, head + read(HERE / 'shaders' / 'cloud_tiles.glsl')))
        if name in ['fluid_%s_cs' % p for p in NEIGHBOUR_PASSES]:
            found = sum(text.count(a) for a, _ in NEIGHBOUR_LISTS)
            if found != 1:
                fail(f'{name} reads its neighbours in {found} places')
            for a, b in NEIGHBOUR_LISTS:
                text = text.replace(a, b)
        if name == 'fluid_scan_cs':  # in three passes, of our own
            scan = read(HERE / 'shaders' / 'fluid_scan.glsl')
            for way in ('BLOCKS', 'SUMS', 'ADD'):
                head = ''.join(sources.parts[p] for p in ('version450', 'fluid.kCommon'))
                out.append((f'fluid_scan_{way.lower()}_cs', stage, f'{head}#define SCAN_{way} 1\n{scan}'))
            continue
        if name == 'sky_froxel_cs':
            out.append(('sky_froxel_lean_cs', stage, changed(name, text, LEAN_VOLUME)))
        if name == 'fluid_scatter_cs':
            text = changed(name, text, SORTED_BY_NUMBER)
        if name in ('fluid_predict_cs', 'fluid_grid_splat_cs'):
            head = without_buffers(sources.parts['version450'] + sources.parts['fluid.kCommon'])
            body = ''.join(sources.parts[p] for p in parts if p not in ('version450', 'fluid.kCommon'))
            if name == 'fluid_grid_splat_cs':
                out.append(('fluid_lean_grid_splat_cs', stage, head + changed(name, body, LEAN_AIR_GRID) + LEAN_AIR_GRID_MAIN))
            else:
                air = read(HERE / 'shaders' / 'fluid_lean.glsl')
                out.append(('fluid_lean_predict_cs', stage, head + '#define AIR_PREDICT 1\n' + air + changed(name, body, LEAN_AIR_PREDICT)))
                out += [(f'fluid_lean_{way}_cs', stage, f'{head}#define AIR_{word} 1\n{air}') for way, word in LEAN_AIR.items()]
        out.append((name, stage, text))
    return out + extra_programs(HERE / 'shaders') + extra_programs(HERE.parent / 'night' / 'shaders') \
        + extra_programs(HERE.parent / 'event' / 'shaders')


def extra_programs(folder):
    """Programs of our own, a file each: <name>.<stage>.glsl. A line '//@include <file>' stands for that file."""
    def text(path):
        return re.sub(r'^//@include (\S+)\n', lambda m: read(folder / m.group(1)), read(path), flags=re.M)
    return [(p.name.split('.')[0], p.name.split('.')[1], text(p)) for p in sorted(folder.glob('*.*.glsl'))]


def header_constants(path):
    """The constants of a header embed_glsl.cmake wrote, by namespace and name."""
    out = {}
    for m in re.finditer(r'\nnamespace (?:\w+::)*(\w+) \{\ninline constexpr char (\w+)\[\] =(.*?);\n\}  // namespace', read(path), re.S):
        out[m.group(1) + '.' + m.group(2)] = ''.join(re.findall(r'\nR"ws\((.*?)\)ws"', m.group(3), re.S))
    return out


def check(sources, third_party):
    folder = third_party.parent / 'out' / 'build' / 'bf-dev' / 'third_party' / 'native-x-renderer' / 'weathersphere_glsl'
    count = 0
    for name in ('weathersphere_glsl.h', 'community_show_glsl.h'):
        for key, text in header_constants(folder / name).items():
            if sources.parts.get(key) != text:
                fail(f"{key} is not what the reference's build has in {name}")
            count += 1
    if count + 1 != len(sources.parts):
        fail(f"the reference's build has {count} constants, here are {len(sources.parts) - 1}")
    print(f"shaders.py: {count} constants, each the same as in the reference's build")


def glslang():
    sys.path.insert(0, str(ROOT / 'port' / 'renderer' / 'shaders'))
    import glslang_build
    return Path(glslang_build.validator())


CPP = '''// The shader programs of the sky, the weather and the night. Written by features/weather/shaders.py: do not edit.
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS), MIT or Apache 2.0. See NOTICE. Not to be committed.
#include "%(header)s"

namespace {
%(blobs)s
const bf::render::weather::ShaderCode kCode[] = {
%(rows)s
};
}  // namespace

namespace bf::render::weather {
std::span<const ShaderCode> %(function)s() { return kCode; }
}  // namespace bf::render::weather
'''


PICTURES_CPP = '''// WeatherSphere's pictures (its data folder, CC0 1.0 and in the public domain: see the NOTICE.md files there).
// Written by features/weather/shaders.py: do not edit.
#include "%(header)s"

%(blobs)s
namespace bf::render::weather {
static const PictureFile kPictures[] = {
%(rows)s
};
std::span<const PictureFile> weather_pictures() { return kPictures; }
}  // namespace bf::render::weather
'''


def names(out, folder, short):
    """How the made sources call the header and the files of a folder that they take in. Short: by the way from their own
    folder, and by the name inside of that folder, which the compiler finds by its -iquote (program_build.flags). A whole
    name would put the folder of the checkout into the sum of the source, and that stands in the program's debug file."""
    header = HERE / 'shader_code.h'
    if short:
        return Path(os.path.relpath(header, out)).as_posix(), lambda path: path.relative_to(folder).as_posix()
    return header.as_posix(), lambda path: path.resolve().as_posix()


def pictures(sphere, out, short):
    header, name_of = names(out, sphere / 'data', short)
    blobs, rows = [], []
    for picture in PICTURES:
        path = sphere / 'data' / (picture if '.' in picture else picture + '.png')
        if not path.exists():
            fail(f'no file {path}')
        name = path.stem
        made = hashlib.sha256(path.read_bytes()).hexdigest()[:16]
        blobs.append(f'extern "C" const uint8_t bf_picture_{name}[];\n'
                     f'BF_INCBIN(bf_picture_{name}, "{name_of(path)}", "{made}")')
        rows.append(f'    {{"{name}", bf_picture_{name}, {path.stat().st_size}}},')
    write_if_new(out / 'weather_pictures.cpp', PICTURES_CPP % {
        'header': header, 'blobs': '\n'.join(blobs), 'rows': '\n'.join(rows)})


def write_if_new(path, text):
    if not path.exists() or path.read_text(encoding='utf-8') != text:
        path.write_text(text, encoding='utf-8', newline='\n')


def build(validator, modules, out, function, jobs, short=False):
    out.mkdir(parents=True, exist_ok=True)
    header, name_of = names(out, out, short)
    known_path = out / 'made.json'
    known = json.loads(known_path.read_text()) if known_path.exists() else {}

    def one(module):
        name, stage, text = module
        want = hashlib.sha256((' '.join(FLAGS) + stage + text).encode('utf-8')).hexdigest()
        spv = out / f'{name}.spv'
        if known.get(name) == want and spv.exists():
            return name, want, None
        source = out / f'{name}.{stage}'
        source.write_text(text, encoding='utf-8', newline='\n')
        r = subprocess.run([str(validator)] + FLAGS + ['-o', str(spv), str(source)], capture_output=True, text=True)
        return name, want, (r.stdout + r.stderr) if r.returncode else ''

    made = 0
    with concurrent.futures.ThreadPoolExecutor(jobs) as pool:
        for name, want, error in pool.map(one, modules):
            if error:
                sys.stderr.write(error[-4000:])
                fail(f'{name} did not compile')
            made += error is not None
            known[name] = want
    known_path.write_text(json.dumps(known, indent=1))

    # The modules go in as they are, by the assembler's .incbin: a big array of numbers takes a compiler minutes.
    blobs, rows = [], []
    for name, stage, _ in modules:
        path = name_of(out / f'{name}.spv')
        size = (out / f'{name}.spv').stat().st_size
        blobs.append(f'extern "C" const uint32_t bf_spv_{name}[];\n'
                     f'BF_INCBIN(bf_spv_{name}, "{path}", "{known[name][:16]}")')
        rows.append(f'    {{"{name}", gfx::SHADER_TYPE_{STAGE[stage]}, bf_spv_{name}, {size}}},'.replace(
            'gfx::', 'bf::render::gfx::'))
    write_if_new(out / f'{function}.cpp', CPP % {
        'header': header, 'blobs': '\n'.join(blobs), 'rows': '\n'.join(rows),
        'function': function})
    total = sum((out / f'{n}.spv').stat().st_size for n, _, _ in modules)
    print(f'shaders.py: {len(modules)} programs ({made} compiled now), {total / 1048576:.1f} MiB of SPIR-V')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--out', type=Path, required=True)
    ap.add_argument('--third-party', type=Path)
    ap.add_argument('--glslang', type=Path)
    ap.add_argument('--check', action='store_true')
    ap.add_argument('--extra', type=Path, help='programs of a folder instead of the weather, for the tests')
    ap.add_argument('--jobs', type=int, default=4)
    ap.add_argument('--short-names', action='store_true', help='for a compiler that is told where the files lie (names)')
    args = ap.parse_args()
    sys.path.insert(0, str(ROOT / 'scripts'))
    import bflib  # noqa: E402
    main_root = Path(bflib.main_root())
    validator = args.glslang or glslang()
    if args.extra:
        build(validator, extra_programs(args.extra), args.out, 'extra_shaders', args.jobs)
        return 0
    third_party = args.third_party or main_root / 'local' / 'reborn-0814' / 'bf' / 'third_party'
    sources = Sources(third_party)
    if args.check:
        check(sources, third_party)
    build(validator, programs(sources), args.out, 'weather_shaders', args.jobs, args.short_names)
    pictures(sources.sphere, args.out, args.short_names)
    return 0


if __name__ == '__main__':
    sys.exit(main())
