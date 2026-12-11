// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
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
  if (abs(relief.r - 0.5) < 0.12 && abs(relief.g - 0.5) < 0.12 && relief.b > 0.7) {
    if (rain.w > 0.5) {  // the hands': no drops ("just keep them looking wet with the shine", 14 Nov 2026)
      out_color = c;
      return;
    }
    float n_count = rain.z, n_scale = view.x / 1024.0 * (rain.x > 0.5 ? 0.23 : clamp(view.y / view.x, 0.4, 1.0));  // (D217)
    vec4 na = Bead(px, 30.0 * n_scale, n_count, 30.0), nb = Bead(px + 7.0 * n_scale, 15.0 * n_scale, n_count, 15.0);
    vec4 nrun = Run(px, 30.0 * n_scale, n_count, eye.w);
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
  if (rain.w > 0.5 && relief.r - relief.b < 0.035) {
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
  float glint = smoothstep(0.34, 0.05, length(n + vec2(0.4, 0.4))) * m;
  float sky = smoothstep(0.25, -0.7, n.y + n.x * 0.5) * m;
  float gathered = smoothstep(0.8, 0.2, length(n - vec2(0.32, 0.32))) * m;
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
