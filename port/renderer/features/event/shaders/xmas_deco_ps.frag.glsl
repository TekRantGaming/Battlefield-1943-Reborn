//@include xmas_deco_common.glsl
#define XMAS_PHOTO_BINDING 3
//@include xmas_photo.glsl
layout(location = 0) in vec3 v_n;
layout(location = 1) flat in int v_kind;
layout(location = 2) flat in float v_glow;
layout(location = 3) in vec3 v_w;
layout(location = 0) out vec4 o_color;
const vec3 kAlbedo[14] = vec3[](vec3(0.90, 0.92, 0.96), vec3(0.95, 0.42, 0.08), vec3(0.035, 0.035, 0.04),
                                vec3(0.26, 0.16, 0.08), vec3(0.05, 0.20, 0.08), vec3(0.30, 0.18, 0.09),
                                vec3(1.0, 0.10, 0.07), vec3(1.0, 0.70, 0.16), vec3(0.18, 0.38, 1.0),
                                vec3(0.85, 0.90, 1.0), vec3(1.0, 0.86, 0.38), vec3(0.85, 0.62, 0.18),
                                vec3(0.75, 0.80, 0.88), vec3(0.12, 1.0, 0.22));
void main() {
  vec3 n = normalize(v_n);
  vec3 albedo = kAlbedo[clamp(v_kind, 0, 13)];
  // D601: the photo textures (christmas_textures.h) on the snowmen, their arms, the firs' needles and trunks and the
  // tinsel (the baubles, bulbs, star, carrots and coal keep their colours). The colour as the photo's or its detail
  // over the kind's own (measured against its mean), the normal bent; in the world's metres (they stand still).
  if (XmasPhotoReady()) {
    float layer = -1.0, tiles = 1.0, own = 0.0, bend = 0.6;
    // (Run b28: with the photo's own colour, 0.9 of it, the snowmen came out a dirty grey: its grain only now.)
    if (v_kind == 0) layer = 3.0, tiles = 1.2, bend = 0.6;                   // snow
    else if (v_kind == 3) layer = 9.0, tiles = 3.0, own = 0.7, bend = 0.5;   // a stick arm: wood
    else if (v_kind == 4) layer = 1.0, tiles = 1.5, own = 0.4, bend = 0.8;   // a fir's needles
    else if (v_kind == 5) layer = 0.0, tiles = 2.0, own = 0.6, bend = 0.9;   // its trunk: bark
    else if (v_kind == 11 || v_kind == 12) layer = 12.0, tiles = 5.0, bend = 0.8;  // tinsel: foil
    vec4 c;
    float h;
    vec3 bent = n;
    if (layer >= 0.0 && XmasPhoto(layer, v_w, v_w, tiles, bend, bent, c, h)) {
      vec3 mean = XmasPhotoMean(layer);
      albedo = mix(albedo * clamp(c.rgb / max(mean, vec3(0.02)), 0.0, 3.0), c.rgb, own);
      n = bent;
    }
  }
  float sun = max(dot(n, k_sun.xyz), 0.0);
  vec3 light = k_key.rgb * (sun * k_gain.x) + k_sky.rgb * ((0.6 + 0.4 * n.y) * k_gain.y);
  float glow = v_glow;
  if (glow >= 3.0) {  // D317: a bulb, twinkling slowly on its own beat (the fraction its phase)
    float beat = fract(glow) * 6.2831853;
    glow = 2.6 * (0.25 + 0.75 * smoothstep(-0.4, 0.9, sin(k_gain.w * (0.8 + 0.5 * fract(glow * 7.0)) + beat)));
  }
  o_color = vec4(albedo * light + albedo * (glow * k_gain.z), 1.0);
}
