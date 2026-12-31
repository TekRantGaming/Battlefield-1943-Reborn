
layout(set = 0, binding = 1) uniform sampler2D colorTex;
layout(set = 0, binding = 2) uniform sampler2D motionTex;
layout(location = 0) out vec4 out_color;

// A pixel's blur, in colour pixels: its motion at the exposure, no longer than the longest allowed.
vec2 BlurOf(vec2 at) {
  const ivec2 q = ivec2(clamp(at, vec2(0.0), size.xy - 1.0) * (size.zw / size.xy));
  vec2 m = texelFetch(motionTex, q, 0).rg * (size.xy / size.zw) * blur.x;
  // (D901: finite before its length, an infinity's is NaN below; a bound far past any blur keeps the direction.)
  m = clamp(m, vec2(-65504.0), vec2(65504.0));
  const float len = length(m);
  if (len > blur.y) m *= blur.y / len;
  return m;
}

void main() {
  const vec2 p = gl_FragCoord.xy;
  const vec4 center = texelFetch(colorTex, ivec2(p), 0);
  out_color = center;
  if (any(greaterThanEqual(p, size.xy))) return;
  const vec2 own = BlurOf(p);
  const float own_len = length(own);
  // The longest blur around (a moving thing's edge spreads over the still pixels beside it).
  vec2 widest = own;
  float widest_len = own_len;
  for (int i = 0; i < 4; ++i) {
    const vec2 o = vec2(i == 0 ? -1.0 : i == 1 ? 1.0 : 0.0, i == 2 ? -1.0 : i == 3 ? 1.0 : 0.0) * max(blur.y * 0.25, 2.0);
    const vec2 m = BlurOf(p + o);
    const float l = length(m);
    if (l > widest_len) widest = m, widest_len = l;
  }
  if (widest_len < 0.75) return;
  const int taps = int(blur.z);
  // Interleaved gradient noise: each pixel's taps start elsewhere along the line.
  const float noise = fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715))));
  vec3 sum = max(center.rgb, vec3(0.0));
  float weight = 1.0;
  for (int i = 0; i < taps; ++i) {
    const float t = (float(i) + noise) / float(taps) - 0.5;
    const vec2 at = p + widest * t;
    if (any(lessThan(at, vec2(0.0))) || any(greaterThanEqual(at, size.xy))) continue;
    const float reach = length(widest * t);
    // A tap counts as far as its own blur reaches back to this pixel, or this pixel's own reaches it.
    const float theirs = length(BlurOf(at));
    const float w = clamp(max(theirs, own_len) * 0.5 - reach + 1.0, 0.0, 1.0);
    sum += max(textureLod(colorTex, at / vec2(textureSize(colorTex, 0)), 0.0).rgb, vec3(0.0)) * w;
    weight += w;
  }
  out_color = vec4(sum / weight, center.a);
}
