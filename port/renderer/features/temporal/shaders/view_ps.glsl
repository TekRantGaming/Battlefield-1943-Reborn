// The camera's motion of each pixel, from this frame's place to the last frame's in pixels, and the depth kept. The
// game's depth is one over the distance through all its slices, 1 at 0.1 m and 0 at 6000 m, which upscalers take as is.
layout(location = 0) out vec2 out_motion;
layout(location = 1) out float out_depth;
void main() {
  const ivec2 pixel = ivec2(gl_FragCoord.xy);
  out_depth = texelFetch(depthTex, pixel, 0).r;
  out_motion = vec2(0.0);
  if (size.z < 0.5) return;
  const float z = (out_depth - slice.x) / (slice.y - slice.x);
  const vec2 uv = (gl_FragCoord.xy - slice.zw) / size.xy;
  const vec4 last = reprojection * vec4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, z, 1.0);
  if (last.w <= 1e-4) return;  // behind the last frame's camera
  const vec2 last_uv = vec2(last.x / last.w * 0.5 + 0.5, 0.5 - last.y / last.w * 0.5);
  out_motion = to_half(clamp((last_uv - uv) * size.xy, -size.xy, size.xy));
}
