#version 450
#extension GL_GOOGLE_include_directive : require
// A multisampled color texture into a texture of one sample (task T-0222, src/blit.h, BlitSource::kColorMsaa): texel
// by texel, its samples averaged (or the one sample asked for), each in the guest's range, red and blue swapped when
// asked, times the factor. NativeXRenderer's kColorMsaaBody, the down copy of a host MSAA twin.
#include "blit_common.glsl"

layout(set = 0, binding = 3) uniform sampler2DMS color_ms_source;

layout(location = 0) out vec4 color;

void main()
{
    ivec2 p = source_texel();
    vec4 c;
    if (msaa.y >= 0) {
        c = guest_range(texelFetch(color_ms_source, p, msaa.y));
    } else {
        c = vec4(0.0);
        for (int i = 0; i < msaa.x; ++i) {
            c += guest_range(texelFetch(color_ms_source, p, i));
        }
        c /= float(msaa.x);
    }
    if (target.z != 0) {
        c = c.bgra;
    }
    color = c * values.x;
}
