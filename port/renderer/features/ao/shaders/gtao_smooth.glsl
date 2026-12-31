
layout(local_size_x = XE_GTAO_NUMTHREADS_X, local_size_y = XE_GTAO_NUMTHREADS_Y) in;
layout(set = 0, binding = 1) uniform usampler2D g_srcSmoothNormals;
layout(set = 0, binding = 2) uniform sampler2D g_srcSmoothDepth;  // the working view-space depth (mip 0)
layout(set = 0, binding = 3, r32ui) uniform writeonly uimage2D g_outSmoothNormals;

vec3 UnpackNormal(uint packedNormal) {
  return normalize(XeGTAO_R11G11B10_UNORM_to_FLOAT3(packedNormal) * 2.0 - 1.0);
}

void main() {
  ivec2 pix = ivec2(gl_GlobalInvocationID.xy);
  ivec2 dir = GTAO_SMOOTH_DIR;
  if (any(greaterThanEqual(pix, ivec2(kk_Working.zw)))) return;
  uint packedNormal = texelFetch(g_srcSmoothNormals, pix, 0).x;
  float z0 = texelFetch(g_srcSmoothDepth, pix, 0).x;
  // View units per working pixel at this depth; the radius in pixels shrinks with distance.
  float pixelSize = z0 * g_GTAOConsts.NDCToViewMul_x_PixelSize.x;
  float radius = min(kk_Smooth.x, kk_Smooth.y / max(pixelSize, 1e-9));
  if (radius < 1.0) {
    imageStore(g_outSmoothNormals, pix, uvec4(packedNormal));
    return;
  }
  vec3 n0 = UnpackNormal(packedNormal);
  vec3 p0 = XeGTAO_ComputeViewspacePosition((vec2(pix) + 0.5) * g_GTAOConsts.ViewportPixelSize, z0, g_GTAOConsts);
  vec3 viewDir = normalize(p0);
  float stride = radius * 0.25;
  ivec2 last = ivec2(kk_Working.xy) - 1;
  vec3 sum = n0;
  for (int i = 1; i <= 4; ++i) {
    float gauss = exp(-0.0625 * float(i * i));  // exp(-(i/4)^2)
    for (int side = -1; side <= 1; side += 2) {
      // The outermost pixels' rebuilt normals see the repeated edge: no taps there or beyond.
      ivec2 q = pix + dir * int(round(float(side * i) * stride));
      if (any(lessThan(q, ivec2(1))) || any(greaterThanEqual(q, last))) continue;
      float zq = texelFetch(g_srcSmoothDepth, q, 0).x;
      vec3 nq = UnpackNormal(texelFetch(g_srcSmoothNormals, q, 0).x);
      vec3 pq = XeGTAO_ComputeViewspacePosition((vec2(q) + 0.5) * g_GTAOConsts.ViewportPixelSize, zq, g_GTAOConsts);
      vec3 d = pq - p0;
      // Across a crease of angle a, a point past it lies at most sin(a) of its distance off this plane. A depth
      // step (a silhouette, an arm in front of the body) is mostly off-plane even with parallel normals: the
      // larger of the two pixels' views decides.
      float len = max(length(d), 1e-6 * z0);
      float offPlane = max(abs(dot(n0, d)), abs(dot(nq, d))) / len;
      // Seen at a grazing angle a surface behind is not far off that plane, but the step to it runs along the
      // view ray: within 15 degrees of it is a depth step.
      float alongView = abs(dot(d, viewDir)) / len;
      float wPlane = clamp((kk_Smooth2.y - offPlane) / (kk_Smooth2.y - kk_Smooth2.x), 0.0, 1.0) *
                     clamp((0.966 - alongView) / (0.966 - 0.906), 0.0, 1.0);
      float wNormal = clamp((dot(n0, nq) - kk_Smooth.w) / (kk_Smooth.z - kk_Smooth.w), 0.0, 1.0);
      sum += nq * (gauss * wPlane * wNormal);
    }
  }
  imageStore(g_outSmoothNormals, pix,
             uvec4(XeGTAO_FLOAT3_to_R11G11B10_UNORM(clamp(normalize(sum) * 0.5 + 0.5, 0.0, 1.0))));
}
