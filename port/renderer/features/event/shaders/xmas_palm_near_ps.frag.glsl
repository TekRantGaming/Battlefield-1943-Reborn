#version 450
// SPDX-License-Identifier: MIT OR Apache-2.0
// A palm's draw drawn again with its bulbs (../palms.h). A near palm's vertex shader (VS 0964981094716FD4) gives the bark texture's place in
// interpolator 7, x and y.
layout(location = 7) in vec4 in_r;
vec2 palm_uv() { return in_r.xy; }
//@include xmas_palm_body.glsl
