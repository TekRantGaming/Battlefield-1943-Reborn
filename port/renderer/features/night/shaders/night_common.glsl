// What the night's programs share (../night.h): their constants, the depth under a place of the picture and where in
// the world that is. NativeXRenderer 0.4.8.12's (night.h; MIT, Copyright (c) 2026 Gustavo Garcia:
// ../LICENSE-NativeXRenderer). Put in place by ../../weather/shaders.py.
layout(set = 0, binding = 0) uniform NightConstants {
  vec4 night;       // x how much darker than the game's day the scene is, y the lamps' bloom, zw the view's share of its depth
  vec4 flags;       // x with the view's depth, y with the world's; zw the view's share of the world's
  vec4 glowp;       // x with the effects' layer, y its strength, zw the view's share of it
  vec4 to_ndc;      // a place of the picture to NDC: xy times, zw added
  vec4 inv0, inv1, inv2;  // the rows from clip x, y and w to the world
  vec4 inv_t;       // xyz taken off clip x, y and w first; w with a camera
  vec4 eye;         // w the lamps' strength
  vec4 counts;      // x the lights, y the lamps shown, z the picture's aspect, w a test's look
  vec4 glow2;       // x the mip the effects' lights are searched in, y their strength, z with them, w the lens flare
  vec4 extra;       // x last frame's effects' lights are known
  vec4 air;         // the air's scatter a metre at the sea and how high it goes, twice
  vec4 air2;        // x the sea's height, y the rain's scatter, z with any, w the share of a light's range it shows in
  uvec4 beams;      // the lights that are turning beams, a bit each
  uvec4 tiles[144];        // the lights that reach each of the picture's 16 x 9 tiles
  uvec4 sprite_tiles[72];  // the lamps shown in each, 64 bits a tile, two tiles a row
  uvec4 air_tiles[144];    // the lights whose glow in the air reaches each
  vec4 lights[288];        // three a light: place and range; colour and cos of the outer angle, -2 for no spot; axis and cos of the inner
  vec4 sprites[192];       // three a lamp: place and radii on the picture; colour and depth; place in the world, bulb and flare
  vec4 air_lights[96];     // one a light: from the eye to it; a ray whose dot with that has a square of w or less passes its glow by
  uvec4 light_steps[32];   // the lights that reach what is so many times 2.5 m away from the eye, the last with all behind it
  uvec4 air_steps[32];     // the lights whose glow in the air begins in front of it
};
layout(set = 0, binding = 1) uniform sampler2D depthTex;
layout(set = 0, binding = 2) uniform sampler2D worldDepthTex;  // from before the first person weapon

// The nearer of the two depths (0.1 / distance).
float DepthAt(vec2 uv) {
  float v = flags.x > 0.5 ? textureLod(depthTex, uv * night.zw, 0.0).r : 0.0;
  float w = flags.y > 0.5 ? textureLod(worldDepthTex, uv * flags.zw, 0.0).r : 0.0;
  return max(v, w);
}
vec3 WorldAt(vec2 uv, float depth) {
  float w = 0.1 / max(depth, 1e-7);
  vec2 ndc = uv * to_ndc.xy + to_ndc.zw;
  vec3 c = vec3(ndc * w, w) - inv_t.xyz;
  return vec3(dot(inv0.xyz, c), dot(inv1.xyz, c), dot(inv2.xyz, c));
}
// 0 for what is not a number or is infinite.
vec4 NightSafe(vec4 v) {
  v = mix(v, vec4(0.0), greaterThan(floatBitsToUint(v) & uvec4(0x7FFFFFFFu), uvec4(0x7F800000u)));
  return clamp(v, vec4(-65504.0), vec4(65504.0));
}
// How much of the effects' layer's colour is a light's: fire and flashes are strong in colour or very bright, smoke is not.
float Hot(vec3 e) {
  float hi = max(e.r, max(e.g, e.b)), lo = min(e.r, min(e.g, e.b));
  float saturation = hi > 1e-4 ? (hi - lo) / hi : 0.0;
  float lum = dot(e, vec3(0.2126, 0.7152, 0.0722));
  return max(smoothstep(0.12, 0.45, saturation), smoothstep(1.5, 6.0, lum));
}
