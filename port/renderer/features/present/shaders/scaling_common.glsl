// What every pixel pass of the spatial scaling reads (task T-0210, src/passes.h, D115): the push constants, the
// source and its clamped load. AMD's headers compute their own constants from these on the GPU (FsrEasuCon,
// FsrRcasCon, CasSetup).

layout(push_constant) uniform ScalingConstants {
    ivec4 origin;  // xy: the output rectangle's first pixel in its target
    vec4 size;     // xy: the input image's size (the top left of its texture); zw: the output rectangle's
    vec4 param;    // x: the pass's sharpness (CAS: 0 to 1; RCAS: stops, 0 the sharpest)
};

// Sampled with a linear filter that clamps to the edge.
layout(set = 0, binding = 0) uniform sampler2D color_source;
layout(location = 0) out vec4 out_color;

// The output pixel this fragment is, from the rectangle's top left.
uvec2 output_pixel()
{
    return uvec2(ivec2(gl_FragCoord.xy) - origin.xy);
}

// An input pixel, clamped to the image: the passes read their neighbours at its edges.
vec4 load_clamped(ivec2 p)
{
    return texelFetch(color_source, clamp(p, ivec2(0), ivec2(size.xy) - 1), 0);
}
