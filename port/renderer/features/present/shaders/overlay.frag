#version 450
// The SDK's ImGui overlays (task T-0210, src/passes.h): the vertex colour times the texture, filtered and clamped.
layout(set = 0, binding = 0) uniform sampler2D overlay_texture;
layout(location = 0) in vec2 v_uv;
layout(location = 1) in vec4 v_color;
layout(location = 0) out vec4 color;

void main()
{
    color = v_color * texture(overlay_texture, v_uv);
}
