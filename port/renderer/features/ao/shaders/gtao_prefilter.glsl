
layout(local_size_x = 8, local_size_y = 8) in;
layout(set = 0, binding = 1) uniform sampler2D g_srcRawDepth;
layout(set = 0, binding = 2, r32f) uniform writeonly image2D g_outWorkingDepthMIP0;
layout(set = 0, binding = 3, r32f) uniform writeonly image2D g_outWorkingDepthMIP1;
layout(set = 0, binding = 4, r32f) uniform writeonly image2D g_outWorkingDepthMIP2;
layout(set = 0, binding = 5, r32f) uniform writeonly image2D g_outWorkingDepthMIP3;
layout(set = 0, binding = 6, r32f) uniform writeonly image2D g_outWorkingDepthMIP4;

// Weighted average depth filter.
float XeGTAO_DepthMIPFilter(float depth0, float depth1, float depth2, float depth3, GTAOConstants consts) {
  float maxDepth = max(max(depth0, depth1), max(depth2, depth3));
  const float depthRangeScaleFactor = 0.75;  // found empirically (XeGTAO)
  float effectRadius = depthRangeScaleFactor * consts.EffectRadius * XE_GTAO_DEFAULT_RADIUS_MULTIPLIER;
  float falloffRange = XE_GTAO_DEFAULT_FALLOFF_RANGE * effectRadius;
  float falloffFrom = effectRadius * (1.0 - consts.EffectFalloffRange);
  float falloffMul = -1.0 / falloffRange;
  float falloffAdd = falloffFrom / falloffRange + 1.0;
  float weight0 = clamp((maxDepth - depth0) * falloffMul + falloffAdd, 0.0, 1.0);
  float weight1 = clamp((maxDepth - depth1) * falloffMul + falloffAdd, 0.0, 1.0);
  float weight2 = clamp((maxDepth - depth2) * falloffMul + falloffAdd, 0.0, 1.0);
  float weight3 = clamp((maxDepth - depth3) * falloffMul + falloffAdd, 0.0, 1.0);
  float weightSum = weight0 + weight1 + weight2 + weight3;
  return (weight0 * depth0 + weight1 * depth1 + weight2 * depth2 + weight3 * depth3) / weightSum;
}

// XeGTAO tests "#ifdef XE_GTAO_USE_HALF_FLOAT_PRECISION", which KK defines as 0, so its clamp is the half float
// one. Kept: view depths are clamped at 65504 world units.
float XeGTAO_ClampDepth(float depth) {
  return clamp(depth, 0.0, 65504.0);
}

shared float g_scratchDepths[8][8];

void main() {
  GTAOConstants consts = g_GTAOConsts;
  uvec2 baseCoord = gl_GlobalInvocationID.xy;
  uvec2 groupThreadID = gl_LocalInvocationID.xy;
  uvec2 pixCoord = baseCoord * 2u;
  vec4 depths4 = textureGatherOffset(g_srcRawDepth, vec2(pixCoord) * consts.ViewportPixelSize, ivec2(1, 1));
  float depth0 = XeGTAO_ClampDepth(XeGTAO_ScreenSpaceToViewSpaceDepth(depths4.w, consts));
  float depth1 = XeGTAO_ClampDepth(XeGTAO_ScreenSpaceToViewSpaceDepth(depths4.z, consts));
  float depth2 = XeGTAO_ClampDepth(XeGTAO_ScreenSpaceToViewSpaceDepth(depths4.x, consts));
  float depth3 = XeGTAO_ClampDepth(XeGTAO_ScreenSpaceToViewSpaceDepth(depths4.y, consts));
  imageStore(g_outWorkingDepthMIP0, ivec2(pixCoord + uvec2(0u, 0u)), vec4(depth0));
  imageStore(g_outWorkingDepthMIP0, ivec2(pixCoord + uvec2(1u, 0u)), vec4(depth1));
  imageStore(g_outWorkingDepthMIP0, ivec2(pixCoord + uvec2(0u, 1u)), vec4(depth2));
  imageStore(g_outWorkingDepthMIP0, ivec2(pixCoord + uvec2(1u, 1u)), vec4(depth3));

  // MIP 1
  float dm1 = XeGTAO_DepthMIPFilter(depth0, depth1, depth2, depth3, consts);
  imageStore(g_outWorkingDepthMIP1, ivec2(baseCoord), vec4(dm1));
  g_scratchDepths[groupThreadID.x][groupThreadID.y] = dm1;
  memoryBarrierShared();
  barrier();

  // MIP 2
  if (all(equal(groupThreadID % 2u, uvec2(0u)))) {
    float inTL = g_scratchDepths[groupThreadID.x + 0u][groupThreadID.y + 0u];
    float inTR = g_scratchDepths[groupThreadID.x + 1u][groupThreadID.y + 0u];
    float inBL = g_scratchDepths[groupThreadID.x + 0u][groupThreadID.y + 1u];
    float inBR = g_scratchDepths[groupThreadID.x + 1u][groupThreadID.y + 1u];
    float dm2 = XeGTAO_DepthMIPFilter(inTL, inTR, inBL, inBR, consts);
    imageStore(g_outWorkingDepthMIP2, ivec2(baseCoord / 2u), vec4(dm2));
    g_scratchDepths[groupThreadID.x][groupThreadID.y] = dm2;
  }
  memoryBarrierShared();
  barrier();

  // MIP 3
  if (all(equal(groupThreadID % 4u, uvec2(0u)))) {
    float inTL = g_scratchDepths[groupThreadID.x + 0u][groupThreadID.y + 0u];
    float inTR = g_scratchDepths[groupThreadID.x + 2u][groupThreadID.y + 0u];
    float inBL = g_scratchDepths[groupThreadID.x + 0u][groupThreadID.y + 2u];
    float inBR = g_scratchDepths[groupThreadID.x + 2u][groupThreadID.y + 2u];
    float dm3 = XeGTAO_DepthMIPFilter(inTL, inTR, inBL, inBR, consts);
    imageStore(g_outWorkingDepthMIP3, ivec2(baseCoord / 4u), vec4(dm3));
    g_scratchDepths[groupThreadID.x][groupThreadID.y] = dm3;
  }
  memoryBarrierShared();
  barrier();

  // MIP 4
  if (all(equal(groupThreadID % 8u, uvec2(0u)))) {
    float inTL = g_scratchDepths[groupThreadID.x + 0u][groupThreadID.y + 0u];
    float inTR = g_scratchDepths[groupThreadID.x + 4u][groupThreadID.y + 0u];
    float inBL = g_scratchDepths[groupThreadID.x + 0u][groupThreadID.y + 4u];
    float inBR = g_scratchDepths[groupThreadID.x + 4u][groupThreadID.y + 4u];
    float dm4 = XeGTAO_DepthMIPFilter(inTL, inTR, inBL, inBR, consts);
    imageStore(g_outWorkingDepthMIP4, ivec2(baseCoord / 8u), vec4(dm4));
  }
}
