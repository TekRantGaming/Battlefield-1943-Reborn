
// The stored depth of a working pixel out of the scene's depth itself: gtao_prepare.glsl's rule without its copy. Past
// the picture's edge it is the edge's.
layout(set = 0, binding = 1) uniform sampler2D g_srcSceneDepth;
float Stored(ivec2 id) {
  ivec2 w = clamp(id, ivec2(0), ivec2(kk_Working.xy) - 1);
  return texelFetch(g_srcSceneDepth, kk_Source.xy + min(w * int(kk_Params.x), kk_Source.zw - 1), 0).x;
}
