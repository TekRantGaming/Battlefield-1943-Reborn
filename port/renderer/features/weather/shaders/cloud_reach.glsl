// Ours: the map of where the clouds can be (../../sky/cloud_reach.h), a cell a thread. What it does with the noise is what
// cloud_density (WeatherSphere's, above) does with it in fair weather, and every step of that only grows with what it is
// given: so from the most of the noise over a cell come the most cover, the tallest kind and the deepest column.
layout(std140, set = 0, binding = 14) uniform ReachConstants {
  vec4 reach_map, reach_cover, reach_rise, reach_high, reach_storm;  // (cloud_reach_ask.glsl)
};
layout(set = 0, binding = 15, rgba8) uniform writeonly image2D reachOut;
layout(set = 0, binding = 16) uniform sampler2D reachFieldTex;  // the most of the weather map's r and g over what a cell reads of it, at its first texel
layout(set = 0, binding = 17) uniform sampler2D reachFinerTex;  // the same of its finer reads: r, g the single cloud's, b the rain's cells, a the deck's
layout(set = 0, binding = 18) uniform sampler3D reachFootTex;   // and of the shape's r, its third level, across
layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

const float kCell = 3200.0 / 13.0;  // (the base's slow wander is a noise of 3200: its squares' borders are cells' borders)
const float kMargin = 2.0;          // a cell and this much round it: the sampler's own rounding is less

ivec2 first(vec2 at, float tile, vec2 off, float n) { return ivec2(floor((at / tile + off) * n - 0.5)); }
// The profile over its foot (height_gradient from a tenth up): it only falls with the height and grows with the kind.
float falling(float h, float kind) {
  float stratus = 1.0 - smoothstep(0.15, 0.3, h), cumulus = 1.0 - smoothstep(0.35, 0.9, h), tall = 1.0 - smoothstep(0.85, 1.0, h);
  return kind < 0.5 ? mix(stratus, cumulus, kind * 2.0) : mix(cumulus, tall, kind * 2.0 - 1.0);
}
void main() {
  ivec2 cell = ivec2(gl_GlobalInvocationID.xy), size = imageSize(reachOut);
  vec2 corner = reach_map.xy + vec2(cell) * kCell, at = corner - kMargin;
  // The rim stands for all that lies outside the map: cloud can be anywhere there. So it can where the storm is.
  if (any(equal(cell, ivec2(0))) || any(equal(cell, size - 1)) ||
      (all(lessThan(at, reach_storm.zw)) && all(greaterThan(corner + kCell + kMargin, reach_storm.xy)))) {
    imageStore(reachOut, cell, vec4(1.0, 0.0, 1.0, 1.0));
    return;
  }
  vec2 field = texelFetch(reachFieldTex, first(at, weather_scale, vec2(0.0), 512.0) & 511, 0).rg;
  vec2 near = texelFetch(reachFinerTex, first(at, 9000.0, vec2(0.13, 0.52), 512.0) & 511, 0).rg;
  float rain = texelFetch(reachFinerTex, first(at, 12000.0, vec2(0.71, 0.37), 512.0) & 511, 0).b;
  float deck = texelFetch(reachFinerTex, first(at, 18000.0, vec2(0.29, 0.71), 512.0) & 511, 0).a;
  // The most cover, over the covers set that the map is made for (the gathering counts for more the less is covered, and
  // takes away as well as adds: the more of the two ends).
  float gather = 0.35 + 1.25 * smoothstep(0.2, 0.6, field.r);
  vec2 sparse = 1.0 - smoothstep(vec2(0.3), vec2(0.65), reach_cover.xy);
  float cover = clamp(cover_amount(reach_cover.x) * (0.6 + field.r * 0.8), 0.0, 1.0);
  cover = clamp(cover * max(mix(1.0, gather, sparse.x), mix(1.0, gather, sparse.y)) * (0.75 + 0.5 * near.r), 0.0, 1.0);
  // The tallest kind and the most depth.
  float grow = mix(0.42, 1.75, smoothstep(0.25, 0.8, near.g)) * mix(0.8, 1.25, field.g);
  float kind = clamp(reach_rise.w + (field.g - 0.5) * 0.8 + (field.r - 0.5) * 0.6, 0.0, 1.0);
  kind = clamp(kind + (grow - 1.0) * 0.3, 0.0, 1.0);
  float raining = smoothstep(reach_cover.z - 0.035, reach_cover.z + 0.035, rain);
  cover = min(mix(cover, max(cover, 0.8), raining) + 0.002, 1.0);
  kind = mix(kind, 1.0, raining);
  grow = max(grow, mix(grow, 1.7, raining));
  float thick = min(reach_rise.z * mix(0.3, 1.0, smoothstep(0.3, 0.9, kind)) * grow, reach_rise.z + 300.0);
  // The base's wander: the most and the least of its noise are at the cell's corners (and what the margin adds).
  vec2 a = corner / 3200.0 + 17.0, b = a + vec2(1.0 / 13.0);
  vec4 wander = (vec4(vnoise(a), vnoise(vec2(b.x, a.y)), vnoise(vec2(a.x, b.y)), vnoise(b)) - 0.5) * 300.0;
  vec2 base = vec2(min(min(wander.x, wander.y), min(wander.z, wander.w)) - 1.0, max(max(wander.x, wander.y), max(wander.z, wander.w)) + 1.0);
  // How deep a column stands at the most by the shape at its foot, while the map holds.
  ivec2 y = ivec2(floor((reach_rise.xy + base) / shape_scale * 32.0 - 0.5));
  ivec2 across = first(at, shape_scale, vec2(0.0), 32.0) & 31;
  float foot = 0.0;
  for (int j = y.x; j <= y.y + 1 && j < y.x + 8; ++j) foot = max(foot, texelFetch(reachFootTex, ivec3(across.x, j & 31, across.y), 0).r);
  foot = y.y + 1 < y.x + 8 ? clamp((foot - (1.0 - cover)) / max(cover, 1e-3) + 0.002, 0.0, 1.0) : 1.0;
  thick *= mix(0.32, 1.0, pow(foot, 0.6));
  // The highest share of that at which the profile is over what the cover leaves.
  float from = 0.1, to = 1.0;
  for (int i = 0; i < 7; ++i) {
    float mid = 0.5 * (from + to);
    if (falling(mid, kind) + 0.001 > 1.0 - cover) from = mid; else to = mid;
  }
  float low = (base.x + reach_high.z) / reach_high.y, high = (base.y + thick * to + 1.0 + reach_high.z) / reach_high.x;
  imageStore(reachOut, cell, vec4(min(ceil(high * 255.0), 255.0) / 255.0, max(floor(low * 255.0), 0.0) / 255.0,
                                  deck >= reach_cover.w - 0.082 ? 1.0 : 0.0, 1.0));
}
