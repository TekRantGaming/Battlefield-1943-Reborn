#version 450
#extension GL_GOOGLE_include_directive : require
// AMD FidelityFX CAS, the sharpening of the bilinear stretch; it scales too, up to 4x the pixels (task T-0210,
// src/passes.h). AMD's ffx_a.h and ffx_cas.h (MIT, third_party/) do the work.
#define A_GPU 1
#define A_GLSL 1
#include "ffx_a.h"
#include "scaling_common.glsl"

AF3 CasLoad(ASU2 p) { return load_clamped(p).rgb; }
void CasInput(inout AF1 r, inout AF1 g, inout AF1 b) {}
#include "ffx_cas.h"

void main()
{
    AU4 const0, const1;
    CasSetup(const0, const1, param.x, size.x, size.y, size.z, size.w);
    AF1 r, g, b;
    CasFilter(r, g, b, output_pixel(), const0, const1, size.xy == size.zw);
    out_color = vec4(r, g, b, 1.0);
}
