// Ours: for each 8 x 8 texels of the clouds' march, in which of 96 stretches along their rays there can be cloud: a bit for
// each, and where the first begins and how long they are (0: not known, every step is taken). All rays of a tile leave the
// same steps out then, so the card's threads stay together (docs/r2d/sky.md, "The empty steps by tiles").
// One ray goes through the tile's middle. At each of its steps it asks for all that the tile's rays can touch there: the
// widened map (cloud_reach_wide.glsl) as far to the sides as the tile and the step are wide, the heights likewise. So what is
// left out had no cloud to begin with.
layout(std140, set = 0, binding = 14) uniform ReachConstants {
  vec4 reach_map, reach_cover, reach_rise, reach_high, reach_storm;  // (cloud_reach_ask.glsl)
};
layout(set = 0, binding = 16) uniform sampler2D cloudReachWideTex;
layout(set = 0, binding = 17, rgba32ui) uniform writeonly uimage2D cloudTilesOut;
layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

const float kCell = 3200.0 / 13.0, kCells = 512.0;
const int kSteps = 96;
// How far a ray goes from the eye, which stands under it, to the height `over` over the sea.
float to_height(vec3 cam, vec3 rd, float over) {
  float b = (PLANET_R + cam.y) * rd.y, c = (cam.y - over) * (2.0 * PLANET_R + cam.y + over), root = sqrt(max(b * b - c, 0.0));
  return b > 0.0 ? -c / (b + root) : root - b;
}
void main() {
  ivec2 tile = ivec2(gl_GlobalInvocationID.xy), size = max(ivec2(view.xy) / 2, ivec2(1));
  if (any(greaterThanEqual(tile * 8, size))) return;
  vec3 cam = eye.xyz / max(misc.z, 1e-3);
  vec2 from = vec2(tile * 8) / vec2(size), to = vec2(tile * 8 + 8) / vec2(size);
  vec3 rd = Ray(0.5 * (from + to));
  float ta = 1e9, tb = 0.0, wide = 0.0;
  bool all_meet = true;
  for (int i = 0; i < 5; ++i) {
    vec3 r = i == 4 ? rd : Ray(vec2((i & 1) == 0 ? from.x : to.x, (i & 2) == 0 ? from.y : to.y));
    wide = max(wide, length(r - rd));
    if (r.y < -0.02) {
      all_meet = false;
      continue;
    }
    ta = min(ta, to_height(cam, r, cloud.z)), tb = max(tb, min(to_height(cam, r, cloud.z + cloud.w + 400.0), 60000.0));
  }
  if (ta > tb) {  // (none of the five looks up at the layer near enough: one between them may)
    imageStore(cloudTilesOut, tile, uvec4(~0u, ~0u, ~0u, 0u));
    return;
  }
  // (The two numbers as the march will read them.)
  ta *= 0.98, tb = all_meet ? min(tb * 1.02, 60000.0) : 60000.0;
  uvec4 way = uvec4(0u, 0u, 0u, packHalf2x16(vec2(ta, (tb - ta) / float(kSteps) * 1.002)));
  vec2 span = unpackHalf2x16(way.w);
  ta = span.x;
  float ds = span.y, lean = max(cloud_kinds.x, 0.0), over = reach_high.z - cloud.z;
  float h1 = altitude(cam + rd * ta, cam);
  for (int i = 0; i < kSteps; ++i) {
    float t = ta + (float(i) + 0.5) * ds, side = (t + 0.5 * ds) * wide + 4.0;  // (4: the heights' own rounding)
    float cells = (side + 0.5 * ds) * (1.0 + lean) / kCell, h0 = h1;
    h1 = altitude(cam + rd * (t + 0.5 * ds), cam);
    bool can = cells >= 4.0;
    if (!can) {
      vec2 wp = cam.xz + rd.xz * t + drift.xy + vec2(0.894427, 0.447214) * (cloud_kinds.x * max(0.5 * (h0 + h1) - cloud.z, 0.0));
      vec2 at = clamp(floor((wp - reach_map.xy) / kCell), vec2(0.0), vec2(kCells - 1.0));
      vec4 r = texelFetch(cloudReachWideTex, ivec2(at.x + kCells * (cells < 1.0 ? 0.0 : cells < 2.0 ? 1.0 : 2.0), at.y), 0);
      float low = min(h0, h1) - side, high = max(h0, h1) + side;
      can = (low + over <= r.r * reach_high.x && high + over >= r.g * reach_high.y) ||
            (r.b > 0.5 && high - cloud_deck.y >= -1.0 && low - cloud_deck.y <= max(cloud_deck.z, 1.0) + 1.0);
    }
    if (can) way[i >> 5] |= 1u << (i & 31);
  }
  imageStore(cloudTilesOut, tile, way);
}
