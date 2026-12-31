
layout(set = 0, binding = 1) uniform sampler2D g_srcSceneCopy;   // the scene colour as it was (host pixels)
layout(set = 0, binding = 2) uniform sampler2D g_srcGiResult;    // the gathered light (working size)
layout(set = 0, binding = 3) uniform sampler2D g_srcWorkDepth;   // working view space depth (mip 0)
layout(set = 0, binding = 4) uniform sampler2D g_srcSceneDepth;  // the scene's stored depth (host pixels)
layout(location = 0) out vec4 out_color;

// The gathered light at a host pixel of the picture: the working pixels around it, bilinear and weighted by how
// close their depth is to this pixel's (as gtao_shaders.h's kOutput).
vec4 GiAt(ivec2 q, float z) {
  float stepSize = kk_Params.x;
  if (stepSize < 1.5) return SsgiFinite(texelFetch(g_srcGiResult, q, 0));
  vec2 f = vec2(q) / stepSize;
  ivec2 base = ivec2(floor(f));
  vec2 t = f - vec2(base);
  ivec2 last = ivec2(kk_Working.xy) - 1;
  vec4 total = vec4(0.0);
  float weight = 0.0;
  for (int j = 0; j < 4; ++j) {
    ivec2 o = ivec2(j & 1, j >> 1);
    ivec2 c = clamp(base + o, ivec2(0), last);
    float bilinear = (o.x != 0 ? t.x : 1.0 - t.x) * (o.y != 0 ? t.y : 1.0 - t.y);
    float dz = abs(texelFetch(g_srcWorkDepth, c, 0).x - z) / max(z, 1e-6);
    float w = (bilinear + 1e-3) / (1e-3 + dz * 50.0);
    total += SsgiFinite(texelFetch(g_srcGiResult, c, 0)) * w;
    weight += w;
  }
  return weight > 0.0 ? total / weight : vec4(0.0, 0.0, 0.0, 1.0);
}

void main() {
  ivec2 p = ivec2(gl_FragCoord.xy);
  ivec2 q = p - kk_Source.xy;
  float stored = texelFetch(g_srcSceneDepth, p, 0).x;
  // The pixels it leaves as they are (the sky, and past the light's reach) are not written at all: the target holds
  // the same colour the copy was made from (the Night Ops performance pass, 20 Nov 2026). kk_Extra.x 1: the old way.
  bool rewrite = (int(kk_Extra.x + 0.5) & 1) != 0;
  if (any(lessThan(q, ivec2(0))) || any(greaterThanEqual(q, kk_Source.zw)) || IsSky(stored)) {
    if (!rewrite) discard;
    out_color = texelFetch(g_srcSceneCopy, p, 0);  // outside the picture, or the sky
    return;
  }
  vec4 colour = texelFetch(g_srcSceneCopy, p, 0);
  float z = XeGTAO_ScreenSpaceToViewSpaceDepth(stored, g_GTAOConsts);
  float distanceFade = 1.0;
  if (kk_Distance.x > 0.0) {
    float cameraDistance = CameraDistance(vec2(q) / kk_Params.x, z);
    if (cameraDistance >= kk_Distance.x) {
      if (!rewrite) discard;
      out_color = colour;
      return;
    }
    distanceFade = 1.0 - smoothstep(kk_Distance.y, kk_Distance.x, cameraDistance);
  }
  vec4 gi = GiAt(q, z);
  float hiddenShare = clamp(1.0 - gi.a, 0.0, 1.0);
  vec3 lit = ToLinear(colour.rgb);
  vec3 A = max(ToLinear(kk_Ambient.rgb), vec3(1e-5));
  float limit = kk_Ambient.w;  // linear
  float scale = max(1.0, Luma(lit) / max(limit * Luma(A), 1e-7));
  vec3 albedo = min(lit / (A * scale), vec3(limit));
  float bounces = 1.0 / max(1.0 - Luma(albedo) * hiddenShare * kk_Shape.x, 0.4);
  vec3 bounce = gi.rgb * kk_Gather.w * bounces;
  vec3 delta = albedo * (bounce - A * hiddenShare * kk_Mode.x);
  delta = max(delta, -kk_Shape.y * lit);
  // The final addition bounded relative to this receiver's own linear colour, all channels together (the bounce's
  // hue kept): at most 75 % extra linear light (about 29 % display lift), even at high intensity.
  vec3 relative = max(delta, vec3(0.0)) / max(lit, vec3(1e-6));
  float largest = max(max(relative.r, relative.g), relative.b);
  delta = min(delta, vec3(0.0)) + max(delta, vec3(0.0)) * min(1.0, 0.75 / max(largest, 1e-6));
  // The fade after the receiver bound, so a saturated bounce cannot cancel it.
  delta *= distanceFade;
  bounce *= distanceFade;
  gi.a = mix(1.0, gi.a, distanceFade);
  vec3 result = ToGamma(lit + delta);
  int debugView = int(kk_Mode.y + 0.5);
  if (debugView == 1) {
    out_color = vec4(ToGamma(bounce), colour.a);
  } else if (debugView == 2) {
    out_color = vec4(clamp(0.5 + (result - colour.rgb) * 2.0, 0.0, 1.0), colour.a);
  } else if (debugView == 3) {
    out_color = vec4(gi.aaa, colour.a);
  } else {
    out_color = vec4(result, colour.a);
  }
}
