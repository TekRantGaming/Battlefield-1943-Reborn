#version 450
#extension GL_GOOGLE_include_directive : require
// One sample of a multisampled depth texture into a depth target (task T-0222, src/blit.h,
// BlitSource::kDepthMsaaToDepth): texel by texel, the first sample unless another is asked for. NativeXRenderer's
// kDepthMsaaToDepthBody, the down copy of a host MSAA twin's depth.
#include "blit_common.glsl"

layout(set = 0, binding = 4) uniform sampler2DMS depth_ms_source;

void main()
{
    gl_FragDepth = texelFetch(depth_ms_source, source_texel(), max(msaa.y, 0)).r;
}
