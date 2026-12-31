#version 450
// The vertex shader of the resolve copies (task T-0041, src/blit.h): one triangle that covers the viewport.
// v_uv is 0 to 1 across the destination rectangle, 0 and 0 at its top left. The copy sets a viewport flipped in y
// (its origin at the bottom edge, its height negative), as DiligentCore's Vulkan backend does for NativeXRenderer
// (its D19), so that v_uv takes the same values at each pixel as there.
layout(location = 0) out vec2 v_uv;

void main()
{
    vec2 p = vec2(float((gl_VertexIndex << 1) & 2), float(gl_VertexIndex & 2));
    v_uv = vec2(p.x, 1.0 - p.y);
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
