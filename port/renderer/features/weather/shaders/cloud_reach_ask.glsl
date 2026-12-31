// Ours: where the clouds can be (../../sky/cloud_reach.h). The march asks this map before it reads a sample's clouds:
// one read, and no more where no cloud can be.
layout(std140, set = 0, binding = 14) uniform ReachConstants {
  vec4 reach_map;    // xy the first cell's corner in the clouds' plan, z one over the map's width, w 1: it is there
  vec4 reach_cover;  // the cover set it is made for: x the most, y the least; the least levels z the rain's cells, w the deck begin at
  vec4 reach_rise;   // xy the least and the most of the base's height and the clouds' slow change (the shape's y); z the layer's depth, w its kind
  vec4 reach_high;   // x what a cell's highest height is a share of; y what its lowest is; z how far under the base both begin
  vec4 reach_storm;  // the storm's square in the clouds' plan: xy its least, zw its most; cloud can be anywhere in it
};
layout(set = 0, binding = 15) uniform sampler2D cloudReachTex;
bool reach_test = false;  // (the march sets it for its own samples)
bool cloud_reaches(vec2 wp, float alt) {
  if (reach_map.w < 0.5) return true;
  vec4 r = textureLod(cloudReachTex, (wp - reach_map.xy) * reach_map.z, 0.0);
  float over = alt - cloud.z + reach_high.z, in_deck = alt - cloud_deck.y;
  return (over <= r.r * reach_high.x && over >= r.g * reach_high.y) || (r.b > 0.5 && in_deck >= -1.0 && in_deck <= max(cloud_deck.z, 1.0) + 1.0);
}
