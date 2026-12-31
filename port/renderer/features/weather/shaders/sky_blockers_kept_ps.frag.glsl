#version 450
// The tops the last blocker map had and the view has not shown since, drawn into the new map's depth (D668,
// Sky::CarryBlockers). Both maps are seen straight down, a whole number of texels apart.
//
// NativeXRenderer 0.4.8.14's (sky.cpp, kCarryPS; MIT, Copyright (c) 2026 Gustavo Garcia).
layout(set = 0, binding = 0) uniform CarryConstants {
  vec4 shift;        // x, y the new map's middle less the last one's (texels), z its size, w how many views
  vec4 place;        // the new map's middle (x, z), a texel (m)
  vec4 heights;      // its lowest height and range, the last one's
  vec4 views[48];
};
layout(set = 0, binding = 1) uniform sampler2D lastTex;
void main() {
  ivec2 at = ivec2(gl_FragCoord.xy), from = at + ivec2(round(shift.xy));
  int n = int(shift.z);
  if (any(lessThan(from, ivec2(0))) || any(greaterThanEqual(from, ivec2(n)))) discard;
  float z = texelFetch(lastTex, from, 0).r;
  if (z <= 0.0) discard;
  vec4 p = vec4(place.x + (gl_FragCoord.x - 0.5 * shift.z) * place.z, heights.z + z * heights.w,
                place.y + (gl_FragCoord.y - 0.5 * shift.z) * place.z, 1.0);
  bool shown = true;
  for (int i = 0; i < int(shift.w) && shown; ++i) {
    float w = dot(views[i * 3 + 2], p);
    vec2 uv = vec2(dot(views[i * 3], p), dot(views[i * 3 + 1], p)) / max(w, 1e-3);
    shown = w > 0.5 && all(greaterThan(uv, vec2(0.01))) && all(lessThan(uv, vec2(0.99)));
  }
  if (shown) discard;
  float d = (p.y - heights.x) / heights.y;
  if (d <= 0.0 || d >= 1.0) discard;
  gl_FragDepth = d;
}
