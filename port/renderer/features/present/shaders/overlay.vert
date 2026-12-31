#version 450
// The SDK's ImGui overlays (task T-0210, src/passes.h, D75): Dear ImGui's vertices, position and texture coordinates
// in the overlay's coordinate space, an RGBA8 colour. The viewport is flipped in y as DiligentCore flips it, so the
// scale and offset are NativeXRenderer's: clip y up, the coordinate space y down.
layout(location = 0) in vec2 in_position;
layout(location = 1) in vec2 in_uv;
layout(location = 2) in vec4 in_color;

layout(push_constant) uniform OverlayConstants {
    vec4 scale_offset;  // clip = position * xy + zw
};

layout(location = 0) out vec2 v_uv;
layout(location = 1) out vec4 v_color;

void main()
{
    v_uv = in_uv;
    v_color = in_color;
    gl_Position = vec4(in_position * scale_offset.xy + scale_offset.zw, 0.0, 1.0);
}
