#version 450
#extension GL_GOOGLE_include_directive : require
// AMD FidelityFX Super Resolution 1's EASU, the edge adaptive upscale, as one pass of at most 2x on an axis (task
// T-0210, src/passes.h). AMD's ffx_a.h and ffx_fsr1.h (MIT, third_party/) do the work.
#define A_GPU 1
#define A_GLSL 1
#include "ffx_a.h"
#include "scaling_common.glsl"

#define FSR_EASU_F 1
AF4 FsrEasuRF(AF2 p) { return textureGather(color_source, p, 0); }
AF4 FsrEasuGF(AF2 p) { return textureGather(color_source, p, 1); }
AF4 FsrEasuBF(AF2 p) { return textureGather(color_source, p, 2); }
#include "ffx_fsr1.h"

void main()
{
    AU4 con0, con1, con2, con3;
    vec2 texture_size = vec2(textureSize(color_source, 0));
    FsrEasuCon(con0, con1, con2, con3, size.x, size.y, texture_size.x, texture_size.y, size.z, size.w);
    AF3 c;
    FsrEasuF(c, output_pixel(), con0, con1, con2, con3);
    out_color = vec4(c, 1.0);
}
