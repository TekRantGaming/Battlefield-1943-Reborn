// SPDX-License-Identifier: LicenseRef-WeatherSphere
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.
// vulkan/sky/wet_ps.glsl: BF1943 NativeXRenderer sky.cpp's kWetPS (with vulkan/sky/wet_ps.head.glsl, lib/sky/wet.glsl):
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.
// Lines "//@ext <name>" are extension points: the program's own pieces go there when it embeds the file
// (cmake/embed_glsl.cmake). With none given, a lone line is left out and a "//@ext <name> begin" ... "//@ext end"
// block keeps its lines, WeatherSphere's own (a piece for the point takes the whole block's place).

void main() {
  vec2 px = gl_FragCoord.xy;
  vec4 c = textureLod(srcTex, px / view.xy, 0.0);
  if (view.w > 1.5) {  // the developer's check 98: the texture's colour on the whole (its smallest level)
    out_color = vec4(textureLod(srcTex, vec2(0.5), 16.0).rgb, c.a);
    return;
  }
  if (view.w > 0.5) {
    float check = mod(floor(px.x / (view.x / 16.0)) + floor(px.y / (view.y / 16.0)), 2.0);
    out_color = vec4(mix(vec3(1.0, 0.0, 1.0), vec3(0.0, 1.0, 0.0), check), c.a);
    return;
  }
  // Not a texture that is no colour at all: the hands' large texture is their surface's relief (its colour on the
  // whole is grey or bluish, not a surface's colour; drawn flat it left the hands as they were, and drops in it showed as dark
  // dents: runs mrg5 and avg1). It is left as it is; the hands still shine when wet.
  vec3 relief = textureLod(srcTex, vec2(0.5), 16.0).rgb;
  // A normal map (its colour on the whole is the blue of one: the weapon's own, found so and not by its number,
  // which differs between the game's ways of drawing a weapon; run slot1) gets the drops as relief ("Can we make the
  // water droplets on the gun a bump map too so they protrude in 3D?", 14 Nov 2026): under each drop, in the same
  // place as in the colour texture, the surface's normal leans outward from the drop's middle, as a dome's does.
  // D470 (misc.x 1): the weather on the surface in the mesh's own space (wet.glsl's SurfaceWeather layers): the walls'
  // beads and runs (D453, D436), the runs down the world's way down across the mesh, the hands wet only; the copy shown
  // by view.z as before. (The owner: "For the wall wetness shader, should we have that replace our weapon wetness
  // shader too for both better quality and continuity?")
  // D477 (misc.x 3): D217's beads and runs below, in metres and down the world's way down where the bake knows the texel.
  bool metric_on = misc.x > 2.5;
  WetMetric wm = metric_on ? WetMetricAt(px) : WetMetric(false, vec2(0.0), vec2(0.0));
  // D482 (eye_world.w 1; the owner: "Let's keep the beads off the steering wheel though", then of the first fix, which
  // cleared what lay within 1.1 m of the eye: "the beads are still on the jeep's steering wheel, but now missing from
  // the body/hood of the vehicle"): the vehicle's controls, as its bake marks them by the model's parts (the facing's w
  // 2: a steering wheel, a stick, a dashboard and gauges, a cockpit's inside), get no beads or runs, only the wet's
  // darkening. Never by the eye's distance.
  bool controls = false;
  if (eye_world.w > 0.5 && misc.y > 0.5 && misc.z < 0.5) controls = textureLod(meshB, px / view.xy, 0.0).w > 1.5;
  if (misc.x > 0.5 && !metric_on) {
    bool normal_map = abs(relief.r - 0.5) < 0.12 && abs(relief.g - 0.5) < 0.12 && relief.b > 0.7;
    MeshPlace mp = MeshPlaceAt(px);
    SurfaceWeather sw = SurfaceWeatherNow();
    if (misc.w > 0.5) {  // (a developer's check, NXR_WET_BAKE_SHOW: the mesh's facing, red where it is not known)
      out_color = vec4(mp.framed > 0.5 ? (misc.w > 1.5 ? fract(mp.p * 10.0) : mp.n * 0.5 + 0.5) : vec3(1.0, 0.0, 0.0), c.a);
      return;
    }
    float beads = misc.z > 0.5 ? 0.75 : 1.0;  // (a little fewer on the weapon than on a wall or a vehicle)
    if (normal_map) {
      out_color = vec4(rain.w > 0.5 && rain.w < 1.5 ? c.rgb : WetLayerRelief(c.rgb, mp, sw, beads), c.a);
      return;
    }
    if ((view.x < 1000.0 && rain.x < 0.5) || rain.x > 1.5 || (rain.w > 0.5 && rain.w < 1.5 && relief.r - relief.b < 0.035)) {
      out_color = c;
      return;
    }
    // (No beads on skin: the hands' textures (rain.w 1), or what is warm in colour, as D217.)
    float warm = smoothstep(1.1, 1.28, c.r / max(c.g, 1e-3)) * smoothstep(1.02, 1.14, c.g / max(c.b, 1e-3));
    bool skin = rain.w > 0.5 && rain.w < 1.5;
    vec3 wet_c = WetLayer(px, c.rgb, mp, sw, beads * (1.0 - warm), skin, warm);  // (D473: wood darker only)
    out_color = vec4(mix(c.rgb, wet_c, view.z), c.a);
    return;
  }
  if (abs(relief.r - 0.5) < 0.12 && abs(relief.g - 0.5) < 0.12 && relief.b > 0.7) {
    if (rain.w > 0.5) {  // the hands': no drops ("just keep them looking wet with the shine", 14 Nov 2026)
      out_color = c;
      return;
    }
    float n_count = rain.z, n_scale = view.x / 1024.0 * (rain.x > 0.5 ? 0.23 : clamp(view.y / view.x, 0.4, 1.0));  // (D217)
    vec4 na = Bead(px, 30.0 * n_scale, n_count, 30.0), nb = Bead(px + 7.0 * n_scale, 15.0 * n_scale, n_count, 15.0);
    vec4 nrun = Run(px, 30.0 * n_scale, n_count, eye.w);
    if (wm.ok) {  // (D477: the same in metres; as the colour's, so the relief lies under the drops it shows)
      vec2 q = px * wm.m;
      na = BeadMetric(q, kBeadCellM, n_count, 30.0), nb = BeadMetric(q + 0.23 * kBeadCellM, 0.5 * kBeadCellM, n_count, 15.0);
      nrun = dot(wm.down, wm.down) > 0.5 ? RunMetric(vec2(dot(q, vec2(-wm.down.y, wm.down.x)), dot(q, wm.down)), kBeadCellM, n_count, eye.w, rain.y)
                                         : vec4(0.0);
    } else if (metric_on && misc.y > 0.5) {
      na = vec4(0.0), nb = vec4(0.0), nrun = vec4(0.0);  // (a seam or a texel the bake missed: none, not UV-sized ones)
    }
    if (controls) na = vec4(0.0), nb = vec4(0.0), nrun = vec4(0.0);  // (D482)
    vec4 at = na.z >= nb.z ? na : nb;
    if (nrun.z > at.z) at = vec4(nrun.xy, nrun.z, 0.0);
    vec3 normal = c.rgb * 2.0 - 1.0;
    normal.xy += at.xy * at.z * 1.5 * view.z;
    out_color = vec4(normalize(normal) * 0.5 + 0.5, c.a);
    return;
  }
  // The colour's drops only in the weapon's large colour texture (the smaller ones are other things); a vehicle's
  // texture that is not its colour and no normal map is left as it is (D217).
  if ((view.x < 1000.0 && rain.x < 0.5) || rain.x > 1.5) {
    out_color = c;
    return;
  }
  // (Nor bluish only: grey on the whole too, run mrg7. A weapon's own colours are warm: its red over its blue.)
  // (Only asked of the hands' textures now, which are told by their material: asked of a weapon's too, a weapon of
  // cool grey steel, the Type 100, got no drops at all: run kitJ.)
  // (D458, rain.w 2: the first person weapon wet without beads (the owner: "I think the wrong wetness shader is being
  // used on the camera screen. That's the wetness shader that should be on walls and such"): its even field of round
  // beads read as a dotted, hammered finish. Darker and shining as the hands, its own colours kept.)
  if (rain.w > 0.5 && rain.w < 1.5 && relief.r - relief.b < 0.035) {
    out_color = c;
    return;
  }
  float count = rain.z, show = view.z;
  // D217: on a vehicle's copy (twice its texture's size, its texture over several metres) the cells a quarter as
  // large: drops of about 5 to 14 mm.
  float scale = view.x / 1024.0 * (rain.x > 0.5 ? 0.23 : 1.0);
  // A long weapon's texture (twice as wide as tall: the bazooka's, 1024 x 512) is spread over a longer model: its
  // cells smaller by the texture's height over its width, so its drops come as small and as many as the Thompson's
  // (the user, 19 Nov 2026: "The droplets on the thompson are dens enough, but not on things like the Bazooka").
  if (rain.x < 0.5) scale *= clamp(view.y / view.x, 0.4, 1.0);
  vec4 a = Bead(px, 30.0 * scale, count, 30.0), b = Bead(px + 7.0 * scale, 15.0 * scale, count, 15.0);
  vec4 run = Run(px, 30.0 * scale, count, eye.w);  // (D217: columns 30 wide, 44 before: more runs)
  if (wm.ok) {
    // D477: a cell of 1.4 cm (and 0.7) on every part of every model; the runs' columns across the world's way down
    // there, faster and more of them as it rains harder; the bend under a drop a quarter of its cell, in texels.
    vec2 q = px * wm.m;
    a = BeadMetric(q, kBeadCellM, count, 30.0), b = BeadMetric(q + 0.23 * kBeadCellM, 0.5 * kBeadCellM, count, 15.0);
    run = dot(wm.down, wm.down) > 0.5 ? RunMetric(vec2(dot(q, vec2(-wm.down.y, wm.down.x)), dot(q, wm.down)), kBeadCellM, count, eye.w, rain.y)
                                      : vec4(0.0);
    scale = kBeadCellM / (30.0 * max(0.5 * (wm.m.x + wm.m.y), 1e-6));
  } else if (metric_on && misc.y > 0.5) {
    a = vec4(0.0), b = vec4(0.0), run = vec4(0.0);  // (a seam or a texel the bake missed: only wet)
  }
  if (controls) a = vec4(0.0), b = vec4(0.0), run = vec4(0.0);  // (D482: the vehicle's controls near the eye: only wet)
  vec4 drop_at = a.z >= b.z ? a : b;
  if (run.z > drop_at.z) drop_at = vec4(run.xy, run.z, 0.0);
  vec2 n = drop_at.xy;
  float m = drop_at.z, shadow = max(a.w, b.w), trail = run.w;
  // No drops on skin ("Should we remove droplets on the hands? they still look like black dots instead of transparent
  // water beads that streak towards the ground", 14 Nov 2026): the hands' texture (rain.w: told by the shaders it is
  // drawn with; by its colour on the whole the weapon's wood and worn metal passed for skin, run mrg1) only gets wet,
  // darker and shining.
  if (rain.w > 0.5) m = 0.0, shadow = 0.0, trail = 0.0;
  // And none where the surface itself is warm in colour (red well over green, green over blue: skin, and wood too):
  // in a hosted match the hands are drawn in other ways and are not told from the weapon (runs mrg3 and mrg4).
  float warm = smoothstep(1.1, 1.28, c.r / max(c.g, 1e-3)) * smoothstep(1.02, 1.14, c.g / max(c.b, 1e-3));
  m *= 1.0 - warm, shadow *= 1.0 - warm, trail *= 1.0 - warm;
  // D315: darker by OpenPBR's coat darkening, the film of water a coat on the surface (lib/sky/wet_darkening.glsl):
  // by the surface's own colour, per channel (a dark or a strongly coloured surface loses more of its weaker
  // channels, so it deepens in colour). It was 22% darker everywhere; a mid grey paint now loses about as much.
#ifdef OLD_WET_DARK
  vec3 darker = vec3(1.0 - 0.22 * min(count * 2.0, 1.0));
#else
  vec3 darker = WetKeepEncoded(c.rgb, min(count * 2.0, 1.0));
#endif
  // A drop as glass ("Make the droplets and the wetness almost glass-like", 14 Nov 2026): clear, so what is under it
  // shows drawn in and turned over, hardly darkened; the light gathers in a bright crescent on the far side; a sharp
  // glint and a soft reflection of the sky on the near side; a thin bright line along the near edge and only a
  // faint dark one along the far; a little shadow beside it.
  vec3 through = textureLod(srcTex, (px - n * m * 8.0 * scale) / view.xy, 0.0).rgb * mix(darker, vec3(1.0), 0.5);
  float toward = clamp(-(n.x + n.y) * 0.7, 0.0, 1.0);
#ifndef OLD_WET_DROP_EDGES
  float glint = (1.0 - smoothstep(0.05, 0.34, length(n + vec2(0.4, 0.4)))) * m;
  float sky = (1.0 - smoothstep(-0.7, 0.25, n.y + n.x * 0.5)) * m;
  float gathered = (1.0 - smoothstep(0.2, 0.8, length(n - vec2(0.32, 0.32)))) * m;
#else
  float glint = smoothstep(0.34, 0.05, length(n + vec2(0.4, 0.4))) * m;
  float sky = smoothstep(0.25, -0.7, n.y + n.x * 0.5) * m;
  float gathered = smoothstep(0.8, 0.2, length(n - vec2(0.32, 0.32))) * m;
#endif
  float rim = 4.0 * m * (1.0 - m);
  vec3 drop = through * (1.0 + 0.45 * gathered - 0.14 * rim * (1.0 - toward)) + vec3(0.55, 0.62, 0.72) * 0.25 * sky +
              vec3(0.8) * rim * toward * 0.35 + vec3(1.0) * glint;
  // The wet surface: darker, and where water has run a slightly brighter, clearer line.
  vec3 surface = c.rgb * darker * (1.0 - 0.18 * shadow);
  surface = mix(surface, c.rgb * mix(darker, vec3(1.0), 0.35) + vec3(0.06), trail * 0.7);
  vec3 wet = mix(surface, drop, m);
//@ext sky.wet_ps.1 begin
  out_color = vec4(mix(c.rgb, wet, show), c.a);
//@ext end
}
