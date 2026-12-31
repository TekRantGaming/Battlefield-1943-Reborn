//@include xmas_boss_common.glsl
//@include xmas_boss_shared.glsl
#define XMAS_PHOTO_BINDING 2
//@include xmas_photo.glsl
layout(location = 0) in vec3 v_n;
layout(location = 1) flat in int v_kind;
layout(location = 2) in float v_glow;
layout(location = 3) flat in int v_part;
layout(location = 4) flat in int v_mat;
layout(location = 5) in vec3 v_q;
layout(location = 6) in vec3 v_w;
layout(location = 0) out vec4 o_color;

// ---- Santa's Air Raid's materials: solid patterns from the place on the thing (v_q), faded to their mean where a
// pixel spans more than their detail (no shimmer far off).
float Fbm(vec3 x) {
  float s = 0.0, a = 0.5;
  for (int i = 0; i < 4; ++i) {
    s += a * N3(x);
    x = x * 2.03 + vec3(1.7, 9.2, 4.1);
    a *= 0.5;
  }
  return s;
}
// How much of a pattern of this frequency (per unit) a pixel still resolves: 1 near, 0 where it would alias.
float g_fw;
vec3 g_own;  // D426: a material's own light (ice, the storm's cloud)
float Keep(float freq) { return 1.0 - smoothstep(0.35, 1.1, g_fw * freq); }
// A noise's detail kept by distance: its mean (0.5) where it cannot be resolved.
float KN(vec3 x, float freq) { return mix(0.5, N3(x * freq), Keep(freq)); }
float KS(float v, float freq) { return v * Keep(freq); }  // a sine's
const vec3 kWoodCol = vec3(0.40, 0.25, 0.12);
const vec3 kRust = vec3(0.40, 0.17, 0.07);
// The material's colour, shine (strength, sharpness), how much it mirrors the sky, and its normal's bend.
void Surface(int mat, vec3 q, inout vec3 n, inout vec3 albedo, out float spec, out float sharp, out float mirror) {
  spec = 0.06, sharp = 12.0, mirror = 0.0;
  // Softer colours than the flat ones: a little less saturated and bright.
  albedo = mix(vec3(dot(albedo, vec3(0.3, 0.59, 0.11))), albedo, 0.8) * 0.82;
  if (mat == 1) {  // wrapping paper: diagonal stripes of a lighter tint, a scatter of gold dots, paper's grain
    float st = KS(smoothstep(0.35, 0.65, sin((q.x + q.y + q.z) * 7.0) * 0.5 + 0.5), 7.0);
    albedo = mix(albedo, mix(albedo, vec3(0.95, 0.93, 0.88), 0.55), st * 0.8 + (1.0 - Keep(7.0)) * 0.25);
    vec3 cell = fract(q * 2.2 + 0.25) - 0.5;
    float spot = (1.0 - smoothstep(0.12, 0.17, length(cell))) * Keep(6.0);
    albedo = mix(albedo, vec3(0.85, 0.62, 0.18), spot);
    albedo *= 0.9 + 0.1 * KN(q, 30.0);
    spec = 0.18 + 0.5 * spot, sharp = 24.0;
  } else if (mat == 2) {  // satin ribbon: fine lengthwise threads, a sheen
    albedo *= 0.85 + 0.15 * KS(sin(dot(q, vec3(3.1, 47.0, 2.3))), 47.0);
    spec = 0.6, sharp = 40.0, mirror = 0.08;
  } else if (mat == 3) {  // a balloon's rubber: smooth and glossy, a little see-through at its edges
    spec = 0.9, sharp = 70.0, mirror = 0.18;
    albedo *= 0.95 + 0.05 * KN(q, 3.0);
  } else if (mat == 4) {  // crinkled foil with a printed band of white stars along it
    float cr = KN(q * vec3(1.0, 1.0, 0.35), 4.0);
    n = normalize(n + (vec3(KN(q, 5.0), KN(q + 7.1, 5.0), KN(q + 3.3, 5.0)) - 0.5) * 0.7);
    albedo *= 0.75 + 0.45 * cr;
    float ang = atan(q.y, q.x);
    vec2 sc = vec2(ang * 1.9099, q.z * 1.2);  // six round it
    vec2 cs = fract(sc) - 0.5;
    float star = (1.0 - smoothstep(0.16, 0.24, length(cs) * (0.75 + 0.25 * cos(atan(cs.y, cs.x) * 5.0)))) * Keep(4.0);
    albedo = mix(albedo, vec3(0.92, 0.9, 0.84), star * 0.9);
    spec = mix(0.8, 0.15, star), sharp = 34.0, mirror = 0.05;
  } else if (mat == 5) {  // gold or brass: brushed, bright highlights, the sky in it
    albedo *= 0.78 + 0.22 * KN(q * vec3(1.0, 1.0, 12.0), 3.0);
    spec = 1.4, sharp = 60.0, mirror = 0.3;
  } else if (mat == 6) {  // Santa's felt: a soft weave, its folds
    albedo *= 0.8 + 0.2 * mix(0.5, Fbm(q * 9.0), Keep(9.0));
    albedo *= 0.95 + 0.05 * KS(sin(q.x * 90.0) * sin(q.y * 90.0), 90.0);
    albedo *= 0.88 + 0.12 * sin(q.y * 5.0 + 4.0 * N3(q * 1.5));
    spec = 0.05, sharp = 8.0;
  } else if (mat == 7) {  // fur trim: white and fluffy
    float fl = mix(0.5, Fbm(q * 14.0), Keep(14.0));
    albedo *= 0.72 + 0.32 * fl;
    n = normalize(n + (vec3(KN(q, 9.0), KN(q + 4.0, 9.0), KN(q + 8.0, 9.0)) - 0.5) * 0.8);
    spec = 0.04;
  } else if (mat == 8) {  // the beard: hanging strands
    albedo *= 0.74 + 0.3 * KN(vec3(q.x * 18.0, q.y * 1.5, q.z * 18.0), 1.0);
    spec = 0.08, sharp = 10.0;
  } else if (mat == 9) {  // skin: warm, a little uneven
    albedo *= 0.93 + 0.07 * KN(q, 8.0);
    spec = 0.14, sharp = 14.0;
  } else if (mat == 10) {  // wood: streaked grain along its length, darker lines
    float g = sin((q.x + q.z) * 9.0 + 6.0 * Fbm(q * vec3(1.2, 0.25, 1.2)));
    albedo = kWoodCol * (0.75 + 0.25 * KS(g, 9.0)) * (0.85 + 0.3 * KN(q, 2.0));
    spec = 0.08, sharp = 10.0;
  } else if (mat == 11) {  // a sleigh's painted boards: plank seams, a gloss, the paint worn through to wood
    float seam = 1.0 - (1.0 - smoothstep(0.0, 0.05, abs(fract(q.y * 1.4) - 0.5) - 0.42)) * Keep(9.0);
    float wear = smoothstep(0.62, 0.7, mix(0.45, Fbm(q * 1.6), Keep(2.0)));
    float grain = 0.85 + 0.15 * KS(sin(q.z * 14.0 + 5.0 * N3(q * vec3(0.5, 3.0, 0.5))), 14.0);
    albedo = mix(albedo, kWoodCol * grain, wear);
    albedo *= 0.55 + 0.45 * seam;
    spec = mix(0.45, 0.06, wear), sharp = 36.0, mirror = 0.05 * (1.0 - wear);
  } else if (mat == 12) {  // a reindeer's coat: hair lying along its body, a darker back, a pale belly
    float hair = KN(vec3(q.x * 22.0, q.y * 22.0, q.z * 2.5), 1.0);
    albedo *= 0.72 + 0.4 * hair;
    albedo = mix(albedo, albedo * 0.6, smoothstep(0.3, 0.9, n.y));
    albedo = mix(albedo, vec3(0.62, 0.52, 0.40), smoothstep(-0.2, -0.75, n.y));
    spec = 0.05;
  } else if (mat == 13) {  // antler: pale bone, streaked
    albedo = vec3(0.62, 0.55, 0.44) * (0.78 + 0.3 * KN(q * vec3(6.0, 0.8, 6.0), 4.0));
    spec = 0.2, sharp = 18.0;
  } else if (mat == 14) {  // riveted iron (painted or bare): panel seams, rivets, rust in patches and streaks
    vec2 pq = vec2(q.x + q.z, q.y);
    vec2 cell = fract(pq * vec2(0.5, 0.7));
    float seam = (1.0 - smoothstep(0.0, 0.03, min(cell.x, cell.y))) * Keep(4.0);
    vec2 rv = fract(pq * vec2(2.5, 0.7)) - vec2(0.5, 0.06);
    float rivet = (1.0 - smoothstep(0.05, 0.09, length(rv * vec2(1.0, 3.5)))) * Keep(6.0);
    float rust = smoothstep(0.5, 0.72, Fbm(q * vec3(0.5, 1.6, 0.5)) + 0.25 * (1.0 - q.y * 0.15) * KN(q, 1.0));
    albedo = mix(albedo * (0.62 + 0.25 * KN(q, 3.0)), kRust * (0.7 + 0.5 * KN(q, 6.0)), rust);
    albedo *= 1.0 - 0.45 * seam;
    albedo = mix(albedo, vec3(0.35), rivet * (1.0 - rust));
    spec = mix(0.4, 0.04, rust) + rivet * 0.6, sharp = 28.0;
  } else if (mat == 15) {  // coal: black facets with glints
    vec3 cid = floor(q * 3.0);
    float facet = H3(cid);
    albedo = vec3(0.045, 0.043, 0.045) * (0.6 + 0.9 * facet);
    n = normalize(n + (vec3(H3(cid + 1.3), H3(cid + 2.7), H3(cid + 5.1)) - 0.5) * 1.1);
    spec = 0.9 * step(0.55, facet), sharp = 45.0;
  } else if (mat == 16) {  // burlap or banner cloth: a coarse weave, darker fibres
    float w = KS(sin(q.x * 28.0 + q.z * 28.0) * sin(q.y * 28.0), 40.0);
    albedo *= 0.82 + 0.18 * w;
    albedo *= 0.8 + 0.3 * KN(q, 4.0);
    spec = 0.02;
  } else if (mat == 17) {  // leather: near black, creased, a dull shine
    albedo = vec3(0.075, 0.055, 0.045) * (0.8 + 0.4 * KN(q, 7.0));
    spec = 0.35, sharp = 22.0;
  } else if (mat == 18) {  // parachute silk: a soft sheen, faint ripstop squares
    float grid = 1.0 - (1.0 - smoothstep(0.0, 0.04, min(fract(q.x * 2.0), fract(q.z * 2.0)))) * Keep(5.0) * 0.25;
    albedo *= grid * (0.92 + 0.08 * KN(q, 2.0));
    spec = 0.35, sharp = 20.0, mirror = 0.06;
  } else if (mat == 19) {  // horn: ridged rings, darker at the root
    float ring = KS(sin(length(q) * 8.0), 8.0);
    albedo = mix(vec3(0.10, 0.08, 0.07), albedo * 0.8, smoothstep(0.0, 6.0, q.y)) * (0.8 + 0.2 * ring);
    spec = 0.3, sharp = 24.0;
  } else if (mat == 20) {  // D426: bark: furrows along its length, ridges, sea moss on its tops
    float f = N3(vec3(q.x * 0.55, q.y * 0.07, q.z * 0.55));
    float ridge = smoothstep(0.3, 0.7, f);
    albedo = mix(vec3(0.05, 0.035, 0.025), vec3(0.24, 0.16, 0.10), ridge) * (0.8 + 0.4 * KN(q, 1.7));
    albedo = mix(albedo, vec3(0.07, 0.13, 0.05), smoothstep(0.45, 0.9, n.y) * KN(q, 0.4));
    n = normalize(n + vec3(KN(q.zyx, 1.1) - 0.5, 0.0, KN(q, 1.1) - 0.5) * 0.5);
    spec = 0.05, sharp = 10.0;
  } else if (mat == 21) {  // D426: needles: tufts, lighter tips, snow lying on their tops
    float tuft = KN(q, 1.3);
    albedo *= 0.55 + 0.75 * tuft;
    albedo = mix(albedo, albedo * 1.4 + vec3(0.0, 0.03, 0.0), smoothstep(0.68, 0.9, KN(q + 3.7, 3.1)));
    // (Run b1: snow on every upward tuft read as camouflage at a distance. Now only on the flattest tops, thinner.)
    float sn = smoothstep(0.62, 0.9, n.y + (KN(q, 0.9) - 0.5) * 0.35);
    albedo = mix(albedo, vec3(0.80, 0.85, 0.92), sn * 0.55);
    n = normalize(n + (vec3(KN(q, 2.0), KN(q + 5.0, 2.0), KN(q + 9.0, 2.0)) - 0.5) * 0.8);
    spec = 0.1 + 0.2 * sn, sharp = 16.0;
  } else if (mat == 22) {  // D426: glass (a bauble): the sky mirrored in it, a sharp highlight
    albedo *= 1.15;
    spec = 1.6, sharp = 90.0, mirror = 0.45;
  } else if (mat == 23) {  // D426: ice: pale blue, cracked, a cold light in it
    albedo = vec3(0.55, 0.80, 0.95) * (0.8 + 0.3 * KN(q, 2.0));
    spec = 1.3, sharp = 70.0, mirror = 0.35;
    g_own = vec3(0.16, 0.34, 0.48);  // (run b14: at 0.10 0.22 0.32 the shards over a deck read as tan pyramids)
  } else if (mat == 24) {  // D426: snow: a soft grain, glints
    albedo = vec3(0.86, 0.90, 0.96) * (0.9 + 0.1 * KN(q, 6.0));
    float gl = step(0.985, H3(floor(q * 22.0))) * Keep(22.0);
    spec = 0.2 + 3.0 * gl, sharp = 40.0;
  } else if (mat == 25) {  // D426: gingerbread: baked, crumbs
    albedo = vec3(0.52, 0.28, 0.11) * (0.75 + 0.35 * KN(q, 3.0));
    albedo *= 1.0 - 0.35 * step(0.86, H3(floor(q * 14.0))) * Keep(14.0);
    spec = 0.12, sharp = 14.0;
  } else if (mat == 26) {  // D426: sea water: dark, rippled, the sky in it, foam streaks
    n = normalize(n + (vec3(KN(q, 1.5), 0.0, KN(q + 4.0, 1.5)) - 0.5) * 0.6);
    float foam = smoothstep(0.62, 0.8, KN(q * vec3(1.0, 3.0, 1.0) + vec3(0.0, k_gain.w * 0.6, 0.0), 0.8));
    albedo = mix(vec3(0.02, 0.09, 0.17), vec3(0.80, 0.86, 0.88), foam);
    spec = mix(1.2, 0.1, foam), sharp = 80.0, mirror = mix(0.35, 0.0, foam);
  } else if (mat == 27) {  // D426: the storm's cloud: dark billows, lightning moving in them
    // (Two octaves, not Fbm's four: a cloud half the screen at times; its billows are big and soft.)
    vec3 bq = q * 0.6 + vec3(0.0, k_gain.w * 0.03, 0.0);
    float b = 0.5 * N3(bq) + 0.25 * N3(bq * 2.03 + vec3(1.7, 9.2, 4.1)) + 0.125;
    albedo = vec3(0.13, 0.14, 0.17) * (0.5 + 1.0 * b);
    float vein = smoothstep(0.5, 0.75, N3(q * 0.9 + vec3(k_gain.w * 0.7)));
    g_own = vec3(0.55, 0.68, 1.0) * (k_more.w * 3.0 * (0.3 + vein) +
                                     0.25 * k_more2.y * vein * (0.5 + 0.5 * sin(k_gain.w * 9.0 + q.x)));
    spec = 0.0, sharp = 4.0;
  } else if (mat == 28) {  // D426: feathers: raven dark, their barbs, a gloss
    albedo = vec3(0.045, 0.04, 0.055) * (0.75 + 0.5 * KS(sin(q.y * 30.0 + q.x * 9.0) * 0.5 + 0.5, 30.0));
    spec = 0.4, sharp = 24.0, mirror = 0.05;
  } else if (mat == 30) {  // D426: the waves' foam: white water, churned
    albedo = vec3(0.92, 0.96, 1.0) * (0.95 + 0.35 * KN(q * vec3(1.0, 2.5, 1.0) + vec3(0.0, k_gain.w * 0.8, 0.0), 1.2));
    spec = 0.25, sharp = 12.0;
  } else if (mat == 29) {  // D426: a holly leaf: glossy, its veins
    albedo = vec3(0.03, 0.15, 0.06) * (0.8 + 0.3 * KN(q, 4.0));
    spec = 0.9, sharp = 50.0, mirror = 0.12;
  }
}

// D601 (TekRantGaming, 12 Dec 2026: "Can everything be textured now?"): the photo textures (christmas_textures.h)
// over the materials' own patterns. `own` how much of the photo's colour is taken as it is (bark, snow, wood), the
// rest its detail only, measured against its mean, over the material's colour (its tints, stripes and dots kept); the
// normal bent by its normal map; the shine by its roughness against its mean. `tiles` the repeats a metre (the tree is
// 150 m tall: its bark and needles big). Far off the mips give the mean: the material as it was.
void Photo(int mat, inout vec3 n, inout vec3 albedo, inout float spec, inout float sharp) {
  if (!XmasPhotoReady()) return;
  float layer = -1.0, tiles = 1.0, own = 0.0, bend = 0.6, con = 1.0;  // con: the detail's strength
  switch (mat) {
    case 1: layer = 4.0, tiles = 0.7, bend = 0.35; break;    // wrapping paper: paper
    case 2: layer = 5.0, tiles = 2.0, bend = 0.4; break;     // satin ribbon
    case 3: layer = 15.0, tiles = 0.8, bend = 0.15; break;   // a balloon: rubber
    case 4: layer = 12.0, tiles = 1.2, bend = 0.7; break;    // foil
    case 5: layer = 10.0, tiles = 1.0, bend = 0.3; break;    // gold or brass: brushed metal
    case 6: layer = 6.0, tiles = 1.6, bend = 0.6; break;     // Santa's felt
    case 7: layer = 7.0, tiles = 1.5, bend = 0.9; break;     // fur trim
    case 8: layer = 7.0, tiles = 1.2, bend = 0.7; break;     // the beard
    case 10: layer = 9.0, tiles = 0.6, own = 0.85, bend = 0.5; break;  // wood
    case 11: layer = 9.0, tiles = 0.6, bend = 0.45; break;   // painted boards: the wood's grain under the paint
    case 12: layer = 7.0, tiles = 1.0, bend = 0.6; break;    // a reindeer's coat
    case 13: layer = 9.0, tiles = 2.2, con = 0.55, bend = 0.35; break;  // antler: the wood's grain as bone's streaks (13 Dec 2026)
    case 14: layer = 11.0, tiles = 0.5, bend = 0.6; break;   // riveted iron
    case 15: layer = 16.0, tiles = 1.4, bend = 0.9; break;   // coal: a dark layered rock (13 Dec 2026)
    case 16: layer = 6.0, tiles = 1.2, bend = 0.7; break;    // burlap or banner cloth: felt
    case 17: layer = 8.0, tiles = 1.2, bend = 0.6; break;    // leather
    case 18: layer = 5.0, tiles = 1.0, bend = 0.3; break;    // parachute silk: satin
    case 19: layer = 9.0, tiles = 1.8, con = 0.5, bend = 0.4; break;    // horn: the wood's grain as its fibres (13 Dec 2026)
    case 20: layer = 0.0, tiles = 0.2, own = 0.6, bend = 1.4; break;    // bark (b25: at 0.12 and 1.0, faint)
    // (Run b22: at 0.2 a metre, a third its own colour, the moss's patches read as camouflage over the tree.)
    case 21: layer = 1.0, tiles = 0.6, con = 0.45, bend = 0.8; break;   // needles
    case 23: layer = 2.0, tiles = 0.35, con = 0.55, bend = 0.5; break;  // ice (b23: full strength read as marble)
    case 24: layer = 3.0, tiles = 0.5, bend = 0.6; break;    // snow (its grain only: b28, its own colour grey)
    case 25: layer = 13.0, tiles = 0.8, own = 0.5, bend = 0.7; break;   // gingerbread: biscuit
    default: return;  // (skin, glass, the moving water, cloud and foam, feathers, holly: their own)
  }
  vec4 c;
  float h;
  vec3 bent = n;
  if (!XmasPhoto(layer, v_q, v_w, tiles, bend, bent, c, h)) return;
  vec4 mean = textureLod(t_xmas_c, vec3(0.5, 0.5, layer), 12.0);
  vec3 detail = albedo * mix(vec3(1.0), clamp(c.rgb / max(mean.rgb, vec3(0.02)), 0.0, 3.0), con);
  albedo = mix(detail, c.rgb, own);
  n = bent;
  float rough = c.a - mean.a;  // (rougher than its mean: duller, a wider highlight)
  spec *= clamp(1.0 - 1.6 * rough, 0.3, 1.8);
  sharp *= clamp(1.0 - 1.2 * rough, 0.45, 1.6);
}

void main() {
  vec3 n = normalize(v_n);
  int kind = clamp(v_kind, 0, 23);
  vec3 albedo = kAlbedo[kind];
  float rage = k_glow.w;
  if (rage > 0.5 && (kind == 14 || (v_part == 7 && kind == 10))) albedo = vec3(1.0, 0.12, 0.05);
  if (v_part == 6) albedo = mix(albedo, kAlbedo[18], clamp(v_glow, 0.0, 1.0));
  float spec = 0.0, sharp = 1.0, mirror = 0.0;
  g_own = vec3(0.0);
  g_fw = max(length(fwidth(v_q)), 1e-5);
  if (v_mat > 0) Surface(v_mat, v_q, n, albedo, spec, sharp, mirror);
  if (v_mat > 0) Photo(v_mat, n, albedo, spec, sharp);
  vec3 v = normalize(k_eye.xyz - v_w);
  float fres = pow(clamp(1.0 - max(dot(n, v), 0.0), 0.0, 1.0), 4.0);  // (D901: never a negative base)
  // D426: the tree's own looks: the sea on it (darker, glossy, rivulets running down), its stage (rime from stage 2,
  // the storm's veins in stage 3), a stage's change (its hardened shell's glow).
  if (v_part != 0) {
    float wet = clamp(k_more.y, 0.0, 1.0);
    if (k_more.z > 1.5 && v_mat != 22 && v_mat != 23) {
      float rime = smoothstep(0.25, 0.7, n.y + (KN(v_q, 0.7) - 0.5) * 0.8) * 0.6;
      albedo = mix(albedo, vec3(0.72, 0.84, 0.95), rime);
      spec = max(spec, 0.5 * rime);
    }
    if (k_more.z > 2.5 && (v_mat == 20 || v_mat == 21)) {
      float vein = 1.0 - smoothstep(0.0, 0.05, abs(N3(v_q * 0.22) - 0.5));
      g_own += vec3(0.45, 0.55, 1.0) * (vein * (0.8 + 0.6 * sin(k_gain.w * 6.0 + v_q.y * 0.3)) * 1.2);
    }
    if (wet > 0.0) {
      albedo *= 1.0 - 0.4 * wet;
      spec = max(spec, 0.9 * wet), sharp = mix(sharp, 60.0, wet), mirror += 0.2 * wet;
      float ang = atan(v_q.z, v_q.x);
      float lane = smoothstep(0.75, 1.0, sin(ang * 60.0 + 3.0 * N3(v_q * 0.2))) * Keep(12.0);
      float run = smoothstep(0.55, 1.0, fract(v_q.y * 0.06 + k_gain.w * 0.8 + H3(vec3(floor(ang * 9.55), 1.0, 2.0))));
      mirror += lane * run * wet * 0.9;
    }
  }
  float sun = max(dot(n, k_sun.xyz), 0.0);
  vec3 flash = vec3(0.70, 0.80, 1.0) * (k_more.w * 2.2 * (0.55 + 0.45 * n.y));
  vec3 light = k_key.rgb * (sun * k_gain.x) + k_sky.rgb * ((0.6 + 0.4 * n.y) * k_gain.y) + flash;
  float glow = v_glow;
  vec3 shine = vec3(0.0);
  if (v_mat > 0 || v_part != 0) {
    if (v_mat > 0 && glow < 2.0) glow *= 0.4;  // (the flat things' own light, less now they are lit and textured)
    vec3 h = normalize(v + k_sun.xyz);
    shine = k_key.rgb * (spec * pow(max(dot(n, h), 0.0), sharp) * step(0.0, dot(n, k_sun.xyz)) * k_gain.x) +
            (k_sky.rgb * k_gain.y + flash) * ((mirror + 0.04 * spec) * (0.4 + 0.6 * fres));
  }
  if (glow >= 3.0) {  // a bulb, twinkling on its own beat (the fraction its phase)
    float beat = fract(glow) * 6.2831853;
    glow = 2.6 * (0.25 + 0.75 * smoothstep(-0.4, 0.9, sin(k_gain.w * (0.8 + 0.5 * fract(glow * 7.0)) + beat)));
  }
  if (v_mat == 26 || v_mat == 30 || v_mat == 23) {
    // The waves' sea and foam lit as the game's own sea reads, mostly by brightness, cool (run b8: lit by the dusk's
    // warm sun and sky as the tree is, a wave read as a tan dune); the ice too (b14: its shards tan).
    const vec3 cool = vec3(0.8, 0.97, 1.2);  // (cooler than the light: the game's fog warms it after this pass)
    light = mix(light, vec3(dot(light, vec3(0.3, 0.59, 0.11))) * cool, 0.75);
    shine = mix(shine, vec3(dot(shine, vec3(0.3, 0.59, 0.11))) * cool, 0.75);
  }
  vec3 col = albedo * light + albedo * (glow * k_gain.z) + shine + g_own * k_gain.z;
  if (v_part != 0) {
    col += vec3(1.0, 0.95, 0.85) * (k_glow.z * 0.6);  // a hit's flash
    // A stage's change: its shell hardened, glowing at its edges (ice blue into stage 2, the storm's violet into 3).
    vec3 sc = k_more.z > 2.5 ? vec3(0.65, 0.45, 1.0) : vec3(0.45, 0.85, 1.0);
    col += sc * (k_more2.x * (0.25 + 1.6 * fres) * (0.75 + 0.25 * sin(k_gain.w * 8.0 + v_w.y * 0.15)));
  }
  o_color = vec4(col, 1.0);
}
