#version 450
#extension GL_GOOGLE_include_directive : require
// A depth copy at one scale into a color texture (task T-0041, src/blit.h, BlitSource::kDepth): texel by texel, the
// depth in every channel.
#include "blit_common.glsl"

layout(location = 0) out vec4 color;

void main()
{
    color = vec4(texelFetch(depth_source, source_texel(), 0).r);
}
