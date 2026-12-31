// What a translated shader binds, read from its SPIR-V (task T-0041, item 3 of docs/renderer-draw.md "What is left").
//
// T-0043's prepared set holds each translation as the SDK's SpirvShaderTranslator made it, and nothing else. The
// pipeline layout and the descriptors of a draw need what the translator knew when it made the module: its stage,
// its constant buffers, its textures and samplers (the fetch constant, dimension and sign of each), the size of its
// float constants, and what it writes. All of it is in the module: the translator decorates each resource with its
// descriptor set and binding and names it (spirv_translator.cpp and spirv_translator_fetch.cpp of the SDK). The
// names are the ones NativeXRenderer binds by today (its pipelines.cpp, TextureName and SamplerName).
//
// The layout the translator writes (its DescriptorSet and ConstantBuffer enums):
//   set 0  binding 0: the guest memory, one storage buffer (one binding when the device binds 512 MiB as one)
//          binding 1: the EDRAM buffer, only with fragment shader interlock (NativeXRenderer has none)
//   set 1  bindings 0 to 4: uniform buffers: system, vertex float, pixel float, bool and loop, fetch constants
//          binding 5: last frame's vertex float constants, only in a shader made from a translation for the object
//          motion (shaders/variants.h MakeMotionVertexShader)
//   set 2  the vertex shader's textures (bindings 0 to T minus 1, sampled images), then its samplers
//   set 3  the same for the pixel shader
//
// Plain C++20 with the standard library. Nothing of ReXGlue, NativeXRenderer or DiligentCore.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace bf::render::draw {

// The translator's descriptor sets and constant buffers.
enum : uint32_t {
  kSetSharedMemory = 0,
  kSetConstants = 1,
  kSetTexturesVertex = 2,
  kSetTexturesPixel = 3,
  kSetCount = 4,
};
enum : uint32_t {
  kConstantsSystem = 0,
  kConstantsFloatVertex = 1,
  kConstantsFloatPixel = 2,
  kConstantsBoolLoop = 3,
  kConstantsFetch = 4,
  kConstantsCount = 5,
  kConstantsPrevious = 5,  // not the translator's: last frame's vertex floats (above)
  kConstantsBindings = 6,  // what the set's layout has, and the dynamic offsets a draw gives
};

// The SDK's xenos::FetchOpDimension as the translator binds it: 1D is bound as 2D.
enum class TextureDimension : uint8_t { k2D = 1, k3D = 2, kCube = 3 };

struct TextureBinding {
  uint32_t binding = 0;
  uint32_t fetch_constant = 0;
  TextureDimension dimension = TextureDimension::k2D;
  bool is_signed = false;
  bool operator==(const TextureBinding&) const = default;
};

// Filters as xenos::TextureFilter (0 point, 1 linear, 2 base map, 3 from the fetch constant) and the aniso filter as
// xenos::AnisoFilter (0 off, 1 to 5 for 1:1 to 16:1, 7 from the fetch constant).
struct SamplerBinding {
  uint32_t binding = 0;
  uint32_t fetch_constant = 0;
  uint8_t mag_filter = 0, min_filter = 0, mip_filter = 0, aniso_filter = 7;
  bool operator==(const SamplerBinding&) const = default;
};

enum class ShaderStage : uint8_t { kNone, kVertex, kPixel };

struct ShaderInfo {
  ShaderStage stage = ShaderStage::kNone;
  bool shared_memory = false;           // binds set 0 binding 0
  bool shared_memory_writable = false;  // without NonWritable: the shader exports to memory
  uint32_t memory_parts = 1;            // the buffers the guest memory is split into: 1, 2 or 4 (geometry.h, N07)
  uint32_t constants = 0;               // the bindings of set 1 it binds, bit i for binding i (kConstantsPrevious too)
  uint32_t float_constants = 0;         // vec4 entries of its float constant buffer (0: none)
  std::vector<TextureBinding> textures;  // in binding order: binding i is textures[i]
  std::vector<SamplerBinding> samplers;  // in binding order, after the textures
  uint32_t inputs = 0;    // locations of its inputs, bit i for location i (below 32)
  uint32_t outputs = 0;   // locations of its outputs: a pixel shader's color targets; a vertex shader's
                          // interpolators, then its point size or point coordinates
  bool writes_depth = false;     // a pixel shader that writes FragDepth
  uint32_t version = 0;          // the SPIR-V version word
  // What draw_textures.h finds its texture set by: the fetch constants of its textures and of its samplers, bit i for
  // constant i, and a number that shaders of a stage share when their textures and samplers are the same (0: it binds
  // none, or nobody numbered it; Pipelines does).
  uint32_t texture_mask = 0, sampler_mask = 0;
  uint32_t set_number = 0;
  uint32_t texture_set() const { return stage == ShaderStage::kVertex ? kSetTexturesVertex : kSetTexturesPixel; }
};

// Reads a translated module. False, with the reason, for a module that is not SPIR-V or that binds anything the
// translator does not (another set, a binding out of the translator's order, a name that does not say its fetch
// constant, a texture whose name and type disagree).
bool read_shader_info(const uint32_t* words, size_t count, ShaderInfo& out, std::string* error);

// The names the translator gives (and NativeXRenderer binds by).
std::string texture_name(const TextureBinding& binding);
std::string sampler_name(const SamplerBinding& binding);

}  // namespace bf::render::draw
