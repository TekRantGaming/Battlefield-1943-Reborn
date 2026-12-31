// Ours: the map of where the clouds can be (cloud_reach.glsl) once more, three times side by side: what a cell or any cell
// one, two and four around it holds. So one read answers for all that lies within so many cells of a place.
layout(set = 0, binding = 15) uniform sampler2D cloudReachTex;
layout(set = 0, binding = 17, rgba8) uniform writeonly image2D reachWideOut;
layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;
void main() {
  ivec2 cell = ivec2(gl_GlobalInvocationID.xy), size = textureSize(cloudReachTex, 0);
  vec4 within[3] = vec4[3](vec4(0.0, 1.0, 0.0, 1.0), vec4(0.0, 1.0, 0.0, 1.0), vec4(0.0, 1.0, 0.0, 1.0));
  for (int y = -4; y <= 4; ++y)
    for (int x = -4; x <= 4; ++x) {
      vec4 r = texelFetch(cloudReachTex, clamp(cell + ivec2(x, y), ivec2(0), size - 1), 0);
      int away = max(abs(x), abs(y));
      for (int i = away <= 1 ? 0 : away <= 2 ? 1 : 2; i < 3; ++i)
        within[i] = vec4(max(within[i].r, r.r), min(within[i].g, r.g), max(within[i].b, r.b), 1.0);
    }
  for (int i = 0; i < 3; ++i) imageStore(reachWideOut, cell + ivec2(i * size.x, 0), within[i]);
}
