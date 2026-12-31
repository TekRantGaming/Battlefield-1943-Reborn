
layout(local_size_x = 8, local_size_y = 8) in;
layout(set = 0, binding = 1) uniform sampler2D g_srcSceneDepth;
layout(set = 0, binding = 2, r32f) uniform writeonly image2D g_outRawDepth;
void main() {
  uvec2 id = gl_GlobalInvocationID.xy;
  if (any(greaterThanEqual(id, kk_Working.zw))) return;
  uvec2 w = min(id, kk_Working.xy - 1u);
  ivec2 p = kk_Source.xy + min(ivec2(w * uint(kk_Params.x)), kk_Source.zw - 1);
  imageStore(g_outRawDepth, ivec2(id), vec4(texelFetch(g_srcSceneDepth, p, 0).x));
}
