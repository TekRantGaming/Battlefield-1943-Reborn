
#define XE_GTAO_DEPTH_MIP_LEVELS 5
#define XE_GTAO_NUMTHREADS_X 8
#define XE_GTAO_NUMTHREADS_Y 8
#define XE_GTAO_DEFAULT_RADIUS_MULTIPLIER 1.457
#define XE_GTAO_DEFAULT_FALLOFF_RANGE 0.615
#define XE_GTAO_DEFAULT_SAMPLE_DISTRIBUTION_POWER 2.0
#define XE_GTAO_DEFAULT_THIN_OCCLUDER_COMPENSATION 0.0
#define XE_GTAO_OCCLUSION_TERM_SCALE 1.5
#define XE_GTAO_PI 3.1415926535897932384626433832795
#define XE_GTAO_PI_HALF 1.5707963267948966192313216916398
#define XE_HILBERT_LEVEL 6u
#define XE_HILBERT_WIDTH (1u << XE_HILBERT_LEVEL)

struct GTAOConstants {
  ivec2 ViewportSize;
  vec2 ViewportPixelSize;  // 1 / ViewportSize
  vec2 DepthUnpackConsts;
  vec2 CameraTanHalfFOV;
  vec2 NDCToViewMul;
  vec2 NDCToViewAdd;
  vec2 NDCToViewMul_x_PixelSize;
  float EffectRadius;  // world (view space) size of the occlusion
  float EffectFalloffRange;
  float RadiusMultiplier;
  float Padding0;
  float FinalValuePower;
  float DenoiseBlurBeta;
  float SampleDistributionPower;
  float ThinOccluderCompensation;
  float DepthMIPSamplingOffset;
  int NoiseIndex;  // frame % 64 with a temporal filter, else 0
};

layout(set = 0, binding = 0) uniform GtaoConstants {
  GTAOConstants g_GTAOConsts;
  ivec4 kk_Source;          // xy: the picture's origin in the targets (host pixels), zw: its size
  uvec4 kk_Working;         // xy: the working size covering the picture, zw: the padded size (multiples of 16)
  vec4 kk_Params;           // x: step (1 full, 2 half resolution), y, z: sky test (y * stored >= z), w: ao_mode
  vec4 kk_Fade;             // x: view depth at which the occlusion has faded out linearly, 0: no fade; y: 1 the apply
                            // blends every pixel (BF_AO_DISCARD_AB, tests); z: 1 the keep-out mask is bound (D432)
  vec4 kk_Reprojection[4];  // rows: last frame's clip = R x this frame's clip (the camera vote, D118)
  vec4 kk_DepthRange;       // x: z_max - z_min, y: z_min (stored depth = x * clip z / clip w + y)
  vec4 kk_Temporal;         // x: history weight (0: none), y, z: last frame's depth unpack mul, add
  vec4 kk_Smooth;           // x: largest radius (working pixels), y: radius (view units), z, w: cos of the
                            // angles between normals smoothed fully and not at all
  vec4 kk_Smooth2;          // x, y: sin of the same for a tap's angle off this pixel's plane
};

// Stored depth at (or past) the far plane: the cleared sky. No occlusion there.
bool IsSky(float stored) {
  return kk_Params.y * stored >= kk_Params.z;
}

// R11G11B10_UNORM <-> vec3
vec3 XeGTAO_R11G11B10_UNORM_to_FLOAT3(uint packedInput) {
  vec3 unpackedOutput;
  unpackedOutput.x = float((packedInput) & 0x000007ffu) / 2047.0;
  unpackedOutput.y = float((packedInput >> 11) & 0x000007ffu) / 2047.0;
  unpackedOutput.z = float((packedInput >> 22) & 0x000003ffu) / 1023.0;
  return unpackedOutput;
}
uint XeGTAO_FLOAT3_to_R11G11B10_UNORM(vec3 unpackedInput) {
  return (uint(clamp(unpackedInput.x, 0.0, 1.0) * 2047.0 + 0.5)) |
         (uint(clamp(unpackedInput.y, 0.0, 1.0) * 2047.0 + 0.5) << 11) |
         (uint(clamp(unpackedInput.z, 0.0, 1.0) * 1023.0 + 0.5) << 22);
}

// Inputs are screen XY and view space depth, output is the view space position.
vec3 XeGTAO_ComputeViewspacePosition(vec2 screenPos, float viewspaceDepth, GTAOConstants consts) {
  vec3 ret;
  ret.xy = (consts.NDCToViewMul * screenPos.xy + consts.NDCToViewAdd) * viewspaceDepth;
  ret.z = viewspaceDepth;
  return ret;
}

float XeGTAO_ScreenSpaceToViewSpaceDepth(float screenDepth, GTAOConstants consts) {
  float depthLinearizeMul = consts.DepthUnpackConsts.x;
  float depthLinearizeAdd = consts.DepthUnpackConsts.y;
  return depthLinearizeMul / (depthLinearizeAdd - screenDepth);
}

vec4 XeGTAO_CalculateEdges(float centerZ, float leftZ, float rightZ, float topZ, float bottomZ) {
  vec4 edgesLRTB = vec4(leftZ, rightZ, topZ, bottomZ) - centerZ;
  float slopeLR = (edgesLRTB.y - edgesLRTB.x) * 0.5;
  float slopeTB = (edgesLRTB.w - edgesLRTB.z) * 0.5;
  vec4 edgesLRTBSlopeAdjusted = edgesLRTB + vec4(slopeLR, -slopeLR, slopeTB, -slopeTB);
  edgesLRTB = min(abs(edgesLRTB), abs(edgesLRTBSlopeAdjusted));
  return clamp(1.25 - edgesLRTB / (centerZ * 0.011), 0.0, 1.0);
}

// 2 bits per edge: 4 gradient values (0, 0.33, 0.66, 1) for smoother transitions.
float XeGTAO_PackEdges(vec4 edgesLRTB) {
  edgesLRTB = round(clamp(edgesLRTB, 0.0, 1.0) * 2.9);
  return dot(edgesLRTB, vec4(64.0 / 255.0, 16.0 / 255.0, 4.0 / 255.0, 1.0 / 255.0));
}

vec3 XeGTAO_CalculateNormal(vec4 edgesLRTB, vec3 pixCenterPos, vec3 pixLPos, vec3 pixRPos, vec3 pixTPos,
                            vec3 pixBPos) {
  vec4 acceptedNormals = clamp(vec4(edgesLRTB.x * edgesLRTB.z, edgesLRTB.z * edgesLRTB.y, edgesLRTB.y * edgesLRTB.w,
                                    edgesLRTB.w * edgesLRTB.x) + 0.01, 0.0, 1.0);
  pixLPos = normalize(pixLPos - pixCenterPos);
  pixRPos = normalize(pixRPos - pixCenterPos);
  pixTPos = normalize(pixTPos - pixCenterPos);
  pixBPos = normalize(pixBPos - pixCenterPos);
  vec3 pixelNormal = acceptedNormals.x * cross(pixLPos, pixTPos) + acceptedNormals.y * cross(pixTPos, pixRPos) +
                     acceptedNormals.z * cross(pixRPos, pixBPos) + acceptedNormals.w * cross(pixBPos, pixLPos);
  return normalize(pixelNormal);
}

// http://h14s.p5r.org/2012/09/0x5f3759df.html, [Drobot2014a] Low Level Optimizations for GCN
float XeGTAO_FastSqrt(float x) {
  return intBitsToFloat(0x1fbd1df5 + (floatBitsToInt(x) >> 1));
}
// Input -1 to 1, output 0 to PI (seblagarde.wordpress.com, inverse trigonometric functions on GCN).
float XeGTAO_FastACos(float inX) {
  const float PI = 3.141593;
  const float HALF_PI = 1.570796;
  float x = abs(inX);
  float res = -0.156583 * x + HALF_PI;
  res *= XeGTAO_FastSqrt(1.0 - x);
  return (inX >= 0.0) ? res : PI - res;
}

// From https://www.shadertoy.com/view/3tB3z3, with R2.
uint HilbertIndex(uint posX, uint posY) {
  uint index = 0u;
  for (uint curLevel = XE_HILBERT_WIDTH / 2u; curLevel > 0u; curLevel /= 2u) {
    uint regionX = (posX & curLevel) > 0u ? 1u : 0u;
    uint regionY = (posY & curLevel) > 0u ? 1u : 0u;
    index += curLevel * curLevel * ((3u * regionX) ^ regionY);
    if (regionY == 0u) {
      if (regionX == 1u) {
        posX = (XE_HILBERT_WIDTH - 1u) - posX;
        posY = (XE_HILBERT_WIDTH - 1u) - posY;
      }
      uint temp = posX;
      posX = posY;
      posY = temp;
    }
  }
  return index;
}

// The sample's noise: a Hilbert curve driving R2. It rotates over 64 patterns only when a temporal filter can
// smooth it (NoiseIndex), else it stays fixed.
vec2 SpatioTemporalNoise(uvec2 pixCoord, uint temporalIndex) {
  uint index = HilbertIndex(pixCoord.x, pixCoord.y);
  index += 288u * (temporalIndex % 64u);
  return fract(0.5 + float(index) * vec2(0.75487766624669276005, 0.5698402909980532659114));
}
