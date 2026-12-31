#version 450
#extension GL_GOOGLE_include_directive : require
// A depth copy to another size into a color texture (task T-0041, src/blit.h, BlitSource::kDepthScaled): the
// nearest texel, the depth in every channel.
#include "blit_common.glsl"

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 color;

void main()
{
    color = vec4(texelFetch(depth_source, ivec2(source_point(v_uv)), 0).r);
}
