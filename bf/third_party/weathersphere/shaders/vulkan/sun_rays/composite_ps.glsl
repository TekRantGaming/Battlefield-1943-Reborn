// SPDX-License-Identifier: LicenseRef-WeatherSphere
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.
// vulkan/sun_rays/composite_ps.glsl: BF1943 NativeXRenderer sun_rays.cpp's kCompositePS:
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.


layout(set = 0, binding = 1) uniform sampler2D raysTex;
layout(set = 0, binding = 2) uniform sampler2D depthTex;
layout(set = 0, binding = 3) uniform sampler2D worldTex;
layout(location = 0) out vec4 out_color;
void main() {
  const vec2 v = gl_FragCoord.xy / view.xy;
  vec3 rays = textureLod(raysTex, v, 0.0).rgb;
  if (color_uv.w > 1.5) {  // the rays alone
    out_color = vec4(rays * sun.z, 1.0);
    return;
  }
  if (color_uv.w > 0.5) {  // the mask's sum, as smeared
    out_color = vec4(rays, 1.0);
    return;
  }
  // D282: the lens's flare (the user, 30 Nov 2026: "Aerial perspective, sun lens flare and dithering"; three-geospatial
  // has one among its effects, made from the picture's bright parts: here only the sun throws it). How much of the
  // sun shows: the mask at the sun (five places within its disc) against the sky a little way off it (the brightest
  // of four): the bare disc is several times the sky round it, a cloud before it no brighter than its neighbours, a
  // palm or the weapon nothing. Then, on the line from the sun through the middle of the view: a soft veil round the
  // sun, a faint ring, and five ghosts of the lens's iris, each its own size and tint. Faint: a tenth of the sky's
  // light at its strongest part.
  vec3 lens = vec3(0.0);
  if (flare.x > 0.0 && all(greaterThan(sun.xy, vec2(-0.05))) && all(lessThan(sun.xy, vec2(1.05)))) {
    const vec2 asp = vec2(sun.w, 1.0);
    vec3 at_sun = textureLod(raysTex, clamp(sun.xy, 0.0, 1.0), 0.0).rgb;
    float around = 0.0;
    for (int i = 0; i < 4; ++i) {
      const vec2 o = vec2((i & 1) == 0 ? -1.0 : 1.0, (i & 2) == 0 ? -1.0 : 1.0);
      at_sun += textureLod(raysTex, clamp(sun.xy + o * 0.008 / asp, 0.0, 1.0), 0.0).rgb;
      around = max(around, dot(textureLod(raysTex, clamp(sun.xy + o * 0.09 / asp, 0.0, 1.0), 0.0).rgb, vec3(0.299, 0.587, 0.114)));
    }
    at_sun *= 0.2;
    const float lum = dot(at_sun, vec3(0.299, 0.587, 0.114));
    // (Inside the view by its last twentieth: the flare fades as the sun leaves it.)
    const vec2 in_view = smoothstep(vec2(-0.05), vec2(0.03), min(sun.xy, 1.0 - sun.xy));
    const float shows = smoothstep(1.6, 3.2, lum / max(around, lum * 0.05 + 1e-6)) * in_view.x * in_view.y;
    if (shows > 0.0) {
      const vec2 p = (v - 0.5) * asp, s = (sun.xy - 0.5) * asp;
      const float r = length(p - s);
      float veil = 0.026 / (1.0 + r * r * 28.0) + 0.011 * exp(-r * r * 9.0);  // (0.045 and 0.02 washed the sky round the sun out: run cl_t_flare)
#ifndef OLD_FLARE_EDGES
      const float ring = 0.012 * (1.0 - smoothstep(0.0, 0.05, abs(r - 0.34))) * smoothstep(0.0, 0.25, length(s));
#else
      const float ring = 0.012 * smoothstep(0.05, 0.0, abs(r - 0.34)) * smoothstep(0.0, 0.25, length(s));
#endif
      vec3 ghosts = vec3(0.0);
      const float where_[5] = float[5](-0.38, -0.72, -1.08, 0.46, -1.55);
      const float size_[5] = float[5](0.035, 0.07, 0.11, 0.022, 0.19);
      const vec3 tint_[5] = vec3[5](vec3(0.55, 0.8, 1.0), vec3(1.0, 0.75, 0.45), vec3(0.6, 1.0, 0.7), vec3(1.0, 0.9, 0.7), vec3(0.75, 0.6, 1.0));
      for (int i = 0; i < 5; ++i) {
        const float d = length(p - s * where_[i]) / size_[i];
        // (A filled disc with a brighter rim, soft at its edge.)
#ifndef OLD_FLARE_EDGES
        ghosts += tint_[i] * ((1.0 - smoothstep(0.82, 1.0, d)) * (0.35 + 0.65 * d * d)) * (i == 4 ? 0.012 : 0.03);
#else
        ghosts += tint_[i] * (smoothstep(1.0, 0.82, d) * (0.35 + 0.65 * d * d)) * (i == 4 ? 0.012 : 0.03);
#endif
      }
      ghosts *= smoothstep(0.02, 0.2, length(s));  // none with the sun in the middle: they would all lie on it
      lens = (vec3(veil + ring) + ghosts) * (at_sun / max(lum, 1e-6)) * min(lum, around * 8.0 + 1e-6) * shows * flare.x;
    }
  }
  if (sun.z <= 0.0) {  // the flare alone
    out_color = vec4(lens * tint.rgb, 1.0);
    return;
  }
  const float metres = 0.1 / max(DepthAt(depthTex, worldTex, v), 1e-6);
  const float air = mix(tint.w, 1.0, smoothstep(1.5, 80.0, metres));
  // The moon's face is kept: a quarter of the rays over its disc, whole from a little outside it.
  const float off = length((v - sun.xy) * vec2(sun.w, 1.0));
  const float face = mask.y > 0.0 ? mix(0.25, 1.0, smoothstep(mask.y * 0.7, mask.y * 2.0, off)) : 1.0;
  out_color = vec4((rays * (sun.z * air * face) + lens) * tint.rgb, 1.0);
}
