#version 450
// The game's grass white while it snows: a slightly blue white, the texture's own light and shade kept about its average
// (sixteen places of a coarse level, so the whole texture's) and eased, so that it reads as snow and not as grey. The
// alpha, the outline of the plants, stays.
//
// NativeXRenderer 0.4.8.12's (christmas_recolour.cpp, D428; MIT, Copyright (c) 2026 Gustavo Garcia).
layout(set = 0, binding = 0) uniform SnowGrassConstants {
  vec4 k;  // xy the copy's size, z 1: the texture's values are gamma encoded, w how white, 0 to 1
};
layout(set = 0, binding = 1) uniform sampler2D srcTex;
layout(location = 0) out vec4 out_color;

float light(vec3 c) { return dot(c, vec3(0.30, 0.59, 0.11)); }

void main() {
  vec4 c = textureLod(srcTex, gl_FragCoord.xy / k.xy, 0.0);
  float average = 0.0;
  for (int y = 0; y < 4; ++y)
    for (int x = 0; x < 4; ++x) average += light(textureLod(srcTex, (vec2(x, y) + 0.5) / 4.0, 4.0).rgb);
  average = max(average / 16.0, 0.02);
  vec3 snow = vec3(0.76, 0.79, 0.84) * clamp(mix(1.0, light(c.rgb) / average, 0.5), 0.86, 1.04);
  if (k.z > 0.5) snow = pow(snow, vec3(1.0 / 2.2));
  out_color = vec4(mix(c.rgb, snow, clamp(k.w, 0.0, 1.0)), c.a);
}
