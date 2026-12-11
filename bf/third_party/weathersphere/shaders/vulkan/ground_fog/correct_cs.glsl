// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/ground_fog/correct_cs.glsl: BF1943 NativeXRenderer ground_fog.cpp's kCorrectCS (with vulkan/ground_fog/correct_cs.head.glsl, lib/ground_fog/correct.glsl):
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.

void main() {
  ivec2 dims = imageSize(g_motion_out);
  ivec2 t = ivec2(gl_GlobalInvocationID.xy);
  if (t.x >= dims.x || t.y >= dims.y) return;
  float h = g_now.z / float(dims.x), dt = g_now.w;
  vec2 x = g_now.xy + (vec2(t) + 0.5) * h;
  vec4 gm = safe(texelFetch(g_guess_motion, t, 0), rest_motion());
  vec4 gf = safe(texelFetch(g_guess_fog, t, 0), rest_offsets());
  vec4 ga = safe(texelFetch(g_guess_amount, t, 0), kRestAmount);
  vec2 cn = gm.zw;
  vec4 here = vel_last(x);
  vec2 u = here.xy + cn;
  u = vel_last(x - 0.5 * dt * u).xy + cn;
  vec2 back = x - u * dt, ahead = x + u * dt;
  vec2 auv = (ahead - g_now.xy) / g_now.z;
  vec4 gm_a = safe(textureLod(g_guess_motion, auv, 0.0), gm), gf_a = safe(textureLod(g_guess_fog, auv, 0.0), gf);
  vec4 ga_a = safe(textureLod(g_guess_amount, auv, 0.0), ga);
  // The range of the four texels carried from.
  vec4 vlo = vec4(1e9), vhi = vec4(-1e9), flo = vec4(1e9), fhi = vec4(-1e9), alo = vec4(1e9), ahi = vec4(-1e9);
  {
    ivec2 ld = textureSize(g_vel, 0);
    vec2 b = (back - g_last.xy) / g_now.z * vec2(ld) - 0.5;
    ivec2 i = ivec2(floor(b));
    for (int k = 0; k < 4; ++k) {
      ivec2 c = i + ivec2(k & 1, k >> 1);
      bool off = off_field(c, ld);
      ivec2 cc = clamp(c, ivec2(0), ld - 1);
      vec4 m = off ? rest_motion() : safe(texelFetch(g_vel, cc, 0), rest_motion());
      vec4 f = off ? rest_offsets() : safe(texelFetch(g_fog, cc, 0), rest_offsets());
      vec4 a = off ? kRestAmount : safe(texelFetch(g_amount, cc, 0), kRestAmount);
      vlo = min(vlo, m), vhi = max(vhi, m), flo = min(flo, f), fhi = max(fhi, f), alo = min(alo, a), ahi = max(ahi, a);
    }
  }
  vec2 v = clamp(gm.xy + 0.5 * (here.xy - gm_a.xy), vlo.xy, vhi.xy);
  vec4 offs = clamp(gf + 0.5 * (fog_last(x) - gf_a), flo, fhi);
  vec4 fog = clamp(ga + 0.5 * (amount_last(x) - ga_a), alo, ahi);
  float q = here.z;  // the expansion rate (a blast's), where it is
  // The vorticity confinement (Fedkiw, Stam and Jensen 2001): the eddies the grid would smear out, spun up again.
  {
    float wc = curl_last(x);
    vec2 eta = vec2(abs(curl_last(x + vec2(h, 0.0))) - abs(curl_last(x - vec2(h, 0.0))),
                    abs(curl_last(x + vec2(0.0, h))) - abs(curl_last(x - vec2(0.0, h)))) / (2.0 * h);
    float el = length(eta);
    if (el > 1e-3) v += g_counts.z * h * wc * vec2(eta.y, -eta.x) / el * dt;
  }
  float d = fog.x, stir = fog.y;
  // What pushes it.
  int count = int(g_counts.x + 0.5);
  float ground_here = g_terrain.z > 0.5 && count > 0 ? TerrainHeight(x) : -1e9;
  for (int i = 0; i < count; ++i) {
    vec4 a = g_push[3 * i], b = g_push[3 * i + 1];
    int kind = int(b.w + 0.5);
    float radius = max(a.z, 0.1);
    if (kind == 2) {
      // A shot: where its line is within about half a metre of the ground under it (where it strikes), the fog
      // thrown out from it, half a metre round (D231: "like Moses parting the sea"). Without the terrain: nothing.
      vec2 ab = b.xy - a.xy;
      float along = clamp(dot(x - a.xy, ab) / max(dot(ab, ab), 1e-4), 0.0, 1.0);
      vec2 off = x - (a.xy + ab * along);
      float l = length(off);
      float over_ground = mix(a.z, b.z, along) - ground_here;
      float in_fog = exp(-(over_ground - 0.2) * (over_ground - 0.2) / 0.5);
      float w = exp(-l * l / 0.55) * in_fog;
      v += (l > 1e-3 ? off / l : vec2(0.0)) * a.w * w;
      q += a.w * w * 0.5;
      d *= 1.0 - 0.9 * w;
      stir += w * 0.5;
      continue;
    }
    vec2 r = x - a.xy;
    float l2 = dot(r, r);
    vec4 box = g_push[3 * i + 2];
    if (kind == 0 && box.z > 0.0) {  // a box (a vehicle: its parts' footprint): how far outside it, as the distance
      vec2 l = vec2(dot(r, box.xy), dot(r, vec2(-box.y, box.x)));
      vec2 out_by = max(abs(l) - box.zw, vec2(0.0));
      l2 = dot(out_by, out_by);
    }
    if (kind == 1) {  // a blast: an expansion (the projection keeps it), the fog at its middle blown away
      if (l2 > radius * radius * 9.0) continue;
      float l = sqrt(l2);
      float w = exp(-l2 / (radius * radius));
      q += a.w / radius * w * 1.5;
      v += (l > 1e-3 ? r / l : vec2(0.0)) * a.w * w * 0.4;
      d *= 1.0 - 0.9 * exp(-l2 / (radius * radius * 0.2));
      stir += w;
      continue;
    }
    // Something moving through (a soldier, a vehicle): the air where it is goes with it (the projection then makes
    // the air round it give way ahead and close in behind); the fog where it stands thrown up, the more the faster it
    // goes; the air it passes stirred. Not what is well over the ground (a plane).
    float reach = max(radius * 1.6, 1.0);  // (a soldier's legs and kit, a hull's skirt: wider than the body's radius)
    if (l2 > reach * reach * 9.0) continue;
    float low = g_terrain.z > 0.5 ? 1.0 - smoothstep(2.5, 6.0, b.z - ground_here) : 1.0;
    float speed = length(b.xy);
    float hold = min(exp(-l2 / (reach * reach)) * a.w * low, 1.0);
    v = mix(v, b.xy, hold * 0.6);
    float core = exp(-l2 / (radius * radius * 1.2)) * low;
    d *= exp(-core * (3.0 + 2.5 * min(speed, 12.0)) * dt);
    stir += hold * min(speed, 12.0) * 0.6 * dt;
  }
  // The motion dies down to the wind's (D267, third step: the wind is in the air, so it goes round what stands as the
  // rest does); an expansion is over in a moment and thins the fog while it lasts.
  v = g_wind.xy + (v - g_wind.xy) * exp(-dt / max(g_counts.w, 0.1));
  float fast = length(v);
  if (fast > 40.0) v *= 40.0 / fast;
  d *= exp(-clamp(q, -4.0, 4.0) * dt);
  q *= exp(-dt / 0.35);
  // Where the billows' two layers were carried from (D267, third step: a flow map): further by the air's motion, the
  // wind in it, and the eddies; a layer starting again from where it is (its weight is nothing then, so it is not seen).
  // The billows go with the air alone: round what stands, held where it is still.
  vec2 carried = (here.xy + cn) * dt;
  vec2 o0 = (g_flow.x > 0.5 ? vec2(0.0) : offs.xy) - carried, o1 = (g_flow.y > 0.5 ? vec2(0.0) : offs.zw) - carried;
  if (dot(o0, o0) > 576.0) o0 *= 24.0 / length(o0);
  if (dot(o1, o1) > 576.0) o1 *= 24.0 / length(o1);
  stir *= exp(-dt / max(g_tune.y, 0.1));
  // Its rest (the rain dimples it), and back to it.
  float rest = 1.0 - 0.3 * g_wind.w * (0.5 + 0.5 * gnoise(vec3(x * 0.9, g_noise2.x)));
  d += (rest - d) * (1.0 - exp(-dt / max(g_tune.x, 0.1)));
  // What stands there is still (the air goes round it); the fog is left as it is: the fog pass's march stops at what is
  // seen, and cutting it out here drew the marks' half-metre squares round what stands in it (D267, 30 Nov 2026).
  float solid = clamp(texelFetch(g_solid, clamp(t, ivec2(0), textureSize(g_solid, 0) - 1), 0).r, 0.0, 1.0);
  v *= 1.0 - solid;
  // Inside a building's room (D222's boxes; D267, third step): no fog (the fog pass leaves it out there).
  // (Gone at the walls' inner faces, fading over the next 0.45 m outward, inside the walls: a wisp crept along a wall's
  // foot inside the storeroom with the fade inside, run gf10_look.)
  float room = smoothstep(-0.45, 0.0, room_inside(x));
  imageStore(g_motion_out, t, vec4(v, clamp(q, -8.0, 8.0), 0.0));
  imageStore(g_fog_out, t, vec4(o0, o1));
  imageStore(g_amount_out, t, vec4(clamp(d, 0.0, 3.0), clamp(stir, 0.0, 2.0), room, 0.0));
  // The developer's view: how much fog, over a checkerboard of 2 m squares read where the first layer was carried
  // from (outside the rooms).
  vec2 cw = x + o0;
  float check = float((int(floor(cw.x * 0.5)) + int(floor(cw.y * 0.5))) & 1);
  imageStore(g_picture, t, vec4(clamp(d, 0.0, 1.5) / 1.5 * (0.55 + 0.45 * check) * (1.0 - room)));
}
