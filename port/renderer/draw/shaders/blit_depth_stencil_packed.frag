#version 450
#extension GL_GOOGLE_include_directive : require
// The 32 bit words a resolve of a depth and stencil surface into a k_24_8 or k_24_8_FLOAT texture writes to memory
// (task T-0041, src/blit.h, BlitSource::kDepthStencilPacked; NativeXRenderer's D64): the stencil in bits 0 to 7 and
// the depth in bits 8 to 31, as 4 bytes, low first, in an RGBA8 texture. That is what a fetch of that memory as
// k_8_8_8_8 reads. Float24 depth is encoded as the SDK's Float32To20e4 does, rounding to nearest even.
#include "blit_common.glsl"

layout(location = 0) out vec4 color;

uint float32_to_20e4(float f)
{
    if (!(f > 0.0)) {
        return 0u;
    }
    uint u = floatBitsToUint(f);
    if (u >= 0x3FFFFFF8u) {
        return 0xFFFFFFu;
    }
    if (u < 0x38800000u) {
        u = (0x800000u | (u & 0x7FFFFFu)) >> min(113u - (u >> 23u), 24u);
    } else {
        u += 0xC8000000u;
    }
    u += 3u + ((u >> 3u) & 1u);
    return (u >> 3u) & 0xFFFFFFu;
}

void main()
{
    ivec2 p = source_texel();
    float d = texelFetch(depth_source, p, 0).r;
    uint s = texelFetch(stencil_source, p, 0).r & 0xFFu;
    uint d24 = values.w != 0.0 ? float32_to_20e4(d) : uint(clamp(d, 0.0, 1.0) * 16777215.0 + 0.5);
    color = vec4(uvec4(s, d24 & 0xFFu, (d24 >> 8u) & 0xFFu, d24 >> 16u)) / 255.0;
}
