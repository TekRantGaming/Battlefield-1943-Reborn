
layout(local_size_x = 8, local_size_y = 8) in;
layout(set = 0, binding = 1) uniform sampler2D g_srcGi;
layout(set = 0, binding = 2) uniform sampler2D g_srcDenoiseDepth;     // working view space depth (mip 0)
layout(set = 0, binding = 3) uniform usampler2D g_srcDenoiseNormals;
layout(set = 0, binding = 4) uniform sampler2D g_srcRawDepth;         // working stored depth (sky test)
layout(set = 0, binding = 5, rgba16f) uniform writeonly image2D g_outGi;

vec3 LoadNormalAt(ivec2 pos) {
  uint packedInput = texelFetch(g_srcDenoiseNormals, pos, 0).x;
  vec3 n = XeGTAO_R11G11B10_UNORM_to_FLOAT3(packedInput) * 2.0 - 1.0;
  float l = length(n);
  return l > 1e-4 ? n / l : vec3(0.0, 0.0, -1.0);
}

void main() {
  uvec2 pix = gl_GlobalInvocationID.xy;
  if (any(greaterThanEqual(pix, kk_Working.zw))) return;
  vec4 centre = SsgiFinite(texelFetch(g_srcGi, ivec2(pix), 0));
  if (any(greaterThanEqual(pix, kk_Working.xy)) || IsSky(texelFetch(g_srcRawDepth, ivec2(pix), 0).x)) {
    imageStore(g_outGi, ivec2(pix), centre);
    return;
  }
  float z = texelFetch(g_srcDenoiseDepth, ivec2(pix), 0).x;
  if (BeyondDistance(vec2(pix), z)) {
    imageStore(g_outGi, ivec2(pix), vec4(0.0, 0.0, 0.0, 1.0));
    return;
  }
  vec3 N = LoadNormalAt(ivec2(pix));
  int stepPx = int(kk_Mode.w);
  ivec2 last = ivec2(kk_Working.xy) - 1;
  const float kKernel[3] = float[3](0.375, 0.25, 0.0625);
  vec4 sum = vec4(0.0);
  float weight = 0.0;
  for (int j = -2; j <= 2; ++j) {
    for (int i = -2; i <= 2; ++i) {
      // Two-slice levels use a compact 3x3 kernel; High keeps the 5x5 one.
      if (kk_Gather.x <= 2.0 && (abs(i) == 2 || abs(j) == 2)) continue;
      ivec2 q = ivec2(pix) + ivec2(i, j) * stepPx;
      if (any(lessThan(q, ivec2(0))) || any(greaterThan(q, last))) continue;
      float zq = texelFetch(g_srcDenoiseDepth, q, 0).x;
      vec3 Nq = LoadNormalAt(q);
      float w = kKernel[abs(i)] * kKernel[abs(j)];
      w *= exp(-abs(zq - z) / max(z * 0.03 * float(stepPx), 1e-5));
      float nd = clamp(dot(N, Nq), 0.0, 1.0);
      nd *= nd;
      nd *= nd;
      w *= nd * nd;
      if (IsSky(texelFetch(g_srcRawDepth, q, 0).x) || !(w > 0.0)) continue;  // the sky has no light to share
      sum += SsgiFinite(texelFetch(g_srcGi, q, 0)) * w;
      weight += w;
    }
  }
  imageStore(g_outGi, ivec2(pix), SsgiFinite(weight > 1e-6 ? sum / weight : centre));
}
