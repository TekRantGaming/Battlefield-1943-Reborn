// SPDX-License-Identifier: LicenseRef-WeatherSphere
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.
// vulkan/particles/draw_ps.glsl: a particle's colour, premultiplied (blended ONE, ONE_MINUS_SRC_ALPHA: an additive
// emitter writes no alpha). The sprite's alpha is its coverage, its colour a tint. Hidden by the scene through the
// view's depth (no depth target), softly over the emitter's fade distance.

layout(set = 0, binding = 3) uniform sampler2DArray g_sprites;
layout(set = 0, binding = 4) uniform sampler2D g_depth;
layout(set = 0, binding = 5) uniform sampler2D g_scene;
// D489 (the owner: "The rain streaks and its impacts should not be able to be seen through objects", and "I've been
// able to see streaks and impacts through walls of buildings and sandbags"): the world's depth before the first person
// weapon's draws cleared the view's (the host's copy; the view's depth again without one). The particles are drawn at
// the frame's end, when on foot the view's depth held only the weapon: every streak and splash showed through walls.
// Each sprite is tested against the nearer of the two: the weapon where it is, the world elsewhere.
layout(set = 0, binding = 6) uniform sampler2D g_world_depth;
layout(location = 0) in vec2 v_uv;
layout(location = 1) in vec4 v_look;
layout(location = 2) flat in int v_emitter;
layout(location = 3) in vec4 v_world;
layout(location = 0) out vec4 out_color;
// D446: a splash where the rain lands (e_spawn.x 3) lit white by the sky (e_bubble.w 1; a bubble's drift elsewhere).
bool SkyLitSplash(int e) { return e_spawn[e].x > 2.5 && e_spawn[e].x < 3.5 && e_bubble[e].w > 0.5; }
// D454: a crisp splash (e_bubble.w 2): small, hard-edged, white as water thrown up under this light.
bool CrispSplash(int e) { return SkyLitSplash(e) && e_bubble[e].w > 1.5; }
// D459: a crisp crown that draws its own droplets (e_bubble.w 3).
bool OwnDrops(int e) { return SkyLitSplash(e) && e_bubble[e].w > 2.5 && e_look[e].z > 1.5; }
// D465: a crisp splash with more presence (e_bubble.w's fraction 0.25): its rim fuller and brighter, so a crown reads on
// a dark wet deck from standing height; the body as clear as before.
bool Presence(int e) { return CrispSplash(e) && fract(e_bubble[e].w) > 0.1; }
// D466, D467: a drip off an eave or an opening drawn to be seen (e_bubble.w 1, spawn shapes 4 and 5): lit by the sky
// over it as the splashes are (no copy of the scene here to bend through it, as the measured drips are drawn).
bool SeenDrip(int e) { return e_spawn[e].x > 3.5 && e_bubble[e].w > 0.5 && e_look[e].z < 1.5; }
float Hash21(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }
// (An edge a pixel or so wide at a threshold of a coverage, however small the sprite is drawn.)
float CrispEdge(float a, float at) {
  float fw = clamp(fwidth(a), 1e-3, 0.5);
  return smoothstep(at - fw, at + fw, a);
}
// D480, D484: clear water, the one look for every water sprite: the view behind (the scene's copy) bent through it by
// its thickness's slope (a dome: what is behind it turned over within it, up to its own size), a thin rim of the sky's
// light at its edge (Fresnel: 0.04 plus 0.96 times the cube of how thin it is there), a small glint of the sun on its
// upper left side, its own tint 6%. h: its thickness (0 to 1); gh: h's slope on the screen (a pixel); r_px: its size
// (pixels, half across); at: where in it (-1 to 1).
vec3 ClearWater(float h, vec2 gh, float r_px, vec2 at) {
  vec2 off = -gh * r_px * r_px * 0.5;
  float ol = length(off);
  if (ol > r_px) off *= r_px / ol;
  // (A drop is a wide-angle lens: it shows what is around it turned over, the ground below it in its upper part. So
  // through its thick middle, what lies up to 3.5% of the view's height below it on the screen: against a bright sky a
  // drop shows darker, against a dark wall lighter, as rain is seen. Run ro15_cw_true: with its own few pixels' bend
  // alone the drips vanished against the sky.)
  off.y += 0.035 * p_screen.y * clamp(h, 0.0, 1.0);
  vec3 bent = texture(g_scene, (gl_FragCoord.xy + off) / p_screen.xy * p_screen_uv.zw).rgb;
  // (A drop a pixel or two across is all rim: at least 0.35 of the sky's light there.)
  float thin = clamp(1.5 / max(r_px, 1e-3), 0.0, 1.0);
  float fres = max(0.04 + 0.96 * pow(1.0 - clamp(h, 0.0, 1.0), 3.0), 0.35 * thin);
  vec3 sky = max(p_fog.rgb, p_ambient.rgb);
  vec2 g = at - vec2(-0.35, 0.35);
  float glint = exp(-dot(g, g) / 0.04) * step(0.05, h);
  return mix(bent * vec3(0.94, 0.96, 0.98), sky, clamp(fres, 0.0, 0.85)) + p_sun_color.rgb * 0.35 * glint;
}
// D487 (p_sun_color.w +1024; the owner, of the white streaks and the davit's dark ghost in the rain over the carrier:
// "Or we remove the bending all together."): clear water with no bending. ClearWater's sample of the scene's copy, up
// to 3.5% of the view's height below the drop, laid a dark copy of the davit over the sky beside it through every near
// streak, and the streaks' alpha (up to 0.8) of that sample and the sky's rim drew them as wide white or grey bands
// (runs ro37: gone with D480 off, kept with D469's stretch or the eave drips off). Here nothing behind is sampled: a
// low body (12% at its thick middle) a little darker than the sky (a drop shows the ground under it turned over), a
// subtle Fresnel rim of the sky's light at its edge (up to 28% more), a small glint of the sun. Its colour (not
// premultiplied) in rgb, its opacity's factor in w.
vec4 ClearWaterUnbent(float h, float r_px, vec2 at) {
  float thin = clamp(1.5 / max(r_px, 1e-3), 0.0, 1.0);
  float fres = max(0.04 + 0.96 * pow(1.0 - clamp(h, 0.0, 1.0), 3.0), 0.35 * thin);
  vec3 sky = max(p_fog.rgb, p_ambient.rgb);
  vec2 g = at - vec2(-0.35, 0.35);
  float glint = exp(-dot(g, g) / 0.04) * step(0.05, h);
  vec3 col = mix(sky * 0.6, sky, clamp(fres, 0.0, 1.0)) + p_sun_color.rgb * 0.15 * glint;
  return vec4(col, 0.12 + 0.28 * clamp(fres, 0.0, 1.0));
}
void main() {
  int e = v_emitter;
  vec2 screen = gl_FragCoord.xy / p_screen.xy;
  float d_view = texture(g_depth, screen * p_screen_uv.xy).r, d_world = texture(g_world_depth, screen * p_screen_uv.xy).r;
  float d = max(d_view, d_world);  // (D489)
  // D506 (p_snow_fog.w 1; the owner: "Snow particles also look like they might not be rendering on the right layer, or
  // are rendering behind things they shouldn't be"): nothing over the first person weapon and arms. They are drawn
  // after the world in their own projection, over every effect, as the reference data's foreground is: where the view's
  // depth at the frame's end is nearer than the world's (the weapon, within 3 m), no particle. Without the world's
  // copy both are the view's depth, so this never holds.
  // (D907, NativeXRenderer's renderer-stability run: this pixel's drop is decided here and done at the end, so the
  // derivatives and the sprite's mip below have the whole 2x2 group: after a discard they are undefined, speckles on
  // the drops' rims and along the weapon's edge on AMD, Intel and RADV.)
  bool cut = mod(p_snow_fog.w, 2.0) > 0.5 && d_view > d_world * 1.001 + 1e-7 && p_screen.z < 3.0 * d_view;
  float scene = d > 0.0 ? p_screen.z / d : 1e9;
  float behind = scene - v_look.y;
  if (e_spawn2[e].w > 2.5) {
    // A lightning bolt (the measured look, our own noise): a zig-zag channel along the card, tapered at its ends,
    // wider where it runs steep, thin and broken up near the eye, fading toward its far end; hidden in the cloud.
    vec2 uv = vec2(v_uv.x, 1.0 - v_uv.y);  // v 0 at the cloud, 1 at its far end
    float r = fract(v_look.z * 0.6180339);
    float n = pt_fbm2(vec2(0.05 * uv.x + r * 17.0, 0.7 * uv.y * 8.0 + r * 31.0)) - 0.3;
    float taper = 1.0 - pow(clamp(4.0 * (abs(uv.y - 0.5) - 0.25), 0.0, 1.0), 3.0);
    float wv = taper * n;
    float dl = clamp(2.0 * abs(uv.x - 0.5 + 0.8 * wv), 0.0, 1.0);
    float steep = clamp(25.0 * abs(dFdy(wv)), 0.0, 1.0);
    float near = 1.0 - clamp(length(v_world.xyz - p_eye.xyz) * 5e-3, 0.0, 1.0);
    float n2 = pt_noise(vec3(15.0 * uv.x + 0.1 * v_world.w, 15.0 * uv.y * 3.333 + 0.1 * v_world.w, 0.0));
    float k = (50.0 - 35.0 * steep) + near * (450.0 + 35.0 * steep + 3500.0 * n2);
    float core = 1.0 - clamp(k * dl / max(e_draw[e].z, 1e-3), 0.0, 1.0);
    float along = mix((1.0 - uv.y) * (1.0 - uv.y), 1.0 - clamp(3.0 * v_world.w, 0.0, 1.0), near);
    float below = 1.0 - clamp((p_eye.y - p_sun.w) / 300.0, 0.0, 1.0);
    float j = (pt_noise(v_world.xyz * vec3(2.5e-4, 1.667e-4, 2.5e-4) + p_eye.w * vec3(0.02857, 0.02222, 0.0)) - 0.5) * 250.0;
    float hide = pow(1.0 - clamp((v_world.y - p_sun.w + j) / 220.0 + 0.3, 0.0, 1.0), 5.0);
    float mask = clamp(hide * below * clamp(behind, 0.0, 1.0), 0.0, 1.0);
    float glow = max(length(p_fog.rgb) * 35.0, 1.0);
    // D472 (p_sun_color.w +8): dimmed by the fog between it and the eye, as far as the fog's density says, to a fifth
    // at most (the light it scatters into that fog is the sky's flash's, D440, drawn by the fog pass).
    if (mod(floor(p_sun_color.w * 0.125), 2.0) > 0.5) mask *= max(exp(-p_fog.w * length(v_world.xyz - p_eye.xyz)), 0.2);
    if (cut) discard;  // (D907)
    out_color = vec4(e_look[e].rgb * glow * core * v_look.x * along * mask, 0.0);
    return;
  }
  vec2 grid = max(e_look[e].xy, vec2(1.0));
  // D459: a crown with its own droplets (e_bubble.w 3) fills the middle half of its quad (twice its size); its number
  // rides in the cell's fraction.
  bool own_drops = OwnDrops(e);
  float cell = own_drops ? floor(v_look.z) : v_look.z, seed = own_drops ? 2.0 * fract(v_look.z) : 0.0;
  vec2 suv = own_drops ? (v_uv - 0.5) * 2.0 + 0.5 : v_uv;
  vec2 uv = (vec2(mod(cell, grid.x), floor(cell / grid.x)) + clamp(suv, 0.0, 1.0)) / grid;
  vec4 sprite;
  if (mod(floor(p_sun_color.w / 64.0), 2.0) > 0.5) {
    // D478: only its own cell. The mip from the quad's own coordinates (smooth across the cell's edge), held to where
    // a cell is still 8 texels across, and the coordinates kept half a texel of that mip inside the cell: no filter
    // or mip reaches the next frame or variant.
    vec2 cell_px = vec2(textureSize(g_sprites, 0).xy) / grid;
    vec2 gx = dFdx(suv) * cell_px, gy = dFdy(suv) * cell_px;
    float lod = clamp(0.5 * log2(max(max(dot(gx, gx), dot(gy, gy)), 1e-8)), 0.0, max(log2(min(cell_px.x, cell_px.y) / 8.0), 0.0));
    vec2 inset = 0.5 * exp2(lod) / cell_px;
    vec2 cuv = clamp(suv, inset, 1.0 - inset);
    sprite = textureLod(g_sprites, vec3((vec2(mod(cell, grid.x), floor(cell / grid.x)) + cuv) / grid, e_look[e].w), lod);
  } else {
    sprite = texture(g_sprites, vec3(uv, e_look[e].w));
  }
  if (own_drops && (any(lessThan(suv, vec2(0.0))) || any(greaterThan(suv, vec2(1.0))))) sprite = vec4(0.0);
  // D446: a sky-lit splash is born on the blocker map's top or the terrain's height map, which lie under the ground the
  // game draws by up to some 20 cm (its own mesh): seen up to 25 cm under that ground (along the view), or most were
  // hidden in it.
  if (SkyLitSplash(e)) behind += 0.25;
  float soft = e_draw[e].y > 0.0 ? clamp(behind / e_draw[e].y, 0.0, 1.0) : step(0.0, behind);
  float cover = sprite.a;
  // D540 (p_snow_fog.w +8): a falling flake solid where its mask is over half (its core), soft to its edge.
  bool snow_dense = mod(floor(p_snow_fog.w * 0.125), 2.0) > 0.5 && abs(e_look[e].w - 4.0) < 0.5 && e_spawn[e].x > 1.5 &&
                    e_spawn[e].x < 2.5;
  if (snow_dense) cover = clamp(2.0 * sprite.a, 0.0, 1.0);
  // D446: a sky-lit crown's blobs solid (the CC0 flipbook's alpha within them some 0.2 to 0.5, its edges soft): the
  // reference's heavy rain shows them as near-solid white specks.
  bool crisp = CrispSplash(e);
  // D454: a crisp splash is clear water: a hard edge a pixel wide that catches the light (its rim, whole) round a
  // see-through body (45% of it). A crown's from its flipbook's coverage; a droplet's an ellipse in its quad (round, or
  // a thin streak along its way as it bounces), not the soft sprite. (The owner: "the impact splashes should also
  // maybe have some more transparency?")
  float rim = 0.0, drops_h = 0.0;  // (D484: the crown's own droplets' coverage)
  // (A puddle's splash, its sheet's droplets (v_look.w 3), crisp from its sprite as a crown is.)
  if (SkyLitSplash(e) && (e_look[e].z > 1.5 || (crisp && v_look.w > 2.5))) {
    if (crisp) {
      float c_out = CrispEdge(sprite.a, 0.22);
      rim = c_out - CrispEdge(sprite.a, 0.5);
      cover = c_out * (0.35 + (Presence(e) ? 0.65 : 0.45) * rim);  // (D463: a clearer body, 0.45 + 0.55 before; D465: a fuller rim)
    } else {
      cover = smoothstep(0.04, 0.35, sprite.a);
    }
    // D459 (the owner: "I think I see the issue with the bounce drops. Those should draw around every splash crown. I
    // think some of the layers are firing off faster than others, such as the rain impact"): the crown's own droplets,
    // two to four (impact_splash's three a landing), born at its foot as it is and thrown out round it, rising and
    // falling back over its life: each a short streak along its way a fifth of the crown's size (the measured 0.75 to
    // 1.8 cm against its 3 to 12), clear with a bright rim as the crown, fading over the last 30%.
    if (own_drops) {
      vec2 qq = vec2(v_uv.x - 0.5, 0.5 - v_uv.y) * 2.0;  // (the quad, up; the crown within +-0.5)
      float T = v_world.w, dc = 0.0, dr = 0.0;
      float nd = 2.0 + floor(Hash21(vec2(seed, 9.1)) * 2.999);
      for (int k = 0; k < 4; ++k) {
        float h1 = Hash21(vec2(seed * 91.7, float(k) + 0.3)), h2 = Hash21(vec2(float(k) * 3.7, seed * 53.1));
        float sx = (h1 - 0.5) * 1.7, hmax = 0.2 + 0.5 * h2;
        vec2 p = vec2(sx * T, -0.4 + 4.0 * hmax * T * (1.0 - T));
        vec2 v = normalize(vec2(sx, 4.0 * hmax * (1.0 - 2.0 * T)) + vec2(1e-4, 0.0));
        vec2 dq = qq - p;
        float rr = length(vec2(dot(dq, v) / 0.06, dot(dq, vec2(-v.y, v.x)) / 0.045));  // (D463: drops, not streaks)
        float c_o = (1.0 - CrispEdge(rr, 1.0)) * step(float(k) + 0.5, nd);
        float rm = max(c_o - (1.0 - CrispEdge(rr, 0.55)), 0.0);
        dc = max(dc, c_o * (0.45 + 0.55 * rm)), dr = max(dr, rm);
      }
      // (Gone past 6 to 8 m, as the droplets' own emitter's were: a few millimetres there are under a pixel.)
      float fade_d = (1.0 - smoothstep(0.7, 1.0, T)) * (1.0 - smoothstep(6.0, 8.0, v_look.y));
      cover = max(cover, dc * fade_d), rim = max(rim, dr * fade_d);
      drops_h = dc * fade_d;
    }
  } else if (crisp) {
    float r = length(v_uv - 0.5) * 2.0, c_out = 1.0 - CrispEdge(r, 0.8);
    rim = c_out - (1.0 - CrispEdge(r, 0.45));
    cover = c_out * (0.35 + (Presence(e) ? 0.65 : 0.45) * rim);  // (D463: a clearer body, 0.45 + 0.55 before; D465)
  }
  float a = cover * v_look.x * soft;
  cut = cut || a <= 1e-4;  // (D907: dropped at the end)
  vec3 col = sprite.rgb;
  float blend = e_spawn2[e].w;
  if (blend > 1.5) {  // a drop: the scene behind it, bent and brightened
    vec2 bend = (v_uv - 0.5) * 0.02;
    vec3 s0 = texture(g_scene, (screen + bend) * p_screen_uv.zw).rgb;
    vec3 s1 = texture(g_scene, (screen - bend * 0.5) * p_screen_uv.zw).rgb;
    vec3 s = 0.5 * (s0 + s1);
    col *= min(10.0 * s * s * s * s, vec3(16.0));
  } else if (v_look.w > 2.5) {
    // D435: its sprite's rg a droplet's facing (0.5 flat), lit by the sky above it and the sun a little.
    vec2 nr = sprite.rg * 2.0 - 1.0;
    float up = clamp(0.65 + 0.35 * -nr.y, 0.0, 1.0);
    col = vec3(0.85, 0.9, 0.95) * (p_ambient.rgb * up + p_sun_color.rgb * 0.5) * e_draw[e].w;
    // D446: water thrown up shows the sky over it: at least the sky's own brightness (the fog's colour, the sky at the
    // horizon) times its whiteness and facing, so a bounce reads bright under an overcast too.
    if (SkyLitSplash(e)) col = max(col, vec3(0.85, 0.9, 0.95) * max(p_fog.rgb, p_ambient.rgb) * up);
  } else if (v_look.w > 1.5) {
    col = vec3(0.0);  // D435: a wet spot: only darker
  } else if (mod(floor(p_sun_color.w / 2048.0), 2.0) > 0.5 && abs(e_look[e].w - 4.0) < 0.5 && e_spawn[e].x > 1.5 &&
             e_spawn[e].x < 3.5) {
    // D492: a snowflake lit as measured: no sun; the fog's colour x Snow Ambient 3.51, and the scene behind it raised to
    // 5.5 c^4 (bright lights behind a flake make it sparkle; the scene's copy, when there is one).
    vec3 behind_c = texture(g_scene, screen * p_screen_uv.zw).rgb;
    // D502 (p_sun_color.w +4096; the owner: "The snow fall particles look transparent, bright, and large"): the
    // original's Ambient Fog Color, its dark MPC value (p_snow_fog), x Snow Ambient 3.51, not the fog's rendered light
    // grey (that x 3.51 was the bright).
    bool look = mod(floor(p_sun_color.w / 4096.0), 2.0) > 0.5;
    vec3 amb = look ? p_snow_fog.rgb : p_fog.rgb;
    col = sprite.rgb * (amb * 3.51 + min(5.5 * behind_c * behind_c * behind_c * behind_c, vec3(16.0)));
    // D510 (p_sun_color.w +8192; the owner: "snow is absolutely rendering behind terrain and objects/buildings"): the
    // measured shader's lit part, base colour 1 lit by the sky's light (the sky SH and the translucency volume's; no
    // direct sun), added to the emissive terms above. Without it a flake over darker ground or a wall was the dark
    // Ambient Fog Color and the scene's c^4 alone, so it showed against the sky only.
    if (look && mod(floor(p_sun_color.w / 8192.0), 2.0) > 0.5) col += sprite.rgb * p_ambient.rgb;
    // D538 (p_snow_fog.w +4; the owner: "snow particles still look different against the sky vs in front of terrain and
    // objects"): a flake the measured 1.5 to 4 times the luminance of the scene behind it at full opacity (the reference
    // data, PS 76e8ac55 on its captures), white (Snow Color 1, particle colour 1), from its sprite's dim edge to its
    // bright middle. The terms above, on this view's own values, came to some 5.5 c^3 times the scene against a bright
    // sky and next to nothing over the ground at dusk: long bright streaks against the sky, faint dots over the land.
    if (look && mod(floor(p_snow_fog.w * 0.25), 2.0) > 0.5) {
      const vec3 kLum = vec3(0.2126, 0.7152, 0.0722);
      float k = mix(1.5, 4.0, clamp(sprite.a, 0.0, 1.0));  // (its coverage: dim edge to full middle)
      col = vec3(min(k * dot(behind_c, kLum), 16.0));
      // D540: and no darker than the measured shader's lit part (base colour 1 x the sky's light): a solid flake over
      // dark ground is white snow under the sky, not the ground's grey made 4 times brighter.
      if (snow_dense) col = max(col, vec3(dot(p_ambient.rgb, kLum)));
      // D546 (p_snow_fog.w +16; the owner: "The snowfall is a little too bright still", then "use the measured value
      // then"): the solid core the measured per-flake peak, 1.33 times the luminance behind it (the reference data's
      // x1.33 over the scene), no floor: D540's 1.5 to 4 times and the sky's light under it came to a median +58%
      // against the measured +14%.
      if (snow_dense && mod(floor(p_snow_fog.w * 0.0625), 2.0) > 0.5) col = vec3(min(1.33 * dot(behind_c, kLum), 16.0));
    }
    // D496: a flake stuck where it landed (a landing's, spawn shape 3): the measured grey 0.8 to 1.0, by its own number.
    if (e_spawn[e].x > 2.5) col *= 0.8 + 0.2 * fract(v_look.z * 7.31 + 0.37);
  } else if (e_draw[e].w > 0.5) {
    col *= (p_ambient.rgb + p_sun_color.rgb * 0.5) * e_draw[e].w;
    // D466: water falling off an edge shows the sky over it: at least 0.8 of its light, a near neutral white.
    if (SeenDrip(e)) col = max(col, vec3(0.88, 0.92, 0.97) * 0.8 * max(p_fog.rgb, p_ambient.rgb));
    // D443: a splash's crown is water thrown up, catching the sky's light: at least half again as bright as what is
    // behind it (the wet, dark ground under an overcast left it grey on grey, unseen).
    if (e_look[e].z > 1.5) {
      vec3 behind_c = texture(g_scene, screen * p_screen_uv.zw).rgb;
      col = max(col, sprite.rgb * 1.6 * behind_c + 0.02);
      // D446: and white with the sky's light (the fog's colour, the sky at the horizon; 0.9 of it, foam's whiteness):
      // a crown under an overcast is the sky's brightness, some ten times the wet ground's (an albedo of 0.1 under it).
      // The sprite's grey (about 0.5) only shades it, from 0.8 to 1.2 of that.
      if (SkyLitSplash(e)) {
        float shade = 0.8 + 0.4 * clamp(dot(sprite.rgb, vec3(0.2126, 0.7152, 0.0722)) / 0.6, 0.0, 1.0);
        col = max(col, vec3(0.9) * max(p_fog.rgb, p_ambient.rgb) * shade);
      }
    }
  }
  // D454: a crisp splash is white water lit by the scene's light: the sky's and the sun's on it (as the droplets'), or
  // the sky's own brightness at the horizon (the fog's colour), whichever is more, taken as a near neutral white (the
  // sky's tint left a lilac cast), and at least twice as bright as what is behind it. All of it scales with the scene's
  // light: dim at night, nothing added.
  if (crisp) {
    const vec3 kLum = vec3(0.2126, 0.7152, 0.0722);
    float lit = max(dot(p_ambient.rgb + p_sun_color.rgb * 0.5, kLum), dot(p_fog.rgb, kLum));
    float shade = (e_look[e].z > 1.5 ? 0.85 + 0.3 * clamp(dot(sprite.rgb, kLum) / 0.6, 0.0, 1.0) : 1.0) *
                  (1.0 + (Presence(e) ? 0.6 : 0.3) * rim);  // (D463: a faint rim, 0.8 before; D465: 0.6)
    vec3 behind_c = texture(g_scene, screen * p_screen_uv.zw).rgb;
    col = vec3(0.92, 0.95, 1.0) * max(0.75 * lit, 1.3 * dot(behind_c, kLum)) * shade;  // (D463: no white-hot cores; 0.9, 2.0 before)
  }
  // D480 (p_sun_color.w +128; the owner: "Can we get rain and run-off to have more of a reflectiveness and
  // transparency, like the current wetness shader on the camera?"): the rain's streaks, the drips, the streams (the drop
  // sheet, layer 0) and the splashes' droplets (crisp, not crowns) as clear water. D484 (+512; the owner: "Can we get
  // those rain impact and splash/bounce layers to also do the same reflectiveness and transparency as the rain?"): the
  // crowns (with their own droplets), the eaves' splashes and the puddles' jets too. All through ClearWater (one look
  // for all water); the wet spots stay a darkening.
  bool cw_drops = mod(floor(p_sun_color.w / 128.0), 2.0) > 0.5;
  bool cw_splash = mod(floor(p_sun_color.w / 512.0), 2.0) > 0.5;
  float layer = e_look[e].w;
  bool drop_like = (!SkyLitSplash(e) || (crisp && e_look[e].z < 1.5)) && layer < 0.5;
  bool splash_like = !drop_like && (abs(layer - 1.0) < 0.5 || abs(layer - 3.0) < 0.5);
  if (e_spawn2[e].w < 2.5 && ((cw_drops && drop_like) || (cw_splash && cw_drops && splash_like))) {
    // Its thickness h (0 at its edge, 1 at its deepest) and where in it (-1 to 1 across, for the glint):
    float h;
    vec2 at = (v_uv - 0.5) * 2.0;
    if (splash_like) {
      h = smoothstep(0.2, 0.75, sprite.a);  // (a crown's or a jet's blobs: the flipbook's coverage)
      h = max(h, drops_h);                  // (D459: the crown's own droplets)
    } else if (crisp) {
      h = sqrt(max(1.0 - dot(at, at) / 0.64, 0.0));  // (a round droplet in its quad, 0.8 of it)
    } else {
      h = sqrt(max(1.0 - at.x * at.x, 0.0));  // (a streak: round across its width)
    }
    // (Its size on the screen: half its quad's width in pixels.)
    float r_px = 0.5 / max(length(vec2(dFdx(v_uv.x), dFdy(v_uv.x))), 1e-4);
    if (mod(floor(p_sun_color.w / 1024.0), 2.0) > 0.5) {  // D487
      vec4 cw = ClearWaterUnbent(h, r_px, at);
      col = cw.rgb;
      a = min(max(cover, h) * soft * clamp(v_look.x * 2.5, 0.0, 1.0), 1.0) * cw.w;
    } else {
      col = ClearWater(h, vec2(dFdx(h), dFdy(h)), r_px, at);
      a = min(max(cover, h) * soft * clamp(v_look.x * 2.5, 0.0, 1.0), 0.8);
    }
    blend = 0.0;
  }
  // D466: a drip shows only once it has left its edge (a twenty-fifth of its life, about 0.1 s): one born above a
  // roof's slope in a leaned texel and ended at once on the roof (D468) is never a dot lying on it.
  if (SeenDrip(e)) a *= smoothstep(0.0, 0.04, v_world.w);
  float fog = 1.0 - exp(-p_fog.w * v_look.y);
  if (cut) discard;  // (D907)
  if (blend > 0.5 && blend < 1.5) {
    out_color = vec4(col * a * (1.0 - fog), 0.0);
  } else if (v_look.w > 1.5 && v_look.w < 2.5 && blend < 0.5 && mod(floor(p_sun_color.w / 64.0), 2.0) > 0.5) {
    // D478: a wet spot only darkens what is under it; the fog in front of it stays (it was mixed to the fog's grey: a
    // pale patch on a dark deck in a storm).
    out_color = vec4(0.0, 0.0, 0.0, a * (1.0 - fog));
  } else {
    out_color = vec4(mix(col, p_fog.rgb, fog) * a, a);
  }
}
