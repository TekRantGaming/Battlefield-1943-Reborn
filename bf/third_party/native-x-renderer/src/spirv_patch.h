// NativeXRenderer - small fix-ups to SPIR-V modules before DiligentCore reflects them (internal, D18).
//
// DiligentCore refuses a module without OpSource and binds resources by name. The SDK's translator emits
// names but no OpSource; the SDK's precompiled utility shaders (texture loading) are stripped of both.

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace native_x_renderer::spirv {

// A resource to name: the variable decorated with this descriptor set and binding, or, with
// push_constants, the push constant block. The variable and its block type get the name (DiligentCore
// names buffers by their block type).
struct ResourceName {
  uint32_t set = 0, binding = 0;
  bool push_constants = false;
  std::string name;
};

// Returns the module with "OpSource Unknown 0" (if it has no OpSource) and OpName instructions for the
// resources listed, in the debug section.
std::vector<uint32_t> PrepareForDiligent(const uint32_t* words, size_t word_count,
                                         const std::vector<ResourceName>& names = {});

// The motion vertex shader of a translated guest vertex shader (D48): the same shader run twice, first
// with the last frame's float constants (a second uniform block, XeFloatConstantsPrevious, variable
// xe_uniform_float_constants_previous, in the float constants' descriptor set), then with this frame's.
// Its position output is this frame's; the two positions in clip space are also written to the vec4
// outputs at `previous_location` and `current_location`. Each load of a float constant becomes a select
// between the two blocks on a private flag, which the entry point sets around the two calls (the driver
// inlines them and folds the flag: each call reads one block).
// Returns an empty vector for a module this cannot patch: SPIR-V before 1.4 (a select with a scalar
// condition on vectors), no xe_uniform_float_constants, no position output, those locations in use, or a
// float constant pointer used other than by OpLoad.
std::vector<uint32_t> MakeMotionVertexShader(const uint32_t* words, size_t word_count, uint32_t previous_location,
                                             uint32_t current_location);

// D419 (the Christmas event's snowball explosions): the particles' pixel shader (premultiplied alpha) with its first
// colour output turned to snow: before each return of its entry point, with brightness b = dot(rgb, weights),
// cover = max(alpha, min(b x cover_gain, cover_most)) and colour = a cold white x cover x mix(shade_least, 1,
// min((b / cover) ^ shade_power, 1)): a flame's added light becomes a covering white puff, a smoke a shaded white of
// its own light and shade; the alpha written is the cover. Empty for a module this cannot patch (no colour output at location 0, no
// GLSL.std.450 import, no fragment entry point).
std::vector<uint32_t> MakeSnowPixelShader(const uint32_t* words, size_t word_count, const float weights[3],
                                          float cover_gain, float cover_most, float shade_power, float shade_least);

// D528 (the grass's tint swapped as snow or dust builds up): the pixel shader with every four-component sample of the
// textures of `fetch_constant` (the translator's variables xe_texture<n>_*) taken toward a neutral of its own
// brightness: rgb = mix(rgb, hue x dot(rgb, Rec. 709's luminance), amount), its alpha as it was, with (hue, amount)
// the system constants' soft_shadow[3] (reserved by D197; the draw path fills it per draw). Empty for a module this
// cannot patch (no such texture sampled, no system constants' soft_shadow, no GLSL.std.450 import).
std::vector<uint32_t> MakeTintPixelShader(const uint32_t* words, size_t word_count, uint32_t fetch_constant);

}  // namespace native_x_renderer::spirv
