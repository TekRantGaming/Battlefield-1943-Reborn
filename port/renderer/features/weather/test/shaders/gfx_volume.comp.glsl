#version 450
layout(local_size_x = 4, local_size_y = 4, local_size_z = 4) in;
layout(binding = 0, r16f) uniform writeonly image3D g_volume;
void main() {
  ivec3 p = ivec3(gl_GlobalInvocationID);
  imageStore(g_volume, p, vec4(float(p.z) * 10.0 + float(p.x)));
}
