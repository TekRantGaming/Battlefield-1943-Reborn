// What the two shaders share that lay the texels of a resolve out as the guest's memory has them (vertex_write.comp,
// vertex_rows.comp).

layout(push_constant) uniform VertexWriteConstants {
    uvec4 place;  // the layout's first word in the buffer as it is bound, the size in guest texels, the pitch in texels
    uvec4 form;   // tiled, the endianness, the words of a texel, log2 of its bytes
    vec4 scale;   // host texels a guest texel, across and down
};

layout(set = 0, binding = 0) uniform sampler2D source;

// The byte offset of a texel in the Xenos 2D tiling (vertex_resolves.h, tiled_offset_2d).
int tiled_offset(int x, int y, uint pitch, int bytes_log2)
{
    int p = int((pitch + 31u) & ~31u);
    int macro_part = ((x >> 5) + (y >> 5) * (p >> 5)) << (bytes_log2 + 7);
    int micro_part = ((x & 7) + ((y & 0xE) << 2)) << bytes_log2;
    int offset = macro_part + ((micro_part & ~0xF) << 1) + (micro_part & 0xF) + ((y & 1) << 4);
    return ((offset & ~0x1FF) << 3) + ((y & 16) << 7) + ((offset & 0x1C0) << 2) +
           (((((y & 8) >> 2) + (x >> 3)) & 3) << 6) + (offset & 0x3F);
}

// The texel of a guest texel: the middle of its host texels.
vec4 texel_of(uvec2 p)
{
    ivec2 host = ivec2(int((float(p.x) + 0.5) * scale.x), int((float(p.y) + 0.5) * scale.y));
    return texelFetch(source, host, 0);
}
