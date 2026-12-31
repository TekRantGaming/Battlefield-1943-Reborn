#version 450
#define KIND_BAZOOKA_US 6
#define KIND_RIFLE_JP 7
#define KIND_RIFLE_US 8
#define KIND_GRENADE_US 9
#define KIND_GRENADE_JP 10
#define KIND_UNIFORM_US 11
#define KIND_UNIFORM_JP 12
#define KIND_UNIFORM_1P_US 13
#define KIND_TNT 14
#define KIND_GINGERBREAD 15
#define KIND_HUT_WALL 16
#define KIND_HUT_TRIM 17
#define KIND_HUT_ROOF 18
#define KIND_HUT_WOOD 19
#define KIND_SNOW_GROUND 100
#define KIND_SNOW_PLANT 101
layout(set = 0, binding = 0) uniform RecolourConstants {
  vec4 k;
};
layout(set = 0, binding = 1) uniform sampler2D srcTex;
layout(location = 0) out vec4 out_color;

float Lum(vec3 c) { return dot(c, vec3(0.30, 0.59, 0.11)); }

// Skin, by its hue: red over green over blue, warm but not yellow (khaki and the Japanese tan are nearly as green as
// red), not grey, not too saturated.
float Skin(vec3 c) {
  float hi = max(c.r, max(c.g, c.b)), lo = min(c.r, min(c.g, c.b));
  float sat = (hi - lo) / max(hi, 1e-3);
  float order = step(c.b, c.g) * step(c.g, c.r);
  float red = (c.r - c.g) / max(c.r - c.b, 1e-3);  // 0 yellow .. 1 red
  return order * smoothstep(0.14, 0.24, sat) * (1.0 - smoothstep(0.82, 0.94, sat)) * smoothstep(0.26, 0.40, red) *
         smoothstep(0.05, 0.12, hi);
}

// D670: the hands' own pieces of the three body textures, all of them skin: the nails (a pale pink, nearly grey), the
// creases and the dark at the cuff do not pass Skin's hue and took the uniform's dye. Green (the sleeve and the shirt
// beside them) is never skin.
float HandPiece(int kind, vec2 uv, vec3 c) {
  bool on;
  if (kind == KIND_UNIFORM_1P_US) {  // (US_1pBody_Color: the hand, all but the sleeve at its lower right)
    on = uv.y < 0.40 || uv.x < 0.718 + 0.16 * max(uv.y - 0.43, 0.0);
  } else if (kind == KIND_UNIFORM_US) {  // (US_Body_Color: the forearm, then the hands under it)
    on = (uv.x > 0.787 + 0.30 * (uv.y - 0.08) && uv.y > 0.078 && uv.y < 0.268) ||
         (uv.x > 0.766 && uv.y > 0.455 && uv.y < 0.60) || (uv.x > 0.785 && uv.y >= 0.60 && uv.y < 0.764);
  } else {  // (Jap_Body_Color: the palm beside the puttees, then the hand in the corner)
    on = (uv.x > 0.712 && uv.x < 0.822 && uv.y > 0.718 && uv.y < 0.872) || (uv.x > 0.764 && uv.y > 0.82);
  }
  return on ? smoothstep(-0.02, 0.0, c.r - c.g) : 0.0;
}

// D667: the rifles' wood in their texture: eight pieces (u from, u to, v from, v to; the first that holds a place), and
// for each, the Garand's eight then the Type 5's, where along the rifle (m) and how high on it (m) a place of the
// texture lies: a u + b v + c, fitted to the two models' own vertices, so the stripes run on from piece to piece.
const vec4 kWood[8] = vec4[8](
    vec4(0.728, 0.790, 0.355, 0.765), vec4(0.746, 0.881, 0.310, 0.980), vec4(0.876, 1.010, 0.318, 0.980), vec4(0.654, 0.732, 0.352, 0.768),
    vec4(0.709, 0.821, 0.026, 0.360), vec4(0.815, 1.010, 0.198, 0.322), vec4(0.820, 1.010, -0.010, 0.200), vec4(0.496, 0.602, 0.262, 0.432));
const vec3 kWoodAlong[16] = vec3[16](
    vec3(-0.003, -0.698, 1.007), vec3(0.042, -0.566, 0.626), vec3(-0.020, -0.568, 0.682), vec3(0.036, -0.677, 0.969),
    vec3(-0.076, 0.853, -0.057), vec3(-1.215, 0.000, 1.750), vec3(1.210, 0.000, -0.235), vec3(0.000, -0.390, 0.641),
    vec3(0.157, -0.847, 0.991), vec3(0.035, -0.574, 0.637), vec3(-0.054, -0.572, 0.714), vec3(-0.013, -0.830, 1.111),
    vec3(-0.084, 0.802, -0.046), vec3(-1.521, 0.000, 2.052), vec3(1.209, 0.000, -0.181), vec3(0.000, -0.398, 0.643));
const vec3 kWoodHeight[16] = vec3[16](
    vec3(-1.277, 0.000, 2.128), vec3(1.052, -0.014, 0.282), vec3(-1.097, 0.000, 2.158), vec3(1.050, 0.000, 0.421),
    vec3(-1.556, 0.000, 2.277), vec3(0.000, 0.000, 1.200), vec3(0.000, 0.000, 1.200), vec3(0.000, 0.000, 1.200),
    vec3(-1.152, 0.000, 2.048), vec3(0.806, -0.018, 0.498), vec3(-0.810, -0.013, 1.911), vec3(0.954, 0.000, 0.501),
    vec3(-1.437, 0.075, 2.179), vec3(0.000, 0.000, 1.200), vec3(0.000, 0.000, 1.200), vec3(0.000, 0.000, 1.200));

// The wood's paint: `c` the texture's colour and `g` the same gamma encoded; what is not wood as it is.
vec3 RifleWood(vec2 uv, vec3 c, vec3 g, bool type5, bool gamma) {
  for (int i = 0; i < 8; ++i) {
    if (uv.x < kWood[i].x || uv.x > kWood[i].y || uv.y < kWood[i].z || uv.y > kWood[i].w) continue;
    // Wood by its colour: saturated and redder than green (the metal, the plates and the brass beside it are not).
    float hi = max(g.r, max(g.g, g.b)), lo = min(g.r, min(g.g, g.b));
    float wood = smoothstep(0.20, 0.32, (hi - lo) / max(hi, 1e-3)) * smoothstep(1.02, 1.10, g.r / max(g.g, 1e-3)) *
                 smoothstep(0.06, 0.12, hi);
    vec3 p = vec3(uv, 1.0);
    int at = i + (type5 ? 8 : 0);
    float t = (dot(kWoodAlong[at], p) + 0.6 * (dot(kWoodHeight[at], p) - 1.2)) / 0.07;  // (7 cm a pair: chosen)
    float band = smoothstep(0.22, 0.28, abs(fract(t) - 0.5));
    vec3 paint = mix(type5 ? vec3(0.66, 0.05, 0.06) : vec3(0.06, 0.36, 0.14), vec3(0.90, 0.91, 0.92), band);
    // (The grain: the wood's own light and shade about its mean, 0.30 on the Garand and 0.65 on the Type 5.)
    paint *= clamp(0.35 + 0.65 * Lum(g) / (type5 ? 0.65 : 0.30), 0.45, 1.2);
    if (!gamma) paint = pow(paint, vec3(2.2));
    return mix(c, paint, wood);
  }
  return c;
}

// D671: a grenade's iron body painted, its shade and some of its wear kept; the Americans' lever, cap and pin, and the
// Japanese one's brass and steel parts and cord, as they are (their places in the two textures).
vec3 Grenade(vec2 uv, vec3 c, vec3 g, bool jp, bool gamma) {
  bool body;
  if (jp)
    body = uv.x < 0.965 && !(uv.x > 0.488 && uv.x < 0.625 && uv.y > 0.12 && uv.y < 0.65) &&
           !(uv.x > 0.500 && uv.x < 0.802 && uv.y > 0.665);
  else
    body = uv.x < 0.752 && uv.y > 0.442;
  if (!body) return c;
  // (Its shade about its own mean, 0.10 and 0.25; the Japanese one's is nearly black.)
  vec3 paint = (jp ? vec3(0.07, 0.42, 0.15) : vec3(0.70, 0.06, 0.06)) *
               (jp ? clamp(0.60 + 4.0 * Lum(g), 0.60, 1.25) : clamp(0.35 + 2.6 * Lum(g), 0.40, 1.25));
  paint = mix(paint, g, 0.12);
  return gamma ? paint : pow(paint, vec3(2.2));
}

void main() {
  vec2 uv = gl_FragCoord.xy / k.xy;
  vec4 c = textureLod(srcTex, uv, 0.0);  // (half size: the four texels under the copy's one, averaged)
  int kind = int(k.z + 0.5);
  bool gamma = kind >= 256;  // (D428: a copy of a texture not sampled as sRGB: its values gamma encoded)
  kind &= 255;
  float l = Lum(c.rgb);
  vec3 r = c.rgb;
  if (kind == KIND_RIFLE_US || kind == KIND_RIFLE_JP) {
    r = RifleWood(uv, c.rgb, gamma ? c.rgb : pow(c.rgb, vec3(1.0 / 2.2)), kind == KIND_RIFLE_JP, gamma);
  } else if (kind == KIND_GRENADE_US || kind == KIND_GRENADE_JP) {
    r = Grenade(uv, c.rgb, gamma ? c.rgb : pow(c.rgb, vec3(1.0 / 2.2)), kind == KIND_GRENADE_JP, gamma);
  } else if (kind == KIND_BAZOOKA_US) {
    // A candy cane: red and white bands wound round the tube (diagonal across its texture), the paint glossy and
    // even, the metal's wear and shade kept; the darkest parts (the bore, the sights' holes) as they were.
    float t = (uv.x + uv.y * 0.5) * 16.0;
    float w = max(fwidth(t), 1e-4);
    float band = smoothstep(0.25 - w, 0.25 + w, abs(fract(t) - 0.5));
    vec3 paint = mix(vec3(0.70, 0.05, 0.06), vec3(0.92, 0.93, 0.96), band);
    vec3 painted = paint * clamp(l / 0.30, 0.45, 1.25);
    r = mix(c.rgb, painted, smoothstep(0.04, 0.10, l));
  } else if (kind == KIND_UNIFORM_JP) {
    // An elf (run xl60: the Japanese tan passes as skin by its hue, so the first version left it tan with green
    // blotches): the cloth green, its folds kept (contrast halved); the leather (belts, straps, pouches, boots: the
    // saturated, redder browns) an elf's red; the puttees (their rectangle in Jap_Body_Color) red and white rings; the
    // darkest parts black; skin only in the hands' corner of the texture.
    float hi = max(c.r, max(c.g, c.b)), lo = min(c.r, min(c.g, c.b));
    float sat = (hi - lo) / max(hi, 1e-3);
    float red = (c.r - c.g) / max(c.r - c.b, 1e-3);
    vec3 green = vec3(0.09, 0.36, 0.13) * clamp(mix(0.30, l, 0.5) / 0.30, 0.45, 1.4);
    float leather = smoothstep(0.40, 0.52, sat) * smoothstep(0.45, 0.60, red) * (1.0 - smoothstep(0.40, 0.55, l)) *
                    step(c.b, c.g) * step(c.g, c.r);
    r = mix(green, vec3(0.55, 0.06, 0.06) * clamp(l / 0.22, 0.5, 1.4), leather);
    float puttees = step(0.28, uv.x) * step(uv.x, 0.72) * step(0.715, uv.y) * step(uv.y, 0.875) * (1.0 - leather);
    float ring = smoothstep(0.22, 0.28, abs(fract(uv.y * 40.0) - 0.5));
    vec3 stripe = mix(vec3(0.70, 0.06, 0.07), vec3(0.92, 0.92, 0.90), ring) * clamp(l / 0.6, 0.55, 1.2);
    r = mix(r, stripe, puttees);
    r = mix(vec3(0.05, 0.045, 0.04) * clamp(l / 0.05, 0.5, 1.5), r, smoothstep(0.03, 0.06, l));
    r = mix(r, c.rgb, max(Skin(c.rgb) * step(0.70, uv.x) * step(0.71, uv.y), HandPiece(kind, uv, c.rgb)));
  } else if (kind == KIND_UNIFORM_US || kind == KIND_UNIFORM_1P_US) {
    // Santa's red (the Americans): the cloth dyed, its folds kept but the camouflage's
    // blotches mostly gone (the shade's contrast halved, so it reads as one cloth); the darkest leather (belts, boots)
    // black as Santa's; skin, even in its creases and nails, as it is.
    vec3 cloth = vec3(0.62, 0.06, 0.05);
    float shade = mix(0.30, l, 0.5);
    vec3 dyed = cloth * clamp(shade / 0.30, 0.45, 1.4);
    dyed = mix(vec3(0.05, 0.045, 0.04) * clamp(l / 0.05, 0.5, 1.5), dyed, smoothstep(0.03, 0.06, l));
    r = mix(dyed, c.rgb, max(Skin(c.rgb), HandPiece(kind, uv, c.rgb)));
  } else if (kind == KIND_TNT) {
    // A present: red paper with small white spots, a gold ribbon both ways round it; the sticks' shade kept.
    vec3 paper = vec3(0.60, 0.07, 0.08);
    vec2 cell = fract(uv * vec2(48.0, 24.0)) - 0.5;
    float spot = 1.0 - smoothstep(0.16, 0.22, length(cell));
    paper = mix(paper, vec3(0.92, 0.90, 0.86), spot * 0.85);
    float ribbon = max(1.0 - smoothstep(0.035, 0.05, abs(fract(uv.x * 2.0) - 0.5)),
                       1.0 - smoothstep(0.035, 0.05, abs(fract(uv.y * 2.0) - 0.5)));
    r = mix(paper, vec3(0.86, 0.67, 0.22), ribbon) * clamp(l / 0.35, 0.5, 1.3);
  } else if (kind == KIND_GINGERBREAD || kind == KIND_HUT_WALL) {
    // Gingerbread: baked brown, the grain and shade kept (contrast eased); the brightest parts (painted trims,
    // frames) white icing.
    vec3 dough = vec3(0.45, 0.26, 0.12) * clamp(mix(0.40, l, 0.6) / 0.40, 0.45, 1.3);
    r = mix(dough, vec3(0.95, 0.93, 0.89), smoothstep(0.60, 0.76, l));
  } else if (kind == KIND_HUT_TRIM) {
    // Icing: the frames' grey (the boards at the edges and round the windows and doors) white; the wood's own grain
    // (its detail texture) shades it.
    r = vec3(0.98, 0.97, 0.94);
  } else if (kind == KIND_HUT_WOOD) {
    // The frames' wood grain under the icing: light and even, a trace of the grain left.
    r = vec3(clamp(0.86 + 0.25 * (l - 0.35), 0.78, 0.95));
  } else if (kind == KIND_HUT_ROOF) {
    // The roof: the grey under its tiles dark gingerbread, sweets on it (round drops, red, green and white, shiny);
    // the tiles' own shade (their detail texture) on top.
    vec3 dough = vec3(0.40, 0.20, 0.08) * clamp(l / 0.5, 0.6, 1.3);
    vec2 cell = uv * 2.0;
    vec2 id = floor(cell);
    float h = fract(sin(dot(id, vec2(12.9898, 78.233))) * 43758.5453);
    vec2 at = vec2(0.3, 0.3) + 0.4 * vec2(fract(h * 7.1), fract(h * 13.7));
    float d = length(fract(cell) - at);
    float sweet = (1.0 - smoothstep(0.12, 0.16, d)) * step(0.25, h);
    vec3 candy = h < 0.57 ? vec3(0.80, 0.06, 0.07) : h < 0.79 ? vec3(0.08, 0.55, 0.16) : vec3(0.95, 0.94, 0.92);
    candy *= 0.85 + 0.6 * (1.0 - smoothstep(0.0, 0.07, length(fract(cell) - at + vec2(0.03))));
    r = mix(dough, candy, sweet);
  } else if (kind == KIND_SNOW_GROUND || kind == KIND_SNOW_PLANT) {
    // D428: the grass white while it snows: a slightly blue white, the texture's own light and shade kept about its
    // average (16 places on a coarse level: the whole texture's), eased a little so it reads as snow and not grey;
    // its alpha (the plants' cut-out) as it was. k.w: how white, the fade in and out.
    float avg = 0.0;
    for (int y = 0; y < 4; ++y)
      for (int x = 0; x < 4; ++x) avg += Lum(textureLod(srcTex, (vec2(x, y) + 0.5) / 4.0, 4.0).rgb);
    avg = max(avg / 16.0, 0.02);
    vec3 snow = vec3(0.76, 0.79, 0.84) * clamp(mix(1.0, l / avg, 0.5), 0.86, 1.04);
    if (gamma) snow = pow(snow, vec3(1.0 / 2.2));
    r = mix(c.rgb, snow, clamp(k.w, 0.0, 1.0));
  }
  out_color = vec4(r, c.a);
}
