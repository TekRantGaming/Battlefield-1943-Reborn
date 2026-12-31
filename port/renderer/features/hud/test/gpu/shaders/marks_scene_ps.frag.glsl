#version 450
// The scene the marks on the ground are drawn into (runs.h): sand over the heightmap's own hills, with its depth as the
// game stores it (0.1 / distance), and some posts in front of it.
layout(std140, set = 0, binding = 0) uniform SceneConstants {
  vec4 k_eye;                       // w: the tangent of half the view's width
  vec4 k_right, k_up, k_forward;    // k_up.w: of half its height
  vec4 k_size;                      // the picture's width and height
  vec4 k_hills;                     // the ground's middle, the hills' height, their two rates
};
layout(location = 0) out vec4 o_color;
float Ground(vec2 xz) { return k_hills.x + k_hills.y * (sin(xz.x * k_hills.z) + cos(xz.y * k_hills.w)); }
float Hash(vec2 p) { return fract(sin(dot(p, vec2(12.9898, 78.233))) * 43758.5453); }
void main() {
  vec2 at = gl_FragCoord.xy / k_size.xy * 2.0 - 1.0;
  vec3 ray = k_forward.xyz + k_right.xyz * (at.x * k_eye.w) - k_up.xyz * (at.y * k_up.w);
  float t = 4000.0;
  if (ray.y < -1e-4) {
    float g = k_hills.x;
    for (int i = 0; i < 24; ++i) {
      t = clamp((g - k_eye.y) / ray.y, 0.05, 4000.0);
      g = Ground((k_eye.xyz + ray * t).xz);
    }
  }
  vec3 p = k_eye.xyz + ray * t;
  vec3 color = t < 4000.0 ? vec3(0.76, 0.65, 0.45) * (0.6 + 0.5 * Hash(floor(p.xz * 8.0))) : vec3(0.4, 0.6, 1.4);
  // The posts: five strips of the picture, nearer than what is behind them.
  vec2 cell = vec2(fract(at.x * 5.0), floor(at.x * 5.0));
  if (cell.x < 0.08 && at.y > -0.4) {
    t *= 0.97 - 0.3 * Hash(cell.yy + 3.0);
    color = vec3(0.2, 0.15, 0.1);
  }
  o_color = vec4(color, 0.375);
  gl_FragDepth = clamp(0.1 / t, 0.0, 1.0);
}
