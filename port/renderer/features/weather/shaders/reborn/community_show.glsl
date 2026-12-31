
float ShowHash(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }
vec3 ShowHue(float h) { return clamp(abs(fract(h + vec3(0.0, 2.0 / 3.0, 1.0 / 3.0)) * 6.0 - 3.0) - 1.0, 0.0, 1.0); }
// A beam's light seen along the ray from E (rd, to L): from O along D (a unit), `len` long, r0 metres round its core at
// O and wider by `cone` a metre along it; px the angle a pixel takes. Narrower than a pixel and a half: dimmer, not
// wider. Seen along its length, brighter (more of it in the way).
float ShowBeam(vec3 E, vec3 rd, float L, vec3 O, vec3 D, float len, float r0, float cone, float px) {
  vec3 w0 = E - O;
  float b = dot(rd, D), d = dot(rd, w0), e = dot(D, w0);
  float den = max(1.0 - b * b, 1e-4);
  float t = clamp((b * e - d) / den, 0.0, L);
  float s = clamp(dot(E + rd * t - O, D), 0.0, len);
  t = clamp(dot(O + D * s - E, rd), 0.0, L);
  s = clamp(dot(E + rd * t - O, D), 0.0, len);
  float dist = length(E + rd * t - O - D * s);
  float r = r0 + cone * s;
  float rp = max(r, max(t, 1.0) * px * 1.5);
  float glow = exp(-dist * dist / (rp * rp)) + 0.12 * exp(-dist / (rp * 5.0));
  float tip = 1.0 - smoothstep(len * 0.4, len, s);
  return glow * (r / rp) * tip * min(inversesqrt(den), 3.0) * exp(-t / 7000.0);
}
// D611, the Christmas show (look 4; TekRantGaming, 14 Dec 2026, Kinetic Krampus on the boss round: the white and yellow
// show again, "a little less chaotic as for a nice Christmas melody ... in step with the song ... a Christmassy light
// show"): look 1's ball, rays, searchlights, fans and spots, slower, warm whites and golds with Christmas reds and greens,
// nothing flashing on and off: each part sways, breathes and twinkles by the song's beat (show_d.w, a smooth count).
vec3 ShowXmasColour(float i) {
  float k = mod(floor(i + 0.5), 4.0);
  return k < 0.5 ? vec3(1.0, 0.93, 0.80) : k < 1.5 ? vec3(1.0, 0.80, 0.40) : k < 2.5 ? vec3(1.0, 0.20, 0.16) : vec3(0.25, 0.95, 0.40);
}
vec4 ShowXmas(vec3 E, vec3 rd, float L, bool nothing, vec3 P, vec3 facing, float px) {
  vec3 C = show_b.xyz;
  float reach = clamp(show_b.w, 300.0, 3000.0);
  float Bt = show_d.w;                 // the beat, smooth
  float swell = 0.5 + 0.5 * cos(6.2831853 * fract(Bt));  // 1 on each beat, easing between (never a flash)
  const float TAU = 6.2831853;
  const vec3 white = vec3(1.0, 0.93, 0.80), gold = vec3(1.0, 0.80, 0.40);
  vec3 add = vec3(0.0);
  float hide = 0.0;
  // The ball (a bauble of mirrors), turning once in 16 bars.
  const float R = 60.0;
  vec3 B = C + vec3(0.0, 340.0, 0.0);
  float spin = Bt / 64.0 * TAU, cs = cos(spin), sn = sin(spin);
  {
    vec3 oc = E - B;
    float tc = -dot(oc, rd);
    float dc = sqrt(max(dot(oc, oc) - tc * tc, 0.0));
    if (tc > 0.0 && tc - R < L) {
      float cov = clamp((R - dc) / (max(tc, 1.0) * px) + 0.5, 0.0, 1.0);
      float th = tc - sqrt(max(R * R - dc * dc, 0.0));
      if (cov > 0.0 && th < L) {
        vec3 n = normalize(E + rd * th - B);
        vec3 nl = vec3(n.x * cs - n.z * sn, n.y, n.x * sn + n.z * cs);
        const float rows = 22.0;
        float fr = (asin(clamp(nl.y, -1.0, 1.0)) / 3.14159265 + 0.5) * rows;
        float ri = min(floor(fr), rows - 1.0);
        float latc = (ri + 0.5) / rows * 3.14159265 - 1.5707963;
        float cols = max(4.0, floor(44.0 * cos(latc)));
        float fc = (atan(nl.z, nl.x) / TAU + 0.5) * cols;
        float ci = floor(fc);
        float id = ShowHash(vec2(ri, ci));
        vec2 gq = abs(fract(vec2(fr, fc)) - 0.5);
        float grout = mix(0.12, 1.0, smoothstep(0.5, 0.36, max(gq.x, gq.y)));
        vec3 tint = ShowXmasColour(floor(id * 7.0));
        vec3 col = mix(vec3(0.10, 0.11, 0.13), tint * 0.35, 0.4 + 0.6 * id);
        // a few mirrors twinkle, a new few each beat, fading in and out over it
        float tw = step(0.9, ShowHash(vec2(id * 91.0, floor(Bt)))) * sin(3.14159265 * fract(Bt));
        col += tint * tw * 3.0;
        col *= grout * (0.9 + 0.2 * swell);
        add += col * cov;
        hide = cov;
        if (cov > 0.5) L = th;
      }
    }
    add += gold * (0.10 + 0.05 * swell) * exp(-max(dc - R, 0.0) / (R * 0.8)) * step(0.0, tc) * (1.0 - hide);
  }
  // Its rays: twelve, turning with it, in white, gold, red and green.
  for (int i = 0; i < 12; ++i) {
    float fi = float(i);
    float yaw = fi * 0.5235988 + spin + 0.3 * sin(fi * 1.7);
    float el = -0.25 - 0.45 * ShowHash(vec2(fi, 4.0));
    vec3 D = vec3(cos(yaw) * cos(el), sin(el), sin(yaw) * cos(el));
    float g = ShowBeam(E, rd, L, B + D * R, D, 1400.0, 0.6, 0.004, px);
    add += ShowXmasColour(fi) * g * (0.35 + 0.15 * swell);
  }
  // Searchlights: eight round the level in warm white and gold, rising and leaning as a wave round the ring, each
  // sway two bars long, so they move with the song.
  float Rs = reach * 1.25 + 250.0;
  for (int i = 0; i < 8; ++i) {
    float fi = float(i);
    float a = fi * 0.7853982 + 0.2;
    vec3 O = C + vec3(cos(a) * Rs, 2.0, sin(a) * Rs);
    float wave = TAU * (Bt / 8.0) - fi * 0.7853982;
    float tilt = 0.32 + 0.16 * sin(wave);
    float yaw = a + 3.14159265 + 0.45 * sin(TAU * (Bt / 16.0) + fi * 0.7853982);
    vec3 D = vec3(cos(yaw) * sin(tilt), cos(tilt), sin(yaw) * sin(tilt));
    float g = ShowBeam(E, rd, L, O, D, 3200.0, 2.5, 0.028, px);
    add += (mod(fi, 2.0) < 0.5 ? white : gold) * g * (0.42 + 0.12 * swell);
  }
  // Fans: four, five beams each (red, gold, green, gold, red), opening and closing over four bars and turning slowly
  // over eight, always on, breathing a little on the beat.
  float Rl = reach * 0.9 + 150.0;
  for (int j = 0; j < 4; ++j) {
    float fj = float(j);
    float a = fj * 1.5707963 + 0.785;
    vec3 O = C + vec3(cos(a) * Rl, 4.0, sin(a) * Rl);
    float spread = 0.15 + 0.3 * (0.5 + 0.5 * sin(TAU * (Bt / 16.0) + fj * 1.5707963));
    float yaw0 = a + 3.14159265 + 0.5 * sin(TAU * (Bt / 32.0) + fj * 1.5707963);
    float el = 0.45 + 0.25 * (0.5 + 0.5 * sin(TAU * (Bt / 16.0) + fj * 0.7853982 + 1.0));
    for (int k = 0; k < 5; ++k) {
      float fk = float(k) - 2.0;
      float yaw = yaw0 + fk / 2.0 * spread;
      vec3 D = vec3(cos(yaw) * cos(el), sin(el), sin(yaw) * cos(el));
      float g = ShowBeam(E, rd, L, O, D, 4500.0, 0.3, 0.0006, px);
      vec3 col = abs(fk) > 1.5 ? vec3(1.0, 0.20, 0.16) : abs(fk) > 0.5 ? gold : vec3(0.25, 0.95, 0.40);
      add += col * g * (0.9 + 0.2 * swell);
    }
  }
  // The ball's spots on the sky and the world, turning with it, twinkling softly with the beats.
  {
    vec3 X = nothing ? E + rd * 2500.0 : P;
    vec3 u = X - B;
    float du = max(length(u), 1.0);
    u /= du;
    vec3 ul = vec3(u.x * cs - u.z * sn, u.y, u.x * sn + u.z * cs);
    const float rows = 16.0;
    float lat = asin(clamp(ul.y, -1.0, 1.0));
    float fr = (lat / 3.14159265 + 0.5) * rows;
    float ri = floor(fr);
    float latc = (ri + 0.5) / rows * 3.14159265 - 1.5707963;
    float cols = max(3.0, floor(32.0 * cos(latc)));
    float fc = (atan(ul.z, ul.x) / TAU + 0.5) * cols;
    float ci = floor(fc);
    float h = ShowHash(vec2(ri + 17.0, ci + 3.0));
    vec2 jit = vec2(ShowHash(vec2(ci, ri + 5.0)), ShowHash(vec2(ri, ci + 9.0))) * 0.5 + 0.25;
    vec2 q = (fract(vec2(fr, fc)) - jit) * vec2(3.14159265 / rows, TAU / cols * cos(lat));
    float spot = smoothstep(0.02, 0.014, length(q)) * step(0.4, h);
    vec3 col = ShowXmasColour(floor(h * 11.0));
    float glow = 0.7 + 0.3 * sin(TAU * (Bt / 4.0) + h * TAU);
    if (nothing) add += col * spot * 0.4 * glow * smoothstep(-0.05, 0.1, rd.y);
    else add += col * spot * max(dot(facing, -u), 0.0) * 0.45 * glow / (1.0 + du * du / 4.0e5);
  }
  return vec4(add * show_a.y, hide * show_a.y);
}
// The show's light along the ray (rgb, added) and how much of what is behind the ball hides (a).
vec4 ShowLights(vec3 E, vec3 rd, float L, bool nothing, vec3 P, vec3 facing, float px) {
  float look = show_a.x, T = show_a.z, pulse = show_a.w;
  if (look > 3.5) return ShowXmas(E, rd, L, nothing, P, facing, px);  // D611
  vec3 C = show_b.xyz;
  float reach = clamp(show_b.w, 300.0, 3000.0);
  float beatn = show_d.w;
  bool rgb = look > 1.5;
  float storm = look > 2.5 ? 1.25 : 1.0;
  const vec3 warm = vec3(1.0, 0.74, 0.3), white = vec3(1.0, 0.95, 0.86), gold = vec3(1.0, 0.86, 0.45);
  vec3 add = vec3(0.0);
  float hide = 0.0;
  // The mirror ball, 340 m over the level's middle, turning (run show2: 34 m across a third of the level read as a dot).
  const float R = 60.0;
  vec3 B = C + vec3(0.0, 340.0, 0.0);
  float spin = T * 0.45, cs = cos(spin), sn = sin(spin);
  {
    vec3 oc = E - B;
    float tc = -dot(oc, rd);
    float dc = sqrt(max(dot(oc, oc) - tc * tc, 0.0));
    if (tc > 0.0 && tc - R < L) {
      float cov = clamp((R - dc) / (max(tc, 1.0) * px) + 0.5, 0.0, 1.0);
      float th = tc - sqrt(max(R * R - dc * dc, 0.0));
      if (cov > 0.0 && th < L) {
        vec3 n = normalize(E + rd * th - B);
        vec3 nl = vec3(n.x * cs - n.z * sn, n.y, n.x * sn + n.z * cs);
        const float rows = 22.0;
        float fr = (asin(clamp(nl.y, -1.0, 1.0)) / 3.14159265 + 0.5) * rows;
        float ri = min(floor(fr), rows - 1.0);
        float latc = (ri + 0.5) / rows * 3.14159265 - 1.5707963;
        float cols = max(4.0, floor(44.0 * cos(latc)));
        float fc = (atan(nl.z, nl.x) / 6.2831853 + 0.5) * cols;
        float ci = floor(fc);
        float lonc = (ci + 0.5) / cols * 6.2831853 - 3.14159265;
        vec3 fl = vec3(cos(latc) * cos(lonc), sin(latc), cos(latc) * sin(lonc));
        vec3 fw = vec3(fl.x * cs + fl.z * sn, fl.y, -fl.x * sn + fl.z * cs);
        vec3 refl = reflect(rd, fw);
        float id = ShowHash(vec2(ri, ci));
        vec2 gq = abs(fract(vec2(fr, fc)) - 0.5);
        float grout = mix(0.12, 1.0, smoothstep(0.5, 0.36, max(gq.x, gq.y)));
        vec3 tint = rgb ? ShowHue(id + beatn * 0.0625) : mix(white, gold, step(0.5, id));
        // Its mirrors: the night in them (a little of the show's light), and the searchlights below flashing in each
        // as it turns to them, and some twinkling to the beat.
        vec3 col = mix(vec3(0.10, 0.11, 0.13), tint * 0.35, 0.4 + 0.6 * id) * (0.55 + 0.45 * max(refl.y, 0.0));
        float spark = 0.0;
        for (int i = 0; i < 6; ++i) {
          float a = float(i) * 1.0471976 + 0.2;
          vec3 Ld = normalize(C + vec3(cos(a) * reach * 1.25, 0.0, sin(a) * reach * 1.25) - B);
          spark += pow(max(dot(refl, Ld), 0.0), 600.0);
        }
        spark += step(0.86 - 0.1 * pulse, ShowHash(vec2(id * 91.0, floor(T * 9.0))));
        col += tint * spark * 5.0;
        col *= grout * (1.0 + 0.8 * pulse);
        add += col * cov;
        hide = cov;
        if (cov > 0.5) L = th;
      }
    }
    // a glow round it
    add += (rgb ? show_c.rgb : gold) * (0.10 + 0.12 * pulse) * exp(-max(dc - R, 0.0) / (R * 0.8)) * step(0.0, tc) * (1.0 - hide);
  }
  // Its rays: twelve, from the ball out and down through the air to its spots, turning with it.
  for (int i = 0; i < 12; ++i) {
    float fi = float(i);
    float yaw = fi * 0.5235988 + spin + 0.3 * sin(fi * 1.7);
    float el = -0.25 - 0.45 * ShowHash(vec2(fi, 4.0));
    vec3 D = vec3(cos(yaw) * cos(el), sin(el), sin(yaw) * cos(el));
    float g = ShowBeam(E, rd, L, B + D * R, D, 1400.0, 0.6, 0.004, px);
    vec3 col = rgb ? ShowHue(fi / 12.0 + beatn * 0.125) : (mod(fi, 3.0) < 1.0 ? gold : white);
    add += col * g * (0.35 + 0.5 * pulse);
  }
  // Searchlights: eight, at the sea round the level, sweeping slowly.
  float Rs = reach * 1.25 + 250.0;
  for (int i = 0; i < 8; ++i) {
    float fi = float(i);
    float a = fi * 0.7853982 + 0.2;
    vec3 O = C + vec3(cos(a) * Rs, 2.0, sin(a) * Rs);
    float tilt = 0.30 + 0.24 * sin(T * 0.37 + fi * 1.7);
    float yaw = a + 3.14159265 + 1.2 * sin(T * 0.29 + fi * 2.3);
    vec3 D = vec3(cos(yaw) * sin(tilt), cos(tilt), sin(yaw) * sin(tilt));
    float g = ShowBeam(E, rd, L, O, D, 3200.0, 2.5, 0.028, px);
    bool even = mod(fi, 2.0) < 0.5;
    vec3 col = rgb ? (even ? show_c.rgb : show_d.rgb) : (even ? white : warm);
    add += col * g * (rgb ? 0.45 + 0.9 * pulse : 0.42 + 0.3 * pulse) * storm;
  }
  // Laser fans: four, nearer in, six beams each, their figure (spread, sweep and rise) changing all the time. (A new
  // figure each bar jumped every beam to it: TekRantGaming, 4 Dec 2026, "a continuous loop ... we don't get that
  // snapping". Each fan's sweep, rise and spread now move at their own steady pace, so a figure flows into the next.)
  float Rl = reach * 0.9 + 150.0;
  for (int j = 0; j < 4; ++j) {
    float fj = float(j);
    float a = fj * 1.5707963 + 0.785;
    vec3 O = C + vec3(cos(a) * Rl, 4.0, sin(a) * Rl);
    float fig = 0.5 + 0.5 * sin(T * (0.21 + 0.05 * fj) + fj * 2.4);
    float spread = 0.12 + 0.5 * fig;
    float yaw0 = a + 3.14159265 + 0.9 * sin(T * (0.62 + 0.11 * fj) + fj * 1.3);
    float el = 0.3 + 0.55 * (0.5 + 0.5 * sin(T * (0.97 + 0.13 * fj) + fj * 2.1));
    // (the white show: the fans by turns on the beat; the club's all of them, harder on the beat)
    float on = rgb ? 0.7 + 0.6 * pulse : (mod(beatn + fj, 2.0) < 1.0 ? 1.0 : 0.3);
    for (int k = 0; k < 6; ++k) {
      float fk = float(k) - 2.5;
      float yaw = yaw0 + fk / 2.5 * spread;
      vec3 D = vec3(cos(yaw) * cos(el), sin(el), sin(yaw) * cos(el));
      float g = ShowBeam(E, rd, L, O, D, 4500.0, 0.3, 0.0006, px);
      vec3 col = rgb ? ShowHue(fj * 0.25 + float(k) * 0.07 + beatn * 0.125) : (mod(fj + float(k), 2.0) < 1.0 ? gold : white);
      add += col * g * on * 1.3 * storm;
    }
  }
  // The ball's spots, turning with it: on the sky round it and on the world (lit where it faces the ball).
  {
    vec3 X = nothing ? E + rd * 2500.0 : P;
    vec3 u = X - B;
    float du = max(length(u), 1.0);
    u /= du;
    vec3 ul = vec3(u.x * cs - u.z * sn, u.y, u.x * sn + u.z * cs);
    const float rows = 16.0;
    float lat = asin(clamp(ul.y, -1.0, 1.0));
    float fr = (lat / 3.14159265 + 0.5) * rows;
    float ri = floor(fr);
    float latc = (ri + 0.5) / rows * 3.14159265 - 1.5707963;
    float cols = max(3.0, floor(32.0 * cos(latc)));
    float fc = (atan(ul.z, ul.x) / 6.2831853 + 0.5) * cols;
    float ci = floor(fc);
    float h = ShowHash(vec2(ri + 17.0, ci + 3.0));
    vec2 jit = vec2(ShowHash(vec2(ci, ri + 5.0)), ShowHash(vec2(ri, ci + 9.0))) * 0.5 + 0.25;
    vec2 q = (fract(vec2(fr, fc)) - jit) * vec2(3.14159265 / rows, 6.2831853 / cols * cos(lat));
    float spot = smoothstep(0.02, 0.014, length(q)) * step(0.4, h);
    vec3 col = rgb ? ShowHue(h * 3.0 + beatn * 0.125) : mix(white, gold, step(0.7, h));
    float beat_k = 0.6 + 0.6 * pulse;
    if (nothing) add += col * spot * 0.4 * beat_k * smoothstep(-0.05, 0.1, rd.y);
    else add += col * spot * max(dot(facing, -u), 0.0) * 0.45 * beat_k / (1.0 + du * du / 4.0e5);
  }
  return vec4(add * show_a.y, hide * show_a.y);
}
