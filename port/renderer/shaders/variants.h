// Shaders made from a finished translation, for the draws of three features of Reborn 0.4.8.12. Each is the same shader
// with a few instructions more, so it takes the pipeline layout and the constants of the shader it came from:
//
// - MakeMotionVertexShader: writes where each vertex was in the last frame and where it is now (object motion for the
//   upscalers and motion blur, NativeXRenderer's D48).
// - MakeSnowPixelShader: an explosion's particles as snow (the Christmas event, D419).
// - MakeTintPixelShader: a texture's colour taken toward another colour by a system constant (the grass as snow or dust
//   builds up, D533).
// - MakeWaterPixelShader: the light of an effect's draw changed in some places of its picture alone (the foam on the sea
//   under clouds). Ours, NativeXRenderer has none.
//
// Each returns an empty vector for a shader it cannot change. The draw then keeps the shader as it was.
//
// The rules, and the numbers of the snow, are NativeXRenderer's (spirv_patch.cpp and shaders.cpp of Reborn 0.4.8.12),
// MIT License, Copyright (c) 2026 Gustavo Garcia. The code here is ours. Its modules are word for word those of
// NativeXRenderer (test/compare_variants.cpp). Standard C++20 only.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace bf_shaders {

// The two vec4 outputs of a motion vertex shader. 24 and 25, not 30 and 31 as before 0.4.8.12: a vertex shader's outputs
// may have 128 components in all with its built ins, and location 31 took the sum past that (D908).
inline constexpr uint32_t kMotionPreviousLocation = 24, kMotionCurrentLocation = 25;
// MotionBinding::binding: the first binding that no other resource of the module's set has.
inline constexpr uint32_t kNextFreeBinding = UINT32_MAX;

struct MotionBinding {
  uint32_t set = 0;
  uint32_t binding = kNextFreeBinding;
};

// The vertex shader run twice, first with the last frame's float constants, then with this frame's. Its position is this
// frame's. The clip space position of the last frame goes to `previous_location`, this frame's to `current_location`.
// The last frame's constants are a second uniform block of the same layout, XeFloatConstantsPrevious, the variable
// xe_uniform_float_constants_previous, in the descriptor set of the float constants. `binding` asks for its binding, or
// for the next free one, and says afterwards where it is.
// Empty: SPIR-V before 1.4, a shader with no float constants, no position, those locations in use, or a pointer to a
// float constant used in another way than a load.
std::vector<uint32_t> MakeMotionVertexShader(const uint32_t* words, size_t word_count,
                                             uint32_t previous_location = kMotionPreviousLocation,
                                             uint32_t current_location = kMotionCurrentLocation,
                                             MotionBinding* binding = nullptr);

// Premultiplied particles as snow. With b the brightness of the colour written (its product with `weights`):
// cover = max(alpha, min(b * cover_gain, cover_most)), the colour a cold white * cover * mix(shade_least, 1,
// min((b / cover) ^ shade_power, 1)), and the alpha the cover. So a flame's light becomes a puff that covers, and a
// smoke a white shaded by its own light. The defaults are what the event draws with.
struct SnowLook {
  float weights[3] = {0.30f, 0.59f, 0.11f};
  float cover_gain = 0.6f, cover_most = 0.9f;
  float shade_power = 0.3f, shade_least = 0.45f;
};
// Empty: no color output at location 0.
std::vector<uint32_t> MakeSnowPixelShader(const uint32_t* words, size_t word_count, const SnowLook& look = {});

// Every whole sample of the textures of one fetch constant (the variables xe_texture<n>_...) taken toward the colour in
// the system constant soft_shadow[3]: rgb = mix(rgb, soft_shadow[3].rgb, soft_shadow[3].w). The alpha stays. The draw
// fills that constant.
// Empty: the shader samples no such texture.
std::vector<uint32_t> MakeTintPixelShader(const uint32_t* words, size_t word_count, uint32_t fetch_constant);

// The colour written (not its alpha) times the system constant soft_shadow[1].rgb where the pixel lies in one of three
// places of its picture, and as it was everywhere else. `input_location`: the input whose xy is the place in the picture. The
// draw fills soft_shadow[2] with two places and [3] with the third, twice: WaterPlace of each. The shader must not read those
// rows itself: one that samples no shadow map does not.
// Empty: no color output at location 0, or no such input.
std::vector<uint32_t> MakeWaterPixelShader(const uint32_t* words, size_t word_count, uint32_t input_location);

// A place in a picture, two numbers: for each axis where it begins in 2048ths of the picture, a whole number, and with it its
// size as a part of the picture, less than 1. Such places are at least 4 of the 2048 apart.
struct WaterPlace {
  float across = 0.0f, down = 0.0f;
};

}  // namespace bf_shaders
