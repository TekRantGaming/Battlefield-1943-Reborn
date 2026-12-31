// A vertex shader for test_host_draw, in the translator's layout (shader_info.h): set 0 the guest memory, set 1 the
// system, float and fetch constants. It does what a translated vertex shader of the game does with the parts the
// test checks: the index from Vulkan swapped by the system constants' endian, the base index added, masked to 24 bits
// and clamped; the position read from guest memory through vertex fetch constant 0 (four big endian floats a vertex);
// the guest to host NDC transform of the system constants; float constant 0 (the packed one) as interpolator 0.
#version 450

#ifdef PARTS  // a card whose buffers are smaller than the guest memory: so many of them, equal ones (run.py)
layout(set = 0, binding = 0, std430) readonly buffer XeSharedMemory {
  uint words[];
} xe_shared_memory[PARTS];
uint guest(uint at) {
  uint part = uint(xe_shared_memory[0].words.length());
  return xe_shared_memory[at / part].words[at % part];
}
#else
layout(set = 0, binding = 0, std430) readonly buffer XeSharedMemory {
  uint words[];
} xe_shared_memory;
uint guest(uint at) { return xe_shared_memory.words[at]; }
#endif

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
  for (int i = 0; i < 4; ++i) p[i] = uintBitsToFloat(swap(guest(base + uint(i)), endian));
  vec3 scale = vec3(xe_system.ndc_scale_x, xe_system.ndc_scale_y, xe_system.ndc_scale_z);
  vec3 offset = vec3(xe_system.ndc_offset_x, xe_system.ndc_offset_y, xe_system.ndc_offset_z);
  gl_Position = vec4(p.xyz * scale + offset * p.w, p.w);
  xe_interpolator0 = xe_float_vertex.c[0];
}
