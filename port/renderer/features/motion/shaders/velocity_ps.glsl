
layout(set = 0, binding = 1) uniform sampler2D depthTex;
layout(set = 0, binding = 2) uniform sampler2D worldTex;
layout(location = 0) out vec2 out_motion;
void main() {
  const ivec2 pixel = ivec2(gl_FragCoord.xy);
  out_motion = vec2(0.0);
  if (depth.z < 0.5 || any(greaterThanEqual(vec2(pixel), size.zw))) return;
  float stored = texelFetch(depthTex, pixel, 0).r;
  float z;
  if (depth.w > 0.5) {
    const float world = texelFetch(worldTex, pixel, 0).r;
    if (depth.x > depth.y ? stored > world : stored < world) return;  // the weapon, nearer than the world
    z = (world - depth.x) / (depth.y - depth.x);
    if (!(z <= 1.0)) return;
    z = max(z, -1.0e4);
  } else {
    z = (stored - depth.x) / (depth.y - depth.x);
    if (z < 0.0 || z > 1.0) return;
  }
  const vec2 uv = (vec2(pixel) + 0.5) / size.zw;
  const vec4 last = reprojection * vec4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, z, 1.0);
  // D901: a point barely in front of last frame's camera (w tiny) gave a motion past the 16-bit float's range, an
  // infinity whose blur below came out NaN (a black or white pixel, then carried on by the antialiasing's history on
  // drivers whose min/max/clamp keep a NaN). Such points kept still, and no motion longer than the screen.
  if (last.w <= 1e-4) return;
  const vec2 last_uv = vec2(last.x / last.w * 0.5 + 0.5, 0.5 - last.y / last.w * 0.5);
  out_motion = clamp((last_uv - uv) * size.zw, -size.zw, size.zw);
}
