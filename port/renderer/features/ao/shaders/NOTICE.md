# Notices of the shaders in this folder

The `.glsl` files are NativeXRenderer's GLSL strings of `gtao_shaders.h` and `ssgi_shaders.h` (Reborn 0.4.8.12, 11530c90,
`bf/third_party/native-x-renderer/src`), one file per string, unchanged, so that they compile to the same SPIR-V
(`../test/shaders.py` checks it). Task T-0212 took them; the notices of their sources follow.

`ssgi_radiance_first.glsl` and `ssgi_denoise_first.glsl` are changed forms of `ssgi_radiance.glsl` and `ssgi_denoise.glsl`: a pass
reads all that it needs before it reckons, so that no read waits for another, and gives the same numbers. The gather's form of
that kind is `ssgi_gather.glsl` with the words that `../test/shaders.py` changes (DERIVED). So is the form of
`ssgi_composite_ps.glsl` that takes the picture as a texture and writes every pixel into another image. The same notices hold
for them.

The occlusion's `gtao_main_first.glsl` is a changed form of `gtao_main.glsl` (fewer steps for the same reckoning), `gtao_smooth_first.glsl`
and `gtao_smooth_row.glsl` are changed forms of `gtao_smooth.glsl`, and `gtao_stored.glsl` is the rule of `gtao_prepare.glsl` as a function.
`ssgi_denoise_shared.glsl` is a changed form of `ssgi_denoise.glsl`: 256 pixels share what they read.
The other passes have forms that `../test/shaders.py` makes (DERIVED). The same notices hold for them.

## NativeXRenderer

MIT. Copyright (c) 2026 Gustavo Garcia. The licence text is NativeXRenderer's LICENSE in Reborn's
`bf/third_party/native-x-renderer`.

## King Kong Recompiled

The shaders are NativeXRenderer's ports of King Kong Recompiled's `backend/shaders/gtao.hlsl` and
`backend/shaders/ssgi.hlsl`. Copyright (c) 2026 TekRantGaming and contributors, MIT (its
`thirdparty/king-kong-recompiled/LICENSE` in NativeXRenderer).

## XeGTAO

XeGTAO, version 1.30. Copyright (C) 2016 to 2021, Intel Corporation. SPDX-License-Identifier: MIT. Based on GTAO/GTSO,
Jimenez et al., "Practical Real-Time Strategies for Accurate Indirect Occlusion". Implementation: Filip Strugar and
Steve Mccalla. https://github.com/GameTechDev/XeGTAO. The sample's normal decoding and noise (vaGTAO.hlsl) are under
the same licence.

Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated
documentation files (the "Software"), to deal in the Software without restriction, including without limitation the
rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit
persons to whom the Software is furnished to do so, subject to the following conditions: The above copyright notice and
this permission notice shall be included in all copies or substantial portions of the Software. THE SOFTWARE IS
PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT
HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE,
ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

The gather of the GI follows Therrien, Levesque and Gilet, "Screen Space Indirect Lighting with Visibility Bitmask"
(2023), a published method; no code of theirs is used (NativeXRenderer's note).

THIRD_PARTY_NOTICES.md at the repository root has no row for NativeXRenderer yet (T-0209 found that too); it is not this
task's file. The report says so.
