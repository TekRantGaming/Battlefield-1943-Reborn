#version 450
// How much each pixel takes of this frame's colour over its history. What the game blends over the view (smoke, dust,
// fire, flashes, tracers) and what falls (rain, snow) has no motion of its own, and an upscaler drags it along as a
// ghost: there it is what they changed of the picture. The sea's waves move with no motion either: one value for them.
// The held weapon is drawn after the first of the effects and is none.
layout(push_constant, std140) uniform ReactiveConstants {
  vec4 amount;  // for each unit of change; the most; the sea's
  vec4 has;     // 1 with the picture before the effects, 1 with the held weapon's depth, 1 with the sea's mask
};
layout(set = 0, binding = 1) uniform sampler2D colorTex;
layout(set = 0, binding = 2) uniform sampler2D beforeTex;
layout(set = 0, binding = 3) uniform sampler2D weaponTex;
layout(set = 0, binding = 4) uniform sampler2D seaTex;
layout(location = 0) out float out_reactive;
void main() {
  const ivec2 pixel = ivec2(gl_FragCoord.xy);
  out_reactive = 0.0;
  if (has.y > 0.5 && texelFetch(weaponTex, pixel, 0).r > 0.0) return;
  if (has.z > 0.5 && texelFetch(seaTex, pixel, 0).r != 0.0) out_reactive = amount.z;
  if (has.x > 0.5) {
    const vec3 change = abs(texelFetch(colorTex, pixel, 0).rgb - texelFetch(beforeTex, pixel, 0).rgb);
    out_reactive = max(out_reactive, max(change.r, max(change.g, change.b)) * amount.x);
  }
  out_reactive = min(out_reactive, amount.y);
}
