// SPDX-License-Identifier: LicenseRef-WeatherSphere
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.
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
  // D451 (precip_b.y 1): the drops and runs from the CC0 lens textures (AtmosphereKit's rain_drops_screen's measured
  // settings): the drops' texture once a screen height; each drop shows while its own phase (alpha) against the drops'
  // clock (the lens's, 0.3 a second) lies within the lens's wetness, so drops form one by one and dry the same way;
  // bent 0.3 at the middle and 5 at the edges (times 0.0015 of the view's height). The runs' texture scrolls down
  // 0.05 of the view's height a second, as many as the lens is wet (and splashed). The middle stays clear as before.
  // How many drops by how much the lens has faced the rain (precip_b.w), the runs by its facing level (precip_c.y).
  // (D455: precip_b.y's 2 the frost as a layer, so the drops' 1 is its parity.)
  // (D458: precip_b.y's 4 the drops sparse and larger.)
  bool lens_tex = mod(precip_b.y, 2.0) > 0.5, frost_layer = mod(floor(precip_b.y / 2.0), 2.0) > 0.5;
  bool lens_sparse = mod(floor(precip_b.y / 4.0), 2.0) > 0.5;
  bool frost_spec = mod(floor(precip_b.y / 16.0), 2.0) > 0.5;  // D464
  // D505 (precip_b.y's 32, and 64 its bend): AtmosphereKit's measured screen frost as drawn, in place of D455's layer.
  bool frost_measured = mod(floor(precip_b.y / 32.0), 2.0) > 0.5, frost_bend = mod(floor(precip_b.y / 64.0), 2.0) > 0.5;
  if (lens_tex) {
    float wet = clamp(view.z * rain.z, 0.0, 1.0) * precip_b.w;  // (precip_b.w: how much the lens faces the rain)
    // D458 (the owner: "I think the wrong wetness shader is being used on the camera screen. That's the wetness shader
    // that should be on walls and such"): the drops' texture at its full count, once a view's height, laid an even
    // field of small round beads over the whole view. Now a few larger drops: the texture at half the scale (a tile
    // two views high, its drops twice as large), turned off the frame's axes, and at most a fifth of its drops at once
    // (each drop's phase within a fifth of the wetness), so they are sparse and come and go one by one.
    vec2 qd = q;
    if (lens_sparse) {
      qd = mat2(0.866, -0.5, 0.5, 0.866) * q * 0.5 + vec2(0.31, 0.17);
      wet *= 0.2;
    }
    vec4 d = texture(lensDropTex, qd);
    float life = fract(d.a - 0.3 * t);
#ifndef OLD_LENS_DRY_EDGE
    float shown = wet >= 0.01 ? smoothstep(0.0, 0.04, life) * (1.0 - smoothstep(0.9 * wet, wet, life)) : 0.0;
#else
    float shown = smoothstep(0.0, 0.04, life) * (1.0 - smoothstep(0.9 * wet, wet, life)) * step(0.01, wet);
#endif
    if (lens_sparse) {
      // D461 (the owner: "I think maybe it's too busy mainly because of the speed it's changing. The drips are warping
      // around like they are rain drop impacts"): each drop's turn was 3.3 s, a fifth of it shown: drops popped in and
      // out every half second. Now a turn of 24 s: a drop lands (0.15 s), sits still, its bend fixed inside it, for
      // 2 to 5 s by the wetness, and dries over its last 1.5 s; none within the middle (the crosshair's) fifth.
      float hold = mix(2.0, 5.0, clamp(wet * 5.0, 0.0, 1.0)) / 24.0;
      life = fract(d.a - t / 24.0);
      shown = smoothstep(0.0, 0.006, life) * (1.0 - smoothstep(max(hold - 1.5 / 24.0, 0.0), hold, life)) *
              step(0.002, wet) * smoothstep(0.12, 0.3, length(mid * vec2(0.62, 1.0)));
    }
    float edge = smoothstep(0.0, 0.75, length(mid));
    float strength = mix(0.3, 5.0, edge) * 0.0015 / 0.035;  // (bend: of 0.035 of the view's height)
    vec2 dn = (d.rg * 2.0 - 1.0) * vec2(1.0, -1.0);
    float cov = smoothstep(0.15, 0.6, d.b) * shown;  // (bent only where a drop is: run wv_nolens)
    a = vec3(dn * strength * cov, cov);
    b = vec3(0.0);
    float runs = clamp(clamp(view.z * rain.z, 0.0, 1.0) * precip_c.y + view.w * rain.w, 0.0, 1.0);  // (precip_c.y: the runs, facing level)
    // (D461: the runs slide at a third of the speed.)
#ifndef OLD_LENS_RUN_WRAP
    vec4 rr = texture(lensDripTex, vec2(q.x, (q.y - (lens_sparse ? 0.05 / 3.0 : 0.05) * precip_c.w) * 4.0));
#else
    vec4 rr = texture(lensDripTex, vec2(q.x, (q.y - (lens_sparse ? 0.0167 : 0.05) * precip_c.w) * 4.0));
#endif
    float trail = smoothstep(0.05, 0.5, rr.r) * step(1.0 - runs, h21(vec2(floor(q.x * 8.0), 3.0)) + 0.0001);
    r = vec3((rr.g * 2.0 - 1.0) * strength * trail * runs, 0.0, trail * runs);
  }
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
  // D451: the drops' and runs' bead shading, lit from above (0.35), and a glint in each (0.15).
  float bead_shade = 0.0, bead_glint = 0.0;
  if (lens_tex && m > 0.0) {
    vec2 nb = normalize(a.xy * m_beads + r.xy * m_runs + vec2(0.0, 1e-5));
    float tilt = clamp(length(a.xy * m_beads + r.xy * m_runs) * 40.0, 0.0, 1.0);
    bead_shade = 0.35 * -nb.y * tilt * m;
    bead_glint = 0.15 * pow(clamp(dot(nb, vec2(-0.45, -0.89)), 0.0, 1.0), 6.0) * tilt * m;
  }
  // D452 (precip_b.z: the frost now, eased): frost on the lens in snow (AtmosphereKit's screen_frost's measured
  // settings): growing in from the edges (half a round vignette, half the frame's edges, to the power 1.35), its front
  // broken by the CC0 growth noise (three times a view's height; scatter 2, sharpness 12), none in the middle (the
  // sights stay clear); the view seen through it bent by the frost's normal (0.2 at 0.85) and tinted (0.525, 0.569,
  // 0.594) at 0.175, the frost lit by what it covers.
  float frost = 0.0, frost_dense = 0.0, frost_relief = 0.0, frost_grow = 0.0;
  vec2 frost_n = vec2(0.0);
  if (precip_b.z > 0.0 && frost_measured) {
    // D505 (the owner: "Too faint", and of D455's layer: "Looks like it's making the player hands/weapon meshes
    // transparent"): AtmosphereKit's measured screen frost (runtime.md 14, screen_frost): the edge mask (shape 0.5,
    // falloff 1.35) times the frost now, through the CC0 scatter texture at scale 3 (scatter 2, sharpness 12: the
    // front (mask + scatter - 1) x 6); over it the view at 0.85, tinted the measured (0.525, 0.569, 0.594) times
    // 0.7 to 1.3 by the scatter, at 0.175 / 0.85. Nothing in it lit by the view round it.
    vec2 c = px / view.xy * 2.0 - 1.0;
    float mask = pow(clamp(mix(length(c), max(abs(c.x), abs(c.y)), 0.5), 0.0, 1.0), 1.35);
    frost_grow = texture(frostScatterTex, q * 3.0).r;
    frost = clamp((mask * precip_b.z + frost_grow - 1.0) * (12.0 / 2.0), 0.0, 1.0);
    frost_n = texture(frostNormalTex, q * 3.0).rg * 2.0 - 1.0;
  } else if (precip_b.z > 0.0) {
    vec2 uv = px / view.xy * 2.0 - 1.0;
    float ring = clamp(length(uv) / 1.41421356, 0.0, 1.0), frame = max(abs(uv.x), abs(uv.y));
    float e = pow(mix(ring, frame, 0.5), 1.35);
    float grow = texture(frostScatterTex, q * 3.0).r;
    vec2 fn = (texture(frostNormalTex, q * 3.0).rg * 2.0 - 1.0) * vec2(1.0, -1.0);
    if (!frost_layer) {
      frost = clamp((e - (1.0 - precip_b.z) + (grow - 0.5) * 2.0 * 0.25) * 12.0, 0.0, 1.0);
      frost *= mix(0.0, 1.0, smoothstep(0.08, 0.3, e));
      bend += fn * 0.2 * 0.85 * frost * (0.02 / 0.035);
    } else {
      // D455 (the owner: "I don't like how the screen frost on the corners look. it makes everything look rippled";
      // "The edges of the screen being frosted during a full snow storm/blizzard would look nice"): a frosted layer
      // over the edges, nothing bent. Its front comes in from the frame's edge as the frost grows (to 0.45 of the way
      // to the middle at the most, so the middle and the sights stay clear), soft over 0.12 either way and broken by
      // the CC0 growth noise; thicker toward the corners. Its crystals: the growth noise's fine fibres (a tile 0.8 of
      // a view's height) and the frost normal's relief as light and shade on it, never as a bend.
      float front = 1.0 - 0.55 * precip_b.z;
      float ef = e + (grow - 0.5) * 0.3;
      // (D464, precip_b.y's 16: AtmosphereKit's measured front, sharpness 12: soft over 1/24 either way, not 0.12.)
      float fw = frost_spec ? 1.0 / 24.0 : 0.12;
      frost = smoothstep(front - fw, front + fw, ef) * smoothstep(0.0, 0.15, precip_b.z);
      float fibres = texture(frostScatterTex, q * 1.25 + vec2(0.37, 0.11)).r;
      frost_dense = frost * mix(0.45, 1.0, smoothstep(front, 1.0, ef)) * mix(0.55, 1.0, smoothstep(0.3, 0.7, fibres));
      frost_relief = dot(fn, vec2(-0.45, 0.89));
    }
  }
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
  // D515: while the picture is moved (drift.x), read between its pixels: the wind's slow sway moves it by fractions of a
  // pixel a frame, which the nearest pixel would step through a whole pixel at a time (reflectTex: the same copy of the
  // scene, bilinear).
  vec3 seen = drift.x > 0.0 ? textureLod(reflectTex, at / view.xy, 0.0).rgb : texelFetch(sceneTex, ivec2(at), 0).rgb;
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
      if (mod(floor(precip_b.y / 8.0), 2.0) > 0.5) {
        // D460 (the owner: "Let's also bring back the additional blur vignette that is applied to the corners of the
        // screen in harsh wind"): its two rings of eight texel reads drew the corners as two or three ghosts (sharp
        // copies, run sf3_wr), not a blur. Now a soft blur: 24 filtered reads on a golden-angle spiral filling the disc
        // (the farther ones a mip down), the same reach and darkening.
        for (int n = 0; n < 24; ++n) {
          float ang = 2.3999632 * float(n), rr = reach * sqrt((float(n) + 0.5) / 24.0);
          vec2 p = clamp(at + vec2(cos(ang), sin(ang)) * rr, vec2(0.5), view.xy - 0.5);
          sum += textureLod(sceneTex, p / view.xy, 0.0).rgb;
        }
        seen = mix(seen, sum / 25.0, min(e * 1.4, 1.0)) * (1.0 - 0.15 * e);
      } else {
        for (int n = 0; n < 16; ++n) {
          float ang = 0.392699 * float(n) + 0.3;
          vec2 p = clamp(at + vec2(cos(ang), sin(ang)) * reach * (n % 2 == 0 ? 1.0 : 0.45), vec2(0.5), view.xy - 0.5);
          sum += texelFetch(sceneTex, ivec2(p), 0).rgb;
        }
        seen = mix(seen, sum / 17.0, min(e * 1.4, 1.0)) * (1.0 - 0.15 * e);
      }
    }
  }
  if (lens_tex && m > 0.0) {  // D451
    float l = dot(seen, vec3(0.333));
    seen = seen * (1.0 + bead_shade) + vec3(l) * bead_glint * 4.0;
  }
  if (frost > 0.0 && frost_measured) {
    // D505: the frosted view (bent as measured with precip_b.y's 64; else softened over the same reach, a sixteen-look
    // golden-angle disc out to the bend's 0.2 x 0.85 x 0.05 of the view's height at the frost's whole), tinted.
    vec3 under = seen;
    if (!frost_bend) {
      float reach = 0.2 * 0.85 * 0.05 * view.y * frost;
      vec3 sum = seen;
      for (int n = 0; n < 16; ++n) {
        float ang = 2.3999632 * float(n), rr = reach * sqrt((float(n) + 0.5) / 16.0);
        vec2 p = clamp(at + vec2(cos(ang), sin(ang)) * rr, vec2(0.5), view.xy - 0.5);
        sum += texelFetch(sceneTex, ivec2(p), 0).rgb;
      }
      under = sum / 17.0;
    } else {
      // (The measured bend: the frost normal times 0.2 x 0.85 x 0.05 of the view, in its width and height; only with
      // precip_b.y's 64, as the owner's rule since D455 is no ripple.)
      vec2 off = frost_n * frost * 0.2 * 0.85 * 0.05 * view.xy;
      under = texelFetch(sceneTex, ivec2(clamp(at + off, vec2(0.5), view.xy - 0.5)), 0).rgb;
    }
    vec3 tinted = mix(under, vec3(0.525, 0.569, 0.594) * (0.7 + 0.6 * frost_grow), 0.175 / 0.85);
    seen = mix(seen, tinted, clamp(frost * 0.85, 0.0, 1.0));
  } else if (frost > 0.0 && frost_layer) {
    // D455: the frosted layer: what is behind it softened a little (twelve looks on a golden-angle spiral, out to 0.25%
    // of the view's height: a frosted pane, no double image), then the ice over it, lit by the view's light (the
    // softened view's brightness and the view round it: it never glows in the dark), brighter than that (ice scatters,
    // white 1.3 times), its crystals' relief light and shade.
    float reach = 0.0025 * view.y * frost;
    vec3 sum = seen;
    for (int n = 0; n < 12; ++n) {
      float ang = 2.3999632 * float(n), rr = reach * sqrt((float(n) + 0.5) / 12.0);
      vec2 p = clamp(at + vec2(cos(ang), sin(ang)) * rr, vec2(0.5), view.xy - 0.5);
      sum += texelFetch(sceneTex, ivec2(p), 0).rgb;
    }
    vec3 soft = sum / 13.0;
    // (The light on the ice: what is behind it and, more, the view round it (eight looks 6% of the view's height off),
    // so the frost over a dark post is lit as the frost round it, not dark with it.)
    vec3 wide = vec3(0.0);
    for (int n = 0; n < 8; ++n) {
      float ang = 0.785398 * float(n) + 0.2;
      wide += texelFetch(sceneTex, ivec2(clamp(at + vec2(cos(ang), sin(ang)) * 0.06 * view.y, vec2(0.5), view.xy - 0.5)), 0).rgb;
    }
    const vec3 kLumF = vec3(0.2126, 0.7152, 0.0722);
    float lum = mix(max(dot(soft, kLumF), 0.0), max(dot(wide / 8.0, kLumF), 0.0), 0.65);
    // (D464: the measured frost colour (0.525, 0.569, 0.594) over its blue, 0.93/0.96/1 before.)
    vec3 ice = (frost_spec ? vec3(0.884, 0.958, 1.0) : vec3(0.93, 0.96, 1.0)) * lum * (1.3 + 0.35 * clamp(frost_relief * 3.0, -1.0, 1.0));
    seen = mix(mix(seen, soft, 0.7 * frost), ice, 0.85 * frost_dense);
  } else if (frost > 0.0) {  // D452: frosted, so a little blurred, and tinted
    float reach = 0.004 * view.y * frost;
    vec3 sum = seen;
    for (int n = 0; n < 8; ++n) {
      float ang = 0.785398 * float(n) + 0.4;
      vec2 p = clamp(at + vec2(cos(ang), sin(ang)) * reach, vec2(0.5), view.xy - 0.5);
      sum += texelFetch(sceneTex, ivec2(p), 0).rgb;
    }
    vec3 soft = sum / 9.0;
    vec3 tint = vec3(0.525, 0.569, 0.594) / 0.563 * max(dot(soft, vec3(0.2126, 0.7152, 0.0722)), 0.0);
    seen = mix(mix(seen, soft, 0.85 * frost), tint, 0.175 * frost);
  }
  out_color = vec4(seen * (1.0 + 0.03 * m - 0.12 * rim), 1.0);
}
