
layout(local_size_x = XE_GTAO_NUMTHREADS_X, local_size_y = XE_GTAO_NUMTHREADS_Y) in;
layout(set = 0, binding = 1) uniform usampler2D g_srcWorkingAOTerm;
layout(set = 0, binding = 2) uniform sampler2D g_srcWorkingEdges;
layout(set = 0, binding = 3, r32ui) uniform writeonly uimage2D g_outFinalAOTerm;

vec4 XeGTAO_UnpackEdges(float _packedVal) {
  uint packedVal = uint(_packedVal * 255.5);
  vec4 edgesLRTB;
  edgesLRTB.x = float((packedVal >> 6) & 0x03u) / 3.0;
  edgesLRTB.y = float((packedVal >> 4) & 0x03u) / 3.0;
  edgesLRTB.z = float((packedVal >> 2) & 0x03u) / 3.0;
  edgesLRTB.w = float((packedVal >> 0) & 0x03u) / 3.0;
  return clamp(edgesLRTB, 0.0, 1.0);
}

void XeGTAO_AddSample(float ssaoValue, float edgeValue, inout float sum, inout float sumWeight) {
  float weight = edgeValue;
  sum += (weight * ssaoValue);
  sumWeight += weight;
}

void XeGTAO_Output(uvec2 pixCoord, float outputValue, bool finalApply) {
  outputValue *= finalApply ? XE_GTAO_OCCLUSION_TERM_SCALE : 1.0;
  imageStore(g_outFinalAOTerm, ivec2(pixCoord), uvec4(uint(outputValue * 255.0 + 0.5)));
}

void XeGTAO_DecodeGatherPartial(uvec4 packedValue, out float outDecoded[4]) {
  for (int i = 0; i < 4; i++) outDecoded[i] = float(packedValue[i]) / 255.0;
}

void XeGTAO_Denoise(uvec2 pixCoordBase, GTAOConstants consts) {
  const bool finalApply = GTAO_DENOISE_FINAL != 0;
  float blurAmount = finalApply ? consts.DenoiseBlurBeta : consts.DenoiseBlurBeta / 5.0;
  const float diagWeight = 0.85 * 0.5;

  float aoTerm[2];  // pixel pixCoordBase and pixel pixCoordBase + (1, 0)
  vec4 edgesC_LRTB[2];
  float weightTL[2];
  float weightTR[2];
  float weightBL[2];
  float weightBR[2];

  // Gather the edge and visibility quads used later.
  vec2 gatherCenter = vec2(pixCoordBase) * consts.ViewportPixelSize;
  vec4 edgesQ0 = textureGatherOffset(g_srcWorkingEdges, gatherCenter, ivec2(0, 0));
  vec4 edgesQ1 = textureGatherOffset(g_srcWorkingEdges, gatherCenter, ivec2(2, 0));
  vec4 edgesQ2 = textureGatherOffset(g_srcWorkingEdges, gatherCenter, ivec2(1, 2));

  float visQ0[4];
  XeGTAO_DecodeGatherPartial(textureGatherOffset(g_srcWorkingAOTerm, gatherCenter, ivec2(0, 0)), visQ0);
  float visQ1[4];
  XeGTAO_DecodeGatherPartial(textureGatherOffset(g_srcWorkingAOTerm, gatherCenter, ivec2(2, 0)), visQ1);
  float visQ2[4];
  XeGTAO_DecodeGatherPartial(textureGatherOffset(g_srcWorkingAOTerm, gatherCenter, ivec2(0, 2)), visQ2);
  float visQ3[4];
  XeGTAO_DecodeGatherPartial(textureGatherOffset(g_srcWorkingAOTerm, gatherCenter, ivec2(2, 2)), visQ3);

  for (int side = 0; side < 2; side++) {
    uvec2 pixCoord = uvec2(pixCoordBase.x + uint(side), pixCoordBase.y);

    vec4 edgesL_LRTB = XeGTAO_UnpackEdges((side == 0) ? (edgesQ0.x) : (edgesQ0.y));
    vec4 edgesT_LRTB = XeGTAO_UnpackEdges((side == 0) ? (edgesQ0.z) : (edgesQ1.w));
    vec4 edgesR_LRTB = XeGTAO_UnpackEdges((side == 0) ? (edgesQ1.x) : (edgesQ1.y));
    vec4 edgesB_LRTB = XeGTAO_UnpackEdges((side == 0) ? (edgesQ2.w) : (edgesQ2.z));

    edgesC_LRTB[side] = XeGTAO_UnpackEdges((side == 0) ? (edgesQ0.y) : (edgesQ1.x));

    // Edges are not perfectly symmetrical: this enforces it, a slightly sharper blur.
    edgesC_LRTB[side] *= vec4(edgesL_LRTB.y, edgesR_LRTB.x, edgesT_LRTB.w, edgesB_LRTB.z);

    // A small amount of AO leaks from neighbours with 3 or 4 edges: less spatial and temporal aliasing.
    const float leak_threshold = 2.5;
    const float leak_strength = 0.5;
    float edginess = (clamp(4.0 - leak_threshold - dot(edgesC_LRTB[side], vec4(1.0)), 0.0, 1.0) /
                      (4.0 - leak_threshold)) * leak_strength;
    edgesC_LRTB[side] = clamp(edgesC_LRTB[side] + edginess, 0.0, 1.0);

    // For diagonals; used by the first and second pass.
    weightTL[side] = diagWeight * (edgesC_LRTB[side].x * edgesL_LRTB.z + edgesC_LRTB[side].z * edgesT_LRTB.x);
    weightTR[side] = diagWeight * (edgesC_LRTB[side].z * edgesT_LRTB.y + edgesC_LRTB[side].y * edgesR_LRTB.z);
    weightBL[side] = diagWeight * (edgesC_LRTB[side].w * edgesB_LRTB.x + edgesC_LRTB[side].x * edgesL_LRTB.w);
    weightBR[side] = diagWeight * (edgesC_LRTB[side].y * edgesR_LRTB.w + edgesC_LRTB[side].w * edgesB_LRTB.y);

    float ssaoValue = (side == 0) ? (visQ0[1]) : (visQ1[0]);
    float ssaoValueL = (side == 0) ? (visQ0[0]) : (visQ0[1]);
    float ssaoValueT = (side == 0) ? (visQ0[2]) : (visQ1[3]);
    float ssaoValueR = (side == 0) ? (visQ1[0]) : (visQ1[1]);
    float ssaoValueB = (side == 0) ? (visQ2[2]) : (visQ3[3]);
    float ssaoValueTL = (side == 0) ? (visQ0[3]) : (visQ0[2]);
    float ssaoValueBR = (side == 0) ? (visQ3[3]) : (visQ3[2]);
    float ssaoValueTR = (side == 0) ? (visQ1[3]) : (visQ1[2]);
    float ssaoValueBL = (side == 0) ? (visQ2[3]) : (visQ2[2]);

    float sumWeight = blurAmount;
    float sum = ssaoValue * sumWeight;

    XeGTAO_AddSample(ssaoValueL, edgesC_LRTB[side].x, sum, sumWeight);
    XeGTAO_AddSample(ssaoValueR, edgesC_LRTB[side].y, sum, sumWeight);
    XeGTAO_AddSample(ssaoValueT, edgesC_LRTB[side].z, sum, sumWeight);
    XeGTAO_AddSample(ssaoValueB, edgesC_LRTB[side].w, sum, sumWeight);

    XeGTAO_AddSample(ssaoValueTL, weightTL[side], sum, sumWeight);
    XeGTAO_AddSample(ssaoValueTR, weightTR[side], sum, sumWeight);
    XeGTAO_AddSample(ssaoValueBL, weightBL[side], sum, sumWeight);
    XeGTAO_AddSample(ssaoValueBR, weightBR[side], sum, sumWeight);

    aoTerm[side] = sum / sumWeight;

    XeGTAO_Output(pixCoord, aoTerm[side], finalApply);
  }
}

void main() {
  XeGTAO_Denoise(gl_GlobalInvocationID.xy * uvec2(2u, 1u), g_GTAOConsts);
}
