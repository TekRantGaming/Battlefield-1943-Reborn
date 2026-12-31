// The fluid's buckets' starts: an exclusive prefix sum of the counts, in three passes over every compute unit. Blocks of
// 256 buckets scanned each by its own workgroup, the blocks' sums scanned by one, each block's offset added. From
// NativeXRenderer's fluid.cpp (MIT, Copyright (c) 2026 Gustavo Garcia; LICENSE-NativeXRenderer), 0.4.8.12. ../shaders.py
// puts the fluid's common part in front and defines one of SCAN_BLOCKS, SCAN_SUMS and SCAN_ADD.
layout(std430, set = 0, binding = 23) buffer FluidBlockSums { uint g_block[]; };
shared uint s_scan[256];
uint group_scan(uint v, uint t) {  // the group's inclusive sum to thread t
  s_scan[t] = v;
  barrier();
  for (uint off = 1u; off < 256u; off <<= 1u) {
    uint add = t >= off ? s_scan[t - off] : 0u;
    barrier();
    s_scan[t] += add;
    barrier();
  }
  return s_scan[t];
}
layout(local_size_x = 256) in;

#if defined(SCAN_BLOCKS)
void main() {
  uint t = gl_LocalInvocationID.x, g = gl_WorkGroupID.x, n = uint(f_counts.z), idx = g * 256u + t;
  uint v = idx < n ? g_counts[idx] : 0u;
  uint inc = group_scan(v, t);
  if (idx < n) g_starts[idx] = inc - v;
  if (t == 255u) g_block[g] = inc;
}
#elif defined(SCAN_SUMS)
void main() {
  uint t = gl_LocalInvocationID.x, n = uint(f_counts.z), blocks = (n + 255u) / 256u;
  uint per = (blocks + 255u) / 256u, b = t * per, sum = 0u;
  for (uint k = 0u; k < per; ++k)
    if (b + k < blocks) sum += g_block[b + k];
  uint run = group_scan(sum, t) - sum;
  for (uint k = 0u; k < per; ++k)
    if (b + k < blocks) {
      uint s = g_block[b + k];
      g_block[b + k] = run;
      run += s;
    }
}
#else
void main() {
  uint t = gl_LocalInvocationID.x, g = gl_WorkGroupID.x, n = uint(f_counts.z), idx = g * 256u + t;
  if (idx >= n) return;
  uint s = g_starts[idx] + g_block[g];
  g_starts[idx] = s;
  g_cursor[idx] = s;
}
#endif
