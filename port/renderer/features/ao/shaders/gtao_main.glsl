
layout(local_size_x = XE_GTAO_NUMTHREADS_X, local_size_y = XE_GTAO_NUMTHREADS_Y) in;
layout(set = 0, binding = 1) uniform sampler2D g_srcWorkingDepth;  // view-space depth, all five mips
layout(set = 0, binding = 2) uniform usampler2D g_srcNormalmap;
layout(set = 0, binding = 3, r32ui) uniform writeonly uimage2D g_outWorkingAOTerm;
layout(set = 0, binding = 4, r32f) uniform writeonly image2D g_outWorkingEdges;

vec3 LoadNormal(ivec2 pos) {
  uint packedInput = texelFetch(g_srcNormalmap, pos, 0).x;
  vec3 unpackedOutput = XeGTAO_R11G11B10_UNORM_to_FLOAT3(packedInput);
  return normalize(unpackedOutput * 2.0 - 1.0);
}

void XeGTAO_OutputWorkingTerm(uvec2 pixCoord, float visibility, vec3 bentNormal) {
  visibility = clamp(visibility / XE_GTAO_OCCLUSION_TERM_SCALE, 0.0, 1.0);
  imageStore(g_outWorkingAOTerm, ivec2(pixCoord), uvec4(uint(visibility * 255.0 + 0.5)));
}

void XeGTAO_MainPass(uvec2 pixCoord, float sliceCount, float stepsPerSlice, vec2 localNoise, vec3 viewspaceNormal,
                     GTAOConstants consts) {
  vec2 normalizedScreenPos = (vec2(pixCoord) + 0.5) * consts.ViewportPixelSize;
  vec4 valuesUL = textureGather(g_srcWorkingDepth, vec2(pixCoord) * consts.ViewportPixelSize);
  vec4 valuesBR = textureGatherOffset(g_srcWorkingDepth, vec2(pixCoord) * consts.ViewportPixelSize, ivec2(1, 1));

  // View space Z at the centre, then left, top, right, bottom.
  float viewspaceZ = valuesUL.y;
  float pixLZ = valuesUL.x;
  float pixTZ = valuesUL.z;
  float pixRZ = valuesBR.z;
  float pixBZ = valuesBR.x;

  vec4 edgesLRTB = XeGTAO_CalculateEdges(viewspaceZ, pixLZ, pixRZ, pixTZ, pixBZ);
  imageStore(g_outWorkingEdges, ivec2(pixCoord), vec4(XeGTAO_PackEdges(edgesLRTB)));

  // The centre moved slightly towards the camera against depth imprecision (XE_GTAO_FP32_DEPTHS).
  viewspaceZ *= 0.99999;

  vec3 pixCenterPos = XeGTAO_ComputeViewspacePosition(normalizedScreenPos, viewspaceZ, consts);
  vec3 viewVec = normalize(-pixCenterPos);

  // XE_GTAO_USE_DEFAULT_CONSTANTS 1.
  float effectRadius = consts.EffectRadius * XE_GTAO_DEFAULT_RADIUS_MULTIPLIER;
  float sampleDistributionPower = XE_GTAO_DEFAULT_SAMPLE_DISTRIBUTION_POWER;
  float falloffRange = XE_GTAO_DEFAULT_FALLOFF_RANGE * effectRadius;
  float falloffFrom = effectRadius * (1.0 - consts.EffectFalloffRange);

  // Fadeout precompute optimisation.
  float falloffMul = -1.0 / falloffRange;
  float falloffAdd = falloffFrom / falloffRange + 1.0;

  float visibility = 0.0;
  vec3 bentNormal = viewspaceNormal;

  {
    float noiseSlice = localNoise.x;
    float noiseSample = localNoise.y;

    // If the offset is under approximately a pixel, push it out to the minimum distance.
    const float pixelTooCloseThreshold = 1.3;

    // Approximate view space pixel size at pixCoord.
    vec2 pixelDirRBViewspaceSizeAtCenterZ = vec2(viewspaceZ) * consts.NDCToViewMul_x_PixelSize;

    float screenspaceRadius = effectRadius / pixelDirRBViewspaceSizeAtCenterZ.x;

    // Fade out for small screen radii.
    visibility += clamp((10.0 - screenspaceRadius) / 100.0, 0.0, 1.0) * 0.5;

    // The minimum distance to start sampling from, to avoid sampling the centre pixel.
    float minS = pixelTooCloseThreshold / screenspaceRadius;

    for (float slice = 0.0; slice < sliceCount; slice++) {
      float sliceK = (slice + noiseSlice) / sliceCount;
      // Lines 5, 6 of the paper.
      float phi = sliceK * XE_GTAO_PI;
      float cosPhi = cos(phi);
      float sinPhi = sin(phi);
      vec2 omega = vec2(cosPhi, -sinPhi);

      // In screen units (pixels).
      omega *= screenspaceRadius;

      // Line 8.
      vec3 directionVec = vec3(cosPhi, sinPhi, 0.0);

      // Line 9.
      vec3 orthoDirectionVec = directionVec - (dot(directionVec, viewVec) * viewVec);

      // Line 10: axisVec is orthogonal to directionVec and viewVec, used to define projectedNormal.
      vec3 axisVec = normalize(cross(orthoDirectionVec, viewVec));

      // Line 11.
      vec3 projectedNormalVec = viewspaceNormal - axisVec * dot(viewspaceNormal, axisVec);

      // Line 13.
      float signNorm = sign(dot(orthoDirectionVec, projectedNormalVec));

      // Line 14.
      float projectedNormalVecLength = length(projectedNormalVec);
      float cosNorm = clamp(dot(projectedNormalVec, viewVec) / projectedNormalVecLength, 0.0, 1.0);

      // Line 15.
      float n = signNorm * XeGTAO_FastACos(cosNorm);

      // A lower weight target; not -1 as in the paper because it is under the horizon.
      float lowHorizonCos0 = cos(n + XE_GTAO_PI_HALF);
      float lowHorizonCos1 = cos(n - XE_GTAO_PI_HALF);

      // Lines 17, 18, the side loop unrolled.
      float horizonCos0 = lowHorizonCos0;
      float horizonCos1 = lowHorizonCos1;

      for (float stepIndex = 0.0; stepIndex < stepsPerSlice; stepIndex++) {
        // R1 sequence (extremelearning.com.au, unreasonable effectiveness of quasirandom sequences).
        float stepBaseNoise = float(slice + stepIndex * stepsPerSlice) * 0.6180339887498948482;
        float stepNoise = fract(noiseSample + stepBaseNoise);

        // Approximately line 20, with noise.
        float s = (stepIndex + stepNoise) / stepsPerSlice;

        // Additional distribution modifier.
        s = pow(s, sampleDistributionPower);

        // Avoid sampling the centre pixel.
        s += minS;

        // Approximately lines 21, 22.
        vec2 sampleOffset = s * omega;

        float sampleOffsetLength = length(sampleOffset);

        // Point sampling: a linear filter would interpolate between neighbouring depths of the same mip.
        float mipLevel = clamp(log2(sampleOffsetLength) - consts.DepthMIPSamplingOffset, 0.0,
                               float(XE_GTAO_DEPTH_MIP_LEVELS));

        // Snap to the pixel centre.
        sampleOffset = round(sampleOffset) * consts.ViewportPixelSize;

        vec2 sampleScreenPos0 = normalizedScreenPos + sampleOffset;
        float SZ0 = textureLod(g_srcWorkingDepth, sampleScreenPos0, mipLevel).x;
        vec3 samplePos0 = XeGTAO_ComputeViewspacePosition(sampleScreenPos0, SZ0, consts);

        vec2 sampleScreenPos1 = normalizedScreenPos - sampleOffset;
        float SZ1 = textureLod(g_srcWorkingDepth, sampleScreenPos1, mipLevel).x;
        vec3 samplePos1 = XeGTAO_ComputeViewspacePosition(sampleScreenPos1, SZ1, consts);

        vec3 sampleDelta0 = samplePos0 - pixCenterPos;
        vec3 sampleDelta1 = samplePos1 - pixCenterPos;
        float sampleDist0 = length(sampleDelta0);
        float sampleDist1 = length(sampleDelta1);

        // Approximately lines 23, 24.
        vec3 sampleHorizonVec0 = sampleDelta0 / sampleDist0;
        vec3 sampleHorizonVec1 = sampleDelta1 / sampleDist1;

        // Samples out of the radius are discarded, with the falloff range for smooth transitions (default
        // constants without the thin object heuristic).
        float weight0 = clamp(sampleDist0 * falloffMul + falloffAdd, 0.0, 1.0);
        float weight1 = clamp(sampleDist1 * falloffMul + falloffAdd, 0.0, 1.0);

        // Sample horizon cos.
        float shc0 = dot(sampleHorizonVec0, viewVec);
        float shc1 = dot(sampleHorizonVec1, viewVec);

        // Discard unwanted samples.
        shc0 = mix(lowHorizonCos0, shc0, weight0);
        shc1 = mix(lowHorizonCos1, shc1, weight1);

        // The thickness heuristic disabled (XeGTAO's default).
        horizonCos0 = max(horizonCos0, shc0);
        horizonCos1 = max(horizonCos1, shc1);
      }

      // XeGTAO's fudge against slight overdarkening on high slopes.
      projectedNormalVecLength = mix(projectedNormalVecLength, 1.0, 0.05);

      // Line 27, unrolled.
      float h0 = -XeGTAO_FastACos(horizonCos1);
      float h1 = XeGTAO_FastACos(horizonCos0);
      float iarc0 = (cosNorm + 2.0 * h0 * sin(n) - cos(2.0 * h0 - n)) / 4.0;
      float iarc1 = (cosNorm + 2.0 * h1 * sin(n) - cos(2.0 * h1 - n)) / 4.0;
      float localVisibility = projectedNormalVecLength * (iarc0 + iarc1);
      visibility += localVisibility;
    }
    visibility /= sliceCount;
    visibility = pow(max(visibility, 0.0), consts.FinalValuePower);  // (D901: never a negative base)
    // Total occlusion is not allowed (the pixel is visible).
    visibility = max(0.03, visibility);
  }

  XeGTAO_OutputWorkingTerm(pixCoord, visibility, bentNormal);
}

void main() {
  uvec2 pixCoord = gl_GlobalInvocationID.xy;
  vec2 noise = SpatioTemporalNoise(pixCoord, uint(g_GTAOConsts.NoiseIndex));
  vec3 normal = LoadNormal(ivec2(pixCoord));
  XeGTAO_MainPass(pixCoord, float(GTAO_SLICES), float(GTAO_STEPS), noise, normal, g_GTAOConsts);
}
