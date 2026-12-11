// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/sky/lens_ps.glsl: BF1943 NativeXRenderer sky.cpp's kLensPS (with vulkan/sky/lens_ps.head.glsl, lib/sky/lens.glsl):
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.
// Lines "//@ext <name>" are extension points: the program's own pieces go there when it embeds the file
// (cmake/embed_glsl.cmake). With none given, a lone line is left out and a "//@ext <name> begin" ... "//@ext end"
// block keeps its lines, WeatherSphere's own (a piece for the point takes the whole block's place).

void main() {
  vec2 px = gl_FragCoord.xy;
  vec2 q = px / view.y;  // squares stay square
  float t = eye.w, amount = rain.z;
  // Few of them. The beads, which sit, keep out of the middle of the view; the drops that run down may cross it, but
  // nothing covers the sights themselves ("drops can occasionally streak down the screen ... we just don't want
  // droplets obscuring the crosshair", 14 Nov 2026).
  vec2 mid = (px - 0.5 * view.xy) / view.y;
  float clear = smoothstep(0.24, 0.46, length(mid * vec2(0.7, 1.0)));
  float sights = smoothstep(0.045, 0.1, length(mid));
//@ext sky.lens_ps.1 begin
  vec3 a = Beads(q, 13.0, t, amount, 3600.0), b = Beads(q + 3.7, 27.0, t * 1.3, amount, 4680.0), r = Runners(q, t, amount);
//@ext end
  // D195: in a vehicle (ssr.y) the drops are on its glass (the user, 18 Nov 2026: "For the planes, the camera droplet
  // effect should be on the first-person cockpit glass"): where what is seen is more than about 2 m off, not on the
  // cockpit's frame and instruments nearer than that (its glass writes no depth).
  if (ssr.y > 0.5) {
    vec2 c_uv = px / view.xy;
    float z = max(textureLod(worldDepthTex, c_uv * cloud.xy, 0.0).r, textureLod(viewDepthTex, c_uv * cloud.zw, 0.0).r);
    float on_glass = z > 1e-6 ? smoothstep(1.6, 2.6, 0.1 / z) : 1.0;
    clear *= on_glass, sights *= on_glass;
  }
  vec2 bend = (a.xy + b.xy * 0.5) * clear + r.xy * sights;
  float m_beads = clamp((a.z + b.z) * clear, 0.0, 1.0), m_runs = r.z * sights;
  float m = clamp(m_beads + m_runs, 0.0, 1.0);
  // A splash is not the rain's beads ("maybe we use a different shader for the splash effect?", then "A little more
  // subtle than that, with sparse blurred splotching maybe", 14 Nov 2026): a few soft patches of water on the lens,
  // the picture blurred and wavering a little inside each, sliding slowly down; they fade as it dries (view.w).
  float blot = 0.0;
  if (view.w > 0.0) {
#ifndef OLD_RAIN_HASH
    // (D303: the slide wrapped every 50 cells, the noise's lattice repeating up and down with it (115 for the finer:
    // 50 x 2.3), so the blots slide on without a jump and the hash's input stays small; it grew to 330 with the lens's
    // hour-long clock.)
    // (D305: 150 cells an hour, not 144: whole 50s, so the clock's wrap at the hour moves the blots by whole turns of the
    // lattice and they go on; they jumped then. NXR_SKY_DEFINES=OLD_PRECIP_FALL: 0.04.)
#ifndef OLD_PRECIP_FALL
    vec2 bq = q * 2.6 + vec2(3.1, -mod(t * (150.0 / 3600.0), 50.0));
#else
    vec2 bq = q * 2.6 + vec2(3.1, -mod(t * 0.04, 50.0));
#endif
    blot = smoothstep(0.6, 0.82, VNoiseWrapY(bq, 50.0) * 0.7 + VNoiseWrapY(bq * 2.3 + 5.7, 115.0) * 0.3) * view.w * mix(0.3, 1.0, sights);
#else
    vec2 bq = q * 2.6 + vec2(3.1, -t * 0.04);
    blot = smoothstep(0.6, 0.82, vnoise(bq) * 0.7 + vnoise(bq * 2.3 + 5.7) * 0.3) * view.w * mix(0.3, 1.0, sights);
#endif
    bend += (vec2(vnoise(q * 14.0 + 1.7), vnoise(q * 14.0 + 9.2)) - 0.5) * 0.25 * blot;
  }
  // D189, D193: a strong storm's shake: the picture moved by drift.zw (of the view's height) and turned a little about
  // its middle by drift.y (the crosshair's aim stays where it is; the drops on the lens do not move). D251: at its own
  // size (it was drawn larger by the shake's strength to keep its corners filled, so it zoomed in and out with the
  // wind's gusts and a strike's shove: "like lens distortion is being turned on and off"); the few pixels at the edge
  // the shake uncovers are the picture's own, mirrored.
  vec2 from = px;
  if (drift.x > 0.0) {
    vec2 c = 0.5 * view.xy, d = px - c;
    float ca = cos(drift.y), sa = sin(drift.y);
    from = c + vec2(ca * d.x - sa * d.y, sa * d.x + ca * d.y) + drift.zw * view.y;
    from = view.xy - abs(view.xy - abs(from));  // mirrored at the edges
  }
  vec2 at = clamp(from + bend * 0.035 * view.y, vec2(0.5), view.xy - 0.5);
  vec3 seen = texelFetch(sceneTex, ivec2(at), 0).rgb;
  if (blot > 0.01) {  // the patch's blur: eight places around, further out the more water
    float reach = 0.007 * view.y * blot;
    vec3 sum = seen;
    for (int n = 0; n < 8; ++n) {
      float ang = 0.785398 * float(n);
      vec2 p = clamp(at + vec2(cos(ang), sin(ang)) * reach * (n % 2 == 0 ? 1.0 : 0.55), vec2(0.5), view.xy - 0.5);
      sum += texelFetch(sceneTex, ivec2(p), 0).rgb;
    }
    seen = mix(seen, sum / 9.0, min(blot * 1.5, 1.0)) * (1.0 + 0.03 * blot);
  }
  // A drop on the lens ("more transparent, blurred, and reflective too", 14 Nov 2026): clear water, so the picture
  // shows through it only a little darker at the rim; out of focus, so what shows is blurred; and it catches the
  // light: a glint on its upper side and a soft brightening there from what is around it.
  float glint = clamp(bend.y, 0.0, 1.0) * m;
  float rim = 4.0 * m_beads * (1.0 - m_beads) + 0.25 * 4.0 * m_runs * (1.0 - m_runs);  // the runs' wet trail hardly darkens
  if (m > 0.01) {
    float reach = 0.0045 * view.y * m;
    vec3 sum = seen;
    for (int n = 0; n < 8; ++n) {
      float ang = 0.785398 * float(n);
      vec2 p = clamp(at + vec2(cos(ang), sin(ang)) * reach * (n % 2 == 0 ? 1.0 : 0.55), vec2(0.5), view.xy - 0.5);
      sum += texelFetch(sceneTex, ivec2(p), 0).rgb;
    }
    vec3 soft = sum / 9.0;
    seen = mix(seen, soft, min(m * 1.4, 1.0));
    seen += soft * 0.22 * glint + vec3(dot(soft, vec3(0.333))) * 0.3 * glint * glint;
  }
  // D191: the window glass's reflection of the renderer's own (the user, 17 Nov 2026: "use our own SSR on them"): where
  // a pane is nearer than the world's opaque depth and nothing nearer covers it (the weapon), its place from its depth
  // and its facing from its neighbours'; the reflected ray marched through the world's depth as the sea's (D190), else
  // the sky drawn that way, else the sky's palette. Fresnel from 4%, the most it takes 85%. (cloud: the depths'
  // shares of their textures here; ssr.z the exposure.)
  {
    vec2 g_uv = from / view.xy;
    float gz = ssr.x > 0.5 ? textureLod(glassTex, g_uv, 0.0).r : 0.0;
    vec2 gndc = g_uv * to_ndc.xy + to_ndc.zw;
    vec3 gray = vec3(dot(inv0.xyz, vec3(gndc, 1.0)), dot(inv1.xyz, vec3(gndc, 1.0)), dot(inv2.xyz, vec3(gndc, 1.0)));
    vec3 GP = eye_world.xyz + gray * (fog_b.x / max(gz, 1e-7));
    vec3 GN = cross(dFdx(GP), dFdy(GP));
    if (ssr.w > 0.5 && gz >= 0.999) seen = vec3(1.0, 1.0, 0.0);  // NXR_GLASS_DEBUG=2: the panes' coverage in yellow
    if (ssr.w > 2.5 && all(lessThan(px, vec2(24.0)))) seen = vec3(1.0, 0.0, 1.0);  // =3: a corner mark, the pass ran
    if (gz > 0.0) {
      float wz = textureLod(worldDepthTex, g_uv * cloud.xy, 0.0).r;
      float vz = textureLod(viewDepthTex, g_uv * cloud.zw, 0.0).r;
      float nl = length(GN);
      if (ssr.w > 2.5) {  // NXR_GLASS_DEBUG=3: why a pane fails (red: behind the world's depth, blue: covered at the
                          // view's end, green: no facing; white: passes), brighter the further off
        vec3 why = vec3(gz < wz * 0.9995 ? 0.3 + 0.7 * clamp((wz - gz) / max(wz, 1e-9) * 20.0, 0.0, 1.0) : 0.0,
                        nl <= 1e-8 ? 1.0 : 0.0,
                        vz > gz * 1.002 ? 0.3 + 0.7 * clamp((vz - gz) / max(gz, 1e-9) * 20.0, 0.0, 1.0) : 0.0);
        seen = dot(why, vec3(1.0)) > 0.0 ? why : vec3(1.0);
      } else if (gz >= wz * 0.9995 && vz <= gz * 1.002 && nl > 1e-8) {
        vec3 rd = normalize(gray);
        vec3 N = GN / nl;
        if (dot(N, rd) > 0.0) N = -N;
        vec3 R = normalize(reflect(rd, N));
        float cosv = clamp(dot(-rd, N), 0.0, 1.0);
        float F = min(0.04 + 0.96 * pow(1.0 - cosv, 5.0), 0.85);
        mat3 to_clip = inverse(transpose(mat3(inv0.xyz, inv1.xyz, inv2.xyz)));
        vec3 found = vec3(0.0);
        float got = 0.0;
        float wdist = fog_b.x / gz;
        vec3 X = GP + R * 0.05;
        float step_len = 0.25 + wdist * 0.004;
        for (int i = 0; i < 36; ++i) {
          X += R * step_len;
          step_len *= 1.14;
          vec3 c = to_clip * (X - eye_world.xyz);
          if (c.z <= 0.05) break;
          vec2 uv = (c.xy / c.z - to_ndc.zw) / to_ndc.xy;
          if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) break;
          float dq = textureLod(worldDepthTex, uv * cloud.xy, 0.0).r;
          if (dq <= 1e-6) continue;
          float wq = fog_b.x / dq;
          if (c.z > wq && c.z - wq < max(0.8, step_len * 1.5) && wq > c.z * 0.85) {
            vec2 edge = min(uv, 1.0 - uv);
            got = smoothstep(0.0, 0.08, min(edge.x, edge.y));
            found = textureLod(reflectTex, uv, 0.0).rgb;
            break;
          }
        }
        vec3 sky_way = mix(horizon_color.rgb, zenith_color.rgb, sqrt(clamp(R.y, 0.0, 1.0))) * ssr.z;
        vec3 cd = to_clip * R;
        if (cd.z > 1e-4) {
          vec2 uv = (cd.xy / cd.z - to_ndc.zw) / to_ndc.xy;
          if (all(greaterThanEqual(uv, vec2(0.0))) && all(lessThanEqual(uv, vec2(1.0))) &&
              textureLod(worldDepthTex, uv * cloud.xy, 0.0).r <= 1e-6) {
            sky_way = textureLod(reflectTex, uv, 0.0).rgb;
          }
        }
        seen = mix(seen, mix(sky_way, found, got), F);
        if (ssr.w > 0.5) seen = mix(seen, vec3(1.0, 0.0, 1.0), 0.6);  // NXR_GLASS_DEBUG=1: the panes in magenta
      } else if (ssr.w > 0.5) {
        seen = mix(seen, vec3(0.0, 1.0, 1.0), 0.4);  // hidden panes in cyan
      }
    }
  }
  // D189: the storm's edges: blurred more toward the corners, and a little darker. D194 (the user, 18 Nov 2026: "I
  // didn't see the edge vignette blur"): its own strength (misc.w: in a vehicle too), from nearer the middle, out to
  // 1.6% of the view's height, two rings of eight places around, and 15% darker at the most.
  if (misc.w > 0.0) {
    float e = smoothstep(0.25, 0.75, length(mid * vec2(0.62, 1.0))) * misc.w;
    if (e > 0.01) {
      float reach = 0.016 * view.y * e;
      vec3 sum = seen;
      for (int n = 0; n < 16; ++n) {
        float ang = 0.392699 * float(n) + 0.3;
        vec2 p = clamp(at + vec2(cos(ang), sin(ang)) * reach * (n % 2 == 0 ? 1.0 : 0.45), vec2(0.5), view.xy - 0.5);
        sum += texelFetch(sceneTex, ivec2(p), 0).rgb;
      }
      seen = mix(seen, sum / 17.0, min(e * 1.4, 1.0)) * (1.0 - 0.15 * e);
    }
  }
  out_color = vec4(seen * (1.0 + 0.03 * m - 0.12 * rim), 1.0);
}
