#version 450
// The test of the host MSAA copies (test_blit.cpp, task T-0222): one sample of a multisampled depth image filled
// from a texture of random depths in 0 to 1, the sample mask of the pipeline choosing which.
layout(push_constant) uniform Fill {
    ivec4 info;
};
layout(set = 0, binding = 0) uniform sampler2D values;

void main()
{
    gl_FragDepth = texelFetch(values, ivec2(gl_FragCoord.xy) + ivec2(0, info.x), 0).r;
}
