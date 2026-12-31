
layout(set = 0, binding = 1) uniform sampler2D g_srcOcclusion;
layout(set = 0, binding = 2) uniform sampler2D g_srcKeepOut;
layout(location = 0) out vec4 out_color;
void main() {
  ivec2 q = ivec2(gl_FragCoord.xy) - kk_Source.xy;
  float ao = 1.0;
  if (all(greaterThanEqual(q, ivec2(0))) && all(lessThan(q, kk_Source.zw))) ao = texelFetch(g_srcOcclusion, q, 0).x;
  if (kk_Fade.z > 0.5 && texelFetch(g_srcKeepOut, ivec2(gl_FragCoord.xy), 0).x > 0.5) ao = 1.0;
  // Nothing occluded (the sky, and past the fade: exactly 1) leaves the colour as it is under the blend (times 1), so
  // it is not blended at all (the Night Ops performance pass, 20 Nov 2026: at night much of the picture is sky).
  if (ao >= 1.0 && kk_Fade.y < 0.5) discard;
  out_color = vec4(ao, ao, ao, 1.0);
}
