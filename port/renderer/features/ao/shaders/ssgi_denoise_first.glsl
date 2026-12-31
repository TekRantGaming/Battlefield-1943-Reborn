
layout(local_size_x = 8, local_size_y = 8) in;
layout(set = 0, binding = 1) uniform sampler2D g_srcGi;
layout(set = 0, binding = 2) uniform sampler2D g_srcDenoiseDepth;     // working view space depth (mip 0)
layout(set = 0, binding = 3) uniform usampler2D g_srcDenoiseNormals;
layout(set = 0, binding = 4) uniform sampler2D g_srcRawDepth;         // working stored depth (sky test)
layout(set = 0, binding = 5, rgba16f) uniform writeonly image2D g_outGi;

vec3 NormalOf(uint packedInput) {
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
  vec3 N = NormalOf(texelFetch(g_srcDenoiseNormals, ivec2(pix), 0).x);
  int stepPx = int(kk_Mode.w);
  ivec2 last = ivec2(kk_Working.xy) - 1;
  const float kKernel[3] = float[3](0.375, 0.25, 0.0625);
  // Our form (NOTICE.md) of the compact 3x3 kernel, which all levels but High have: every pixel around is read first,
  // and one outside the picture counts for nothing. The 5x5 one stays with the original's form.
  float depths[9], stored[9];
  uint normals[9];
  vec4 light[9];
  bool inside[9];
  [[unroll]] for (int k = 0; k < 9; ++k) {
    ivec2 q = ivec2(pix) + ivec2(k % 3 - 1, k / 3 - 1) * stepPx;
    inside[k] = all(greaterThanEqual(q, ivec2(0))) && all(lessThanEqual(q, last));
    q = clamp(q, ivec2(0), last);
    depths[k] = texelFetch(g_srcDenoiseDepth, q, 0).x;
    normals[k] = texelFetch(g_srcDenoiseNormals, q, 0).x;
    stored[k] = texelFetch(g_srcRawDepth, q, 0).x;
    light[k] = texelFetch(g_srcGi, q, 0);
  }
  vec4 sum = vec4(0.0);
  float weight = 0.0;
  [[unroll]] for (int k = 0; k < 9; ++k) {
    vec3 Nq = NormalOf(normals[k]);
    float w = kKernel[abs(k % 3 - 1)] * kKernel[abs(k / 3 - 1)];
    w *= exp(-abs(depths[k] - z) / max(z * 0.03 * float(stepPx), 1e-5));
    float nd = clamp(dot(N, Nq), 0.0, 1.0);
    nd *= nd;
    nd *= nd;
    w *= nd * nd;
    bool used = inside[k] && !IsSky(stored[k]) && w > 0.0;  // the sky has no light to share
    sum = used ? sum + SsgiFinite(light[k]) * w : sum;
    weight = used ? weight + w : weight;
  }
  imageStore(g_outGi, ivec2(pix), SsgiFinite(weight > 1e-6 ? sum / weight : centre));
}
