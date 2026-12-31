#version 450
#extension GL_GOOGLE_include_directive : require
// AMD FidelityFX Super Resolution 1's RCAS, its sharpening, at one size (task T-0210, src/passes.h). AMD's ffx_a.h
// and ffx_fsr1.h (MIT, third_party/) do the work.
#define A_GPU 1
#define A_GLSL 1
#include "ffx_a.h"
#include "scaling_common.glsl"

#define FSR_RCAS_F 1
AF4 FsrRcasLoadF(ASU2 p) { return load_clamped(p); }
void FsrRcasInputF(inout AF1 r, inout AF1 g, inout AF1 b) {}
#include "ffx_fsr1.h"

void main()
{
    AU4 con;
    FsrRcasCon(con, param.x);
    AF1 r, g, b;
    FsrRcasF(r, g, b, output_pixel(), con);
    out_color = vec4(r, g, b, 1.0);
}
