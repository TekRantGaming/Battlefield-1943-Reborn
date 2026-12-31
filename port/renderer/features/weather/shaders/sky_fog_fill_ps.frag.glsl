#version 450
// The haze that was drawn in half of the pixels, laid over all of the picture (docs/r2d/reborn-ops-speed.md, "The haze in
// half of the pixels"). A drawn pixel stands for every second one, in the next row for the others, like a chess board. What
// the haze keeps of the scene and what it adds are apart, so the scene's own detail stays whole: a pixel between takes both
// from the four round it, the nearer in depth the more, and lays them over its own colour.
// STREAKS: shaders.py has put the haze's own functions before this, with FarStreaks: the far rain is drawn here, for a streak
// is thinner than the drawn pixels are apart.
layout(constant_id = 90) const bool SC_TINT = true;     // the wet look's colour is there
layout(set = 0, binding = 100) uniform sampler2D haze0Tex;  // rgb what is added, a what is kept of the scene
layout(set = 0, binding = 101) uniform sampler2D haze1Tex;  // rgb what is kept of each colour besides, a how bright a streak is
#ifndef STREAKS
layout(set = 0, binding = 2) uniform sampler2D depthTex;
layout(set = 0, binding = 3) uniform sampler2D worldDepthTex;
layout(set = 0, binding = 4) uniform sampler2D sceneTex;
layout(location = 0) out vec4 out_color;
#endif

float DepthAt(ivec2 p) { return max(texelFetch(depthTex, p, 0).r, texelFetch(worldDepthTex, p, 0).r); }

void main() {
  ivec2 at = ivec2(gl_FragCoord.xy), size = textureSize(depthTex, 0), last = ivec2(textureSize(haze0Tex, 0).x, size.y) - 1;
  vec4 scene = texelFetch(sceneTex, at, 0), haze;
  vec3 tint = vec3(0.0);
  if (((at.x ^ at.y) & 1) == 0) {
    haze = texelFetch(haze0Tex, ivec2(at.x >> 1, at.y), 0);
    if (SC_TINT) tint = texelFetch(haze1Tex, ivec2(at.x >> 1, at.y), 0).rgb;
  } else if (textureSize(haze0Tex, 0).y > size.y && (haze = texelFetch(haze0Tex, ivec2(at.x >> 1, at.y + size.y), 0)).a >= 0.0) {
    if (SC_TINT) tint = texelFetch(haze1Tex, ivec2(at.x >> 1, at.y + size.y), 0).rgb;  // the sea: drawn itself (HALF_HAZE_MAIN)
  } else {
    float depth = max(DepthAt(at), 1e-7), sum = 0.0;
    // (A gather at a texel's corner has the four round that corner: left and up in one, right and down in the other.)
    const ivec2 kBeside[4] = ivec2[4](ivec2(-1, 0), ivec2(0, -1), ivec2(1, 0), ivec2(0, 1));
    vec4 beside;
    if (all(greaterThan(at, ivec2(0))) && all(lessThan(at, size - 1)) && textureSize(worldDepthTex, 0) == size) {
      vec2 a = vec2(at) / vec2(size), b = vec2(at + 1) / vec2(size);
      beside = max(vec4(textureGather(depthTex, a).xz, textureGather(depthTex, b).zx),
                   vec4(textureGather(worldDepthTex, a).xz, textureGather(worldDepthTex, b).zx));
    } else {
      for (int i = 0; i < 4; ++i) beside[i] = DepthAt(clamp(at + kBeside[i], ivec2(0), size - 1));
    }
    haze = vec4(0.0);
    for (int i = 0; i < 4; ++i) {
      ivec2 p = at + kBeside[i];
      float off = abs(beside[i] - depth) / depth;
      if (off > 0.1 || p.x < 0 || p.y < 0 || (p.x >> 1) > last.x || p.y > last.y) continue;
      float w = 1.0 / (0.002 + off);
      haze += texelFetch(haze0Tex, ivec2(p.x >> 1, p.y), 0) * w, sum += w;
      if (SC_TINT) tint += texelFetch(haze1Tex, ivec2(p.x >> 1, p.y), 0).rgb * w;
    }
    if (sum <= 0.0) {
      // Something thin that no pixel beside it has: the drawn one a little further round that is nearest to it in depth.
      const ivec2 kRound[12] = ivec2[12](ivec2(1, 2), ivec2(-1, -2), ivec2(2, 1), ivec2(-2, -1), ivec2(1, -2), ivec2(-1, 2),
                                         ivec2(2, -1), ivec2(-2, 1), ivec2(-1, 0), ivec2(0, -1), ivec2(1, 0), ivec2(0, 1));
      float least = 1e30, there = depth;
      ivec2 to = at + ivec2(-1, 0);
      for (int i = 0; i < 12; ++i) {
        ivec2 p = at + kRound[i];
        if (p.x < 0 || p.y < 0 || (p.x >> 1) > last.x || p.y > last.y) continue;
        float d = max(DepthAt(p), 1e-7), off = abs(log2(d / depth));
        if (off < least) least = off, to = p, there = d;
      }
      haze = texelFetch(haze0Tex, ivec2(max(to.x, 0) >> 1, to.y), 0), sum = 1.0;
      if (SC_TINT) tint = texelFetch(haze1Tex, ivec2(max(to.x, 0) >> 1, to.y), 0).rgb;
      // It stands nearer than what was found: as much less haze as the way to it is shorter.
      if (there < depth && haze.a > 0.0 && haze.a < 1.0) {
        float kept = pow(haze.a, there / depth);
        haze = vec4(haze.rgb * ((1.0 - kept) / (1.0 - haze.a)), kept);
      }
    }
    haze /= sum, tint /= sum;
  }
#ifdef STREAKS
  float more, streaks = FarStreaks(gl_FragCoord.xy, DepthAt(at), more);
  if (streaks > 0.0) {
    float bright = texelFetch(haze1Tex, ivec2(at.x >> 1, at.y), 0).a;
    haze.rgb += fog_color.rgb * (bright * streaks / max(dot(fog_color.rgb, vec3(0.2126, 0.7152, 0.0722)), 1e-6));
    haze.a *= 1.0 + more * streaks, tint *= 1.0 + more * streaks;
  }
#endif
  out_color = vec4(haze.rgb + scene.rgb * (haze.a + tint), scene.a);
}
