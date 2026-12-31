#version 450
// SPDX-License-Identifier: MIT OR Apache-2.0
// A palm's draw drawn again with its bulbs (../palms.h). A farther palm's vertex shader (VS 7F9C4510A49E9322) gives the bark texture's place in
// interpolator 8, z and w.
layout(location = 8) in vec4 in_r;
vec2 palm_uv() { return in_r.zw; }
//@include xmas_palm_body.glsl
