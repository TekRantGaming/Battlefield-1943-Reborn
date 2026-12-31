#version 450
// The effects' layer without what was in it before the effects (../night.h, Layer). NativeXRenderer 0.4.8.12's (night.h;
// MIT, Copyright (c) 2026 Gustavo Garcia: ../LICENSE-NativeXRenderer).
layout(set = 0, binding = 0) uniform sampler2D layerTex;
layout(set = 0, binding = 1) uniform sampler2D beforeTex;
layout(location = 0) in vec2 v_texcoord;
layout(location = 0) out vec4 out_color;
void main() {
  ivec2 at = ivec2(gl_FragCoord.xy);
  vec4 a = texelFetch(layerTex, at, 0), b = texelFetch(beforeTex, min(at, textureSize(beforeTex, 0) - 1), 0);
  out_color = vec4(max(a.rgb - b.rgb, vec3(0.0)), a.a);
}
