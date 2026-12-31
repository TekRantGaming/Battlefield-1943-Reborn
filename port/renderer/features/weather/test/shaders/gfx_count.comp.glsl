#version 450
// Each run reads what the last one wrote: a barrier left out shows as a wrong count.
layout(local_size_x = 64) in;
layout(binding = 0) uniform CountConstants { uvec4 turn; } b;
layout(std430, binding = 1) buffer Counts { uint n[]; } counts;
layout(std430, binding = 2) buffer Turned { uint n[]; } turned;
void main() {
  uint i = gl_GlobalInvocationID.x;
  uint size = uint(counts.n.length());
  if (b.turn.x == 0u) turned.n[i] = counts.n[(i + b.turn.y) % size] + 1u;
  else counts.n[i] = turned.n[(i + b.turn.y) % size] + 1u;
}
