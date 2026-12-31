#version 450
#extension GL_GOOGLE_include_directive : require
// A color copy at one scale (task T-0041, src/blit.h, BlitSource::kColor): texel by texel, in the guest's range,
// red and blue swapped when asked, times the exponent bias's factor.
#include "blit_common.glsl"

layout(location = 0) out vec4 color;

void main()
{
    vec4 c = guest_range(texelFetch(color_source, source_texel(), 0));
    if (target.z != 0) {
        c = c.bgra;
    }
    color = c * values.x;
}
