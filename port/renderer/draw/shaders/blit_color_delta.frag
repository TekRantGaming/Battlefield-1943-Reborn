#version 450
#extension GL_GOOGLE_include_directive : require
// What a write changed in a color texture (task T-0222, src/blit.h, BlitSource::kColorDelta): the texture less the
// same texture as it was before the write, texel by texel. The pipeline adds it to what the target holds, in every
// sample. NativeXRenderer's kColorDeltaBody, the up copy of a float twin after an effect wrote its texture.
#include "blit_common.glsl"

layout(set = 0, binding = 5) uniform sampler2D before_source;

layout(location = 0) out vec4 color;

void main()
{
    ivec2 p = source_texel();
    color = texelFetch(color_source, p, 0) - texelFetch(before_source, p, 0);
}
