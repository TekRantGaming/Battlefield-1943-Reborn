#version 450
// The front buffer through the guest's display gamma ramp at its own size (task T-0210, src/passes.h, D36), as the
// SDK's apply_gamma shaders and NativeXRenderer's kColorGamma apply it. The table maps each 8 bit channel to 10 bits
// (red in bits 20 to 29, green 10 to 19, blue 0 to 9). The piecewise linear ramp takes the 10 bit value: its 7 high
// bits choose an entry of the channel (base in bits 0 to 15, delta in 16 to 31), its 3 low bits interpolate.

layout(push_constant) uniform GammaConstants {
    ivec4 source;     // xy: the first source texel
    ivec4 target;     // xy: the first target texel (the viewport's origin); w: the front buffer's swizzle
    ivec4 ramp_kind;  // x: 0 the 256 entry table, 1 the piecewise linear ramp; y: 1 cuts off as a 16 bit float image does
};

layout(set = 0, binding = 0) uniform sampler2D color_source;
layout(set = 0, binding = 1) uniform usampler2D ramp;
layout(location = 0) out vec4 color;

float apply_ramp(float value, int channel)
{
    // What is not a number counts as 0, told by its bits (isnan may be left out by a compiler), and the places stay inside
    // the table: an integer made of such a value is another one on every card (NativeXRenderer's D901).
    if ((floatBitsToUint(value) & 0x7FFFFFFFu) > 0x7F800000u) {
        value = 0.0;
    }
    value = clamp(value, 0.0, 1.0);
    if (ramp_kind.x == 0) {
        uint entry = texelFetch(ramp, ivec2(clamp(int(value * 255.0 + 0.5), 0, 255), 0), 0).r;
        return float((entry >> uint(20 - 10 * channel)) & 1023u) / 1023.0;
    }
    uint v = min(uint(value * 1023.0 + 0.5), 1023u);
    uint entry = texelFetch(ramp, ivec2(int(v >> 3u), 1 + channel), 0).r;
    float result = float(entry & 0xFFFFu) + float((v & 7u) * (entry >> 16u)) * 0.125;
    // 1.52737048e-05 is 1 / 65472, the largest base of an entry.
    return clamp(result * 1.52737048e-05, 0.0, 1.0);
}

void main()
{
    vec4 c = texelFetch(color_source, ivec2(gl_FragCoord.xy) - target.xy + source.xy, 0);
    // The front buffer's fetch constant swizzle, 3 bits a component (4 and 5 the constants 0 and 1): a resolve that
    // swapped red and blue is swapped back here.
    vec4 swizzled;
    for (int i = 0; i < 4; ++i) {
        int component = (target.w >> (3 * i)) & 7;
        swizzled[i] = component < 4 ? c[component] : float(component & 1);
    }
    vec3 ramped = vec3(apply_ramp(swizzled.r, 0), apply_ramp(swizzled.g, 1), apply_ramp(swizzled.b, 2));
    if (ramp_kind.y != 0) {
        // Straight into the window's image. NativeXRenderer has an RGBA16F image between. A card cuts a float off when it
        // writes it there (nis.comp), and some of the ramp's values then come out one step of 255 lower.
        ramped = uintBitsToFloat(floatBitsToUint(ramped) & 0xFFFFE000u);
    }
    color = vec4(ramped, 1.0);
}
