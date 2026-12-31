
layout(local_size_x = 8, local_size_y = 8) in;
layout(set = 0, binding = 1) uniform sampler2D g_srcViewDepth;   // view space depth, all five mips (point)
layout(set = 0, binding = 2) uniform usampler2D g_srcNormalmap;
layout(set = 0, binding = 3) uniform sampler2D g_srcRadiance;    // the source light, working size, five mips (linear)
layout(set = 0, binding = 4) uniform sampler2D g_srcRawDepth;    // the working stored depth (sky test)
layout(set = 0, binding = 5, rgba16f) uniform writeonly image2D g_outGi;

vec3 LoadNormalAt(ivec2 pos) {
  uint packedInput = texelFetch(g_srcNormalmap, pos, 0).x;
  vec3 n = XeGTAO_R11G11B10_UNORM_to_FLOAT3(packedInput) * 2.0 - 1.0;
  float l = length(n);
  return l > 1e-4 ? n / l : vec3(0.0, 0.0, -1.0);
}

// The slice's measure of light from its lower edge up to angle t (from the view vector, signed): the integral of
// cos(t - n) |sin t|. sinN, cosN: sin(n), cos(n).
float SliceMeasure(float t, float n, float sinN, float cosN) {
  float c = cos(2.0 * t - n) * 0.25, k = t * sinN * 0.5, z = cosN * 0.25;
  return t >= 0.0 ? (-c + k + z) : (c - k - z);
}

// The sectors between two heights u0 <= u1 (0 to 1), each edge rounded to the nearest boundary: a sliver covers
// nothing, so a flat surface does not hide its own sky.
uint SectorBits(float u0, float u1) {
  uint a = uint(clamp(round(u0 * 32.0), 0.0, 32.0));
  uint b = uint(clamp(round(u1 * 32.0), 0.0, 32.0));
  if (b <= a) return 0u;
  uint count = b - a;
  uint run = count >= 32u ? 0xFFFFFFFFu : ((1u << count) - 1u);
  return a >= 32u ? 0u : (run << a);
}

void main() {
  uvec2 pix = gl_GlobalInvocationID.xy;
  if (any(greaterThanEqual(pix, kk_Working.zw))) return;
  if (any(greaterThanEqual(pix, kk_Working.xy)) || IsSky(texelFetch(g_srcRawDepth, ivec2(pix), 0).x)) {
    imageStore(g_outGi, ivec2(pix), vec4(0.0, 0.0, 0.0, 1.0));  // the sky, or the padding
    return;
  }
  GTAOConstants consts = g_GTAOConsts;
  vec2 uv = (vec2(pix) + 0.5) * consts.ViewportPixelSize;
  float z = texelFetch(g_srcViewDepth, ivec2(pix), 0).x * 0.99999;
  vec3 P = XeGTAO_ComputeViewspacePosition(uv, z, consts);
  if (kk_Distance.x > 0.0 && length(P) >= kk_Distance.x) {
    imageStore(g_outGi, ivec2(pix), vec4(0.0, 0.0, 0.0, 1.0));
    return;  // no gather samples for distant receivers
  }
  vec3 V = normalize(-P);
  vec3 N = LoadNormalAt(ivec2(pix));

  float radius = kk_Params.z;
  float thickness = kk_Params.w;
  // View space size of a working pixel at this depth, and the radius on the screen.
  float pixelSize = z * consts.NDCToViewMul_x_PixelSize.x;
  float radiusPx = min(radius / max(pixelSize, 1e-6), kk_Gather.z);
  if (radiusPx < 2.0) {
    imageStore(g_outGi, ivec2(pix), vec4(0.0, 0.0, 0.0, 1.0));
    return;
  }
  uint sliceCount = uint(kk_Gather.x);
  uint stepCount = uint(kk_Gather.y);
  float minS = 1.3 / radiusPx;  // not the pixel itself
  float maxMip = kk_Mode.z - 1.0;
  vec2 noise = Noise(pix);

  vec3 light = vec3(0.0);
  float hidden = 0.0;
  float weightSum = 0.0;
  for (uint slice = 0u; slice < sliceCount; ++slice) {
    float phi = (float(slice) + noise.x) / float(sliceCount) * SSGI_PI;
    float cosPhi = cos(phi), sinPhi = sin(phi);
    vec2 omega = vec2(cosPhi, -sinPhi) * radiusPx;  // working pixels (y down)
    vec3 dirV = vec3(cosPhi, sinPhi, 0.0);           // view space (y up)
    vec3 ortho = dirV - dot(dirV, V) * V;
    vec3 axis = normalize(cross(ortho, V));
    vec3 projN = N - axis * dot(N, axis);
    float projLen = length(projN);
    float cosN = clamp(dot(projN, V) / max(projLen, 1e-4), 0.0, 1.0);
    float n = (dot(ortho, projN) >= 0.0 ? 1.0 : -1.0) * XeGTAO_FastACos(cosN);
    // The slice's measure from the normal's one horizon to the other.
    float sinN = sin(n), cosNs = cos(n);
    float low = SliceMeasure(n - SSGI_HALF_PI, n, sinN, cosNs);
    float total = max(SliceMeasure(n + SSGI_HALF_PI, n, sinN, cosNs) - low, 1e-4);
    float invTotal = 1.0 / total;

    uint mask = 0u;
    vec3 sliceLight = vec3(0.0);
    for (uint side = 0u; side < 2u; ++side) {
      float sideSign = side == 0u ? 1.0 : -1.0;
      for (uint s = 0u; s < stepCount; ++s) {
        float stepNoise = fract(noise.y + float(slice + s * sliceCount + side * 7u) * 0.6180339887);
        float t = (float(s) + stepNoise) / float(stepCount);
        t = t * t + minS;  // denser near the pixel
        vec2 offset = round(t * omega) * sideSign;
        vec2 sp = vec2(pix) + 0.5 + offset;
        if (any(lessThan(sp, vec2(0.0))) || any(greaterThanEqual(sp, vec2(kk_Working.xy)))) break;
        float offsetLength = length(offset);
        vec2 suv = sp * consts.ViewportPixelSize;
        float mip = clamp(log2(offsetLength) - consts.DepthMIPSamplingOffset, 0.0, float(XE_GTAO_DEPTH_MIP_LEVELS - 1));
        float sz = textureLod(g_srcViewDepth, suv, mip).x;
        vec3 S = XeGTAO_ComputeViewspacePosition(suv, sz, consts);
        vec3 d = S - P;
        float dist = length(d);
        // No transport of sub-surface or local reconstruction noise (KK task 073).
        if (dist > radius || dist < max(0.15, 2.0 * abs(pixelSize))) continue;
        vec3 back = d - V * thickness;
        float af = XeGTAO_FastACos(dot(d / dist, V));
        float ab = XeGTAO_FastACos(dot(normalize(back), V));
        // Angles in the slice from the view vector, positive towards +omega, within the normal's hemisphere, then
        // into the sector space.
        vec2 h = side == 0u ? vec2(af, ab) : vec2(-ab, -af);
        h = clamp(h, vec2(n - SSGI_HALF_PI), vec2(n + SSGI_HALF_PI));
        vec2 u = clamp((vec2(SliceMeasure(h.x, n, sinN, cosNs), SliceMeasure(h.y, n, sinN, cosNs)) - low) * invTotal,
                       0.0, 1.0);
        uint bits = SectorBits(u.x, u.y);
        uint fresh = bits & ~mask;
        mask |= bits;
        if (fresh == 0u) continue;
        // The surface there must face this pixel to light it, and this pixel must face it.
        vec3 Ns = LoadNormalAt(ivec2(sp));
        vec3 dir = d / dist;
        float sourceFacing = dot(Ns, -dir);
        float receiverFacing = dot(N, dir);
        if (sourceFacing <= 0.0 || receiverFacing <= 0.0) continue;
        // A smooth grazing band: a nearly tangent sample on the same surface must not become a bright emitter.
        float facing = clamp(sourceFacing * 2.0, 0.0, 1.0) * clamp(receiverFacing * 2.0, 0.0, 1.0);
        float fade = clamp((radius - dist) / (0.3 * radius), 0.0, 1.0);
        // The radiance's mip of about the samples' spacing there, so a far sample stands for the surfaces around it.
        float spacing = 2.0 * sqrt(offsetLength * radiusPx) / float(stepCount);
        float rmip = clamp(log2(max(spacing * 0.5, 1.0)), 0.0, maxMip);
        vec3 L = SsgiFinite(vec4(textureLod(g_srcRadiance, suv, rmip).rgb, 0.0)).rgb;
        sliceLight += L * (float(bitCount(fresh)) / 32.0) * facing * fade;
      }
    }
    float sliceWeight = projLen * total;
    light += sliceLight * sliceWeight;
    hidden += float(bitCount(mask)) / 32.0 * sliceWeight;
    weightSum += sliceWeight;
  }
  float inv = weightSum > 1e-4 ? 1.0 / weightSum : 0.0;
  // Fade in over small radii on the screen (a few pixels give no reliable slices).
  float fadeIn = clamp((radiusPx - 2.0) / 6.0, 0.0, 1.0);
  vec4 result = SsgiFinite(vec4(light * inv * fadeIn, 1.0 - clamp(hidden * inv, 0.0, 1.0) * fadeIn));
#ifdef SSGI_NAN_TEST
  // NXR_SSGI_NAN_TEST=1 (a test, D918): a NaN in every 64th working pixel each way, as a bad texel would come in.
  if (all(equal(pix % 64u, uvec2(32u)))) result = vec4(uintBitsToFloat(0x7FC00000u));
#endif
  imageStore(g_outGi, ivec2(pix), result);
}
