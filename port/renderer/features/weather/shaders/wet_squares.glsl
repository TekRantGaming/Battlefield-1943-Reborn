// Which squares of a wet copy a run lies in now, or lay in when the copy was drawn last (docs/r2d/temporal.md, "The wet guns
// and vehicles"): one texel for each square of fog_b.w x fog_b.w, and only the texels of those squares are drawn again.
// shaders.py puts this behind the functions of sky_wet_ps, whose Run and RunMetric are asked for here in short.
//
// It says yes too often rather than too seldom: the last digits of a number can be others in the two programs.

// Whether a run can lie within `reach` of the place `q`, both in columns (x across them, y down). A run's head goes down
// `turn` columns and begins again; `pace`: how fast by this rain.
bool RunIn(vec2 q, vec2 reach, float columns, float t, float pace, float turn) {
  float far = reach.y + 0.01, at = mod(q.y, turn);
  for (float id = floor(q.x - reach.x); id <= q.x + reach.x; id += 1.0) {
    if (abs(id) > kColumns - 0.5) return true;
    vec3 column = WetColumn(id);
    if (column.z < 0.9999 - columns) continue;
    if (abs(q.x - id - 0.5 - 0.06 * sin(q.y * 0.9 + column.y * 20.0)) > 0.17 + reach.x + 0.06 * reach.y) continue;
    // The pace goes in steps of 1 / 3600. Just between two of them it may be the one or the other.
    float steps = (0.012 + 0.02 * column.x) * pace * 3600.0 + 0.5;
    for (float k = floor(steps - 0.002); k <= steps + 0.002; k += 1.0) {
      float under = at - fract(t * (k / 3600.0) + column.y) * turn;
      if (under - turn * floor((under + 6.01 + far) / turn) < 0.34 + far) return true;
    }
  }
  return false;
}
bool RunInMetres(vec2 at, vec2 reach, vec2 down, float t, float rain_now) {
  if (dot(down, down) < 0.5) return false;
  vec2 q = vec2(dot(at, vec2(-down.y, down.x)), dot(at, down)) / kBeadCellM;
  vec2 r = vec2(dot(reach, abs(down.yx)), dot(reach, abs(down))) / kBeadCellM + 0.02;
  return RunIn(q, r, min(rain.z * 0.85 * (0.25 + 0.75 * rain_now), 0.85), t, 0.5 + 1.5 * rain_now, 0.5 / kBeadCellM);
}

void main() {
  float side = fog_b.w;
  vec2 first = floor(gl_FragCoord.xy) * side;
  bool moves = false;
  if (misc.x > 2.5 && misc.y > 0.5) {
    // Each texel of the mesh's map in the square stands for texels_each of the copy's. WetMetricAt reads the map two of
    // these further on too, and where that is the same texel of it there is no metre: the last two of them have one.
    ivec2 size = textureSize(meshA, 0);
    vec2 texels_each = view.xy / vec2(size);
    ivec2 from = ivec2(first / texels_each), many = ivec2(side / texels_each);
    ivec2 on = ivec2(max(2.0 / texels_each, vec2(1.0)));
    vec2 reach = 0.5 * min(texels_each - 1.0, vec2(1.0));
    for (int i = 0; i < many.x * many.y && !moves; ++i) {
      ivec2 at = from + ivec2(i % many.x, i / many.x);
      WetMetric w = WetMetricOf(texelFetch(meshA, at, 0), texelFetch(meshA, ivec2(min(at.x + on.x, size.x - 1), at.y), 0),
                                texelFetch(meshA, ivec2(at.x, min(at.y + on.y, size.y - 1)), 0));
      if (!w.ok) continue;
      vec2 middle = (vec2(at + 1) * texels_each - 0.5 - reach) * w.m;
      moves = RunInMetres(middle, reach * w.m, w.down, eye.w, rain.y) || RunInMetres(middle, reach * w.m, w.before, fog_b.y, fog_b.z);
    }
  } else {
    float cell = 30.0 * view.x / 1024.0 * (rain.x > 0.5 ? 0.23 : clamp(view.y / view.x, 0.4, 1.0));
    vec2 q = (first + 0.5 * side) / cell, r = vec2(0.5 * side - 0.5) / cell + 0.02;
    moves = RunIn(q, r, min(rain.z * 0.85 * (0.5 + 0.5 * rain.y), 0.85), eye.w, 1.0, view.y / cell) ||
            RunIn(q, r, min(rain.z * 0.85 * (0.5 + 0.5 * fog_b.z), 0.85), fog_b.y, 1.0, view.y / cell);
  }
  out_color = vec4(moves ? 1.0 : 0.0);
}
