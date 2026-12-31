
// gtao_main.glsl with less to work out for the same picture. Each slice's directions come out of the one before by a
// turn, what the paper builds from vectors stands here as the few numbers that are used of them, and a pixel whose
// whole reach is less than one pixel of the screen (the sky) reads nothing, because nothing could shade it.
// The numbers differ in the last bits of a float, so that a pixel now and then is one level of 255 off
// (../game/test/test_programs.cpp counts them). The results are numbers from 0 to 255, and so are the pictures.
layout(local_size_x = XE_GTAO_NUMTHREADS_X, local_size_y = XE_GTAO_NUMTHREADS_Y) in;
layout(set = 0, binding = 1) uniform sampler2D g_srcWorkingDepth;  // view-space depth, all five mips
layout(set = 0, binding = 2) uniform usampler2D g_srcNormalmap;
layout(set = 0, binding = 3, r8ui) uniform writeonly uimage2D g_outWorkingAOTerm;
layout(set = 0, binding = 4, r8) uniform writeonly image2D g_outWorkingEdges;

const float kTurn = XE_GTAO_PI / float(GTAO_SLICES);
const float kTurnCos = cos(kTurn);
const float kTurnSin = sin(kTurn);

void main() {
  uvec2 pixCoord = gl_GlobalInvocationID.xy;
  GTAOConstants consts = g_GTAOConsts;
  vec2 pixel = consts.ViewportPixelSize;
  vec4 valuesUL = textureGather(g_srcWorkingDepth, vec2(pixCoord) * pixel);
  vec4 valuesBR = textureGatherOffset(g_srcWorkingDepth, vec2(pixCoord) * pixel, ivec2(1, 1));
  vec3 N = normalize(XeGTAO_R11G11B10_UNORM_to_FLOAT3(texelFetch(g_srcNormalmap, ivec2(pixCoord), 0).x) * 2.0 - 1.0);

  // View space Z at the centre, then left, top, right, bottom.
  float z = valuesUL.y;
  vec4 edgesLRTB = XeGTAO_CalculateEdges(z, valuesUL.x, valuesBR.z, valuesUL.z, valuesBR.x);
  imageStore(g_outWorkingEdges, ivec2(pixCoord), vec4(XeGTAO_PackEdges(edgesLRTB)));
  z *= 0.99999;

  vec2 uv = (vec2(pixCoord) + 0.5) * pixel;
  vec2 ray = consts.NDCToViewMul * uv + consts.NDCToViewAdd;  // view x and y at a view depth of 1
  vec3 P = vec3(ray * z, z);
  vec3 V = normalize(-P);

  float effectRadius = consts.EffectRadius * XE_GTAO_DEFAULT_RADIUS_MULTIPLIER;
  float falloffRange = XE_GTAO_DEFAULT_FALLOFF_RANGE * effectRadius;
  float falloffFrom = effectRadius * (1.0 - consts.EffectFalloffRange);
  float falloffMul = -1.0 / falloffRange;
  float falloffAdd = falloffFrom / falloffRange + 1.0;

  float radiusPx = effectRadius / (z * consts.NDCToViewMul_x_PixelSize.x);
  float visibility = clamp((10.0 - radiusPx) / 100.0, 0.0, 1.0) * 0.5;
  float minS = 1.3 / radiusPx;
  // A sample lies at least one pixel away, and so at least this far from P whatever its depth is. Past the falloff's
  // end it has no weight.
  vec2 step1 = abs(consts.NDCToViewMul_x_PixelSize);
  bool reaches = !(falloffFrom + falloffRange < 0.99 * z * min(step1.x, step1.y) * abs(V.z));

  vec2 noise = SpatioTemporalNoise(pixCoord, uint(consts.NoiseIndex));
  float phi = noise.x * kTurn;
  vec2 dir = vec2(cos(phi), sin(phi));  // y up
  float NV = dot(N, V);

  for (int slice = 0; slice < GTAO_SLICES; ++slice) {
    // Lines 9 to 15 of the paper: the angle n of the normal in the slice, by the slice's axis = dir x V.
    vec3 axis = vec3(dir.y * V.z, -dir.x * V.z, dir.x * V.y - dir.y * V.x);
    float along = dot(N, axis) * inversesqrt(dot(axis, axis));
    float projected = sqrt(max(1.0 - along * along, 1e-12));
    float cosNorm = clamp(NV / projected, 0.0, 1.0);
    float n = sign(dot(dir, N.xy) - dot(dir, V.xy) * NV) * XeGTAO_FastACos(cosNorm);
    float sinN = sin(n);

    // The horizons, no lower than the normal's own: cos(n + PI / 2) and cos(n - PI / 2).
    float horizon0 = -sinN, horizon1 = sinN;
    if (reaches) {
      vec2 omega = vec2(dir.x, -dir.y) * radiusPx;
      [[unroll]] for (int i = 0; i < GTAO_STEPS; ++i) {
        // R1 sequence (extremelearning.com.au, unreasonable effectiveness of quasirandom sequences).
        float s = (float(i) + fract(noise.y + float(slice + i * GTAO_STEPS) * 0.6180339887498948482)) / float(GTAO_STEPS);
        s = s * s + minS;
        float mip = clamp(log2(s * radiusPx) - consts.DepthMIPSamplingOffset, 0.0, float(XE_GTAO_DEPTH_MIP_LEVELS));
        vec2 offset = round(s * omega);  // whole pixels
        vec2 uvStep = offset * pixel;
        float z0 = textureLod(g_srcWorkingDepth, uv + uvStep, mip).x;
        float z1 = textureLod(g_srcWorkingDepth, uv - uvStep, mip).x;
        vec2 rayStep = offset * consts.NDCToViewMul_x_PixelSize;
        vec3 d0 = vec3((ray + rayStep) * z0, z0) - P;
        vec3 d1 = vec3((ray - rayStep) * z1, z1) - P;
        float inv0 = inversesqrt(dot(d0, d0)), inv1 = inversesqrt(dot(d1, d1));
        float weight0 = clamp(falloffMul / inv0 + falloffAdd, 0.0, 1.0);
        float weight1 = clamp(falloffMul / inv1 + falloffAdd, 0.0, 1.0);
        horizon0 = max(horizon0, mix(-sinN, dot(d0, V) * inv0, weight0));
        horizon1 = max(horizon1, mix(sinN, dot(d1, V) * inv1, weight1));
      }
    }

    // XeGTAO's fudge against slight overdarkening on high slopes, and line 27: the two sides in one, with
    // cos(a) + cos(b) = 2 cos((a + b) / 2) cos((a - b) / 2).
    float h0 = -XeGTAO_FastACos(horizon1);
    float h1 = XeGTAO_FastACos(horizon0);
    float sum = h0 + h1;
    visibility += mix(projected, 1.0, 0.05) * 0.5 * (cosNorm + sum * sinN - cos(sum - n) * cos(h0 - h1));

    dir = vec2(dir.x * kTurnCos - dir.y * kTurnSin, dir.y * kTurnCos + dir.x * kTurnSin);
  }
  visibility = pow(max(visibility / float(GTAO_SLICES), 0.0), consts.FinalValuePower);
  visibility = clamp(max(0.03, visibility) / XE_GTAO_OCCLUSION_TERM_SCALE, 0.0, 1.0);
  imageStore(g_outWorkingAOTerm, ivec2(pixCoord), uvec4(uint(visibility * 255.0 + 0.5)));
}
