// The gun's vertex shader in test_mesh, in the translator's layout (as port/renderer/draw/test/shaders/
// draw_over_test.vert): the guest position read from memory, and interpolators 0 to 7 at locations 0 to 7, as the SDK's
// translator places a mask of 00FF (the gun's vertex shader 574AF3705A349158 has that mask). Interpolator 3 is a place
// in the world and interpolator 7 a place on the texture, where kOverPS reads them; both from the guest position and
// float constant 0 (the packed one).
#version 450

layout(set = 0, binding = 0, std430) readonly buffer XeSharedMemory {
  uint words[];
} xe_shared_memory;

layout(set = 1, binding = 0, std140) uniform XeSystemConstants {
  layout(offset = 8) uint vertex_index_endian;
  layout(offset = 16) int vertex_base_index;
  layout(offset = 128) float ndc_scale_x;
  layout(offset = 132) float ndc_scale_y;
  layout(offset = 136) float ndc_scale_z;
  layout(offset = 144) float ndc_offset_x;
  layout(offset = 148) float ndc_offset_y;
  layout(offset = 152) float ndc_offset_z;
  layout(offset = 496) uint vertex_index_min;
  layout(offset = 500) uint vertex_index_max;
} xe_system;

layout(set = 1, binding = 1, std140) uniform XeFloatConstantsVertex {
  vec4 c[1];
} xe_float_vertex;

layout(set = 1, binding = 4, std140) uniform XeFetchConstants {
  uvec4 words[48];
} xe_fetch;

layout(location = 0) out vec4 xe_interpolator0;
layout(location = 1) out vec4 xe_interpolator1;
layout(location = 2) out vec4 xe_interpolator2;
layout(location = 3) out vec4 xe_interpolator3;
layout(location = 4) out vec4 xe_interpolator4;
layout(location = 5) out vec4 xe_interpolator5;
layout(location = 6) out vec4 xe_interpolator6;
layout(location = 7) out vec4 xe_interpolator7;

// The translator's EndianSwap32Uint: 1 swaps the bytes of each half, 2 all four bytes, 3 the halves.
uint swap(uint v, uint endian) {
  if (endian == 1u || endian == 2u) v = ((v & 0x00FF00FFu) << 8) | ((v >> 8) & 0x00FF00FFu);
  if (endian == 2u || endian == 3u) v = (v << 16) | (v >> 16);
  return v;
}

void main() {
  uint index = swap(uint(gl_VertexIndex), xe_system.vertex_index_endian);
  index = (index + uint(xe_system.vertex_base_index)) & 0xFFFFFFu;
  index = clamp(index, xe_system.vertex_index_min, xe_system.vertex_index_max);
  uint word0 = xe_fetch.words[0].x, word1 = xe_fetch.words[0].y;
  uint base = (word0 >> 2) + index * 4u;
  uint endian = word1 & 3u;
  vec4 p;
  for (int i = 0; i < 4; ++i) p[i] = uintBitsToFloat(swap(xe_shared_memory.words[base + uint(i)], endian));
  vec3 scale = vec3(xe_system.ndc_scale_x, xe_system.ndc_scale_y, xe_system.ndc_scale_z);
  vec3 offset = vec3(xe_system.ndc_offset_x, xe_system.ndc_offset_y, xe_system.ndc_offset_z);
  gl_Position = vec4(p.xyz * scale + offset * p.w, p.w);
  vec4 c0 = xe_float_vertex.c[0];
  xe_interpolator0 = c0;
  xe_interpolator1 = vec4(0.0);
  xe_interpolator2 = vec4(0.0);
  xe_interpolator3 = vec4(p.x * 0.3 + c0.x, p.y * 0.15 + c0.y, c0.z, 1.0);
  xe_interpolator4 = vec4(0.0);
  xe_interpolator5 = vec4(0.0);
  xe_interpolator6 = vec4(0.0);
  xe_interpolator7 = vec4(p.x * 0.5 + 0.5 + c0.w, 0.5 - p.y * 0.5, 0.0, 1.0);
}
