#version 450
// The layer's test: a colour and the texel's place into an image, a part of it by a specialization constant.
layout(local_size_x = 8, local_size_y = 8) in;
layout(constant_id = 7) const bool SC_TWICE = false;
layout(binding = 4) uniform FillConstants { vec4 colour; vec4 step; } b;
layout(binding = 9, rgba16f) uniform writeonly image2D g_out;
void main() {
  ivec2 p = ivec2(gl_GlobalInvocationID.xy);
  if (any(greaterThanEqual(p, imageSize(g_out)))) return;
  imageStore(g_out, p, (b.colour + b.step * float(p.x + 100 * p.y)) * (SC_TWICE ? 2.0 : 1.0));
}
