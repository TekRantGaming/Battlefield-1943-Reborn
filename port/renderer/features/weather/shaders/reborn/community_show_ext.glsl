// The Community Night show's lines inside WeatherSphere's shaders (TekRantGaming: 3f06bb0b, 1943 Reborn 0.4.8.8; with
// the lines of our merge 0f68e74b that join the show to WeatherSphere's lines): class 1 of the WeatherSphere ownership
// audit (layout plan, step 1). Not WeatherSphere's, and not under its licence: NativeXRenderer's (LICENSE).
//
// Given to weathersphere_embed_glsl only with NXR_COMMUNITY_EXTENSIONS (CMakeLists.txt; the show's C++ is
// src/community_show.cpp, its own GLSL shaders/community_show.glsl). Without it, each point takes WeatherSphere's own
// lines (the disco's colour gone: the clouds', the fog's, the bolt's and the sky's own colours, as at 1f7f523f) or
// nothing, and the constant block's slot sky.common_block.3 is WeatherSphere's ext_3.
//
// A piece is "//@insert <name> (where it was; its class; its commits)", its lines exactly as they are, then "//@end".
// Lines outside the pieces (these) are not compiled.

//@insert sky.common_block.3  (sky.cpp.kCommonBlock, line 368 at 063ccf5a; class 1; 3f06bb0b 1943 Reborn 0.4.8.8)
  vec4 disco;                // Community Night 1: rgb the beat's colour (the lightning's light takes it), w how much (0: none)
  vec4 disco_b;              // x the beat's light now, y the bass, z the highs
  vec4 show_a;               // Wake Island's show: x its look (0 none, 1 the white and yellow light show, 2 the RGB club, 3 the storm's), y how much, z the song's time (s), w the beat's light
  vec4 show_b;               // xyz the level's middle (x, the sea's height, z), w its reach (m)
  vec4 show_c;               // rgb the beat's colour (as bright as a white), w the bass
  vec4 show_d;               // rgb the second colour, w the song's beat number
//@end

//@insert sky.common_rest.1  (sky.cpp.kCommonRest, line 517 at 063ccf5a; class 1; 0f68e74b Merge upstream 0.4.8.8 (0bfed29f) into our line (1f7f523f))
    // (Under the weather it greys as the palette does: toward the painted sky, which the palette's grey has made.
    // Community Night 1: wholly the palette under the disco, which colours it; at disco.w 0 the weather's share alone.)
    sky = mix(mix(day_sky, sky, mix(layers.w * 0.75, 1.0, disco.w)), sky, night_amount);
//@end

//@insert sky.cloud_ps.5  (sky.cpp.kCloudPS, line 1630 at 063ccf5a; class 1; 0f68e74b Merge upstream 0.4.8.8 (0bfed29f) into our line (1f7f523f))
      // (Community Night 1: neither tint under the disco, disco.w: 1 - 0 at none, the same numbers as without it.)
      light = sun_part * mix(vec3(1.0), vec3(1.0, 0.97, 0.91), 0.8 * (1.0 - dn) * (1.0 - disco.w)) +
              (light - sun_part) * mix(vec3(1.0), mix(vec3(1.0, 0.97, 0.91), vec3(0.6, 0.66, 0.76), dn), 0.8 * (1.0 - disco.w));
//@end

//@insert sky.cloud_ps.6  (sky.cpp.kCloudPS, line 1634 at 063ccf5a; class 1; 3f06bb0b 1943 Reborn 0.4.8.8)
      light *= mix(vec3(1.0), mix(vec3(1.0, 0.97, 0.91), vec3(0.6, 0.66, 0.76), dn), 0.8 * (1.0 - disco.w));
//@end

//@insert sky.cloud_ps.7  (sky.cpp.kCloudPS, line 1644 at 063ccf5a; class 1; 0f68e74b Merge upstream 0.4.8.8 (0bfed29f) into our line (1f7f523f), 3f06bb0b 1943 Reborn 0.4.8.8)
      // (Community Night 1: the storm's dark in the disco's colour, not its blue-grey: run cn1_t9's muddy skies. At
      // disco.w 0 the mix is the blue-grey itself.)
      vec3 dark_col = mix(vec3(0.2, 0.235, 0.3), 0.3 + 0.25 * disco.rgb, disco.w);
      vec3 keep = mix(vec3(1.0), dark_col, dark * 0.85);
//@end

//@insert sky.cloud_ps.8  (sky.cpp.kCloudPS, line 1672 at 063ccf5a; class 1; 3f06bb0b 1943 Reborn 0.4.8.8)
        light += mix(vec3(0.64, 0.7, 1.0), disco.rgb, disco.w) * flash.w * glow * (0.25 + 1.1 * dn);
//@end

//@insert sky.fog_ps.3  (sky.cpp.kFogPS, line 2836 at 063ccf5a; class 1; 0f68e74b Merge upstream 0.4.8.8 (0bfed29f) into our line (1f7f523f))
  vec3 rd_dy = dFdy(rd);  // (Wake Island's show: the angle a pixel takes, taken here where every pixel runs)
//@end

//@insert sky.fog_ps.8  (sky.cpp.kFogPS, line 3241 at 063ccf5a; class 1; 3f06bb0b 1943 Reborn 0.4.8.8)
    vec3 lit = mix(vec3(0.72, 0.8, 1.0), disco.rgb, disco.w) * flash.w * (0.05 + 0.4 * pow(max(dot(rd, fd), 0.0), 8.0));
//@end

//@insert sky.fog_ps.18  (sky.cpp.kFogPS, line 3881 at 063ccf5a; class 1; 0f68e74b Merge upstream 0.4.8.8 (0bfed29f) into our line (1f7f523f))
      sky_way = mix(sky_way, vec3(dot(sky_way, vec3(0.3, 0.55, 0.15))) * 0.9, smoothstep(0.2, 0.8, max(cloud.x, cloud_deck.x)) * (1.0 - disco.w)) * view.z;  // (D297: the deck's; Community Night 1: not greyed under the disco)
//@end

//@insert sky.fog_ps.19  (sky.cpp.kFogPS, line 4045 at 063ccf5a; class 1; 0f68e74b Merge upstream 0.4.8.8 (0bfed29f) into our line (1f7f523f), 3f06bb0b 1943 Reborn 0.4.8.8)
    // (Wake Island's show, the club's songs: the smoke on the ground in the beat's colour, brighter on the beat. show_a.x
    // 0 without the show.)
    if (show_a.x > 1.5 && show_a.x < 3.5)  // (not the Christmas show, 4: D611)
      own = mix(own, show_c.rgb * surf_lit * (0.2 + 0.9 * show_a.w + 0.25 * show_c.w) / max(view.z, 1e-6), 0.85 * show_a.y);
//@end

//@insert sky.fog_ps.20  (sky.cpp.kFogPS, line 4078 at 063ccf5a; class 1; 3f06bb0b 1943 Reborn 0.4.8.8, 0f68e74b Merge upstream 0.4.8.8 (0bfed29f) into our line (1f7f523f))
      vec3 tint = mix(vec3(0.62, 0.68, 1.0), disco.rgb, disco.w);
      // (Community Night 1: the disco's bolt coloured to its core, its glow wider; at disco.w 0 white and 1.5, as before.)
      vec3 hot = mix(vec3(1.0), tint * 1.6, disco.w * 0.75);
      bolt_light = (mix(tint, hot, smoothstep(0.35, 0.9, core)) * core * 6.0 + tint * glow * (1.5 + 2.5 * disco.w)) * bolt.y * tb * t_low;
//@end

//@insert sky.fog_ps.22  (sky.cpp.kFogPS, line 4262 at 063ccf5a; class 1; 3f06bb0b 1943 Reborn 0.4.8.8, 0f68e74b Merge upstream 0.4.8.8 (0bfed29f) into our line (1f7f523f))
  // Community Night 1: the far scene (the sea, the islands, the ships off) in the disco's colour, as bright as it was
  // drawn and brighter on the beat, from 120 m out, whole by 800 m (run cn1_t9: the sea's own grey water stood under
  // the coloured sky). What is near keeps its own colours. (disco.w 0: none of it.)
  if (disco.w > 0.0 && !nothing) {
    float far_m = disco.w * 0.65 * smoothstep(120.0, 800.0, seen);
    if (far_m > 0.001) {
      vec3 sc = texelFetch(sceneTex, ivec2(gl_FragCoord.xy), 0).rgb;
      float sl = dot(sc, vec3(0.2126, 0.7152, 0.0722));
      vec3 dc = disco.rgb / sqrt(max(dot(disco.rgb, vec3(0.2126, 0.7152, 0.0722)), 0.05));
      out_color.rgb += dc * sl * out_color.a * far_m * (1.0 + disco_b.x);
      out_color.a *= 1.0 - far_m;
    }
  }
//@end

//@insert sky.fog_ps.23  (sky.cpp.kFogPS, line 4442 at 063ccf5a; class 1; 0f68e74b Merge upstream 0.4.8.8 (0bfed29f) into our line (1f7f523f), 3f06bb0b 1943 Reborn 0.4.8.8)
  // Community Night 1, Wake Island's show (kShowGlsl): its beams, its mirror ball and the ball's spots over all else but
  // the falling snow's flakes, which are nearer. (show_a.x 0 without it.)
  if (show_a.x > 0.5 && show_a.y > 0.001) {
    vec4 sh = ShowLights(eye_world.xyz, rd, L, nothing, P, facing, max(length(rd_dy), 1e-5));
    out_color = vec4(out_color.rgb * (1.0 - sh.a) + sh.rgb, out_color.a * (1.0 - sh.a));
  }
//@end

//@insert sky.froxel_cs.1  (sky.cpp.kFroxelCS, line 4568 at 063ccf5a; class 1; 0f68e74b Merge upstream 0.4.8.8 (0bfed29f) into our line (1f7f523f))
    return mix(mix(max(day, vec3(0.0)), painted, mix(layers.w * 0.75, 1.0, disco.w)), painted, night) + moon;  // (disco.w: as sky_color)
//@end
