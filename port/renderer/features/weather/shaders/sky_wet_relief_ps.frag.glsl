#version 450
// The wet copy's relief of a texture, its coarsest level's colour (WeatherSphere's wet_ps.glsl reads the same), drawn
// into one float texel for the processor to read back (D2203, Sky::WetRelief).
//
// NativeXRenderer 0.4.8.14's (sky.cpp; MIT, Copyright (c) 2026 Gustavo Garcia).
layout(set = 0, binding = 2) uniform sampler2D srcTex;
layout(location = 0) out vec4 out_color;
void main() { out_color = vec4(textureLod(srcTex, vec2(0.5), 16.0).rgb, 1.0); }
