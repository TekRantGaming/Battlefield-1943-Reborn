
#define XE_GTAO_DEPTH_MIP_LEVELS 5
#define XE_GTAO_NUMTHREADS_X 8
#define XE_GTAO_NUMTHREADS_Y 8
#define XE_GTAO_DEFAULT_RADIUS_MULTIPLIER 1.457
#define XE_GTAO_DEFAULT_FALLOFF_RANGE 0.615
#define XE_HILBERT_LEVEL 6u
#define XE_HILBERT_WIDTH (1u << XE_HILBERT_LEVEL)
#define SSGI_PI 3.14159265
#define SSGI_HALF_PI 1.5707963

// D918: a value with an infinity or a NaN in it becomes 0, by its bits (a driver may fold isnan away without the
// float controls, and min, max and clamp leave a NaN undefined), and mix() with a bvec is a select. One such texel,
// from the scene's light or the game's own shaders on another driver, otherwise spread through the weighted sums
// below (a NaN times a weight of 0 is still NaN) and the a-trous steps into a black or white block, and lived on in
// the history.
vec4 SsgiFinite(vec4 v) {
#ifdef SSGI_NAN_TEST_NOFIX
  return v;  // NXR_SSGI_NAN_TEST=2: the injection without this guard (the before of an A/B in one build)
#endif
  return mix(v, vec4(0.0), equal(floatBitsToUint(v) & uvec4(0x7F800000u), uvec4(0x7F800000u)));
}

struct GTAOConstants {
  ivec2 ViewportSize;
  vec2 ViewportPixelSize;  // 1 / ViewportSize
  vec2 DepthUnpackConsts;
  vec2 CameraTanHalfFOV;
  vec2 NDCToViewMul;
  vec2 NDCToViewAdd;
  vec2 NDCToViewMul_x_PixelSize;
  float EffectRadius;  // the depth prefilter's weights only (KK's GI Gtao: 6 near planes)
  float EffectFalloffRange;
  float RadiusMultiplier;
  float Padding0;
  float FinalValuePower;
  float DenoiseBlurBeta;
  float SampleDistributionPower;
  float ThinOccluderCompensation;
  float DepthMIPSamplingOffset;
  int NoiseIndex;
};

layout(set = 0, binding = 0) uniform SsgiConstants {
  GTAOConstants g_GTAOConsts;  // XeGTAO's, as the depth was prepared (ViewportSize is the padded size)
  ivec4 kk_Source;             // xy: the picture's origin in the targets (host pixels), zw: its size
  uvec4 kk_Working;            // xy: working size covering the picture, zw: padded size (multiples of 16)
  vec4 kk_Params;              // x: step (1 or 2), y: unused, z: radius, w: thickness (world units)
  vec4 kk_Gather;              // x: slices, y: steps per side, z: largest radius on the screen (working pixels),
                               // w: intensity (with KK's x3 calibration)
  vec4 kk_Ambient;             // rgb: the frame's flat ambient light (picture values), w: the largest albedo (linear)
  vec4 kk_Mode;                // x: occlusion of the ambient (0 to 1), y: debug view, z: radiance mips, w: denoise step
  vec4 kk_Extra;               // x: 1 the composite writes every pixel (BF_AO_DISCARD_AB, tests), y: noise index, z: 1 with a history, w: the new light's weight
  vec4 kk_Reprojection[4];     // rows: last frame's clip = R x this frame's clip (the camera vote, D118)
  vec4 kk_DepthRange;          // x: z_max - z_min, y: z_min, z, w: last frame's depth unpack mul, add
  vec4 kk_Shape;               // x: multi-bounce strength, y: largest darkening share, z: gamma, w: sunlit restoration
  vec4 kk_Distance;            // x: max camera distance (0 unlimited), y: fade start
  vec4 kk_Sky;                 // x, y: sky test (x * stored >= y)
};

// Stored depth at (or past) the far plane: the cleared sky.
bool IsSky(float stored) {
  return kk_Sky.x * stored >= kk_Sky.y;
}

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

float XeGTAO_FastSqrt(float x) {
  return intBitsToFloat(0x1fbd1df5 + (floatBitsToInt(x) >> 1));
}
float XeGTAO_FastACos(float inX) {
  const float PI = 3.141593;
  const float HALF_PI = 1.570796;
  float x = abs(inX);
  float res = -0.156583 * x + HALF_PI;
  res *= XeGTAO_FastSqrt(1.0 - x);
  return (inX >= 0.0) ? res : PI - res;
}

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

// XeGTAO's Hilbert curve driving R2 with KK's different start (17), so the GI's pattern is not the AO's. The same
// every frame without a temporal filter (nothing crawls); with one, another per frame (kk_Extra.y).
vec2 Noise(uvec2 pixCoord) {
  uint index = HilbertIndex(pixCoord.x, pixCoord.y) + 17u + 288u * (uint(kk_Extra.y) % 64u);
  return fract(0.5 + float(index) * vec2(0.75487766624669276005, 0.5698402909980532659114));
}

float Luma(vec3 c) {
  return dot(c, vec3(0.2126, 0.7152, 0.0722));
}

// The game's targets hold gamma encoded values (about 2.2 on Battlefield 1943's 8-bit scene colour): the light is
// gathered and added in linear light.
vec3 ToLinear(vec3 c) {
  return pow(max(c, vec3(0.0)), vec3(kk_Shape.z));
}
vec3 ToGamma(vec3 c) {
  return pow(max(c, vec3(0.0)), vec3(1.0 / kk_Shape.z));
}

float CameraDistance(vec2 workingPixel, float z) {
  vec2 uv = (workingPixel + 0.5) * g_GTAOConsts.ViewportPixelSize;
  return length(XeGTAO_ComputeViewspacePosition(uv, z, g_GTAOConsts));
}
bool BeyondDistance(vec2 pixel, float z) {
  return kk_Distance.x > 0.0 && CameraDistance(pixel, z) >= kk_Distance.x;
}
