
layout(set = 0, binding = 1) uniform sampler2D colorTex;
layout(set = 0, binding = 2) uniform sampler2D depthTex;
layout(location = 0) out vec4 out_color;
void main() {
  const ivec2 h = ivec2(gl_FragCoord.xy);
  vec3 sum = vec3(0.0);
  float weight = 0.0, largest = 0.0;
  for (int i = 0; i < 4; ++i) {
    const ivec2 p = min(h * 2 + ivec2(i & 1, i >> 1), ivec2(size.xy) - 1);
    const float r = RadiusAt(depthTex, vec2(p) + 0.5);
    const float w = 0.2 + r / max(lens.z, 1e-3);
    sum += max(texelFetch(colorTex, p, 0).rgb, vec3(0.0)) * w;
    weight += w;
    largest = max(largest, r);
  }
  out_color = vec4(sum / weight, largest);
}
