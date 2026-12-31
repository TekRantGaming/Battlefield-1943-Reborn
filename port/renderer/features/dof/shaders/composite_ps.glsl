
layout(set = 0, binding = 1) uniform sampler2D fillTex;
layout(set = 0, binding = 2) uniform sampler2D depthTex;
layout(location = 0) out vec4 out_color;
void main() {
  const vec2 p = gl_FragCoord.xy;
  if (sights.z > 0.5 && (sights.z < 1.5 || p.x < size.x * 0.5)) {  // NXR_DOF_SHOW: the distance in bands, under 3 m (2: the left half)
    const float m = MetresAt(depthTex, p);
    if (m >= 3.0) discard;
    const vec3 bands[8] = vec3[8](vec3(1, 0, 0), vec3(1, 0.5, 0), vec3(1, 1, 0), vec3(0, 1, 0), vec3(0, 1, 1),
                                  vec3(0, 0, 1), vec3(1, 0, 1), vec3(1, 1, 1));
    const float edges[7] = float[7](0.15, 0.25, 0.35, 0.5, 0.7, 1.0, 1.4);
    int i = 0;
    while (i < 7 && m >= edges[i]) ++i;
    out_color = vec4(bands[i], 1.0);
    return;
  }
  const float own = RadiusAt(depthTex, p);
  const vec4 b = textureLod(fillTex, p * 0.5 * half_size.zw, 0.0);
  const float show = max(clamp(own - 0.25, 0.0, 1.0), b.a);
  if (show < 1.0 / 255.0 || b.a < 1e-4) discard;
  out_color = vec4(b.rgb / max(b.a, 1e-4), show);
}
