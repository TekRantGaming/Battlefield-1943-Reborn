//@include xmas_ice_common.glsl
//@include xmas_ice_field.glsl
layout(set = 0, binding = 3) uniform sampler2DArray t_ice_c;
layout(set = 0, binding = 4) uniform sampler2DArray t_ice_n;
layout(set = 0, binding = 5) uniform sampler2DArray t_cover;
layout(location = 0) in vec3 v_w;
layout(location = 1) in vec3 v_n;
layout(location = 2) in float v_v;
layout(location = 3) flat in int v_kind;
layout(location = 0) out vec4 o_color;
const vec3 kL = vec3(0.2126, 0.7152, 0.0722);
// 1 where nothing stands between p and the sun in the game's shadow map (the snow cover's look-up, D302).
float Sunlit(vec3 p) {
  if (k_ice.w < 0.5) return 1.0;
  for (int i = 0; i < 3; ++i) {
    vec4 rx = k_cover[i * 3], ry = k_cover[i * 3 + 1], rz = k_cover[i * 3 + 2];
    vec2 at = vec2(dot(rx.xyz, p) + rx.w, dot(ry.xyz, p) + ry.w);
    if (abs(at.x) < 0.48 && abs(at.y) < 0.48) {
      float stored = textureLod(t_cover, vec3(at + 0.5, float(i)), 0.0).r;
      float len = max(length(rz.xyz), 1e-6);
      return dot(rz.xyz, p) + rz.w <= stored + 0.25 * len ? 1.0 : 0.0;
    }
  }
  return 1.0;
}
vec2 Turn(vec2 p, float a) { return vec2(cos(a) * p.x - sin(a) * p.y, sin(a) * p.x + cos(a) * p.y); }
void main() {
  vec3 to_eye = k_eye.xyz - v_w;
  float dist = length(to_eye);
  vec3 V = to_eye / max(dist, 1e-3);
  float open = 0.0, d = 0.0;
  vec4 ca, na, cb, cd;
  vec2 xz = v_w.xz;
  if (v_kind == 0) {
    d = IceEdge(xz, open);
    // The surface: Ice004's plates, cracks and scratches (3 m a repeat), Ice001 turned and larger (9 m) mixed in by a
    // slow noise so neither repeats plainly; under it the clear ice's darker layer seen 40 cm down along the view.
    ca = texture(t_ice_c, vec3(xz / 3.0, 0.0));
    na = texture(t_ice_n, vec3(xz / 3.0, 0.0));
    cb = texture(t_ice_c, vec3(Turn(xz, 0.7) / 9.0, 1.0));
    vec2 deep = xz - V.xz / max(V.y, 0.25) * 0.4;
    cd = texture(t_ice_c, vec3(Turn(deep, 2.1) / 6.5, 1.0));
  } else {
    open = 1.0;
    vec2 side = vec2(dot(xz, vec2(-v_n.z, v_n.x)), v_w.y);
    ca = texture(t_ice_c, vec3(side / 2.0, 1.0));
    na = vec4(0.5, 0.5, 0.5, 1.0);
    cb = ca, cd = ca;
  }
  vec3 L = normalize(k_sun.xyz);
  vec3 n;
  vec3 albedo;
  float rough;
  if (v_kind == 0) {
    float big = Noise(xz / 41.0 + 3.7), mid = Noise(xz / 11.0 + 9.1);
    float la = dot(ca.rgb, kL), lb = dot(cb.rgb, kL), ld = dot(cd.rgb, kL);
    float surf = mix(la, lb, smoothstep(0.35, 0.65, mid));
    // How frosted: the surface's own light parts (its cracks, its scratches, its frozen bubbles), more in some
    // stretches than others, more toward the shores (where the fog pass's snow begins).
    float frost = clamp((surf - 0.3) * 1.5 + (big - 0.5) * 0.7, 0.0, 1.0);
    frost = clamp(frost + 0.45 * (1.0 - smoothstep(1.0, 9.0, d)) * (1.0 - open), 0.0, 1.0);
    vec3 clear = vec3(0.07, 0.16, 0.21) * (0.6 + 1.0 * ld);
    vec3 white = vec3(0.80, 0.88, 0.95) * (0.85 + 0.3 * lb);
    albedo = mix(clear, white, frost);
    vec2 s = na.rg * 2.0 - 1.0;
    n = normalize(vec3(-s.x * 0.3, 1.0, -s.y * 0.3));
    rough = mix(0.04, 0.4, frost) * (0.6 + 0.8 * ca.a);
    // Snow on the ice (Snow009A): streaks the wind has laid across it (a noise stretched along one way) and a rim
    // along the shores under the weather's own drifts; none along the open sea, where the waves keep it bare.
    vec2 w = Turn(xz, 0.45);
    float streak = smoothstep(0.6, 0.78, Noise(vec2(w.x / 26.0, w.y / 5.5) + 1.3) + 0.25 * (Noise(xz / 7.0) - 0.5));
    float drift = max(streak * 0.85, 1.0 - smoothstep(0.5, 3.5, d)) * (1.0 - open);
    // (D906: read before the branch: its edge splits 2x2 groups, and a texture's mip level inside it is undefined.)
    vec4 cs = texture(t_ice_c, vec3(xz / 2.5, 2.0));
    if (drift > 0.01) {
      drift *= smoothstep(0.25, 0.6, drift + 0.35 * (dot(cs.rgb, kL) - 0.5));
      albedo = mix(albedo, cs.rgb * 1.08, drift);
      n = normalize(mix(n, vec3(0.0, 1.0, 0.0), drift));
      rough = mix(rough, 0.75, drift);
    }
  } else {
    // The slab's side: white at its top (the frost), blue-green below, the sea's under it.
    float la = dot(ca.rgb, kL);
    albedo = mix(vec3(0.62, 0.74, 0.80), vec3(0.05, 0.14, 0.17), smoothstep(0.0, 0.6, v_v)) * (0.75 + 0.5 * la);
    n = normalize(v_n);
    rough = 0.25;
  }
  // The light: the sun's off in the game's shadow (four looks a quarter metre round: a soft edge).
  float lit = 0.0;
  for (int k = 0; k < 4; ++k) {
    vec2 o = vec2(k == 0 || k == 3 ? 0.25 : -0.25, k < 2 ? 0.25 : -0.25);
    lit += 0.25 * Sunlit(v_w + vec3(o.x, 0.3, o.y));
  }
  float sun = max(dot(n, L), 0.0);
  // (a touch cooler than the light: the blue that ice scatters back, so it reads as ice in the warm low sun too)
  vec3 diffuse = k_key.rgb * (sun * lit * k_gain.x) + k_sky.rgb * ((0.6 + 0.4 * n.y) * k_gain.y);
  diffuse = mix(diffuse, vec3(dot(diffuse, kL)), 0.5) * vec3(0.9, 0.98, 1.08);
  float nv = max(dot(n, V), 0.0);
  // D901: pow() bases clamped to 0..1: a dot of unit vectors can pass 1 by a rounding step, and pow() of a negative
  // base is undefined (NaN on drivers that work it as exp2(log2(x) * y): black or white ice pixels).
  float F = (0.02 + 0.98 * pow(clamp(1.0 - nv, 0.0, 1.0), 5.0)) * (1.0 - rough);
  // The sky it mirrors: the sky light's brightness in a cool grey (the light's own colour is the warm under-cloud
  // ambient, which tinted the far ice salmon where the sky you see behind it is grey-white: run f6).
  vec3 sky = vec3(dot(k_sky.rgb, kL)) * vec3(0.92, 0.97, 1.04) * (1.5 * k_gain.y) + k_key.rgb * 0.04;
  vec3 H = normalize(L + V);
  // The glint rougher with distance: the cracks' normals far off sparkle frame to frame otherwise.
  float gr = max(rough, 0.08 + dist * 0.002);
  float e = clamp(2.0 / max(gr * gr, 1e-4) - 2.0, 8.0, 3000.0);
  float fs = 0.02 + 0.98 * pow(clamp(1.0 - max(dot(H, V), 0.0), 0.0, 1.0), 5.0);
  vec3 glint = k_key.rgb * (k_gain.x * lit * fs * pow(max(dot(n, H), 0.0), e) * (e + 8.0) / 25.13 * sun);
  vec3 c = albedo * diffuse * (1.0 - F) + sky * F + min(glint, vec3(2.5));
  if (v_kind == 0 && d < 0.0) discard;  // (after the textures: their filtering wants the whole quad)
  o_color = vec4(c, 1.0);
}
