
layout(set = 0, binding = 1) uniform sampler2D halfTex;
layout(location = 0) out vec4 out_color;
void main() {
  const vec2 p = gl_FragCoord.xy;
  const vec4 center = textureLod(halfTex, p * half_size.zw, 0.0);
  const float largest = lens.z * 0.5;  // in half size texels
  const float own = center.a * 0.5;
  const int taps = int(lens.w);
  // The texel itself only where it is soft (beside a soft thing, a sharp texel's own colour is the view's, under it).
  const float self = 0.5 * clamp(own * 2.0, 0.0, 1.0);
  vec3 sum = center.rgb * self;
  float weight = self + 1e-4, covered = 0.0;
  for (int i = 0; i < taps; ++i) {
    const float r = largest * sqrt((float(i) + 0.5) / float(taps));
    const float angle = float(i) * 2.39996323;
    const vec2 at = p + r * vec2(cos(angle), sin(angle));
    const vec4 s = textureLod(halfTex, at * half_size.zw, 0.0);
    const float theirs = s.a * 0.5;
    const float reach = clamp(theirs - r + 1.0, 0.0, 1.0);
    const float inside = clamp(own - r + 1.0, 0.0, 1.0) * clamp(theirs * 2.0, 0.0, 1.0);
    const float w = max(reach, inside);
    sum += s.rgb * w;
    weight += w;
    covered += reach * step(0.5, theirs);
  }
  const float show = max(clamp(own * 2.0, 0.0, 1.0), clamp(covered / float(taps) * 2.0, 0.0, 1.0));
  out_color = vec4(sum / weight, show);
}
