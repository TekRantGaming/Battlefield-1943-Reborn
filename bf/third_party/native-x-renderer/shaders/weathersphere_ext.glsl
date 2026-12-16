// NativeXRenderer's own lines inside WeatherSphere's shaders: not WeatherSphere's, and not under its licence.
//
// These are the GLSL lines git blame credits to TekRantGaming's commits inside WeatherSphere's own code (the Night Ops
// speed-ups and their test switches, 0.4.8.6's rain clock, the weapon skin's wet copy, the fluid's wall_x fix): class 2
// of the WeatherSphere ownership audit (layout plan, step 1), taken again at 063ccf5a. They stay in the game's tree
// (layout plan, step 3; the user's answer to its question 1: in the game, out of WeatherSphere's own copy).
// WeatherSphere's files (bf/third_party/weathersphere/shaders) hold a line "//@ext <name>" or a block "//@ext <name>
// begin" ... "//@ext end" (WeatherSphere's own lines, as before these edits: its default) where each piece goes;
// CMakeLists.txt hands this file to weathersphere_embed_glsl, which puts each piece in its place, so the shaders the
// game compiles are byte for byte what they were. Always given (with or without NXR_COMMUNITY_EXTENSIONS).
// The Community Night show's lines and the night rooms' (class 1) are community_show_ext.glsl and night_rooms_ext.glsl.
//
// A piece is "//@insert <name> (where it was; its class; its commits)", its lines exactly as they are, then "//@end".
// Lines outside the pieces (these) are not compiled.

//@insert sky.common_block.1  (sky.cpp.kCommonBlock, line 312 at 063ccf5a; class 2; 20bd073e Renderer: GPU timers no longer exhaust the Vulkan query pool (a crash))
  vec4 bolt;                 // D192: x how many of the bolt's pieces (0: none); y its light now; z pixels a metre makes at 1 m; w flags for the clouds: 1 skip hidden rays, 2 the checkerboard (half the texels marched a frame)
//@end

//@insert sky.cloud_bindings.1  (sky.cpp.kCloudBindings, line 635 at 063ccf5a; class 2; 4c77eb82 Night Ops performance: the effects' lights' search as a compute shader)
layout(set = 0, binding = 7) uniform sampler2D cloudDepthTex;  // the view's depth (full size), for the hidden rays
//@end

//@insert sky.cloud_shared.1  (sky.cpp.kCloudShared, line 948 at 063ccf5a; class 2; 88ebb990 Night Ops performance: the clouds' march 2.52 to 1.81 ms at the clear )
  // The bands' own heights and depths only where there are bands: times nothing (lay 0, as with the layer's depth and
  // kind now) they change nothing, and their two noises were worked out for every sample (the Night Ops performance
  // pass, 20 Nov 2026). gale.w 1: the old way.
  if (lay > 0.0 || gale.w > 0.5) {
//@end

//@insert sky.cloud_shared.2  (sky.cpp.kCloudShared, line 954 at 063ccf5a; class 2; 88ebb990 Night Ops performance: the clouds' march 2.52 to 1.81 ms at the clear )
  }
//@end

//@insert sky.cloud_shared.3  (sky.cpp.kCloudShared, line 956 at 063ccf5a; class 2; 88ebb990 Night Ops performance: the clouds' march 2.52 to 1.81 ms at the clear )
  // The depth only thins the column (times 0.32 to 1), so a sample under its base or over the column's whole depth is
  // out of the cloud whatever the noise there: its look up is passed over (the Night Ops performance pass, 20 Nov
  // 2026: most of the march's samples lie in the layer's shell over the low clouds' tops). gale.z 1: the old way.
  float above = alt - local_base;
  float h = -1.0;
  if (gale.z > 0.5 || (above >= 0.0 && above <= local_thick * 1.001)) {
//@end

//@insert sky.cloud_shared.4  (sky.cpp.kCloudShared, line 980 at 063ccf5a; class 2; 88ebb990 Night Ops performance: the clouds' march 2.52 to 1.81 ms at the clear )
    h = above / local_thick;
//@end

//@insert sky.cloud_shared.5  (sky.cpp.kCloudShared, line 1003 at 063ccf5a; class 2; 88ebb990 Night Ops performance: the clouds' march 2.52 to 1.81 ms at the clear )
  }
//@end

//@insert sky.cloud_shared.6  (sky.cpp.kCloudShared, line 1005 at 063ccf5a; class 2; 2c553afc Night Ops performance: the storm's fog and rain look up only where it , 611ef2e1 Night Ops performance: two fog and cloud changes taken back (slower th)
  // The shape at this height can be no more than its profile here (`shape_most`: the noise's remap is 0 to 1), and
  // the cloud is 0 wherever that is under the cover's threshold, while the storm does not fill the deck in (under 0.3
  // its fill below is exactly nothing): then the shape's look up and the rest are passed over (the Night Ops
  // performance pass, 20 Nov 2026: the clear night's thin cloud made the march the sky's most). gale.y 1: the old way.
  // (The profile only inside the layer, as before: worked out for every sample it cost more than the look up saved.)
  float dome = 0.0, shape_most = 0.0;
  bool can_show = false;
//@end

//@insert sky.cloud_shared.7  (sky.cpp.kCloudShared, line 1013 at 063ccf5a; class 2; 611ef2e1 Night Ops performance: two fog and cloud changes taken back (slower th)
    dome = smoothstep(0.0, 0.05, h) * sqrt(max(1.0 - pow(h, 1.7), 0.0)) * mix(1.0, 0.8, smoothstep(0.55, 1.0, h));
    shape_most = mix(height_gradient(h, local_type), dome, lay);
    can_show = shape_most > 1.0 - cover || storm > 0.3 || gale.y > 0.5;
  }
  if (can_show) {
//@end

//@insert sky.cloud_shared.8  (sky.cpp.kCloudShared, line 1058 at 063ccf5a; class 2; 2c553afc Night Ops performance: the storm's fog and rain look up only where it )
    base *= shape_most;
//@end

//@insert sky.cloud_ps.1  (sky.cpp.kCloudPS, line 1392 at 063ccf5a; class 2; 20bd073e Renderer: GPU timers no longer exhaust the Vulkan query pool (a crash)) + sky.cloud_ps.2  (sky.cpp.kCloudPS, line 1403 at 063ccf5a; class 2; 20bd073e Renderer: GPU timers no longer exhaust the Vulkan query pool (a crash)), with the lines between them (layout plan step 7: one block)
  // The texel this one marches: itself, or with the checkerboard (bolt.w's 2, native_x_renderer_cloud_checkerboard)
  // the pass runs over half the width and each fragment marches the texel of this frame's parity in its pair (every
  // thread of a group at work: a whole size checkerboard left half of each group idle and saved almost nothing).
  ivec2 texel = ivec2(gl_FragCoord.xy);
  vec2 uv = v_uv;
  if ((int(bolt.w + 0.5) & 2) != 0) {
    ivec2 size = max(ivec2(view.xy) / 2, ivec2(1));
    texel.x = texel.x * 2 + ((texel.y + int(misc.x)) & 1);
    if (texel.x >= size.x) {
      out_color = vec4(0.0, 0.0, 0.0, 1.0);
      out_where = vec4(0.0);
      return;
    }
    uv = (vec2(texel) + 0.5) / vec2(size);
  }
//@end

//@insert sky.cloud_ps.9  (D914, renderer-stability 16 Dec 2026)
  // D914: with the checkerboard (bolt.w's 2) the start within the step by the texel's place among the marched texels
  // (x / 2: they make a whole grid there) and by its own marches (every other frame: misc.x / 2). The noise (ign) is
  // made for a whole grid: on one parity of a checkerboard its nearest texels' starts differed by a tenth to a quarter
  // of a step, ramps that showed as diagonal ribs across the clouds while the view turned; and a texel's start moved
  // 0.236 of a step march to march (two frames of the golden ratio), nearly every fourth march the same.
  bool checker_start = (int(bolt.w + 0.5) & 2) != 0;
  vec2 start_at = checker_start ? vec2(float(texel.x >> 1), float(texel.y)) + 0.5 : vec2(texel) + 0.5;
  float start_frame = checker_start ? float(int(misc.x + 0.5) >> 1) : misc.x;
  float t = t0 + (inside > 0.01 ? min(dt, 12.0) * 0.5 : first_step * fract(ign(start_at) + 0.618034 * start_frame));
//@end

//@insert sky.cloud_ps.3  (sky.cpp.kCloudPS, line 1423 at 063ccf5a; class 2; 20bd073e Renderer: GPU timers no longer exhaust the Vulkan query pool (a crash), 4c77eb82 Night Ops performance: the effects' lights' search as a compute shader) + sky.cloud_ps.4  (sky.cpp.kCloudPS, line 1442 at 063ccf5a; class 2; 4c77eb82 Night Ops performance: the effects' lights' search as a compute shader), with the lines between them (layout plan step 7: one block)
  int cloud_flags = int(bolt.w + 0.5);
  // A hidden ray is not marched (the Night Ops performance pass, 20 Nov 2026: the march was most of the sky's 3 ms a
  // frame in a storm, and its long low rays, up to 144 steps, are the ones the island, the ship and the buildings
  // hide). Hidden: every full size pixel this one covers, and one more round them (the reach of the passes' bilinear
  // reads of this texture), shows the scene nearer than where the ray enters the layer. Those pixels show no sky and
  // none of this ray's cloud (the over pass takes only cloud that lies before the scene), so what is written here is
  // never seen.
  if ((cloud_flags & 1) != 0) {
    ivec2 full = ivec2(view.xy);
    ivec2 b = texel * 2 - 1;
    float far_depth = 1e9;  // the smallest stored depth among them: the farthest (0: the sky)
    for (int y = 0; y < 4; ++y) {
      for (int x = 0; x < 4; ++x)
        far_depth = min(far_depth, texelFetch(cloudDepthTex, clamp(b + ivec2(x, y), ivec2(0), full - 1), 0).r);
    }
    if (far_depth > 1e-6) {
      vec2 ndc = uv * to_ndc.xy + to_ndc.zw;
      vec3 c = vec3(ndc, 1.0);
      vec3 r = vec3(dot(inv0.xyz, c), dot(inv1.xyz, c), dot(inv2.xyz, c));
      if (fog_b.x / far_depth * length(r) < t0 * world_scale * 0.9) return;
    }
  }
//@end

//@insert sky.resolve_ps.0  (D913, renderer-stability 16 Dec 2026: the checkerboard's last march)
// The checkerboard's march of the frame before (Sky::clouds_prev_, where_prev_): packed as this frame's, of the other
// parity, so it holds exactly the texels this frame did not march.
layout(set = 0, binding = 6) uniform sampler2D cloudPrevTex;
layout(set = 0, binding = 7) uniform sampler2D wherePrevTex;
//@end

//@insert sky.resolve_ps.1  (sky.cpp.kResolvePS, line 1825 at 063ccf5a; class 2; 20bd073e Renderer: GPU timers no longer exhaust the Vulkan query pool (a crash)) + sky.resolve_ps.2  (sky.cpp.kResolvePS, line 1840 at 063ccf5a; class 2; 20bd073e Renderer: GPU timers no longer exhaust the Vulkan query pool (a crash)), with the lines between them (layout plan step 7: one block)
  // The checkerboard (native_x_renderer_cloud_checkerboard): this frame's marched texels are those of one parity; a
  // texel of the other takes the last march's value for it as its "now" (D913; the mean of its four marched
  // neighbours when there is none), and the box its history is kept in is the 3 x 3 round it, this frame's marched
  // texels and the last march's others (D913; this frame's alone when there is none).
  bool checker = (int(bolt.w + 0.5) & 2) != 0;
  ivec2 me = ivec2(gl_FragCoord.xy);
  ivec2 size = textureSize(cloudTex, 0);
  bool marched = !checker || ((me.x + me.y + int(misc.x)) & 1) == 0;
  // D913: the march of the frame before (bolt.w's 4 while it is kept; the other parity, so exactly the texels this
  // frame does not march), and how far its texels lie from this frame's: where this texel's direction was then
  // (standing still and turning nowhere: nothing).
  bool have_last = checker && (int(bolt.w + 0.5) & 4) != 0 && misc.y > 0.5;
  ivec2 last_shift = ivec2(0);
  if (have_last) {
    vec3 r0 = Ray(v_uv);
    vec3 c0 = vec3(dot(last0.xyz, r0), dot(last1.xyz, r0), dot(last2.xyz, r0));
    if (c0.z > 1e-4) last_shift = ivec2(floor((c0.xy / c0.z - last_to_ndc.zw) / last_to_ndc.xy * vec2(size))) - me;
    else have_last = false;
  }
  bool from_last = false;  // this texel's "now" is the last march's
  if (checker) {
    // This frame's marched texels are packed into the texture's left half (x / 2 of each row).
    if (marched) {
      now = texelFetch(cloudTex, ivec2(me.x >> 1, me.y), 0), now_w = texelFetch(whereTex, ivec2(me.x >> 1, me.y), 0);
    } else {
      // D913: a texel not marched now was marched by the frame before: its value there (where its direction was then)
      // is its "now". Before D913, the mean of its four marched neighbours, a value blurred across a cloud's edge.
      ivec2 p = me + last_shift;
      if (have_last && all(greaterThanEqual(p, ivec2(0))) && p.x < size.x && p.y < size.y &&
          ((p.x + p.y + int(misc.x) + 1) & 1) == 0) {
        now = texelFetch(cloudPrevTex, ivec2(p.x >> 1, p.y), 0), now_w = texelFetch(wherePrevTex, ivec2(p.x >> 1, p.y), 0);
        from_last = true;
      } else {
        now = vec4(0.0), now_w = vec4(0.0);
        float n = 0.0;
        for (int k = 0; k < 4; ++k) {
          ivec2 q = me + ivec2(k == 0 ? 1 : k == 1 ? -1 : 0, k == 2 ? 1 : k == 3 ? -1 : 0);
          if (any(lessThan(q, ivec2(0))) || q.x >= size.x || q.y >= size.y) continue;
          now += texelFetch(cloudTex, ivec2(q.x >> 1, q.y), 0), now_w += texelFetch(whereTex, ivec2(q.x >> 1, q.y), 0);
          n += 1.0;
        }
        now /= max(n, 1.0), now_w /= max(n, 1.0);
      }
    }
  }
//@end

//@insert sky.resolve_ps.5  (D913, renderer-stability 16 Dec 2026)
  // D913: standing still, a texel the checkerboard did not march takes nothing new: the last march's value for it was
  // blended in the frame before, when it was marched (blended again, each march counted twice and every frame moved
  // the texel, the Fast clouds' grain shimmering at the frame rate). Its history is still kept in the box, which holds
  // that value. The eye moving through the layer (misc.w over its 0.1) or a lightning flash: the share as before.
  if (from_last && misc.w <= 0.1001) take = 0.0;
  // D921: an infinity or a NaN never enters the clouds' history (with the checkerboard's take of 0 above, a bad value
  // in it was kept frame after frame; a NaN times 0 is still NaN): the other of this frame's value and the history
  // stands in for a bad one, and with both bad, nothing (by the bits: isnan may be folded away without the float
  // controls).
  bool now_bad = any(greaterThanEqual(floatBitsToUint(now) & uvec4(0x7FFFFFFFu), uvec4(0x7F800000u))) ||
                 any(greaterThanEqual(floatBitsToUint(now_w) & uvec4(0x7FFFFFFFu), uvec4(0x7F800000u)));
  bool then_bad = any(greaterThanEqual(floatBitsToUint(then) & uvec4(0x7FFFFFFFu), uvec4(0x7F800000u))) ||
                  any(greaterThanEqual(floatBitsToUint(then_w) & uvec4(0x7FFFFFFFu), uvec4(0x7F800000u)));
  if (now_bad && then_bad) now = then = now_w = then_w = vec4(0.0);
  else if (then_bad) then = now, then_w = now_w;
  else if (now_bad) now = then, now_w = then_w;
//@end

//@insert sky.resolve_ps.3  (sky.cpp.kResolvePS, line 1862 at 063ccf5a; class 2; 20bd073e Renderer: GPU timers no longer exhaust the Vulkan query pool (a crash)) + sky.resolve_ps.4  (sky.cpp.kResolvePS, line 1870 at 063ccf5a; class 2; 20bd073e Renderer: GPU timers no longer exhaust the Vulkan query pool (a crash)), with the lines between them (layout plan step 7: one block)
      vec4 s, sw;
      if (checker) {
        ivec2 q = me + ivec2(x, y);
        if ((((x + y) & 1) != 0) == marched) {
          // D913: the 3 x 3 box's texels this frame did not march, from the last march (where they were then), so the
          // box is of nine samples as without the checkerboard. Of this frame's four or five alone (before D913) it
          // was so narrow that the march's grain clamped the history to a new edge every frame: Fast clouds shimmered.
          ivec2 ql = q + last_shift;
          if (!have_last || any(lessThan(ql, ivec2(0))) || ql.x >= size.x || ql.y >= size.y ||
              ((ql.x + ql.y + int(misc.x) + 1) & 1) != 0) continue;
          s = texelFetch(cloudPrevTex, ivec2(ql.x >> 1, ql.y), 0), sw = texelFetch(wherePrevTex, ivec2(ql.x >> 1, ql.y), 0);
        } else {
          if (any(lessThan(q, ivec2(0))) || q.x >= size.x || q.y >= size.y) continue;
          s = texelFetch(cloudTex, ivec2(q.x >> 1, q.y), 0), sw = texelFetch(whereTex, ivec2(q.x >> 1, q.y), 0);
        }
      } else {
        vec2 at = v_uv + vec2(float(x), float(y)) * px;
        s = textureLod(cloudTex, at, 0.0), sw = textureLod(whereTex, at, 0.0);
      }
//@end

//@insert sky.fog_ps.5  (sky.cpp.kFogPS, line 2927 at 063ccf5a; class 2; 82cc841e 0.4.8.6 testing, 2c553afc Night Ops performance: the storm's fog and rain look up only where it )
  int fog_off = int(bolt.w + 0.5);  // BF_FOG_PARTS (tests): 8 the ground fog off, 16 the shafts, 32 the rain here, 64 the sea, 128 the horizon's haze (D238); 256: the planar reflection is there (D252); 8192: Fast clouds (the shafts' march halved)
  if (!FV_SNOW_OUT && fog_a.z > 0.0 && fog_b.z > 0.5 && (fog_off & 8) == 0) {  // (D637: not in the lying snow's own pass)
//@end

//@insert sky.fog_ps.6  (sky.cpp.kFogPS, line 3147 at 063ccf5a; class 2; 82cc841e 0.4.8.6 testing)
      // (With Fast clouds, 8192, ten steps (ally-0486, 1 Dec 2026: the shafts were 1.0 ms of a 15 W ROG Ally's storm
      // frame, ~1 of the fog and rain pass's 3.4); the steps' dither and the antialiasing's frames hide the longer
      // step. 16384: NXR_FOG_OFF's twenty kept with Fast clouds, for comparisons.)
//@end

//@insert sky.fog_ps.7  (sky.cpp.kFogPS, line 3187 at 063ccf5a; class 2; 611ef2e1 Night Ops performance: two fog and cloud changes taken back (slower th)
        // (Its streaks' look up skipped where the step adds nothing cost more than it saved: the gradients it then needs
        // at every step, for the same texture level. Measured on four maps, 20 Nov 2026.)
//@end

//@insert sky.fog_ps.9  (sky.cpp.kFogPS, line 3266 at 063ccf5a; class 2; 82cc841e 0.4.8.6 testing)
    // (0.4.8.6: the rain's own clock, rain.z (Sky::Fog), not the world's: it only runs forward and never stops while
    // frames are drawn. See the streaks' place below. rain.w: NXR_RAIN_OLD's test, the way before.)
    bool rain_old = rain.w > 0.5;
    float amount = rain_now, tsec = rain_old ? eye.w : rain.z;
//@end

//@insert sky.fog_ps.10  (sky.cpp.kFogPS, line 3298 at 063ccf5a; class 2; 82cc841e 0.4.8.6 testing)
    // 0.4.8.6: a drop's place along the rain's way is measured from the eye, not from the world's origin
    // (TekRantGaming, 29 Nov 2026: "rain sometimes goes in the wrong direction ... it would change direction when i
    // walk about and move in the game it also froze at one point"). The cylinders go with the eye, so with the eye's
    // place along the way in it the streaks fell at their speed plus the eye's own speed along the rain's lean:
    // walking with the wind slowed them, a jeep driven with it (the eye going 7 to 8 m/s along the rain's way) held
    // them still in the air and faster sent them up, and a jump of the camera (out of a vehicle, a respawn) jerked
    // them all (NXR_RAIN_TRACE, runs rain_b1 and rain_b2). Now they always fall at 8 to 11 m/s past the eye.
    float eye_along = rain_old ? dot(eye_world.xyz, axis) : 0.0;
//@end

//@insert sky.fog_ps.11  (sky.cpp.kFogPS, line 3342 at 063ccf5a; class 2; 02f187f8 Night Ops performance: the rain's streaks test across the column befor)
      float h1 = h21(vec2(col, fi * 7.0 + 1.0));
      // Across the column first: the streak is thin, and away from it the rest is not needed (all of it is times this).
//@end

//@insert sky.fog_ps.12  (sky.cpp.kFogPS, line 3347 at 063ccf5a; class 2; 3ac6c52c Night Ops performance: the fog check covers the streaks' change (225 f, 02f187f8 Night Ops performance: the rain's streaks test across the column befor)
      if (across <= 0.0 && (fog_off & 4) == 0) continue;  // (BF_FOG_AB's old way: every drop's hashes)
      float h2 = h21(vec2(col, fi * 7.0 + 2.0)), h3 = h21(vec2(col, fi * 7.0 + 3.0));
//@end

//@insert sky.fog_ps.13  (sky.cpp.kFogPS, line 3389 at 063ccf5a; class 2; 2c553afc Night Ops performance: the storm's fog and rain look up only where it ) + sky.fog_ps.14  (sky.cpp.kFogPS, line 3395 at 063ccf5a; class 2; 2c553afc Night Ops performance: the storm's fog and rain look up only where it ), with the lines between them (layout plan step 7: one block)
      // Under cover (a roof, the carrier's island) only where a drop is drawn at all: most of a cylinder's pixels are
      // between its thin streaks, and the shadow map's look up was made for every one of them (the Night Ops
      // performance pass, 20 Nov 2026: the fog and rain pass 0.5 ms at the clear night, 1.85 in the full storm).
      float drop_here = on * along * across;
      if ((int(bolt.w + 0.5) & 4) != 0) {  // BF_FOG_AB's old order, for comparisons: the look up first, for all
        if (Covered(eye_world.xyz + rd * t) > 0.5) continue;
      } else if (drop_here <= 0.0 || Covered(eye_world.xyz + rd * t) > 0.5) {
        continue;
      }
      sum += drop_here * 0.55 / (1.0 + 0.3 * fi);
//@end

//@insert sky.fog_ps.15  (sky.cpp.kFogPS, line 3412 at 063ccf5a; class 2; 611ef2e1 Night Ops performance: two fog and cloud changes taken back (slower th)
    // BF_FOG_AB's old way: looked up for every pixel, as it was.
    bool old_way = (int(bolt.w + 0.5) & 4) != 0;
    float open_all = old_way ? (facing.y < -0.5 ? 0.0 : 1.0 - Covered(P + vec3(0.0, 0.3, 0.0))) : 0.0;
//@end

//@insert sky.fog_ps.16  (sky.cpp.kFogPS, line 3416 at 063ccf5a; class 2; 2c553afc Night Ops performance: the storm's fog and rain look up only where it , 611ef2e1 Night Ops performance: two fog and cloud changes taken back (slower th)
      // (Only here is it used: the sky's pixels, and those right at the eye, look nothing up.)
      float open = old_way ? open_all : (facing.y < -0.5 ? 0.0 : 1.0 - Covered(P + vec3(0.0, 0.3, 0.0)));
//@end

//@insert sky.fog_ps.17  (sky.cpp.kFogPS, line 3765 at 063ccf5a; class 2; 2c553afc Night Ops performance: the storm's fog and rain look up only where it )
  if (FV_SEA && ssr.x > 0.0 && fog_b.z > 0.5 && rd.y < -1e-4 && eye_h > 0.05 && (fog_off & 64) == 0) {
//@end

//@insert sky.lens_ps.1  (sky.cpp.kLensPS, line 5037 at 063ccf5a; class 2; 2c553afc Night Ops performance: the storm's fog and rain look up only where it ) + sky.lens_ps.2  (sky.cpp.kLensPS, line 5041 at 063ccf5a; class 2; 2c553afc Night Ops performance: the storm's fog and rain look up only where it ), with the lines between them (layout plan step 7: one block)
  // (The beads only where they may show: everything of theirs is times `clear`, 0 in the middle of the view; the
  // runners only where `sights` lets them. The Night Ops performance pass, 20 Nov 2026.)
  vec3 a = vec3(0.0), b = vec3(0.0), r = vec3(0.0);
  if (clear > 0.0) a = Beads(q, 13.0, t, amount, 3600.0), b = Beads(q + 3.7, 27.0, t * 1.3, amount, 4680.0);
  if (sights > 0.0) r = Runners(q, t, amount);
//@end

//@insert sky.wet_ps.1  (sky.cpp.kWetPS, line 5351 at 063ccf5a; class 2; bcb2bb93 Weapon skins: the electric skin on your own Thompson and Type 100)
  // (No brighter than the texture's own brightest channel here, or white: over the player's weapon skin, whose float
  // copy is above white, a drop's glint brightened its arcs past what the game's colour target holds.)
  out_color = vec4(min(mix(c.rgb, wet, show), vec3(max(max(c.r, c.g), max(c.b, 1.0)))), c.a);
//@end

//@insert fluid.cloud_body.1  (fluid.cpp.kCloudBody, line 606 at 063ccf5a; class 2; c7b0926a Bots and storm: chat lines filled in one pass, squad orders cleared at)
  float wall_x = (r - eye * 1.45) / 0.14;  // (squared by hand: pow of a negative base is undefined in SPIR-V)
  float wall = exp(-wall_x * wall_x);   // the eye's wall, where the inflow piles up and rises
//@end
