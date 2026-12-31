#version 450
// The terrain's heights as plain numbers (Sky::DrawPlainHeights). The game's heightmap holds the bits of 16 bit numbers in
// a format of another kind, so each reader took four texels, decoded each and blended them by hand. From this copy one
// look does it. A strip of rows at a time.
layout(local_size_x = 8, local_size_y = 8) in;
layout(std140, set = 0, binding = 0) uniform PlainHeights {
  vec4 k_plain;  // x the heightmap's size, y how its texels are read (TerrainDecode), z the first row
};
layout(set = 0, binding = 1) uniform sampler2DArray g_height;
layout(set = 0, binding = 2, r32f) uniform writeonly image2D g_plain;

void main() {
  ivec2 p = ivec2(gl_GlobalInvocationID.xy) + ivec2(0, int(k_plain.z));
  if (any(greaterThanEqual(p, ivec2(k_plain.x)))) return;
  float h = textureLod(g_height, vec3((vec2(p) + 0.5) / k_plain.x, 0.0), 0.0).r;
  if (k_plain.y == 1.0) {
    h = float(packHalf2x16(vec2(h, 0.0)) & 0xFFFFu) / 65535.0;
  } else if (k_plain.y == 2.0) {
    float b = round(h * 32767.0);
    h = (b < 0.0 ? b + 65536.0 : b) / 65535.0;
  }
  imageStore(g_plain, p, vec4(h));
}
