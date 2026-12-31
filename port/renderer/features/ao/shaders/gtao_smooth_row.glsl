
// gtao_smooth.glsl for 64 pixels at a time. They lie side by side along the direction that is smoothed, so nearly all
// their taps fall on the same pixels: those are read and unpacked once, into memory that the 64 share. A tap goes at most
// GTAO_SMOOTH_REACH pixels far (Gtao::apply asks for this form only then). The rules and the numbers are the same.
#define GTAO_SMOOTH_REACH 32
#if GTAO_SMOOTH_ALONG == 0
layout(local_size_x = 64, local_size_y = 1) in;
#else
layout(local_size_x = 1, local_size_y = 64) in;
#endif
layout(set = 0, binding = 1) uniform usampler2D g_srcSmoothNormals;
layout(set = 0, binding = 2) uniform sampler2D g_srcSmoothDepth;  // the working view-space depth (mip 0)
layout(set = 0, binding = 3, r32ui) uniform writeonly uimage2D g_outSmoothNormals;

shared vec4 g_row[64 + 2 * GTAO_SMOOTH_REACH];  // the normal, and the view depth

vec3 UnpackNormal(uint packedNormal) {
  return normalize(XeGTAO_R11G11B10_UNORM_to_FLOAT3(packedNormal) * 2.0 - 1.0);
}

void Read(int slot, ivec2 first, ivec2 dir, ivec2 last) {
  int reach = int(ceil(kk_Smooth.x));
  if (slot < GTAO_SMOOTH_REACH - reach || slot > 63 + GTAO_SMOOTH_REACH + reach) return;  // nobody asks for it
  ivec2 at = clamp(first + dir * (slot - GTAO_SMOOTH_REACH), ivec2(0), last);
  g_row[slot] = vec4(UnpackNormal(texelFetch(g_srcSmoothNormals, at, 0).x), texelFetch(g_srcSmoothDepth, at, 0).x);
}

void main() {
  const ivec2 dir = GTAO_SMOOTH_ALONG == 0 ? ivec2(1, 0) : ivec2(0, 1);
  ivec2 pix = ivec2(gl_GlobalInvocationID.xy);
  int here = int(gl_LocalInvocationIndex);
  ivec2 first = pix - dir * here;
  Read(here, first, dir, ivec2(kk_Working.zw) - 1);
  Read(here + 64, first, dir, ivec2(kk_Working.zw) - 1);
  memoryBarrierShared();
  barrier();
  if (any(greaterThanEqual(pix, ivec2(kk_Working.zw)))) return;

  here += GTAO_SMOOTH_REACH;
  vec3 n0 = g_row[here].xyz;
  float z0 = g_row[here].w;
  // View units per working pixel at this depth; the radius in pixels shrinks with distance.
  float pixelSize = z0 * g_GTAOConsts.NDCToViewMul_x_PixelSize.x;
  float radius = min(kk_Smooth.x, kk_Smooth.y / max(pixelSize, 1e-9));
  if (radius < 1.0) {
    imageStore(g_outSmoothNormals, pix, uvec4(texelFetch(g_srcSmoothNormals, pix, 0).x));
    return;
  }
  vec3 p0 = XeGTAO_ComputeViewspacePosition((vec2(pix) + 0.5) * g_GTAOConsts.ViewportPixelSize, z0, g_GTAOConsts);
  vec3 viewDir = normalize(p0);
  float stride = radius * 0.25;
  ivec2 last = ivec2(kk_Working.xy) - 1;
  vec3 sum = n0;
  [[unroll]] for (int k = 0; k < 8; ++k) {
    const float kGauss[4] = float[4](exp(-0.0625), exp(-0.25), exp(-0.5625), exp(-1.0));  // exp(-(i/4)^2)
    int away = int(round(float((k & 1) == 0 ? -(k / 2 + 1) : k / 2 + 1) * stride));
    ivec2 q = pix + dir * away;
    vec4 tap = g_row[clamp(here + away, 0, 63 + 2 * GTAO_SMOOTH_REACH)];
    vec3 pq = XeGTAO_ComputeViewspacePosition((vec2(q) + 0.5) * g_GTAOConsts.ViewportPixelSize, tap.w, g_GTAOConsts);
    vec3 d = pq - p0;
    float len = max(length(d), 1e-6 * z0);
    float offPlane = max(abs(dot(n0, d)), abs(dot(tap.xyz, d))) / len;
    float alongView = abs(dot(d, viewDir)) / len;
    float wPlane = clamp((kk_Smooth2.y - offPlane) / (kk_Smooth2.y - kk_Smooth2.x), 0.0, 1.0) *
                   clamp((0.966 - alongView) / (0.966 - 0.906), 0.0, 1.0);
    float wNormal = clamp((dot(n0, tap.xyz) - kk_Smooth.w) / (kk_Smooth.z - kk_Smooth.w), 0.0, 1.0);
    // The outermost pixels' rebuilt normals see the repeated edge: no taps there or beyond.
    bool inside = !(any(lessThan(q, ivec2(1))) || any(greaterThanEqual(q, last)));
    if (inside) sum += tap.xyz * (kGauss[k / 2] * wPlane * wNormal);
  }
  imageStore(g_outSmoothNormals, pix,
             uvec4(XeGTAO_FLOAT3_to_R11G11B10_UNORM(clamp(normalize(sum) * 0.5 + 0.5, 0.0, 1.0))));
}
