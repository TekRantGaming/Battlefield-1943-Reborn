#version 450
// The test of the host MSAA copies (test_blit.cpp, task T-0222): one sample of a multisampled color image filled
// from a texture of random values, the sample mask of the pipeline choosing which. Row info.x of the texture is the
// image's row 0.
layout(push_constant) uniform Fill {
    ivec4 info;
};
layout(set = 0, binding = 0) uniform sampler2D values;
layout(location = 0) out vec4 color;

void main()
{
    color = texelFetch(values, ivec2(gl_FragCoord.xy) + ivec2(0, info.x), 0);
}
