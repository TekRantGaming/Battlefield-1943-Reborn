//@include xmas_boss_common.glsl
layout(std430, set = 0, binding = 1) readonly buffer BossVerts { vec4 g_v[]; };
layout(location = 0) out vec3 v_n;
layout(location = 1) flat out int v_kind;
layout(location = 2) out float v_glow;
layout(location = 3) flat out int v_part;
layout(location = 4) flat out int v_mat;
layout(location = 5) out vec3 v_q;  // the place in its thing's own frame (the material's pattern)
layout(location = 6) out vec3 v_w;  // the world place
vec3 TurnY(vec3 p, float a) {
  float c = cos(a), s = sin(a);
  return vec3(c * p.x + s * p.z, p.y, -s * p.x + c * p.z);
}
void main() {
  int i = gl_VertexIndex * 3;
  vec4 a = g_v[i], b = g_v[i + 1], c = g_v[i + 2];
  vec3 p = a.xyz, n = c.xyz;
  float glow = c.w;
  int part = int(b.x + 0.5);
  if (part != 0) {
    if (part == 3 || part == 4) {
      // An arm raised about its shoulder (in the x, y plane).
      float side = part == 3 ? -1.0 : 1.0;
      float ang = (part == 3 ? k_arms.x : k_arms.y) * side;
      vec3 pivot = vec3(14.0 * side, 40.0, 0.0);
      vec3 q = p - pivot;
      float cs = cos(ang), sn = sin(ang);
      p = pivot + vec3(cs * q.x - sn * q.y, sn * q.x + cs * q.y, q.z);
      n = vec3(cs * n.x - sn * n.y, sn * n.x + cs * n.y, n.z);
    } else if (part == 2) {
      p.y = 50.0 + (p.y - 50.0) * (0.35 + 1.5 * k_pose.w);  // its mouth opened about its middle
    } else if (part == 5) {
      glow *= k_glow.x;
    } else if (part == 6) {
      glow *= k_glow.y;
    }
    // Its sway and lean: more the higher (its top moved by k_pose.xy), its height scaled.
    float h = clamp(p.y / 92.0, 0.0, 1.1);
    p.y *= k_pose.z;
    p = TurnY(p, k_boss.w);
    n = TurnY(n, k_boss.w);
    p.xz += k_pose.xy * (h * h);
    p = p * k_more.x + k_boss.xyz;  // (D426: drawn at its size)
  }
  vec4 w = vec4(p, 1.0);
  vec4 clip = vec4(dot(k_wvp[0], w), dot(k_wvp[1], w), dot(k_wvp[2], w), dot(k_wvp[3], w));
  clip.xyz = clip.xyz * k_ndc_scale.xyz + k_ndc_offset.xyz * clip.w;
  gl_Position = clip;
  v_n = n;
  int code = int(a.w + 0.5);
  v_kind = code & 31;
  v_mat = code >> 5;
  v_q = b.yzw;
  v_w = p;
  v_glow = glow;
  v_part = part;
}
