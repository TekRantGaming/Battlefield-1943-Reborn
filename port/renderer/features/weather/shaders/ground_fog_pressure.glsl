// Ours: the ground fog's pressure, four rounds of WeatherSphere's kJacobiCS (vulkan/ground_fog/jacobi_cs.glsl) in one go,
// the same numbers. That one is a pass of its own for each round, and reads ten texels a place, each with what stands
// there. Here a group reads its square and four texels round it once, and works in the memory the group shares: each round
// needs one texel more round it, so after four the 16 x 16 in the middle are right, and only those are written.
layout(local_size_x = 24, local_size_y = 24) in;
layout(set = 0, binding = 1) uniform sampler2D g_p;
layout(set = 0, binding = 2) uniform sampler2D g_aux;
layout(set = 0, binding = 3) uniform sampler2D g_solid;
layout(set = 0, binding = 4, r32f) uniform writeonly image2D g_p_out;
const int kSide = 24, kRound = 4;
// A square's row more on each side, so that no place asks for what lies outside of the memory.
const int kWide = kSide + 2;
shared float s_p[2][kWide * kWide];
shared uint s_kind[kWide * kWide];  // 0: air, 1: what stands there, 2: off the field (its pressure is 0)
int place(ivec2 l) { return (l.y + 1) * kWide + l.x + 1; }
float beside(int from, int at, float pc) {
  uint kind = s_kind[at];
  return kind == 2u ? 0.0 : kind == 1u ? pc : s_p[from][at];
}
void main() {
  ivec2 dims = imageSize(g_p_out), l = ivec2(gl_LocalInvocationID.xy);
  ivec2 t = ivec2(gl_WorkGroupID.xy) * (kSide - 2 * kRound) + l - kRound;
  int at = place(l);
  bool off = off_field(t, dims);
  ivec2 c = clamp(t, ivec2(0), dims - 1);
  float h = g_now.z / float(dims.x), b = 0.0;
  s_kind[at] = off ? 2u : texelFetch(g_solid, clamp(c, ivec2(0), textureSize(g_solid, 0) - 1), 0).r > 0.5 ? 1u : 0u;
  s_p[0][at] = off ? 0.0 : texelFetch(g_p, c, 0).r;
  if (!off) b = texelFetch(g_aux, c, 0).x;
  // (The row round the square is never right and never needed.)
  if (l.x == 0) s_kind[at - 1] = 2u;
  if (l.x == kSide - 1) s_kind[at + 1] = 2u;
  if (l.y == 0) s_kind[at - kWide] = 2u;
  if (l.y == kSide - 1) s_kind[at + kWide] = 2u;
  for (int i = 0; i < kRound; ++i) {
    int from = i & 1;
    barrier();
    float pc = s_p[from][at];
    float p = (beside(from, at - 1, pc) + beside(from, at + 1, pc) + beside(from, at - kWide, pc) + beside(from, at + kWide, pc) - h * h * b) * 0.25;
    s_p[from ^ 1][at] = off || isnan(p) || isinf(p) ? 0.0 : p;
  }
  if (!off && all(greaterThanEqual(l, ivec2(kRound))) && all(lessThan(l, ivec2(kSide - kRound))))
    imageStore(g_p_out, t, vec4(s_p[0][at]));
}
