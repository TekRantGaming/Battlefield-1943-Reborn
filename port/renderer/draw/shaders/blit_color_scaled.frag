#version 450
#extension GL_GOOGLE_include_directive : require
// A color copy to another size (task T-0041, src/blit.h, BlitSource::kColorScaled): filtered, red and blue swapped
// when asked, in the guest's range, swizzled (3 bits a component, 4 and 5 the constants 0 and 1), times the factor.
#include "blit_common.glsl"

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 color;

void main()
{
    vec2 size = vec2(textureSize(color_source, 0));
    vec4 c = textureLod(color_source, source_point(v_uv) / size, 0.0);
    if (target.z != 0) {
        c = c.bgra;
    }
    c = guest_range(c);
    vec4 swizzled;
    for (int i = 0; i < 4; ++i) {
        int component = (target.w >> (3 * i)) & 7;
        swizzled[i] = component < 4 ? c[component] : float(component & 1);
    }
    color = swizzled * values.x;
}
