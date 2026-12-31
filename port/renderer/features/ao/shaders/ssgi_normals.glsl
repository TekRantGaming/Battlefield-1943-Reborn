
layout(local_size_x = XE_GTAO_NUMTHREADS_X, local_size_y = XE_GTAO_NUMTHREADS_Y) in;
layout(set = 0, binding = 1) uniform sampler2D g_srcRawDepth;
layout(set = 0, binding = 2, r32ui) uniform writeonly uimage2D g_outNormalmap;

vec3 XeGTAO_ComputeViewspaceNormal(uvec2 pixCoord, GTAOConstants consts) {
  vec2 normalizedScreenPos = (vec2(pixCoord) + 0.5) * consts.ViewportPixelSize;
  vec4 valuesUL = textureGather(g_srcRawDepth, vec2(pixCoord) * consts.ViewportPixelSize);
  vec4 valuesBR = textureGatherOffset(g_srcRawDepth, vec2(pixCoord) * consts.ViewportPixelSize, ivec2(1, 1));
  float viewspaceZ = XeGTAO_ScreenSpaceToViewSpaceDepth(valuesUL.y, consts);
  float pixLZ = XeGTAO_ScreenSpaceToViewSpaceDepth(valuesUL.x, consts);
  float pixTZ = XeGTAO_ScreenSpaceToViewSpaceDepth(valuesUL.z, consts);
  float pixRZ = XeGTAO_ScreenSpaceToViewSpaceDepth(valuesBR.z, consts);
  float pixBZ = XeGTAO_ScreenSpaceToViewSpaceDepth(valuesBR.x, consts);
  vec4 edgesLRTB = XeGTAO_CalculateEdges(viewspaceZ, pixLZ, pixRZ, pixTZ, pixBZ);
  vec3 CENTER = XeGTAO_ComputeViewspacePosition(normalizedScreenPos, viewspaceZ, consts);
  vec3 LEFT = XeGTAO_ComputeViewspacePosition(normalizedScreenPos + vec2(-1.0, 0.0) * consts.ViewportPixelSize, pixLZ, consts);
  vec3 RIGHT = XeGTAO_ComputeViewspacePosition(normalizedScreenPos + vec2(1.0, 0.0) * consts.ViewportPixelSize, pixRZ, consts);
  vec3 TOP = XeGTAO_ComputeViewspacePosition(normalizedScreenPos + vec2(0.0, -1.0) * consts.ViewportPixelSize, pixTZ, consts);
  vec3 BOTTOM = XeGTAO_ComputeViewspacePosition(normalizedScreenPos + vec2(0.0, 1.0) * consts.ViewportPixelSize, pixBZ, consts);
  return XeGTAO_CalculateNormal(edgesLRTB, CENTER, LEFT, RIGHT, TOP, BOTTOM);
}

void main() {
  uvec2 pixCoord = gl_GlobalInvocationID.xy;
  vec3 viewspaceNormal = XeGTAO_ComputeViewspaceNormal(pixCoord, g_GTAOConsts);
  imageStore(g_outNormalmap, ivec2(pixCoord),
             uvec4(XeGTAO_FLOAT3_to_R11G11B10_UNORM(clamp(viewspaceNormal * 0.5 + 0.5, 0.0, 1.0))));
}
