#version 450
// The ground's height at a place, from the game's terrain heightmap (../game/ground_probe.h). NativeXRenderer 0.4.8.12's
// (terrain.cpp; MIT, Copyright (c) 2026 Gustavo Garcia: ../LICENSE-NativeXRenderer).
layout(local_size_x = 1) in;
layout(std140, set = 0, binding = 0) uniform TerrainProbeConstants {
  vec4 k_scale, k_offset, k_uv;  // the terrain's c20, c21 and c22
  vec4 k_target;                 // z the heightmap's size
  vec4 k_decode;                 // x how its texels are read (below)
  vec4 k_probe;                  // xy the place (the world's x and z), w the ask's number
};
layout(set = 0, binding = 1) uniform sampler2DArray g_height;
layout(std430, set = 0, binding = 2) writeonly buffer TerrainProbeResult { uint g_result[]; };

// A k_16 heightmap's texels as the host's format holds them: their bits in an R16_FLOAT (1), in an R16_SNORM (2), or as
// they are.
float Texel(ivec2 p) {
  int n = int(k_target.z);
  p = clamp(p, ivec2(0), ivec2(n - 1));
  float h = texelFetch(g_height, ivec3(p, 0), 0).r;
  if (k_decode.x == 1.0) return float(packHalf2x16(vec2(h, 0.0)) & 0xFFFFu) / 65535.0;
  if (k_decode.x == 2.0) {
    float b = round(h * 32767.0);
    return (b < 0.0 ? b + 65536.0 : b) / 65535.0;
  }
  return h;
}

float Height(vec2 xz) {
  vec2 g = (xz - k_offset.xz) / k_scale.xz;
  vec2 t = (g * k_uv.xy + k_uv.zw) * k_target.z - 0.5;
  ivec2 i = ivec2(floor(t));
  vec2 f = t - vec2(i);
  float a = mix(Texel(i), Texel(i + ivec2(1, 0)), f.x);
  float b = mix(Texel(i + ivec2(0, 1)), Texel(i + ivec2(1, 1)), f.x);
  return mix(a, b, f.y) * k_scale.y + k_offset.y;
}

void main() {
  g_result[0] = uint(k_probe.w);
  g_result[1] = floatBitsToUint(Height(k_probe.xy));
}
