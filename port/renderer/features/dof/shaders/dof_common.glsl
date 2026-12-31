#version 450
layout(push_constant, std140) uniform DofConstants {
  vec4 size;   // the view in the colour: width, height; in the depth: width, height
  vec4 lens;   // the focus (metres: no blur from there on), the nearest (the most blur), the largest radius in colour pixels, the taps
  vec4 half_size;  // the half size textures: width, height, 1 / width, 1 / height
  vec4 sights;  // the sights' clear middle: its radius and where the blur is whole (shares of the height); the bands (NXR_DOF_SHOW)
};
float MetresAt(sampler2D depthTex, vec2 at) {
  const ivec2 q = ivec2(clamp(at, vec2(0.0), size.xy - 1.0) * (size.zw / size.xy));
  return 0.1 / max(texelFetch(depthTex, q, 0).r, 1e-6);
}
// A pixel's blur radius in colour pixels, from its distance (the stored depth is 0.1 / metres): none from the focus
// on, the most at the nearest and nearer, smoothly between (no edge where the blur begins); and none in the middle of
// the view, where the sights are lined up, more away from it.
float RadiusAt(sampler2D depthTex, vec2 at) {
  const float t = clamp((lens.x - MetresAt(depthTex, at)) / (lens.x - lens.y), 0.0, 1.0);
  const float away = smoothstep(sights.x, sights.y, length(at - size.xy * 0.5) / size.y);
  return t * t * (3.0 - 2.0 * t) * away * lens.z;
}
