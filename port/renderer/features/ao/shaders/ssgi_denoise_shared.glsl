// ssgi_denoise.glsl's 5x5 kernel for 16 x 16 pixels at a time, for steps of 1 and 2 pixels. Their taps fall on the same
// pixels, and those are read once, into memory that the 256 share: 1.6 or 2.3 reads a pixel where each read 25. With a
// step of 4 the border is so wide that nothing is won, on AMD's cards something lost. The rules and the numbers are the
// same.
#define SSGI_SIDE 24  // 16 and two steps of 2 at either end
layout(local_size_x = 16, local_size_y = 16) in;
layout(set = 0, binding = 1) uniform sampler2D g_srcGi;
layout(set = 0, binding = 2) uniform sampler2D g_srcDenoiseDepth;     // working view space depth (mip 0)
layout(set = 0, binding = 3) uniform usampler2D g_srcDenoiseNormals;
layout(set = 0, binding = 4) uniform sampler2D g_srcRawDepth;         // working stored depth (sky test)
layout(set = 0, binding = 5, rgba16f) uniform writeonly image2D g_outGi;

shared uvec2 g_light[SSGI_SIDE * SSGI_SIDE];  // as it is stored
shared vec4 g_place[SSGI_SIDE * SSGI_SIDE];   // the normal, the view depth (below 0: no light there)

vec3 NormalOf(uint packedInput) {
  vec3 n = XeGTAO_R11G11B10_UNORM_to_FLOAT3(packedInput) * 2.0 - 1.0;
  float l = length(n);
  return l > 1e-4 ? n / l : vec3(0.0, 0.0, -1.0);
}

vec4 LightOf(uvec2 tap) {
  return vec4(unpackHalf2x16(tap.x), unpackHalf2x16(tap.y));
}

void Read(int i, int side, ivec2 first, ivec2 last) {
  ivec2 at = ivec2(i % side, i / side);
  ivec2 q = first + at;
  uvec2 tap = uvec2(0u);
  vec4 place = vec4(0.0, 0.0, 0.0, -1.0);
  if (all(greaterThanEqual(q, ivec2(0))) && all(lessThanEqual(q, last))) {
    vec4 light = texelFetch(g_srcGi, q, 0);
    float stored = texelFetch(g_srcRawDepth, q, 0).x;
    float z = texelFetch(g_srcDenoiseDepth, q, 0).x;
    uint normal = texelFetch(g_srcDenoiseNormals, q, 0).x;
    light = SsgiFinite(light);
    tap = uvec2(packHalf2x16(light.xy), packHalf2x16(light.zw));
    place = vec4(NormalOf(normal), IsSky(stored) ? -1.0 : z);
  }
  g_light[at.y * SSGI_SIDE + at.x] = tap;
  g_place[at.y * SSGI_SIDE + at.x] = place;
}

void main() {
  int stepPx = int(kk_Mode.w);
  ivec2 last = ivec2(kk_Working.xy) - 1;
  ivec2 pix = ivec2(gl_GlobalInvocationID.xy);
  int side = 16 + 4 * stepPx;
  for (int i = int(gl_LocalInvocationIndex); i < side * side; i += 256) {
    Read(i, side, ivec2(gl_WorkGroupID.xy) * 16 - 2 * stepPx, last);
  }
  memoryBarrierShared();
  barrier();
  if (any(greaterThanEqual(pix, ivec2(kk_Working.zw)))) return;
  if (any(greaterThan(pix, last))) {
    imageStore(g_outGi, pix, SsgiFinite(texelFetch(g_srcGi, pix, 0)));
    return;
  }

  int middle = (int(gl_LocalInvocationID.y) + 2 * stepPx) * SSGI_SIDE + int(gl_LocalInvocationID.x) + 2 * stepPx;
  vec4 here = g_place[middle];
  float z = here.w;
  vec4 centre = LightOf(g_light[middle]);
  if (z < 0.0) {
    imageStore(g_outGi, pix, centre);
    return;
  }
  if (BeyondDistance(vec2(pix), z)) {
    imageStore(g_outGi, pix, vec4(0.0, 0.0, 0.0, 1.0));
    return;
  }
  const float kKernel[3] = float[3](0.375, 0.25, 0.0625);
  float perDepth = -1.0 / max(z * 0.03 * float(stepPx), 1e-5);
  vec4 sum = vec4(0.0);
  float weight = 0.0;
  [[unroll]] for (int k = 0; k < 25; ++k) {
    ivec2 d = ivec2(k % 5 - 2, k / 5 - 2);
    int q = middle + (d.y * SSGI_SIDE + d.x) * stepPx;
    vec4 tap = g_place[q];
    float w = kKernel[abs(d.x)] * kKernel[abs(d.y)] * exp(abs(tap.w - z) * perDepth);
    float nd = clamp(dot(here.xyz, tap.xyz), 0.0, 1.0);
    nd *= nd;
    nd *= nd;
    w = tap.w >= 0.0 ? w * (nd * nd) : 0.0;
    sum += LightOf(g_light[q]) * w;
    weight += w;
  }
  imageStore(g_outGi, pix, SsgiFinite(weight > 1e-6 ? sum / weight : centre));
}
