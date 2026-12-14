// The night rooms' lines inside WeatherSphere's shaders (D222, TekRantGaming: 4fb58423, 87c346ef, cf9aa613): class 1
// of the WeatherSphere ownership audit (layout plan, step 1). Not WeatherSphere's, and not under its licence:
// NativeXRenderer's (LICENSE).
//
// Given to weathersphere_embed_glsl only with NXR_COMMUNITY_EXTENSIONS (CMakeLists.txt; the rooms' C++ is
// src/night_rooms.cpp). Without it, each point takes WeatherSphere's own lines (the fog pass's output without a
// room's lift or tint) or nothing, and the constant block's slot sky.common_block.2 is WeatherSphere's ext_2.
//
// A piece is "//@insert <name> (where it was; its class; its commits)", its lines exactly as they are, then "//@end".
// Lines outside the pieces (these) are not compiled.

//@insert sky.common_block.2  (sky.cpp.kCommonBlock, line 329 at 063ccf5a; class 1; 4fb58423 Night Ops: the insides of buildings lit at night (D222), cf9aa613 Night Ops rooms: the far depth partition read right, so no room boxes )
  vec4 rooms[192];           // D222: per room (kMaxRooms) the world to its space (three rows), its half size and lift (w), its box on the view (0 to 1), its roof's slopes (xy)
  vec4 room_info;            // D222: x how many rooms; y 1 to tint them
  vec4 room_depth;           // D222: the world's farthest partition: stored depth = x / distance + y, from z down (z 0: none)
//@end

//@insert sky.fog_ps.1  (sky.cpp.kFogPS, line 2682 at 063ccf5a; class 1; 4fb58423 Night Ops: the insides of buildings lit at night (D222), 87c346ef Night Ops rooms: keep the light inside, no flicker (D222), cf9aa613 Night Ops rooms: the far depth partition read right, so no room boxes ) + sky.fog_ps.2  (sky.cpp.kFogPS, line 2702 at 063ccf5a; class 1; 4fb58423 Night Ops: the insides of buildings lit at night (D222), 87c346ef Night Ops rooms: keep the light inside, no flicker (D222)), with the lines between them (layout plan step 7: one block)
// D222: the buildings' rooms at night (TekRantGaming, 23 Nov 2026: "the insides of buildings are far too dark"): what
// is inside a room is drawn brighter, the scene's own colour times the room's lift (its share of the fog pass's alpha,
// which keeps the scene by what shows through the fog). Inside: within the box of the inside faces of its walls, floor
// and ceiling (a pitched roof's underside falls from the ridge toward the walls), less a margin, fading in from there.
// Returns the lift (1: none); `seen` how much of a room this is, `left` how much the fade toward the walls takes off.
const float kRoomInset = 0.15;  // metres the light stops short of a room's walls and ceiling
const float kRoomFade = 0.6;    // metres over which it comes in from there
// D222: the distance along the view (ViewRay's units) for the rooms: 0.1 / depth (fog_b.x) in the game's nearer depth
// partitions; in its farthest, whose depth reaches 0 at its far plane, from that partition's own curve. (TekRantGaming,
// 25 Nov 2026, from a plane: "I can see the light boxes for all the buildings": 0.1 / depth put a roof 200 m away 6 m
// too deep, inside its room.)
float RoomDistance(float depth) {
  if (room_depth.z > 0.0 && depth <= room_depth.z) return room_depth.x / max(depth - room_depth.y, 1e-9);
  return fog_b.x / max(depth, 1e-7);
}
float RoomLift(vec3 P, vec3 facing, out float seen, out float left) {
  float room = 1.0;
  seen = 0.0, left = 0.0;
  int rn = int(room_info.x + 0.5);
  vec2 uv = gl_FragCoord.xy / view.xy;
  for (int i = 0; i < rn; ++i) {
    vec4 rect = rooms[i * 6 + 4];
    if (uv.x < rect.x || uv.y < rect.y || uv.x > rect.z || uv.y > rect.w) continue;
    vec4 r0 = rooms[i * 6], r1 = rooms[i * 6 + 1], r2 = rooms[i * 6 + 2], hl = rooms[i * 6 + 3];
    vec2 roof = rooms[i * 6 + 5].xy;
    vec3 q = vec3(dot(r0.xyz, P) + r0.w, dot(r1.xyz, P) + r1.w, dot(r2.xyz, P) + r2.w);
    vec3 out_by = abs(q) - hl.xyz;  // over 0: beyond the inside face on that axis
    if (q.y > 0.0) out_by.y = q.y - (hl.y - roof.x * abs(q.x) - roof.y * abs(q.z));
    // (24 Nov 2026, TekRantGaming: "the box needs to be reduced on all buildings a little as the light can bleed into
    // the texture or bleed into the outside of the building", and it flickered as the eye moved.) The light stops
    // kRoomInset short of the walls and the ceiling and fades in over kRoomFade, so no wall, outside face or roof is
    // ever lifted, whatever way it faces: no facing test (the facing from the depth's neighbours shimmered at edges).
    // The floor keeps its 15 cm under the box (it is the box's bottom face, and the walls' fade bounds it).
    float edge = max(max(out_by.x, out_by.z), q.y > 0.0 ? out_by.y : -1e3) + kRoomInset;
    if (edge >= 0.0 || (q.y < 0.0 && out_by.y > 0.15)) continue;
    float k = smoothstep(0.0, kRoomFade, -edge);
    left = max(left, 1.0 - k);
    if (k * (hl.w - 1.0) > (room - 1.0)) room = 1.0 + k * (hl.w - 1.0);
    seen = max(seen, k);
  }
  return room;
}
//@end

//@insert sky.fog_ps.4  (sky.cpp.kFogPS, line 2853 at 063ccf5a; class 1; 4fb58423 Night Ops: the insides of buildings lit at night (D222), cf9aa613 Night Ops rooms: the far depth partition read right, so no room boxes )
  // D222: the pass drawn for the rooms alone (no fog, weather or rain now): their lift, nothing else.
  if (room_info.z > 0.5) {
    float seen, left;
    float lift = nothing ? 1.0 : RoomLift(eye_world.xyz + r * RoomDistance(depth), facing, seen, left);
    vec3 tint = room_info.y > 0.5 && !nothing ? (vec3(0.0, 0.25, 0.0) * seen + vec3(0.3, 0.0, 0.0) * left) * view.z : vec3(0.0);
    out_color = vec4(tint, lift);
    return;
  }
//@end

//@insert sky.fog_ps.21  (sky.cpp.kFogPS, line 4210 at 063ccf5a; class 1; 4fb58423 Night Ops: the insides of buildings lit at night (D222), cf9aa613 Night Ops rooms: the far depth partition read right, so no room boxes )
  float room_seen = 0.0, room_left = 0.0;
  float room = !nothing && room_info.x > 0.5 ? RoomLift(eye_world.xyz + r * RoomDistance(depth), facing, room_seen, room_left) : 1.0;
  vec3 room_tint = room_info.y > 0.5 ? (vec3(0.0, 0.25, 0.0) * room_seen + vec3(0.3, 0.0, 0.0) * room_left) * view.z : vec3(0.0);
//@end

//@insert sky.fog_ps.24  (sky.cpp.kFogPS, the pass's output at 063ccf5a; class 1; 4fb58423 Night Ops: the insides of buildings lit at night (D222): its room_tint and room)
  out_color = vec4((light + rain_light + bolt_light) * view.z + sea_refl * sea_f * shows * sea_shade + cloud_back + room_tint,
                   keep * cloud_shade * room);
//@end

//@insert sky.fog_ps.25  (sky.cpp.kFogPS, D299's WIND_VIEW at 063ccf5a: not in the rooms' own pass, room_info.z (D222))
  if (!nothing && room_info.z < 0.5) {
//@end
