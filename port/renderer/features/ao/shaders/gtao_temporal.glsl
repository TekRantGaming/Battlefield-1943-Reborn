
layout(local_size_x = 8, local_size_y = 8) in;
layout(set = 0, binding = 1) uniform sampler2D g_srcSpatialAO;
layout(set = 0, binding = 2) uniform sampler2D g_srcTemporalSceneDepth;
layout(set = 0, binding = 3) uniform sampler2D g_srcHistoryAO;
layout(set = 0, binding = 4) uniform sampler2D g_srcHistoryDepth;
layout(set = 0, binding = 5, r32f) uniform writeonly image2D g_outTemporalAO;
layout(set = 0, binding = 6, r32f) uniform writeonly image2D g_outTemporalDepth;

void main() {
  ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
  if (any(greaterThanEqual(pixel, kk_Source.zw))) return;
  float stored = texelFetch(g_srcTemporalSceneDepth, kk_Source.xy + pixel, 0).x;
  float current = texelFetch(g_srcSpatialAO, pixel, 0).x;
  imageStore(g_outTemporalDepth, pixel, vec4(stored));
  float result = current;
  if (kk_Temporal.x > 0.0 && !IsSky(stored)) {
    // The pixel's centre in clip space (D3D's: y up), then in the last frame's picture.
    vec2 size = vec2(kk_Source.zw);
    vec2 uv = (vec2(pixel) + 0.5) / size;
    vec4 clip = vec4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, (stored - kk_DepthRange.y) / kk_DepthRange.x, 1.0);
    vec4 prev = vec4(dot(kk_Reprojection[0], clip), dot(kk_Reprojection[1], clip), dot(kk_Reprojection[2], clip),
                     dot(kk_Reprojection[3], clip));
    vec2 prevNdc = prev.xy / max(prev.w, 1e-6);
    vec2 prevPixel = vec2(prevNdc.x * 0.5 + 0.5, 0.5 - prevNdc.y * 0.5) * size - 0.5;
    // Large camera jumps are cuts. There is no history outside the last picture.
    if (prev.w > 1e-6 && all(greaterThanEqual(prevPixel, vec2(0.0))) && all(lessThanEqual(prevPixel, size - 1.0)) &&
        all(lessThan(abs(prevPixel - vec2(pixel)), size * 0.25))) {
      float expected = prev.z / prev.w * kk_DepthRange.x + kk_DepthRange.y;
      float expectedZ = kk_Temporal.y / (kk_Temporal.z - expected);
      float sum = 0.0, weight = 0.0;
      ivec2 base = ivec2(floor(prevPixel));
      vec2 f = fract(prevPixel);
      for (int j = 0; j < 4; ++j) {
        ivec2 o = ivec2(j & 1, j >> 1);
        ivec2 q = min(base + o, kk_Source.zw - 1);
        float depth = texelFetch(g_srcHistoryDepth, q, 0).x;
        float z = kk_Temporal.y / (kk_Temporal.z - depth);
        float w = (o.x != 0 ? f.x : 1.0 - f.x) * (o.y != 0 ? f.y : 1.0 - f.y);
        if (expectedZ > 0.0 && z > 0.0 && abs(z - expectedZ) < max(0.002, expectedZ * 0.01)) {
          sum += texelFetch(g_srcHistoryAO, q, 0).x * w;
          weight += w;
        }
      }
      if (weight > 0.5) {
        float lo = current, hi = current;
        for (int y = -1; y <= 1; ++y) {
          for (int x = -1; x <= 1; ++x) {
            ivec2 q = clamp(pixel + ivec2(x, y), ivec2(0), kk_Source.zw - 1);
            float value = texelFetch(g_srcSpatialAO, q, 0).x;
            lo = min(lo, value);
            hi = max(hi, value);
          }
        }
        result = mix(current, clamp(sum / weight, lo, hi), kk_Temporal.x);
      }
    }
  }
  imageStore(g_outTemporalAO, pixel, vec4(clamp(result, 0.0, 1.0)));
}
