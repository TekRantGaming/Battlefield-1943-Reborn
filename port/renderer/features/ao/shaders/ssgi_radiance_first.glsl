
layout(local_size_x = 8, local_size_y = 8) in;
layout(set = 0, binding = 1) uniform sampler2D g_srcSceneColor;   // a copy of the scene colour (host pixels)
layout(set = 0, binding = 2) uniform sampler2D g_srcSourceDepth;  // the scene's stored depth (host pixels)
layout(set = 0, binding = 3, rgba16f) uniform writeonly image2D g_outRadianceMIP0;
layout(set = 0, binding = 4, rgba16f) uniform writeonly image2D g_outRadianceMIP1;
layout(set = 0, binding = 5, rgba16f) uniform writeonly image2D g_outRadianceMIP2;
layout(set = 0, binding = 6, rgba16f) uniform writeonly image2D g_outRadianceMIP3;
layout(set = 0, binding = 7, rgba16f) uniform writeonly image2D g_outRadianceMIP4;

// KK's SourceRadiance (task 073): the final lit picture is not diffuse reflectance. A bounded amount of energy is
// restored only where the brightness is above the frame's ambient lit albedo ceiling, a sunlit-ness heuristic (no
// sun direction, no material). The smooth ramp avoids a moving hard threshold; one peak keeps the source's hue.
vec3 SourceRadiance(vec3 energy) {
  float ambient = Luma(max(kk_Ambient.rgb, vec3(0.0)));
  float ceiling = ambient * pow(kk_Ambient.w, 1.0 / kk_Shape.z);
  float lower = pow(ceiling, kk_Shape.z);
  float upper = pow(ceiling + max(0.15, ceiling), kk_Shape.z);
  float sunlit = smoothstep(lower, upper, Luma(energy));
  float peak = max(max(energy.r, energy.g), energy.b);
  return energy + (energy / max(peak, 1e-4)) * (kk_Shape.w * sunlit);
}

// Our form (NOTICE.md): the depth and the colour of all four working pixels, each a block of SSGI_STEP x SSGI_STEP host
// texels, are read first. The compiler knows how many there are and lays the turns side by side, so none waits for
// another. The sums are the same.
#define SSGI_BLOCK (SSGI_STEP * SSGI_STEP)
vec3 g_color[4 * SSGI_BLOCK];
float g_depth[4 * SSGI_BLOCK];

void ReadBlocks(uvec2 pixCoord) {
  ivec2 last = kk_Source.xy + kk_Source.zw - 1;
  [[unroll]] for (int k = 0; k < 4; ++k) {
    ivec2 base = kk_Source.xy + ivec2(min(pixCoord + uvec2(k & 1, k >> 1), kk_Working.xy - 1u)) * SSGI_STEP;
    [[unroll]] for (int s = 0; s < SSGI_BLOCK; ++s) {
      ivec2 p = min(base + ivec2(s % SSGI_STEP, s / SSGI_STEP), last);
      g_depth[k * SSGI_BLOCK + s] = texelFetch(g_srcSourceDepth, p, 0).x;
      g_color[k * SSGI_BLOCK + s] = texelFetch(g_srcSceneColor, p, 0).rgb;
    }
  }
}

vec3 RadianceAt(int k) {
  vec3 sum = vec3(0.0);
  [[unroll]] for (int i = k * SSGI_BLOCK; i < (k + 1) * SSGI_BLOCK; ++i) {
    // Every host texel is tested before the mean: a half resolution block may hold both rock and sky, and the
    // sky must never send light.
    sum += IsSky(g_depth[i]) ? vec3(0.0) : g_color[i];
  }
  return SourceRadiance(ToLinear(sum / float(SSGI_BLOCK)));
}

shared vec3 g_scratch[8][8];

void main() {
  uvec2 baseCoord = gl_GlobalInvocationID.xy;
  uvec2 t = gl_LocalInvocationID.xy;
  uvec2 pixCoord = baseCoord * 2u;
  ReadBlocks(pixCoord);
  vec3 r0 = RadianceAt(0);
  vec3 r1 = RadianceAt(1);
  vec3 r2 = RadianceAt(2);
  vec3 r3 = RadianceAt(3);
  imageStore(g_outRadianceMIP0, ivec2(pixCoord), vec4(r0, 1.0));
  imageStore(g_outRadianceMIP0, ivec2(pixCoord + uvec2(1u, 0u)), vec4(r1, 1.0));
  imageStore(g_outRadianceMIP0, ivec2(pixCoord + uvec2(0u, 1u)), vec4(r2, 1.0));
  imageStore(g_outRadianceMIP0, ivec2(pixCoord + uvec2(1u, 1u)), vec4(r3, 1.0));

  vec3 m1 = (r0 + r1 + r2 + r3) * 0.25;
  imageStore(g_outRadianceMIP1, ivec2(baseCoord), vec4(m1, 1.0));
  g_scratch[t.x][t.y] = m1;
  memoryBarrierShared();
  barrier();

  if (all(equal(t % 2u, uvec2(0u)))) {
    vec3 m2 = (g_scratch[t.x][t.y] + g_scratch[t.x + 1u][t.y] + g_scratch[t.x][t.y + 1u] +
               g_scratch[t.x + 1u][t.y + 1u]) * 0.25;
    imageStore(g_outRadianceMIP2, ivec2(baseCoord / 2u), vec4(m2, 1.0));
    g_scratch[t.x][t.y] = m2;
  }
  memoryBarrierShared();
  barrier();

  if (all(equal(t % 4u, uvec2(0u)))) {
    vec3 m3 = (g_scratch[t.x][t.y] + g_scratch[t.x + 2u][t.y] + g_scratch[t.x][t.y + 2u] +
               g_scratch[t.x + 2u][t.y + 2u]) * 0.25;
    imageStore(g_outRadianceMIP3, ivec2(baseCoord / 4u), vec4(m3, 1.0));
    g_scratch[t.x][t.y] = m3;
  }
  memoryBarrierShared();
  barrier();

  if (all(equal(t % 8u, uvec2(0u)))) {
    vec3 m4 = (g_scratch[t.x][t.y] + g_scratch[t.x + 4u][t.y] + g_scratch[t.x][t.y + 4u] +
               g_scratch[t.x + 4u][t.y + 4u]) * 0.25;
    imageStore(g_outRadianceMIP4, ivec2(baseCoord / 8u), vec4(m4, 1.0));
  }
}
