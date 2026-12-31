// What every pixel shader of the resolve copies reads (task T-0041, src/blit.h): the push constants, the source
// bindings, and the guest's range of a render target's value.

layout(push_constant) uniform BlitConstants {
    ivec4 source;  // xy: the first source texel; zw: the source rectangle's size (the scaled copies)
    ivec4 target;  // xy: the first target texel (the viewport's origin); z: swap red and blue; w: the swizzle
    vec4 values;   // x: the color factor; y: not 0 for a 2_10_10_10_FLOAT source; z: not 0 for a 16 bit fixed
                   // point source; w: not 0 for float24 (20e4) depth, else unorm24
    ivec4 msaa;    // the copies of host MSAA (task T-0222): x the samples of a multisampled source, y the sample to
                   // take (below 0: the average of the color's samples)
};

// Binding 0 is sampled with a linear filter (the color copies), bindings 1 and 2 with a point filter (the depth and
// the stencil). Every filter clamps to the edge.
layout(set = 0, binding = 0) uniform sampler2D color_source;
layout(set = 0, binding = 1) uniform sampler2D depth_source;
layout(set = 0, binding = 2) uniform usampler2D stencil_source;

// A render target's value as the guest's format holds it, as NativeXRenderer's GuestRange gives it. A 16 bit fixed
// point target holds minus 32 to 32, a NaN as 0 (its D139). A 2_10_10_10_FLOAT target holds RGB in the 7e3 range
// (0 to 31.875), a NaN as 0 too, and alpha in 0 to 1 at 2 bits. Both are kept in wider host formats. A NaN is told by its
// bits: a compiler may leave isnan out, and clamp keeps a NaN on some cards, which the game's blurs then spread (D901).
vec4 guest_range(vec4 c)
{
    bvec4 no_number = greaterThan(floatBitsToUint(c) & uvec4(0x7FFFFFFFu), uvec4(0x7F800000u));
    if (values.z != 0.0) {
        return clamp(mix(c, vec4(0.0), no_number), vec4(-32.0), vec4(32.0));
    }
    if (values.y == 0.0) {
        return c;
    }
    vec3 rgb = mix(c.rgb, vec3(0.0), no_number.rgb);
    return vec4(clamp(rgb, 0.0, 31.875), round(clamp(c.a, 0.0, 1.0) * 3.0) / 3.0);
}

// The source texel of a copy at one scale: the same offset from the first source texel as the pixel has from the
// first target texel.
ivec2 source_texel()
{
    return ivec2(gl_FragCoord.xy) - target.xy + source.xy;
}

// The source point of a scaled copy, in source texels.
vec2 source_point(vec2 uv)
{
    return vec2(source.xy) + uv * vec2(source.zw);
}
