
layout(local_size_x = 8, local_size_y = 8) in;
layout(set = 0, binding = 1) uniform usampler2D g_srcFinalAOTerm;
layout(set = 0, binding = 2) uniform sampler2D g_srcOutputDepth;  // the scene's stored depth
layout(set = 0, binding = 3) uniform sampler2D g_srcViewDepth;    // the working view-space depth (mip 0)
layout(set = 0, binding = 4, r32f) uniform writeonly image2D g_outOcclusion;

float ViewDepth(float stored) {
  return XeGTAO_ScreenSpaceToViewSpaceDepth(stored, g_GTAOConsts);
}

void main() {
  ivec2 id = ivec2(gl_GlobalInvocationID.xy);
  if (any(greaterThanEqual(id, kk_Source.zw))) return;
  float stored = texelFetch(g_srcOutputDepth, kk_Source.xy + id, 0).x;
  float ao = 1.0;
  if (!IsSky(stored)) {
    if (kk_Params.x < 1.5) {
      ao = float(texelFetch(g_srcFinalAOTerm, id, 0).x) / 255.0;
    } else {
      float z = ViewDepth(stored);
      vec2 f = vec2(id) * 0.5;
      ivec2 base = ivec2(floor(f));
      vec2 t = f - vec2(base);
      ivec2 last = ivec2(kk_Working.xy) - 1;
      float total = 0.0, weight = 0.0;
      for (int j = 0; j < 4; ++j) {
        ivec2 o = ivec2(j & 1, j >> 1);
        ivec2 q = clamp(base + o, ivec2(0), last);
        float bilinear = (o.x != 0 ? t.x : 1.0 - t.x) * (o.y != 0 ? t.y : 1.0 - t.y);
        float dz = abs(texelFetch(g_srcViewDepth, q, 0).x - z) / max(z, 1e-6);
        float w = (bilinear + 1e-3) / (1e-3 + dz * 50.0);
        total += float(texelFetch(g_srcFinalAOTerm, q, 0).x) / 255.0 * w;
        weight += w;
      }
      ao = weight > 0.0 ? total / weight : 1.0;
    }
    // KK's distance fade (native_ao_fade).
    if (kk_Fade.x > 0.0) ao = mix(1.0, ao, clamp(1.0 - ViewDepth(stored) / kk_Fade.x, 0.0, 1.0));
  }
  imageStore(g_outOcclusion, id, vec4(clamp(ao, 0.0, 1.0)));
}
