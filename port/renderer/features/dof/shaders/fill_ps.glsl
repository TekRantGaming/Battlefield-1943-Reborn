
layout(set = 0, binding = 1) uniform sampler2D blurTex;
layout(location = 0) out vec4 out_color;
void main() {
  const vec2 uv = gl_FragCoord.xy * half_size.zw;
  vec4 sum = vec4(0.0);
  for (int i = 0; i < 4; ++i) {
    const vec2 o = vec2((i & 1) != 0 ? 0.75 : -0.75, (i & 2) != 0 ? 0.75 : -0.75);
    const vec4 s = textureLod(blurTex, uv + o * half_size.zw, 0.0);
    sum += vec4(s.rgb * s.a, s.a);
  }
  out_color = sum * 0.25;
}
