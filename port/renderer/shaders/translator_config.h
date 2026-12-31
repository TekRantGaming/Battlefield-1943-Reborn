// What the SPIR-V of a translation depends on besides the shader and its modification (task T-0043).
//
// NativeXRenderer's ShaderCache::Initialize and Worker set all of it: the translator's features (from the Vulkan
// device), its three switches, the render scale the shaders revert (it follows the screen, chosen at the start), and
// the fetch constant of the soft shadows. A set must be translated with exactly these, so the game writes them as
// text, and a set carries the text and its hash. The game uses a set only when its own text gives the same hash.
//
// Standard C++ only since the port of Reborn 0.4.8.12: the features are our own struct, with the SDK's names.
// CopyFeatures moves them to and from the SDK's (the setup tool that still runs the SDK's translator, and the tests).

#pragma once

#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <sstream>
#include <string>

#include "prepared_set.h"

namespace bf_shaders {

// SPIR-V versions as a module's header has them.
inline constexpr unsigned kSpirv10 = 0x00010000, kSpirv13 = 0x00010300, kSpirv14 = 0x00010400, kSpirv15 = 0x00010500;

// SpirvShaderTranslator::Features, field for field. The defaults are the SDK's for "no features".
struct TranslatorFeatures {
  unsigned spirv_version = kSpirv10;
  uint32_t max_storage_buffer_range = 128u * 1024 * 1024;
  bool full_draw_index_uint32 = false;
  bool vertex_pipeline_stores_and_atomics = false;
  bool fragment_stores_and_atomics = false;
  bool clip_distance = false;
  bool cull_distance = false;
  bool image_view_format_swizzle = false;
  bool signed_zero_inf_nan_preserve_float32 = false;
  bool denorm_flush_to_zero_float32 = false;
  bool rounding_mode_rte_float32 = false;
  bool fragment_shader_sample_interlock = false;
  bool demote_to_helper_invocation = false;
  bool sample_rate_shading = false;
};

template <typename From, typename To>
void CopyFeatures(const From& from, To& to) {
  to.spirv_version = from.spirv_version;
  to.max_storage_buffer_range = from.max_storage_buffer_range;
  to.full_draw_index_uint32 = from.full_draw_index_uint32;
  to.vertex_pipeline_stores_and_atomics = from.vertex_pipeline_stores_and_atomics;
  to.fragment_stores_and_atomics = from.fragment_stores_and_atomics;
  to.clip_distance = from.clip_distance;
  to.cull_distance = from.cull_distance;
  to.image_view_format_swizzle = from.image_view_format_swizzle;
  to.signed_zero_inf_nan_preserve_float32 = from.signed_zero_inf_nan_preserve_float32;
  to.denorm_flush_to_zero_float32 = from.denorm_flush_to_zero_float32;
  to.rounding_mode_rte_float32 = from.rounding_mode_rte_float32;
  to.fragment_shader_sample_interlock = from.fragment_shader_sample_interlock;
  to.demote_to_helper_invocation = from.demote_to_helper_invocation;
  to.sample_rate_shading = from.sample_rate_shading;
}

// How a shader says that 0 times anything is 0, as on the console (translate/alu.cpp).
enum class ZeroProducts : uint32_t {
  kTested = 0,     // a product is replaced by 0 when its smaller factor is 0, as the SDK's translator does it
  kNative = 1,     // the form that the drivers of AMD's cards know as their own multiply. Needs SPV_KHR_float_controls2
  kMinusZero = 2,  // for the tests alone: every zero whose sign kNative leaves to the driver is -0
  kMarked = 3,     // kTested, and a pixel shader names the tests that draws of small numbers do without (matched.h)
};

// The newest form of the text, and what the game writes. The SDK's translator makes no form above kSdkConfigFormat: a
// comparison with it is made in that one.
inline constexpr uint32_t kConfigFormat = 4, kSdkConfigFormat = 3;

struct TranslatorConfig {
  TranslatorFeatures features;
  bool native_2x_msaa_with_attachments = true;  // NativeXRenderer's arguments
  bool native_2x_msaa_no_attachments = true;
  bool edram_fragment_shader_interlock = false;
  float scale_x = 1.0f, scale_y = 1.0f;
  uint32_t soft_shadow_fetch_constant = UINT32_MAX;
  // Format 2 (task T-0245): what the translator of SDK 0.12 adds for NativeXRenderer 0.4.8.7. The text of an older
  // format stays as it was, so the sets made before keep their hash.
  // - nan_clip_largest: SetNanClipLargest, the size past which a vertex position counts as a NaN one (N16, K16:
  //   such vertices are clipped when the modification's nan_clip bit is set). SDK 0.12's default.
  // - quad_predication: whether the ground's pixel shaders are translated with SetQuadPredication (N18, D264).
  //   Which shaders: bf::render::draw::quad_predication (draw/src/ground_shaders.h).
  // Format 3 (Reborn 0.4.8.12): the translator tests a bad position by its bits and takes one of four zeros as bad
  // (D404), has param_gen_reduced (D802) with its system constant, and two switches that are on unless a test turns
  // them off:
  // - relative_index_clamp: SetRelativeIndexClamp (D405), an index into the float constants or the registers held
  //   inside its array.
  // - shared_memory_address_mask: SetSharedMemoryAddressMask (D410), a guest address held inside the 512 MB.
  // A set of format 2 was made by the translator of 0.4.8.7, so a game that asks for format 3 never takes one.
  // Format 4 (ours, 23 Dec 2026) is format 3 with the system constants in places that every Vulkan device reads: no
  // vector crosses a line of 16 bytes, and the arrays begin on one. In the SDK's places the device must have
  // scalarBlockLayout (NativeXRenderer's D401), and where it lacks it the driver may read what it likes. The renderer
  // fills these places (draw/src/constants.h), so it takes no set of another format.
  uint32_t format = 1;
  float nan_clip_largest = 1e20f;
  bool quad_predication = true;
  bool relative_index_clamp = true;
  bool shared_memory_address_mask = true;
  // Ours, 24 Dec 2026. In the text only when it is another than the SDK's, so the sets made before keep their hash.
  ZeroProducts zero_products = ZeroProducts::kTested;
  // Ours, 25 Dec 2026, in the text only when it is on: where the pixels around decide the level of a 2D texture, the card
  // takes the differences to them by itself (OpImageSampleImplicitLod). The SDK's shader works them out and hands them
  // over (Grad), which cards of NVIDIA take longer for (docs/r2d/temporal.md, "The card's own slopes").
  bool own_slopes = false;
  // Ours, 25 Dec 2026, in the text only when it is on: the same numbers in fewer steps. The gamma of a texture is the
  // greatest of four lines, and the texel offset of a 2D texture comes ready made in the first two words of its fetch
  // constant, which nothing else reads (SentTexture).
  bool short_ways = false;
  // Ours, 26 Dec 2026, in the text only when it is on: which tile of the burnt marks a square of the ground has is read
  // from the middle of the texel that the shader's own fraction means (translate/tile_index.h). The SDK's shader leaves
  // the texel to the card, whose rounding took the next square's tile along each edge: lines in the burnt ground.
  bool exact_tiles = false;
  // Ours, 28 Dec 2026, in the text only when it is on: the render scale is no number in the shaders but comes with the
  // system constants (texture_scale, param_gen_reduced_scale_inv). So the player changes it in play, and the text and
  // all that is stored under it are the same at every scale: scale_x and scale_y are 1.
  bool scale_sent = false;
};

// The console rounds a coordinate to 1/256 of a texel. This much more keeps a pixel's middle on the right side.
constexpr float kRoundingOffset = 1.5f / 1024.0f;

// The words of a texture's fetch constant as the shaders with short_ways take them: words 0 and 1 are kRoundingOffset
// by the width and by the height, and the third dimension's clamp, which word 0 had, is in word 5 from kSentClamp on,
// where the address of the smaller levels was.
constexpr uint32_t kSentClamp = 12;
inline void SentTexture(const uint32_t (&words)[6], uint32_t (&out)[6]) {
  const uint32_t size = words[2];
  out[0] = std::bit_cast<uint32_t>(kRoundingOffset / float((size & 0x1FFF) + 1));
  out[1] = std::bit_cast<uint32_t>(kRoundingOffset / float((size >> 13 & 0x1FFF) + 1));
  out[5] = (words[5] & ((1u << kSentClamp) - 1)) | (words[0] >> 17 & 3) << kSentClamp;
}

// What NativeXRenderer 0.4.8.12 asks the Vulkan device before it makes its configuration (ShaderCache::Initialize).
struct DeviceFacts {
  uint32_t api_version = 0;                 // VkPhysicalDeviceProperties::apiVersion
  uint32_t max_storage_buffer_range = 0;    // its limits.maxStorageBufferRange
  bool shader_clip_distance = false;        // the feature shaderClipDistance, and it is enabled
  bool float_preserve = false;              // shaderSignedZeroInfNanPreserveFloat32 of the float controls
  // Ours: whether each float operation can say what the driver may do with it (shaderFloatControls2, enabled), and
  // whether the card multiplies by the console's rule for 0 and its driver knows the form for it.
  bool float_controls_2 = false, multiplies_as_console = false;
  // Ours: whether the textures are read with the card's own slopes. No fact of a card yet: the renderer says yes for all.
  bool own_slopes = false;
  // Ours: whether the renderer sends the fetch constants as SentTexture makes them.
  bool short_ways = false;
  // Ours: whether the ground asks for its tiles to the texel. The renderer says yes for all.
  bool exact_tiles = false;
  // Ours: the size past which a corner's place is broken (nan_clip_largest). The renderer asks for far less than this.
  float largest_position = 1e20f;
  // Ours: whether the renderer sends the render scale with the constants. It does.
  bool scale_sent = false;
};

inline TranslatorConfig ConfigFor(const DeviceFacts& device, float scale_x, float scale_y,
                                  uint32_t soft_shadow_fetch_constant) {
  TranslatorConfig c;
  c.format = kConfigFormat;
  const uint32_t version = (device.api_version >> 22 << 10) | ((device.api_version >> 12) & 0x3FF);  // no patch
  c.features.spirv_version = version >= ((1u << 10) | 2) ? kSpirv15 : version >= ((1u << 10) | 1) ? kSpirv13 : kSpirv10;
  // One binding for the whole 512 MB where the device allows it, else the translator's 2 or 4.
  c.features.max_storage_buffer_range =
      device.max_storage_buffer_range >= 512u * 1024 * 1024 ? UINT32_MAX : device.max_storage_buffer_range;
  c.features.full_draw_index_uint32 = true;
  c.features.clip_distance = device.shader_clip_distance;
  c.features.signed_zero_inf_nan_preserve_float32 = c.features.spirv_version >= kSpirv15 && device.float_preserve;
  if (c.features.signed_zero_inf_nan_preserve_float32 && device.float_controls_2 && device.multiplies_as_console) {
    c.zero_products = ZeroProducts::kNative;
  }
  c.own_slopes = device.own_slopes;
  c.short_ways = device.short_ways;
  c.exact_tiles = device.exact_tiles;
  c.scale_sent = device.scale_sent;
  c.nan_clip_largest = device.largest_position;
  if (!c.scale_sent) c.scale_x = scale_x, c.scale_y = scale_y;
  c.soft_shadow_fetch_constant = soft_shadow_fetch_constant;
  return c;
}

inline uint32_t FloatBits(float value) {
  uint32_t bits;
  std::memcpy(&bits, &value, sizeof(bits));
  return bits;
}

inline float BitsFloat(uint32_t bits) {
  float value;
  std::memcpy(&value, &bits, sizeof(value));
  return value;
}

// One line per value, always in this order, so the same configuration always gives the same text and hash.
// Floats are written as their bits, so nothing is lost.
inline std::string ConfigText(const TranslatorConfig& c) {
  const auto& f = c.features;
  std::ostringstream out;
  out << "format=" << (c.format >= 4 ? 4 : c.format >= 3 ? 3 : c.format >= 2 ? 2 : 1) << "\n";
  out << "spirv_version=" << f.spirv_version << "\n";
  out << "max_storage_buffer_range=" << f.max_storage_buffer_range << "\n";
  out << "full_draw_index_uint32=" << int(f.full_draw_index_uint32) << "\n";
  out << "vertex_pipeline_stores_and_atomics=" << int(f.vertex_pipeline_stores_and_atomics) << "\n";
  out << "fragment_stores_and_atomics=" << int(f.fragment_stores_and_atomics) << "\n";
  out << "clip_distance=" << int(f.clip_distance) << "\n";
  out << "cull_distance=" << int(f.cull_distance) << "\n";
  out << "image_view_format_swizzle=" << int(f.image_view_format_swizzle) << "\n";
  out << "signed_zero_inf_nan_preserve_float32=" << int(f.signed_zero_inf_nan_preserve_float32) << "\n";
  out << "denorm_flush_to_zero_float32=" << int(f.denorm_flush_to_zero_float32) << "\n";
  out << "rounding_mode_rte_float32=" << int(f.rounding_mode_rte_float32) << "\n";
  out << "fragment_shader_sample_interlock=" << int(f.fragment_shader_sample_interlock) << "\n";
  out << "demote_to_helper_invocation=" << int(f.demote_to_helper_invocation) << "\n";
  out << "sample_rate_shading=" << int(f.sample_rate_shading) << "\n";
  out << "native_2x_msaa_with_attachments=" << int(c.native_2x_msaa_with_attachments) << "\n";
  out << "native_2x_msaa_no_attachments=" << int(c.native_2x_msaa_no_attachments) << "\n";
  out << "edram_fragment_shader_interlock=" << int(c.edram_fragment_shader_interlock) << "\n";
  out << "scale_x_bits=" << FloatBits(c.scale_x) << "\n";
  out << "scale_y_bits=" << FloatBits(c.scale_y) << "\n";
  out << "soft_shadow_fetch_constant=" << c.soft_shadow_fetch_constant << "\n";
  if (c.format >= 2) {
    out << "nan_clip_largest_bits=" << FloatBits(c.nan_clip_largest) << "\n";
    out << "quad_predication=" << int(c.quad_predication) << "\n";
  }
  if (c.format >= 3) {
    out << "relative_index_clamp=" << int(c.relative_index_clamp) << "\n";
    out << "shared_memory_address_mask=" << int(c.shared_memory_address_mask) << "\n";
  }
  if (c.zero_products != ZeroProducts::kTested) out << "zero_products=" << uint32_t(c.zero_products) << "\n";
  if (c.own_slopes) out << "own_slopes=1\n";
  if (c.short_ways) out << "short_ways=1\n";
  if (c.exact_tiles) out << "exact_tiles=1\n";
  if (c.scale_sent) out << "scale_sent=1\n";
  return out.str();
}

inline uint64_t ConfigHash(const std::string& text) { return Fnv1a64(text.data(), text.size()); }

// The text of ConfigText back into a configuration. False for an unknown or missing line. The text it gives back
// is the one it read only when the result is true and ConfigText of it equals it (the caller checks).
inline bool ParseConfig(const std::string& text, TranslatorConfig& c, std::string* error) {
  std::map<std::string, uint64_t> values;
  std::istringstream in(text);
  std::string line;
  while (std::getline(in, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.empty()) continue;
    size_t eq = line.find('=');
    if (eq == std::string::npos) {
      if (error) *error = "not a line of the configuration: " + line;
      return false;
    }
    values[line.substr(0, eq)] = std::strtoull(line.c_str() + eq + 1, nullptr, 10);
  }
  bool good = true;
  auto get = [&](const char* name) -> uint64_t {
    auto it = values.find(name);
    if (it == values.end()) {
      if (error && good) *error = std::string("missing in the configuration: ") + name;
      good = false;
      return 0;
    }
    return it->second;
  };
  auto& f = c.features;
  const uint64_t format = get("format");
  if ((format < 1 || format > kConfigFormat) && good) {
    if (error) *error = "another format of the configuration";
    return false;
  }
  c.format = uint32_t(format);
  f.spirv_version = unsigned(get("spirv_version"));
  f.max_storage_buffer_range = uint32_t(get("max_storage_buffer_range"));
  f.full_draw_index_uint32 = get("full_draw_index_uint32") != 0;
  f.vertex_pipeline_stores_and_atomics = get("vertex_pipeline_stores_and_atomics") != 0;
  f.fragment_stores_and_atomics = get("fragment_stores_and_atomics") != 0;
  f.clip_distance = get("clip_distance") != 0;
  f.cull_distance = get("cull_distance") != 0;
  f.image_view_format_swizzle = get("image_view_format_swizzle") != 0;
  f.signed_zero_inf_nan_preserve_float32 = get("signed_zero_inf_nan_preserve_float32") != 0;
  f.denorm_flush_to_zero_float32 = get("denorm_flush_to_zero_float32") != 0;
  f.rounding_mode_rte_float32 = get("rounding_mode_rte_float32") != 0;
  f.fragment_shader_sample_interlock = get("fragment_shader_sample_interlock") != 0;
  f.demote_to_helper_invocation = get("demote_to_helper_invocation") != 0;
  f.sample_rate_shading = get("sample_rate_shading") != 0;
  c.native_2x_msaa_with_attachments = get("native_2x_msaa_with_attachments") != 0;
  c.native_2x_msaa_no_attachments = get("native_2x_msaa_no_attachments") != 0;
  c.edram_fragment_shader_interlock = get("edram_fragment_shader_interlock") != 0;
  c.scale_x = BitsFloat(uint32_t(get("scale_x_bits")));
  c.scale_y = BitsFloat(uint32_t(get("scale_y_bits")));
  c.soft_shadow_fetch_constant = uint32_t(get("soft_shadow_fetch_constant"));
  if (c.format >= 2) {
    c.nan_clip_largest = BitsFloat(uint32_t(get("nan_clip_largest_bits")));
    c.quad_predication = get("quad_predication") != 0;
  }
  if (c.format >= 3) {
    c.relative_index_clamp = get("relative_index_clamp") != 0;
    c.shared_memory_address_mask = get("shared_memory_address_mask") != 0;
  }
  c.zero_products = ZeroProducts::kTested;
  if (values.count("zero_products")) {
    const uint64_t way = get("zero_products");
    if (way == 0 || way > uint64_t(ZeroProducts::kMarked)) {
      if (error && good) *error = "another form of the products than this program knows";
      return false;
    }
    c.zero_products = ZeroProducts(way);
  }
  c.own_slopes = false;
  if (values.count("own_slopes")) {
    if (get("own_slopes") != 1) {
      if (error && good) *error = "another way to read a texture than this program knows";
      return false;
    }
    c.own_slopes = true;
  }
  c.short_ways = false;
  if (values.count("short_ways")) {
    if (get("short_ways") != 1) {
      if (error && good) *error = "a shorter way than this program knows";
      return false;
    }
    c.short_ways = true;
  }
  c.exact_tiles = false;
  if (values.count("exact_tiles")) {
    if (get("exact_tiles") != 1) {
      if (error && good) *error = "another way to ask for a tile than this program knows";
      return false;
    }
    c.exact_tiles = true;
  }
  c.scale_sent = false;
  if (values.count("scale_sent")) {
    if (get("scale_sent") != 1) {
      if (error && good) *error = "another way to send the scale than this program knows";
      return false;
    }
    c.scale_sent = true;
  }
  return good;
}

// The settings of formats 2 and 3 on the SDK's translator, before one shader is translated. `quad`: the shader is a
// pixel shader that bf::render::draw::quad_predication names. Templates, so a tool on an older SDK still builds: SDK
// 0.10 has none of these calls, the SDK of Reborn 0.4.8.7 not those of format 3.
template <typename Translator>
void ApplyFormat2(Translator& translator, const TranslatorConfig& c, bool quad) {
  if (c.format < 2) return;
  translator.SetNanClipLargest(c.nan_clip_largest);
  translator.SetQuadPredication(c.quad_predication && quad);
}

// False when the configuration asks for what the SDK's translator does not have.
template <typename Translator>
[[nodiscard]] bool ApplyFormat3(Translator& translator, const TranslatorConfig& c) {
  if (c.format > kSdkConfigFormat) return false;
  if (c.format < 3) return true;
  if constexpr (requires { translator.SetRelativeIndexClamp(true), translator.SetSharedMemoryAddressMask(true); }) {
    translator.SetRelativeIndexClamp(c.relative_index_clamp);
    translator.SetSharedMemoryAddressMask(c.shared_memory_address_mask);
    return true;
  }
  return false;
}

}  // namespace bf_shaders
