
layout(local_size_x = 8, local_size_y = 8) in;
layout(set = 0, binding = 1) uniform sampler2D g_srcGi;
layout(set = 0, binding = 2) uniform sampler2D g_srcHistory;       // last frame's accumulated light (working size)
layout(set = 0, binding = 3) uniform sampler2D g_srcHistoryDepth;  // last frame's view space depth (working size)
layout(set = 0, binding = 4) uniform sampler2D g_srcRawDepth;      // this frame's working stored depth
layout(set = 0, binding = 5, rgba16f) uniform writeonly image2D g_outGi;

void main() {
  uvec2 pix = gl_GlobalInvocationID.xy;
  if (any(greaterThanEqual(pix, kk_Working.zw))) return;
  vec4 current = SsgiFinite(texelFetch(g_srcGi, ivec2(pix), 0));
  float stored = texelFetch(g_srcRawDepth, ivec2(pix), 0).x;
  if (kk_Extra.z < 0.5 || any(greaterThanEqual(pix, kk_Working.xy)) || IsSky(stored) ||
      BeyondDistance(vec2(pix), XeGTAO_ScreenSpaceToViewSpaceDepth(stored, g_GTAOConsts))) {
    imageStore(g_outGi, ivec2(pix), current);
    return;
  }
  // Working pixel i is picture pixel step * i: its centre in this frame's clip space, then in last frame's.
  float stepSize = kk_Params.x;
  vec2 size = vec2(kk_Source.zw);
  vec2 uv = (vec2(pix) * stepSize + 0.5) / size;
  vec4 clip = vec4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, (stored - kk_DepthRange.y) / kk_DepthRange.x, 1.0);
  vec4 prev = vec4(dot(kk_Reprojection[0], clip), dot(kk_Reprojection[1], clip), dot(kk_Reprojection[2], clip),
                   dot(kk_Reprojection[3], clip));
  if (abs(prev.w) <= 1e-9) {
    imageStore(g_outGi, ivec2(pix), current);
    return;
  }
  vec3 pn = prev.xyz / prev.w;
  vec2 prevPicture = vec2(pn.x * 0.5 + 0.5, 0.5 - pn.y * 0.5) * size - 0.5;  // picture pixels (centres at .0)
  vec2 pw = prevPicture / stepSize;                                          // working pixels (centres at .0)
  if (any(lessThan(pw, vec2(-0.5))) || any(greaterThan(pw, vec2(kk_Working.xy) - 0.5))) {
    imageStore(g_outGi, ivec2(pix), current);
    return;
  }
  // The point's view depth then, from its clip z through last frame's depth unpack.
  float expected = pn.z * kk_DepthRange.x + kk_DepthRange.y;
  float prevZ = kk_DepthRange.z / (kk_DepthRange.w - expected);
  ivec2 base = ivec2(floor(pw));
  vec2 t = pw - vec2(base);
  ivec2 last = ivec2(kk_Working.xy) - 1;
  vec4 history = vec4(0.0);
  float weight = 0.0;
  for (int j = 0; j < 4; ++j) {
    ivec2 o = ivec2(j & 1, j >> 1);
    ivec2 c = clamp(base + o, ivec2(0), last);
    float bilinear = (o.x != 0 ? t.x : 1.0 - t.x) * (o.y != 0 ? t.y : 1.0 - t.y);
    float hz = texelFetch(g_srcHistoryDepth, c, 0).x;
    if (prevZ > 0.0 && abs(hz - prevZ) <= 0.05 * prevZ) {  // (a branch: a NaN times a weight of 0 stays NaN)
      history += SsgiFinite(texelFetch(g_srcHistory, c, 0)) * bilinear;
      weight += bilinear;
    }
  }
  if (weight < 0.25) {
    imageStore(g_outGi, ivec2(pix), current);  // a surface the camera did not see last frame
    return;
  }
  history /= weight;
  vec4 lo = current, hi = current;
  for (int k = 0; k < 9; ++k) {
    ivec2 q = clamp(ivec2(pix) + ivec2(k % 3 - 1, k / 3 - 1), ivec2(0), last);
    vec4 v = SsgiFinite(texelFetch(g_srcGi, q, 0));
    lo = min(lo, v);
    hi = max(hi, v);
  }
  vec4 pad = (hi - lo) * 0.5;
  history = clamp(history, lo - pad, hi + pad);
  imageStore(g_outGi, ivec2(pix), SsgiFinite(mix(history, current, kk_Extra.w)));
}
