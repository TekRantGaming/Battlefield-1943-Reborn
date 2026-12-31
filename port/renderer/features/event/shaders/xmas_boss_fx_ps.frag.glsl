//@include xmas_boss_common.glsl
//@include xmas_boss_shared.glsl
layout(location = 0) in vec3 v_n;
layout(location = 1) flat in int v_kind;
layout(location = 2) in float v_glow;
layout(location = 3) flat in int v_part;
layout(location = 4) flat in int v_mat;
layout(location = 5) in vec3 v_q;
layout(location = 6) in vec3 v_w;
layout(location = 0) out vec4 o_color;
void main() {
  int type = v_mat;
  vec3 tint = kAlbedo[clamp(v_kind, 0, 23)];
  vec2 uv = v_q.xy;
  float seed = v_q.z;
  float a = clamp(v_glow, 0.0, 1.5);
  float t = k_gain.w;
  float flash = k_more.w;
  vec3 amb = k_sky.rgb * k_gain.y + k_key.rgb * (k_gain.x * 0.35 * clamp(k_sun.y + 0.25, 0.0, 1.0)) +
             vec3(0.7, 0.8, 1.0) * (flash * 2.0);
  // White water and spray scatter the light about: mostly its brightness, cooled a little (run b3: lit by the dusk's
  // colour as it is, the rise's spray read as orange dust and its foam as rust).
  float lum = dot(amb, vec3(0.3, 0.59, 0.11));
  // Brighter than the sea round it (run b9: at 1.15 its foam came out grey, 122 122 131 on a sea of 113 122 138,
  // and read as a sandbank, not white water).
  amb = mix(amb, vec3(lum) * vec3(0.93, 0.97, 1.05), 0.8) * 1.6;
  float d = length(v_w - k_eye.xyz);
  float haze = (1.0 - exp(-d * 0.0004)) * 0.6;
  vec3 hazec = k_sky.rgb * (k_gain.y * 0.9);
  if (type == 3 || type == 6) {  // light, added: a glow's ball, a bolt's line
    float g = type == 3 ? exp(-dot(uv, uv) * 3.5) * (1.0 - smoothstep(0.8, 1.0, length(uv))) : exp(-uv.x * uv.x * 7.0);
    o_color = vec4(tint * (g * a * 2.0 * k_gain.z * (1.0 - haze)), 0.0);
    return;
  }
  vec3 col;
  float alpha;
  if (type == 4) {  // foam on the sea (seed: across its band, 0 to 1)
    float n = N3(vec3(v_q.xy + vec2(t * 0.04, t * 0.03), 0.5)) * 0.6 + N3(vec3(v_q.xy * 3.3, t * 0.15)) * 0.4;
    float band = smoothstep(0.0, 0.3, seed) * (1.0 - smoothstep(0.65, 1.0, seed));
    alpha = smoothstep(0.42, 0.62, n * (0.6 + 0.4 * band) + 0.25 * band) * band * a;
    col = vec3(0.88, 0.92, 0.95) * amb;
  } else if (type == 5) {  // a sheet or stream of water falling (uv.y: 0 its top)
    float flow = N3(vec3(uv.x * 2.5 + seed * 11.0, uv.y * 7.0 - t * 4.0, seed));
    float shape = (1.0 - uv.x * uv.x) * smoothstep(0.0, 0.08, uv.y) * (1.0 - smoothstep(0.75, 1.0, uv.y));
    alpha = shape * a * (0.3 + 0.7 * flow);
    col = vec3(0.75, 0.84, 0.88) * amb * (0.8 + 0.4 * flow);
  } else {  // spray (1) or a wisp of the storm's cloud (2): a ragged puff
    float r2 = dot(uv, uv);
    float n1 = N3(vec3(uv * 1.8 + seed * 7.13, seed * 1.7 + t * 0.25));
    float n2 = N3(vec3(uv * 4.3 + seed * 3.1, t * 0.4));
    float shape = 1.0 - smoothstep(0.15, 1.0, r2 + (n1 - 0.5) * 0.75 + (n2 - 0.5) * 0.3);
    if (type == 2) {
      alpha = shape * a * (0.6 + 0.4 * n1);
      col = vec3(0.12, 0.13, 0.16) * (0.6 + 0.6 * n2) * amb + vec3(0.5, 0.62, 1.0) * (flash * 1.5 * n1);
    } else {
      alpha = shape * a * (0.5 + 0.5 * n1);
      col = mix(vec3(0.92, 0.95, 0.97), tint, 0.3) * amb * (0.85 + 0.3 * n2);
    }
  }
  alpha = clamp(alpha, 0.0, 1.0);
  if (alpha < 0.004) discard;  // (the clear edges of the puffs and bands: nothing to blend)
  col = mix(col, hazec, haze);
  o_color = vec4(col * alpha, alpha);
}
