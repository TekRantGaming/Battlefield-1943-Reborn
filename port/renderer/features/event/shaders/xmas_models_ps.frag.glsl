//@include xmas_models_common.glsl
layout(set = 0, binding = 3) uniform sampler2D t_base;
layout(set = 0, binding = 4) uniform sampler2D t_mr;
layout(set = 0, binding = 5) uniform sampler2D t_normal;
layout(set = 0, binding = 6) uniform sampler2D t_emissive;
layout(location = 0) in vec3 v_world;
layout(location = 1) in vec3 v_n;
layout(location = 2) in vec2 v_uv;
layout(location = 3) flat in vec4 v_tint;
layout(location = 0) out vec4 o_color;
void main() {
  vec4 base = m_base * texture(t_base, v_uv);
  // D906: the alpha test's discard at the end: the normal map's derivatives and the textures' implicit level below
  // need the 2x2 group's every pixel still running (after a discard they are undefined: AMD, Intel and RADV gave
  // speckles along the cut-out edges; NVIDIA happens to keep the neighbours as helpers).
  bool cut = m_pbr.z >= 0.0 && base.a < m_pbr.z;
  // The instance's tint: mode 0 multiplies; mode 1 turns the reds (a hat's cloth) to the tint, keeping whites.
  int mode = int(fract(v_tint.w) * 4.0 + 0.5);
  float glow = floor(v_tint.w) / 4.0;
  if (mode == 1) {
    // (By its hue, in linear light: a deep red's green and blue are nearly nothing, a gold's green is 0.6 of its red.)
    float red = smoothstep(0.6, 0.85, 1.0 - max(base.g, base.b) / max(base.r, 1e-4)) * step(0.02, base.r);
    // The tint is the colour a mid red (0.34 linear, sRGB 0.62) becomes; darker and lighter reds keep their shading.
    base.rgb = mix(base.rgb, v_tint.rgb * (base.r / 0.34), red);
  } else {
    base.rgb *= v_tint.rgb;
  }
  vec3 n = normalize(v_n);
  if (m_flags.z > 0.5) {  // the normal map, on a frame from the derivatives (no tangents needed)
    vec3 dp1 = dFdx(v_world), dp2 = dFdy(v_world);
    vec2 duv1 = dFdx(v_uv), duv2 = dFdy(v_uv);
    vec3 dp2perp = cross(dp2, n), dp1perp = cross(n, dp1);
    vec3 t = dp2perp * duv1.x + dp1perp * duv2.x;
    vec3 b = dp2perp * duv1.y + dp1perp * duv2.y;
    float s = inversesqrt(max(max(dot(t, t), dot(b, b)), 1e-20));
    vec3 tn = texture(t_normal, v_uv).xyz * 2.0 - 1.0;
    tn.xy *= m_pbr.w;
    // (D906: a length test, not isnan: our GLSL is compiled without NaN-preserving float controls, glsl.cpp.)
    vec3 mapped = mat3(t * s, b * s, n) * tn;
    float ml = dot(mapped, mapped);
    if (ml > 1e-12) n = mapped * inversesqrt(ml);
  }
  float metal = m_pbr.x, rough = m_pbr.y;
  if (m_flags.y > 0.5) {
    vec4 mr = texture(t_mr, v_uv);
    rough *= mr.g;
    metal *= mr.b;
  }
  rough = clamp(rough, 0.05, 1.0);
  // The decorations' light (christmas.cpp kPS): the sky's sun and its ambient, with a soft highlight.
  float sun = max(dot(n, k_sun.xyz), 0.0);
  vec3 diffuse = base.rgb * (1.0 - metal);
  vec3 light = k_key.rgb * (sun * k_gain.x) + k_sky.rgb * ((0.6 + 0.4 * n.y) * k_gain.y);
  vec3 colour = diffuse * light;
  vec3 f0 = mix(vec3(0.04), base.rgb, metal);
  float shine = 2.0 / (rough * rough * rough * rough) - 2.0;
  // (No view vector at hand: the highlight where the normal halves the sun and straight up, a sky's reflection.)
  vec3 h = normalize(k_sun.xyz + vec3(0.0, 1.0, 0.0));
  float spec = pow(max(dot(n, h), 0.0), clamp(shine, 1.0, 2048.0)) * (shine + 8.0) / 25.0;
  colour += f0 * (k_key.rgb * (spec * sun * k_gain.x) + k_sky.rgb * (metal * 0.5 * k_gain.y));
  vec3 emissive = m_emissive.rgb;
  if (m_flags.w > 0.5) emissive *= texture(t_emissive, v_uv).rgb;
  colour += (emissive + base.rgb * glow) * k_gain.z;
  if (cut) discard;
  o_color = vec4(colour, 1.0);
}
