#version 450
#extension GL_GOOGLE_include_directive : require
// A picture laid over the target (src/passes.h, PixelPass::kLayer): a page that another program drew on nothing, its
// colours already times its cover. Pixel for pixel, no filter.
#include "scaling_common.glsl"

void main()
{
    out_color = load_clamped(ivec2(output_pixel()));
}
