// SPDX-License-Identifier: MIT OR Apache-2.0
// From NativeXRenderer christmas_look.cpp of 1943 Reborn 0.4.8.12 (MIT, LICENSE-NativeXRenderer): a palm's bulbs
// (xmas_palm_ps.frag.glsl and xmas_palm_near_ps.frag.glsl, which give palm_uv).
layout(push_constant) uniform Push {
  vec4 pa;  // x the clock (s), y brightness
  vec4 pb;  // x strings round the trunk, y the helix's turns along a unit of v, z bulbs along a unit of v
  vec4 pc;  // x a bulb's half size across its string, y along it (each in its spacing), z the halo's strength
};
layout(location = 0) out vec4 out_color;
float h11(float n) { return fract(sin(n * 127.1) * 43758.5453); }
void main() {
  vec2 uv = palm_uv();
  // The strings: where t = u * strings - v * turns is a whole number (a helix round the trunk, its pitch the turns;
  // with no turns, rings round it). The bulbs along each, a set number to a unit of v.
  float t = uv.x * pb.x - uv.y * pb.y;
  float string_id = floor(t + 0.5);
  float across = t - string_id;
  float along = uv.y * pb.z + 0.37 * string_id;  // (each string's bulbs a little apart from the next's)
  float bulb_id = floor(along + 0.5);
  float a = along - bulb_id;
  vec2 d = vec2(across / max(pc.x, 1e-3), a / max(pc.y, 1e-3));
  float r = length(d);
  // (Softened by the pixel's own size, so a far bulb stays a soft dot and does not shimmer.)
  float w = max(fwidth(r), 1e-3);
  float core = 1.0 - smoothstep(1.0 - w, 1.0 + w, r);
  float halo = exp(-r * r * 0.9) * pc.z;
  if (core + halo < 0.004) discard;
  float h = h11(string_id * 57.13 + bulb_id * 3.71 + 0.5);
  int pick = int(h * 4.0) & 3;
  vec3 colour = pick == 0 ? vec3(1.0, 0.10, 0.07) : pick == 1 ? vec3(1.0, 0.70, 0.16)
              : pick == 2 ? vec3(0.18, 0.38, 1.0) : vec3(0.12, 1.0, 0.22);
  // Each twinkling slowly on its own beat (as the tinsel's bulbs).
  float beat = fract(h * 13.0) * 6.2831853;
  float glow = 2.6 * (0.25 + 0.75 * smoothstep(-0.4, 0.9, sin(pa.x * (0.8 + 0.5 * fract(h * 7.0)) + beat)));
  out_color = vec4(colour * glow * pa.y * (core + halo * 0.5), 1.0);
}
