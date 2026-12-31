#version 450
#extension GL_GOOGLE_include_directive : require
// A depth texture into a depth target (task T-0222, src/blit.h, BlitSource::kDepthToDepth): the nearest texel, to
// another size or the same. NativeXRenderer's kDepthToDepthBody, the up copy of a host MSAA twin's depth (every
// sample of a pixel takes the same value).
#include "blit_common.glsl"

layout(location = 0) in vec2 v_uv;

void main()
{
    gl_FragDepth = texelFetch(depth_source, ivec2(source_point(v_uv)), 0).r;
}
