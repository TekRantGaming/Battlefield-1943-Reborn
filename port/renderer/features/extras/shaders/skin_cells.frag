#version 450
// The table that skin_copy.frag reads its storm from (skin.h, SkinCells): the hashes at the four corners of every cell
// of the storm's noises, and for each cell of the flashes those that are alight in it or beside it, one after the
// other: their middle less the cell, their light and their reach. The noises and the flashes are NativeXRenderer's
// (kStorm in weapon_skin.cpp; MIT, Copyright (c) 2026 Gustavo Garcia: the notice stands in skin_spirv.inc). A corner
// is hashed here as kStorm writes it, from the cell that asks: drivers round it otherwise from the other side, and
// that step in the noise is part of the picture.
layout(std140, set = 0, binding = 0) uniform SkinConstants {
  vec4 k;            // x the clock (seconds), y and z the texture's size, w the lightning's brightness in the texture
  vec4 k2;           // x the most any channel may be, y how stirred up the storm is (0 to 1)
  ivec4 k_at[17];    // each window of the table: its first texel less its first cell. 16: the flashes', nine to a cell
  ivec4 k_rect[17];  // its first texel and its end
};
layout(location = 0) out vec4 out_cell;
//@noise
vec4 flash(vec2 cell, int wanted) {
  float t = k.x, heat = k2.y, rate = 0.12 + 0.8 * heat;
  int found = 0;
  for (int dy = -1; dy <= 1; ++dy)
    for (int dx = -1; dx <= 1; ++dx) {
      vec2 cc = cell + vec2(dx, dy);
      float clock = t * rate + h21(cc + 3.3) * 9.0, turn = floor(clock), age = fract(clock) / rate;
      float pick = h21(cc + turn * 1.37);
      if (pick < 0.70 - 0.3 * heat) continue;
      vec2 mid = cc + 0.2 + 0.6 * vec2(h21(cc + turn * 2.11 + 1.0), h21(cc + turn * 3.7 + 5.0));
      float stroke = age < 0.06 ? 1.0 : (age > 0.10 && age < 0.17 ? 0.7 : 0.0);
      float light = max(stroke, 0.45 * exp(-age * 5.0));
      if (light < 1e-5) continue;
      if (found++ == wanted) return vec4(mid - cell, light, 0.07 + 0.10 * pick);
    }
  return vec4(0.0);
}
void main() {
  ivec2 texel = ivec2(gl_FragCoord.xy);
  out_cell = vec4(0.0);
  for (int w = 0; w < 17; ++w) {
    if (any(lessThan(texel, k_rect[w].xy)) || any(greaterThanEqual(texel, k_rect[w].zw))) continue;
    if (w == 16) {
      ivec2 place = texel - k_at[w].xy;
      out_cell = flash(vec2(ivec2(place.x / 9, place.y)), place.x % 9);
    } else {
      vec2 i = vec2(texel - k_at[w].xy);
      out_cell = vec4(h21(i), h21(i + vec2(1.0, 0.0)), h21(i + vec2(0.0, 1.0)), h21(i + vec2(1.0, 1.0)));
    }
    return;
  }
}
