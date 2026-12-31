// The vertex and texture fetches: see translation.h.
//
// The game's vertices are read from the guest's memory as words and taken apart here. A texture has two images on the
// host, one with signed and one with unsigned numbers, and a stacked one has a 3D image and a 2D array. Which holds
// what is wanted, and in which order its components are, is in the system constants and the fetch constant.

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>

#include "translation.h"

namespace bf_shaders::translate {

namespace {

// Bits of a texture's size in the third word of its fetch constant.
constexpr uint32_t kSize1D = 24, kSize2D = 13, kLayers2D = 6, kSize3D = 11, kDepth3D = 10;
constexpr uint32_t kDataIs3D = 2;  // of the fetch constant's dimension
// What a component of a texture holds.
constexpr uint32_t kSignSigned = 1, kSignBiased = 2, kSignGamma = 3;
constexpr uint32_t kAnisoOff = 0, kAnisoMost = 5;
constexpr uint32_t kSetVertexTextures = 2, kSetPixelTextures = 3;

}  // namespace

// A word of a fetch constant, by its number in all of them.
Id Translation::fetch_constant_word(uint32_t word) {
  return load_member(fetch_constants_,
                     {int_0_, b_.constant_int(int32_t(word >> 2)), b_.constant_int(int32_t(word & 3))});
}

void Translation::vertex_fetch(const VertexFetchInstruction& i) {
  set_instruction_predicate(i.predicated, i.condition);
  const uint32_t used = i.result.used_result_components();
  const uint32_t needed_words = VertexFormatWords(i.format, used);
  if (!needed_words && i.mini) return store_result(i.result, 0);
  reopen();

  // The element's address in words. A full fetch leaves it for the mini fetches after it.
  const uint32_t constant = i.fetch_constant * 2;
  Id address;
  if (i.mini) {
    address = b_.load(vertex_fetch_address_);
  } else {
    const Id word = fetch_constant_word(constant);
    address = b_.op(OpShiftRightLogical, uint_[1], {word, b_.constant_uint(2)});
    address = b_.op(OpBitcast, int_[1], {address});
    if (i.stride) {
      Id index = components(load_operand(i.index), i.index, 0b0001);
      if (i.index_rounded) index = b_.exact(OpFAdd, float_[1], {index, b_.constant_float(0.5f)});
      index = b_.op(OpConvertFToS, int_[1], {b_.glsl(kFloor, float_[1], {index})});
      if (i.stride > 1) index = b_.op(OpIMul, int_[1], {index, b_.constant_int(int32_t(i.stride))});
      address = b_.op(OpIAdd, int_[1], {address, index});
    }
    b_.store(address, vertex_fetch_address_);
  }
  if (!needed_words) return store_result(i.result, 0);

  Id word[4];
  uint32_t word_count = 0, place[4] = {};
  for (uint32_t k = 0; k < 4; ++k) {
    if (!(needed_words >> k & 1)) continue;
    const int32_t offset = i.offset + int32_t(k);
    const Id word_address =
        offset ? b_.op(OpIAdd, int_[1], {address, b_.constant_int(offset)}) : address;
    place[k] = word_count;
    word[word_count++] = load_shared_memory(word_address);
  }
  Id words = word_count > 1 ? b_.op(OpCompositeConstruct, uint_[word_count], std::span(word, word_count)) : word[0];
  const Id swap = fetch_constant_word(constant + 1);
  words = endian_swap(words, b_.op(OpBitwiseAnd, uint_[1], {swap, b_.constant_uint(0b11)}));

  const uint32_t of_format = used & ((1u << VertexFormatComponents(i.format)) - 1);
  Id result = vertex_components(i, words, word_count, place, of_format);
  const Id type = b_.type_of(result);
  if (i.exp_adjust) {
    const Op by_scalar = b_.components(result) > 1 ? OpVectorTimesScalar : OpFMul;
    result = b_.exact(by_scalar, type, {result, b_.constant_float(std::ldexp(1.0f, i.exp_adjust))});
  }
  // The components the format does not have are 0.
  if (const uint32_t missing = used & ~of_format) {
    result = b_.op(OpCompositeConstruct, float_[std::popcount(used)], {result, zero_[std::popcount(missing)]});
  }
  store_result(i.result, result);
}

// The used components of a vertex element, as floats. `place[w]` is where word w is in `words`.
Id Translation::vertex_components(const VertexFetchInstruction& i, Id words, uint32_t word_count,
                                  const uint32_t (&place)[4], uint32_t used) {
  const uint32_t count = uint32_t(std::popcount(used));
  const Id type = float_[count];
  const Op by_scalar = count > 1 ? OpVectorTimesScalar : OpFMul;
  uint8_t width[4] = {}, offset[4] = {}, in_word[4] = {};
  auto packed = [&](std::initializer_list<int> widths) {
    uint32_t c = 0, at = 0, w = 0;
    for (const int bits : widths) {
      if (at == 32) ++w, at = 0;
      width[c] = uint8_t(bits);
      offset[c] = uint8_t(at);
      in_word[c++] = uint8_t(w);
      at += uint32_t(bits);
    }
  };
  switch (i.format) {
    case VertexFormat::k_8_8_8_8: packed({8, 8, 8, 8}); break;
    case VertexFormat::k_2_10_10_10: packed({10, 10, 10, 2}); break;
    case VertexFormat::k_10_11_11: packed({11, 11, 10}); break;
    case VertexFormat::k_11_11_10: packed({10, 11, 11}); break;
    case VertexFormat::k_16_16: packed({16, 16}); break;
    case VertexFormat::k_16_16_16_16: packed({16, 16, 16, 16}); break;

    case VertexFormat::k_16_16_FLOAT:
    case VertexFormat::k_16_16_16_16_FLOAT: {
      Id half[2] = {};
      for (uint32_t w = 0; w < 2; ++w) {
        const uint32_t needed = used >> (w * 2) & 0b11;
        if (!needed) continue;
        const Id word = word_count > 1 ? b_.extract(words, uint_[1], place[w]) : words;
        half[w] = b_.glsl(kUnpackHalf2x16, float_[2], {word});
        if (needed != 0b11) half[w] = b_.extract(half[w], float_[1], needed & 1 ? 0 : 1);
      }
      if (!half[0] || !half[1]) return half[0] ? half[0] : half[1];
      return b_.op(OpCompositeConstruct, type, {half[0], half[1]});
    }

    case VertexFormat::k_32:
    case VertexFormat::k_32_32:
    case VertexFormat::k_32_32_32_32: {
      if (!i.is_signed) {
        const Id result = b_.op(OpConvertUToF, type, {words});
        if (i.is_integer) return result;
        return b_.exact(by_scalar, type, {result, b_.constant_float(1.0f / 4294967295.0f)});
      }
      Id result = b_.op(OpConvertSToF, type, {b_.op(OpBitcast, int_[count], {words})});
      if (i.is_integer) return result;
      const float scale = i.signed_zero_repeats ? 1.0f / 2147483647.5f : 1.0f / 2147483647.0f;
      result = b_.exact(by_scalar, type, {result, b_.constant_float(scale)});
      if (i.signed_zero_repeats) result = b_.exact(OpFAdd, type, {result, smear(0.5f / 2147483647.5f, type)});
      return result;
    }

    case VertexFormat::k_32_FLOAT:
    case VertexFormat::k_32_32_FLOAT:
    case VertexFormat::k_32_32_32_FLOAT:
    case VertexFormat::k_32_32_32_32_FLOAT: return b_.op(OpBitcast, type, {words});
  }

  // Several components in a word.
  const Id* integers = i.is_signed ? int_ : uint_;
  if (i.is_signed) words = b_.op(OpBitcast, int_[word_count], {words});
  Id component[4];
  float scale[4];
  uint32_t n = 0, open_word = kNone;
  Id word = words;
  for (uint32_t c = 0; c < 4; ++c) {
    if (!(used >> c & 1)) continue;
    if (word_count > 1 && open_word != in_word[c]) {
      open_word = in_word[c];
      word = b_.extract(words, integers[1], place[open_word]);
    }
    const Id bits = b_.constant_int(width[c]), at = b_.constant_int(offset[c]);
    component[n] = b_.op(i.is_signed ? OpBitFieldSExtract : OpBitFieldUExtract, integers[1], {word, at, bits});
    float most = float((1u << (i.is_signed ? width[c] - 1 : width[c])) - 1);
    if (i.is_signed && i.signed_zero_repeats) most += 0.5f;
    scale[n++] = 1.0f / most;
  }
  Id result = n > 1 ? b_.op(OpCompositeConstruct, integers[n], std::span(component, n)) : component[0];
  result = b_.op(i.is_signed ? OpConvertSToF : OpConvertUToF, type, {result});
  if (i.is_integer) return result;
  auto constants = [&](float factor) {
    Id members[4];
    for (uint32_t k = 0; k < n; ++k) members[k] = b_.constant_float(factor * scale[k]);
    return n > 1 ? b_.constant_composite(type, std::span(members, n)) : members[0];
  };
  result = b_.exact(OpFMul, type, {result, constants(1.0f)});
  if (!i.is_signed) return result;
  // The lowest number is one below minus the highest: it is minus one too, or 0 lies between two numbers.
  if (!i.signed_zero_repeats) return b_.glsl(kFMax, type, {result, smear(-1.0f, type)});
  return b_.exact(OpFAdd, type, {result, constants(0.5f)});
}

// Textures and samplers, each once for every way they are used.

uint32_t Translation::texture_binding(uint32_t fetch_constant, Dimension dimension, bool is_signed) {
  if (dimension == Dimension::k1D) dimension = Dimension::k2D;
  for (uint32_t i = 0; i < textures_.size(); ++i) {
    const TextureBinding& t = textures_[i];
    if (t.fetch_constant == fetch_constant && t.dimension == dimension && t.is_signed == is_signed) return i;
  }
  const bool is_3d = dimension == Dimension::k3DOrStacked, is_cube = dimension == Dimension::kCube;
  char name[32];
  std::snprintf(name, sizeof(name), "xe_texture%u_%s_%c", fetch_constant, is_3d ? "3d" : is_cube ? "cube" : "2d",
                is_signed ? 's' : 'u');
  const Id image = b_.type_image(float_[1], is_3d ? kDim3D : is_cube ? kDimCube : kDim2D, !is_3d && !is_cube);
  const Id id = b_.variable(kUniformConstant, image, name);
  b_.decorate(id, kDescriptorSet, {vertex_ ? kSetVertexTextures : kSetPixelTextures});
  b_.decorate(id, kBinding, {uint32_t(textures_.size())});
  if (spirv_14_) interface_.push_back(id);
  textures_.push_back({fetch_constant, dimension, is_signed, id});
  return uint32_t(textures_.size() - 1);
}

uint32_t Translation::sampler_binding(uint32_t fetch_constant, Filter mag, Filter min, Filter mip, uint32_t aniso) {
  if (aniso != kAnisoFromConstant) aniso = std::min(aniso, kAnisoMost);
  for (uint32_t i = 0; i < samplers_.size(); ++i) {
    const SamplerBinding& s = samplers_[i];
    if (s.fetch_constant == fetch_constant && s.mag == mag && s.min == min && s.mip == mip && s.aniso == aniso) {
      return i;
    }
  }
  constexpr char kFilterNames[] = "plbf";  // point, linear, the base map only, from the fetch constant
  char name[48];
  const int length = std::snprintf(name, sizeof(name), "xe_sampler%u_%c%c%c", fetch_constant,
                                   kFilterNames[uint32_t(mag)], kFilterNames[uint32_t(min)], kFilterNames[uint32_t(mip)]);
  if (aniso != kAnisoFromConstant) {
    std::snprintf(name + length, sizeof(name) - size_t(length), "_a%u", aniso == kAnisoOff ? 0 : 1u << (aniso - 1));
  }
  const Id id = b_.variable(kUniformConstant, b_.type_sampler(), name);
  b_.decorate(id, kDescriptorSet, {vertex_ ? kSetVertexTextures : kSetPixelTextures});
  if (spirv_14_) interface_.push_back(id);
  samplers_.push_back({fetch_constant, mag, min, mip, aniso, id});
  return uint32_t(samplers_.size() - 1);
}

Id Translation::sampled_image(Id image, Id sampler) {
  return b_.op(OpSampledImage, b_.type_sampled_image(b_.type_of(image)), {image, sampler});
}

void Translation::texture_fetch(const TextureFetchInstruction& i, bool exact) {
  set_instruction_predicate(i.predicated, i.condition);
  reopen();
  // The four samples of the shadow map may come by several fetches into one register. Another value loses them.
  uint32_t shadow_components = 0;
  if (soft_shadow_register_ != kNone) {
    if (i.result.index == soft_shadow_register_) shadow_components = soft_shadow_components_;
    if (i.result.target == Target::kRegister && i.result.used_write_mask() &&
        (i.result.address != Address::kAbsolute || i.result.index == soft_shadow_register_)) {
      soft_shadow_register_ = kNone;
    }
  }

  auto set = [&](uint32_t mask, Id variable) {
    b_.store(components(load_operand(i.coordinates), i.coordinates, mask), variable);
  };
  switch (i.op) {
    case Fetch::kSetLod: return set(0b0001, fetch_lod_);
    case Fetch::kSetGradientsHorizontal: return set(0b0111, fetch_gradients_h_);
    case Fetch::kSetGradientsVertical: return set(0b0111, fetch_gradients_v_);
    default: break;
  }

  const uint32_t used = i.result.used_result_components();
  const uint32_t count = uint32_t(std::popcount(used));
  uint32_t wanted = i.non_zero_components();
  if (i.op == Fetch::kGetBorderColorFraction) wanted = 0;  // neither the SDK nor this makes it; the game has none
  if (i.op == Fetch::kGetWeights) wanted &= 0b0111;        // nor the weight between two mips
  const bool computes_lod = i.use_computed_lod && (!vertex_ || i.use_register_gradients);
  if (i.op == Fetch::kGetComputedLod && (!computes_lod || i.use_register_gradients)) wanted = 0;
  if (!wanted) {
    if (used) store_result(i.result, zero_[count]);
    return;
  }

  Id result[4] = {zero_[1], zero_[1], zero_[1], zero_[1]};
  if (i.op == Fetch::kGetGradients) {
    const Id storage = load_operand(i.coordinates);
    const uint32_t mask = (wanted & 0b0011 ? 1 : 0) | (wanted & 0b1100 ? 2 : 0);
    const Id value = components(storage, i.coordinates, mask);
    const Id of[2] = {mask == 3 ? b_.extract(value, float_[1], 0) : value,
                      mask == 3 ? b_.extract(value, float_[1], 1) : value};
    b_.capability(kCapabilityDerivativeControl);
    for (uint32_t c = 0; c < 4; ++c) {
      if (wanted >> c & 1) result[c] = b_.op(c & 1 ? OpDPdyCoarse : OpDPdxCoarse, float_[1], {of[c >> 1]});
    }
  } else {
    fetch_texture(i, wanted, computes_lod, shadow_components, exact, result);
  }

  Id stored[4];
  uint32_t n = 0;
  for (uint32_t c = 0; c < 4; ++c) {
    if (used >> c & 1) stored[n++] = result[c];
  }
  store_result(i.result, n > 1 ? b_.op(OpCompositeConstruct, float_[n], std::span(stored, n)) : stored[0]);
}

void Translation::fetch_texture(const TextureFetchInstruction& i, uint32_t wanted, bool computes_lod,
                                uint32_t shadow_components, bool exact, Id (&result)[4]) {
  const uint32_t constant = i.fetch_constant * 6;
  const bool is_3d = i.dimension == Dimension::k3DOrStacked, is_cube = i.dimension == Dimension::kCube;
  const bool weights = i.op == Fetch::kGetWeights, samples = i.op == Fetch::kTextureFetch;
  exact = exact && samples && i.dimension == Dimension::k2D && !i.unnormalized;

  TextureImages images = {};
  uint32_t sampler_index = kNone, image_index = kNone;
  if (!weights) {
    sampler_index =
        sampler_binding(i.fetch_constant, i.mag, i.min, i.op == Fetch::kGetComputedLod ? Filter::kLinear : i.mip,
                        computes_lod ? i.aniso : kAnisoOff);
    // Of a 3D one: a stack of layers as a 2D array, and the volume.
    const Dimension flat = is_3d ? Dimension::k2D : i.dimension;
    image_index = texture_binding(i.fetch_constant, flat, false);
    const uint32_t flat_signed = texture_binding(i.fetch_constant, flat, true);
    uint32_t volume_unsigned = kNone, volume_signed = kNone;
    if (is_3d) {
      volume_unsigned = texture_binding(i.fetch_constant, i.dimension, false);
      volume_signed = texture_binding(i.fetch_constant, i.dimension, true);
    }
    images.sampler = b_.load(samplers_[sampler_index].variable);
    images.flat[0] = b_.load(textures_[image_index].variable);
    images.flat[1] = b_.load(textures_[flat_signed].variable);
    if (is_3d) {
      images.volume[0] = b_.load(textures_[volume_unsigned].variable);
      images.volume[1] = b_.load(textures_[volume_signed].variable);
    }
  }

  // What is added to the coordinates, in texels.
  float offset[3] = {};
  if (i.op != Fetch::kGetComputedLod && !exact) {
    const float half = weights ? 0.5f : 0.0f;
    offset[0] = i.offset_x + kRoundingOffset - half;
    if (i.dimension != Dimension::k1D) offset[1] = i.offset_y + kRoundingOffset - half;
    if (is_3d) offset[2] = i.offset_z + kRoundingOffset - half;
    if (is_cube && !weights) offset[2] = i.offset_z;
  }

  // Whether the offsets come ready made, in parts of the texture.
  const bool sent = config_.short_ways && !weights && i.op != Fetch::kGetComputedLod && !i.unnormalized &&
                    i.dimension != Dimension::k1D && !is_3d;

  // The sizes that takes.
  uint32_t sizes = 0;
  bool asks_is_3d = false;
  if (weights) {
    if (!i.unnormalized) sizes = wanted & (i.dimension == Dimension::k1D ? 0b0001 : is_3d ? 0b0111 : 0b0011);
  } else {
    for (uint32_t c = 0; c < 3; ++c) {
      if (offset[c] != 0.0f && !sent) sizes |= 1u << c;
    }
    if (i.unnormalized) sizes |= i.dimension == Dimension::k1D ? 0b0001 : is_3d ? 0b0111 : 0b0011;
    if (exact) sizes |= 0b0011;
    if (is_3d) sizes |= 0b0100;
    if (is_cube) sizes &= 0b0011;
    asks_is_3d = is_3d;
  }
  Id data_is_3d = 0;
  if (asks_is_3d || (is_3d && sizes)) {
    const Id word_5 = fetch_constant_word(constant + 5);
    const Id uint_2 = b_.constant_uint(2);
    const Id dimension = b_.op(OpBitFieldUExtract, uint_[1], {word_5, b_.constant_uint(9), uint_2});
    data_is_3d = b_.op(OpIEqual, bool_[1], {dimension, b_.constant_uint(kDataIs3D)});
  }
  Id size[3] = {};
  if (sizes) texture_size(i, sizes, data_is_3d, size);

  const uint32_t needed = weights ? wanted : i.dimension == Dimension::k1D ? 0b0001 : is_3d || is_cube ? 0b0111 : 0b0011;
  Id coordinates[3] = {zero_[1], zero_[1], zero_[1]};
  {
    const Id value = components(load_operand(i.coordinates), i.coordinates, needed);
    const bool several = std::popcount(needed) > 1;
    for (uint32_t c = 0, n = 0; c < 3; ++c) {
      if (needed >> c & 1) coordinates[c] = several ? b_.extract(value, float_[1], n++) : value;
    }
  }
  if (i.dimension == Dimension::k2D && samples) {
    // The layer of an array: the third coordinate, from 0 to 1 over all of them.
    Operand third = i.coordinates;
    third.count = 3;
    const Id z = components(load_operand(third), third, 0b0100);
    const Id word_2 = fetch_constant_word(constant + 2);
    const Id layers = texture_layers(word_2);
    const Id layer = b_.exact(OpFMul, float_[1], {z, b_.op(OpConvertUToF, float_[1], {layers})});
    coordinates[2] = b_.glsl(kFloor, float_[1], {layer});
    // One of the four samples a shader takes of the sun's shadow map around a pixel. The filter that is put in
    // their place needs the place between them.
    if (soft_shadow_coordinates_ && i.fetch_constant == config_.soft_shadow_fetch_constant && !i.unnormalized &&
        i.mag == Filter::kPoint && i.min == Filter::kPoint && (i.offset_x || i.offset_y) &&
        i.result.target == Target::kRegister && i.result.address == Address::kAbsolute) {
      b_.store(b_.op(OpCompositeConstruct, float_[3], coordinates), soft_shadow_coordinates_);
      soft_shadow_register_ = i.result.index;
      soft_shadow_components_ = shadow_components | i.result.used_write_mask();
      soft_shadow_sampler_ = sampler_index;
      soft_shadow_texture_ = image_index;
    }
  }

  // A texture the game drew has the render scale: its texels are smaller, so the offsets are too.
  Id scaled = 0, scale[2] = {}, scale_inverse[2] = {};
  if (config_.scale_sent) {
    if (weights || offset[0] != 0.0f || offset[1] != 0.0f) {
      scaled = test_bits(system(kSystemTexturesResolutionScaled), 1u << i.fetch_constant);
      const Id sent_scale = system(weights ? kSystemTextureScale : kSystemParamGenReducedScaleInv);
      for (uint32_t c = 0; c < 2; ++c)
        (weights ? scale : scale_inverse)[c] = b_.extract(sent_scale, float_[1], weights ? c : 2 + c);
    }
  } else if (scale_[0] > 1.0f || scale_[1] > 1.0f) {
    scaled = test_bits(system(kSystemTexturesResolutionScaled), 1u << i.fetch_constant);
    for (uint32_t c = 0; c < 2; ++c) {
      if (!(scale_[c] > 1.0f)) continue;
      scale[c] = b_.constant_float(scale_[c]);
      scale_inverse[c] = b_.constant_float(1.0f / scale_[c]);
    }
  }

  if (weights) {
    // How far the coordinates are between two texels.
    for (uint32_t c = 0; c < 2; ++c) {
      if (!scale[c] || !(wanted >> c & 1)) continue;
      auto larger = [&](Id value) {
        return b_.select(float_[1], scaled, b_.exact(OpFMul, float_[1], {value, scale[c]}), value);
      };
      if (i.unnormalized) coordinates[c] = larger(coordinates[c]);
      if (sizes >> c & 1) size[c] = larger(size[c]);
    }
    for (uint32_t c = 0; c < 3; ++c) {
      if (!(needed >> c & 1)) continue;
      Id place = coordinates[c];
      if (!i.unnormalized) place = b_.exact(OpFMul, float_[1], {place, size[c]});
      if (offset[c] != 0.0f) place = b_.exact(OpFAdd, float_[1], {place, b_.constant_float(offset[c])});
      result[c] = b_.glsl(kFract, float_[1], {place});
    }
    return;
  }

  for (uint32_t c = 0; c < (i.dimension == Dimension::k1D ? 1 : 2); ++c) {
    Id added = offset[c] != 0.0f ? b_.constant_float(offset[c]) : 0;
    if (added && sent) {
      added = b_.op(OpBitcast, float_[1], {fetch_constant_word(constant + c)});
      if (offset[c] != kRoundingOffset) {
        added = b_.exact(OpFMul, float_[1], {added, b_.constant_float(offset[c] / kRoundingOffset)});
      }
    }
    if (added && scale_inverse[c]) {
      const Id smaller = b_.exact(OpFMul, float_[1], {added, scale_inverse[c]});
      added = b_.select(float_[1], scaled, smaller, added);
    }
    if (i.unnormalized) {
      if (added) coordinates[c] = b_.exact(OpFAdd, float_[1], {coordinates[c], added});
      coordinates[c] = b_.exact(OpFDiv, float_[1], {coordinates[c], size[c]});
    } else if (added) {
      if (!sent) added = b_.exact(OpFDiv, float_[1], {added, size[c]});
      coordinates[c] = b_.exact(OpFAdd, float_[1], {coordinates[c], added});
    } else if (exact) {
      // The middle of the texel, found by the same multiplication as the fraction the shader takes of it.
      const Id texel = b_.glsl(kFloor, float_[1], {b_.exact(OpFMul, float_[1], {coordinates[c], size[c]})});
      const Id middle = b_.exact(OpFAdd, float_[1], {texel, b_.constant_float(0.5f)});
      coordinates[c] = b_.exact(OpFDiv, float_[1], {middle, size[c]});
    }
  }
  if (is_3d) coordinates[2] = volume_coordinate(i, coordinates[2], offset[2], size[2], data_is_3d);
  if (is_cube) cube_direction(offset[2], coordinates);

  const Id signs = system(kSystemTextureSwizzledSigns, i.fetch_constant >> 4, i.fetch_constant >> 2 & 3);
  const uint32_t signs_at = 8 * (i.fetch_constant & 3);
  // The middle of a texel says nothing of how the coordinates change, and such a table has one level.
  if (samples) return sample_texture(i, wanted, computes_lod && !exact, images, coordinates, size, data_is_3d, signs, signs_at, result);

  // The level of detail the texture would be sampled with.
  const Id all_signed = b_.constant_uint(kSignSigned * 0b01010101), uint_8 = b_.constant_uint(8);
  const Id sign_bits = b_.op(OpBitFieldUExtract, uint_[1], {signs, b_.constant_uint(signs_at), uint_8});
  const Id is_signed = b_.op(OpIEqual, bool_[1], {sign_bits, all_signed});
  auto query = [&](const Id (&image)[2], uint32_t n) {
    const Id place = b_.op(OpCompositeConstruct, float_[n], std::span(coordinates, n));
    auto lod = [&](Id from) {
      const Id both = b_.op(OpImageQueryLod, float_[2], {sampled_image(from, images.sampler), place});
      b_.capability(kCapabilityImageQuery);
      return b_.extract(both, float_[1], 1);
    };
    If use_signed(b_, is_signed, kSelectionDontFlatten);
    const Id lod_signed = lod(image[1]);
    use_signed.begin_else();
    const Id lod_unsigned = lod(image[0]);
    use_signed.end();
    return use_signed.phi(lod_signed, lod_unsigned);
  };
  if (!is_3d) {
    result[0] = query(images.flat, is_cube ? 3 : 2);
    return;
  }
  If volume(b_, data_is_3d, kSelectionDontFlatten);
  const Id lod_volume = query(images.volume, 3);
  volume.begin_else();
  const Id lod_flat = query(images.flat, 2);
  volume.end();
  result[0] = volume.phi(lod_volume, lod_flat);
}

// The layers of a 2D array, from the third word of its fetch constant.
Id Translation::texture_layers(Id word_2) {
  const Id uint_1 = b_.constant_uint(1), bits = b_.constant_uint(kLayers2D);
  const Id last = b_.op(OpBitFieldUExtract, uint_[1], {word_2, b_.constant_uint(kSize2D * 2), bits});
  return b_.op(OpIAdd, uint_[1], {last, uint_1});
}

// The sizes named by the bits of `needed`, in texels, as floats.
void Translation::texture_size(const TextureFetchInstruction& i, uint32_t needed, Id data_is_3d, Id (&size)[3]) {
  const Id word_2 = fetch_constant_word(i.fetch_constant * 6 + 2);
  auto field = [&](uint32_t at, uint32_t bits) {
    const Id bits_id = b_.constant_uint(bits);
    return b_.op(OpBitFieldUExtract, uint_[1], {word_2, b_.constant_uint(at), bits_id});
  };
  for (uint32_t c = 0; c < 3; ++c) {
    if (!(needed >> c & 1)) continue;
    if (i.dimension == Dimension::k1D) {
      size[c] = field(0, kSize1D);
    } else if (i.dimension != Dimension::k3DOrStacked) {
      size[c] = field(kSize2D * c, kSize2D);
    } else {
      const Id volume = field(kSize3D * c, c == 2 ? kDepth3D : kSize3D);
      const Id flat = field(kSize2D * c, c == 2 ? kLayers2D : kSize2D);
      size[c] = b_.select(uint_[1], data_is_3d, volume, flat);
    }
  }
  for (uint32_t c = 0; c < 3; ++c) {
    if (!(needed >> c & 1)) continue;
    size[c] = b_.op(OpIAdd, uint_[1], {size[c], b_.constant_uint(1)});
    size[c] = b_.op(OpConvertUToF, float_[1], {size[c]});
  }
}

// The third coordinate of a volume, from 0 to 1, or of a stack of layers, in layers.
Id Translation::volume_coordinate(const TextureFetchInstruction& i, Id z, float offset, Id size, Id data_is_3d) {
  const Id added = offset != 0.0f ? b_.constant_float(offset) : 0;
  if (i.unnormalized) {
    if (added) z = b_.exact(OpFAdd, float_[1], {z, added});
    If volume(b_, data_is_3d, kSelectionDontFlatten);
    const Id normalized = b_.exact(OpFDiv, float_[1], {z, size});
    volume.end();
    return volume.phi(normalized, z);
  }
  Block& head = b_.block();
  Block& merge = b_.new_block();
  Block* volume = added ? &b_.new_block() : nullptr;
  Block& stack = b_.new_block();
  b_.selection_merge(merge, kSelectionDontFlatten);
  b_.branch_if(data_is_3d, volume ? *volume : merge, stack);
  Id in_volume = z;
  if (volume) {
    b_.go_to(*volume);
    in_volume = b_.exact(OpFAdd, float_[1], {z, b_.exact(OpFDiv, float_[1], {added, size})});
    b_.branch(merge);
  }
  b_.go_to(stack);
  Id in_stack = b_.exact(OpFMul, float_[1], {z, size});
  if (added) in_stack = b_.exact(OpFAdd, float_[1], {in_stack, added});
  b_.branch(merge);
  b_.go_to(merge);
  return b_.op(OpPhi, float_[1], {in_volume, volume ? volume->label : head.label, in_stack, stack.label});
}

// The console names a place on a cube by its face and two coordinates from 1 to 2 on it. The host takes a direction.
void Translation::cube_direction(float face_offset, Id (&coordinates)[3]) {
  const Id two = b_.constant_float(2.0f), minus_3 = b_.constant_float(-3.0f);
  for (uint32_t c = 0; c < 2; ++c) {
    coordinates[c] = b_.exact(OpFMul, float_[1], {coordinates[c], two});
    coordinates[c] = b_.exact(OpFAdd, float_[1], {coordinates[c], minus_3});
  }
  Id face = coordinates[2];
  if (face_offset != 0.0f) face = b_.exact(OpFAdd, float_[1], {face, b_.constant_float(face_offset)});
  face = b_.glsl(kNClamp, float_[1], {face, zero_[1], b_.constant_float(5.0f)});
  face = b_.op(OpConvertFToU, uint_[1], {face});
  const Id uint_1 = b_.constant_uint(1);
  const Id axis = b_.op(OpShiftRightLogical, uint_[1], {face, uint_1});
  const Id below = test_bits(face, 1);
  const Id one = b_.constant_float(1.0f);
  const Id major = b_.select(float_[1], below, b_.constant_float(-1.0f), one);
  const Id s = coordinates[0], t = coordinates[1];
  const Id minus_s = b_.exact(OpFNegate, float_[1], {s});
  const Id minus_t = b_.exact(OpFNegate, float_[1], {t});

  Block& head = b_.block();
  Block* const by_axis[3] = {&b_.new_block(), &b_.new_block(), &b_.new_block()};
  Block& merge = b_.new_block();
  b_.selection_merge(merge, kSelectionNone);
  b_.put(OpSwitch, {axis, by_axis[2]->label, 0, by_axis[0]->label, 1, by_axis[1]->label});
  head.successors.insert(head.successors.end(), by_axis, by_axis + 3);
  // By the axis of the face: its direction's x, y and z.
  Id direction[3][3] = {{major, minus_t, 0}, {s, major, 0}, {0, minus_t, major}};
  b_.go_to(*by_axis[0]);
  direction[0][2] = b_.select(float_[1], below, s, minus_s);
  b_.branch(merge);
  b_.go_to(*by_axis[1]);
  direction[1][2] = b_.select(float_[1], below, minus_t, t);
  b_.branch(merge);
  b_.go_to(*by_axis[2]);
  direction[2][0] = b_.select(float_[1], below, minus_s, s);
  b_.branch(merge);
  b_.go_to(merge);
  for (uint32_t c = 0; c < 3; ++c) {
    coordinates[c] = b_.op(OpPhi, float_[1], {direction[0][c], by_axis[0]->label, direction[1][c], by_axis[1]->label,
                                              direction[2][c], by_axis[2]->label});
  }
}

// The unsigned and the signed image of a texture sampled at one place, each only when a component needs it.
void Translation::sample_both(const Id (&image)[2], Id sampler, Id place, const Id (&lod)[2], const Id (&any)[2],
                              Id (&sampled)[2], bool own_slopes) {
  for (uint32_t k = 0; k < 2; ++k) {
    If needed(b_, any[k], kSelectionDontFlatten);
    const Id both = sampled_image(image[k], sampler);
    const Id value = own_slopes ? b_.op(OpImageSampleImplicitLod, float_[4], {both, place, kImageBias, lod[0]})
                     : lod[1]   ? b_.op(OpImageSampleExplicitLod, float_[4], {both, place, kImageGrad, lod[0], lod[1]})
                                : b_.op(OpImageSampleExplicitLod, float_[4], {both, place, kImageLod, lod[0]});
    needed.end();
    sampled[k] = needed.phi(value, zero_[4]);
  }
}

void Translation::sample_texture(const TextureFetchInstruction& i, uint32_t wanted, bool computes_lod,
                                 const TextureImages& images, const Id (&coordinates)[3], const Id (&size)[3],
                                 Id data_is_3d, Id signs, uint32_t signs_at, Id (&result)[4]) {
  const uint32_t constant = i.fetch_constant * 6;
  const bool is_3d = i.dimension == Dimension::k3DOrStacked;
  auto each_wanted = [&](auto act) {
    for (uint32_t c = 0; c < 4; ++c) {
      if (wanted >> c & 1) act(c);
    }
  };

  // Which components are signed, and whether any or all are.
  Id sign[4] = {}, is_signed[4] = {}, all_signed = 0, any[2] = {};
  const Id uint_2 = b_.constant_uint(2), signed_kind = b_.constant_uint(kSignSigned);
  each_wanted([&](uint32_t c) {
    sign[c] = b_.op(OpBitFieldUExtract, uint_[1], {signs, b_.constant_uint(signs_at + 2 * c), uint_2});
    is_signed[c] = b_.op(OpIEqual, bool_[1], {sign[c], signed_kind});
    all_signed = all_signed ? b_.op(OpLogicalAnd, bool_[1], {all_signed, is_signed[c]}) : is_signed[c];
    any[1] = any[1] ? b_.op(OpLogicalOr, bool_[1], {any[1], is_signed[c]}) : is_signed[c];
  });
  any[0] = not_(all_signed);

  // The level of detail: the constant's bias, the register's, the instruction's.
  const Id word_3 = b_.op(OpBitcast, int_[1], {fetch_constant_word(constant + 3)});
  const Id word_4 = fetch_constant_word(constant + 4);
  const Id word_4_signed = b_.op(OpBitcast, int_[1], {word_4});
  const Id by_32 = b_.constant_float(1.0f / 32.0f), uint_10 = b_.constant_uint(10);
  const Id bias = b_.op(OpBitFieldSExtract, int_[1], {word_4_signed, b_.constant_uint(12), uint_10});
  Id lod = b_.exact(OpFMul, float_[1], {b_.op(OpConvertSToF, float_[1], {bias}), by_32});
  if (i.use_register_lod) lod = b_.exact(OpFAdd, float_[1], {b_.load(fetch_lod_), lod});
  if (i.lod_bias != 0.0f) lod = b_.exact(OpFAdd, float_[1], {lod, b_.constant_float(i.lod_bias)});
  Id detail[2] = {lod};  // or the gradients across and down
  const bool own_slopes = config_.own_slopes && computes_lod && !vertex_ && !i.use_register_gradients &&
                          i.dimension == Dimension::k2D;
  if (computes_lod && !own_slopes) texture_gradients(i, coordinates, size, b_.glsl(kExp2, float_[1], {lod}), detail);

  Id sampled[2];
  if (!is_3d) {
    sample_both(images.flat, images.sampler, b_.op(OpCompositeConstruct, float_[3], coordinates), detail, any, sampled,
                own_slopes);
  } else {
    If volume(b_, data_is_3d, kSelectionDontFlatten);
    Id in_volume[2], in_stack[2];
    sample_both(images.volume, images.sampler, b_.op(OpCompositeConstruct, float_[3], coordinates), detail, any,
                in_volume);
    volume.begin_else();
    sample_stack(i, computes_lod, images, coordinates, size[2], word_4, detail, any, in_stack);
    volume.end();
    for (uint32_t k = 0; k < 2; ++k) sampled[k] = volume.phi(in_volume[k], in_stack[k]);
  }

  // The components in the order the fetch constant names them: 0 to 3 one of the texture's, 4 and 5 are 0 and 1.
  const Id swizzles = system(kSystemTextureSwizzles, i.fetch_constant >> 3, i.fetch_constant >> 1 & 3);
  each_wanted([&](uint32_t c) {
    const uint32_t bit = 1u << (12 * (i.fetch_constant & 1) + 3 * c);
    const Id bit_0 = test_bits(swizzles, bit);
    If is_constant(b_, test_bits(swizzles, bit << 2), kSelectionDontFlatten);
    const Id zero_or_one = b_.select(float_[1], bit_0, one_[1], zero_[1]);
    is_constant.begin_else();
    const Id from = b_.select(float_[4], b_.smear(is_signed[c], bool_[4]), sampled[1], sampled[0]);
    auto one_of = [&](uint32_t first) {
      const Id even = b_.extract(from, float_[1], first), odd = b_.extract(from, float_[1], first + 1);
      return b_.select(float_[1], bit_0, odd, even);
    };
    const Id x_or_y = one_of(0), z_or_w = one_of(2);
    const Id component = b_.select(float_[1], test_bits(swizzles, bit << 1), z_or_w, x_or_y);
    is_constant.end();
    result[c] = is_constant.phi(zero_or_one, component);
  });

  // What the numbers mean: as they are, from 0 to 1 for minus one to one, or gamma.
  const Id two = b_.constant_float(2.0f), minus_1 = b_.constant_float(-1.0f);
  each_wanted([&](uint32_t c) {
    Block& head = b_.block();
    Block& biased = b_.new_block();
    Block& gamma = b_.new_block();
    Block& merge = b_.new_block();
    b_.selection_merge(merge, kSelectionDontFlatten);
    b_.put(OpSwitch, {sign[c], merge.label, kSignBiased, biased.label, kSignGamma, gamma.label});
    head.successors.insert(head.successors.end(), {&biased, &gamma, &merge});
    b_.go_to(biased);
    Id value_biased = b_.exact(OpFMul, float_[1], {result[c], two});
    value_biased = b_.exact(OpFAdd, float_[1], {value_biased, minus_1});
    b_.branch(merge);
    b_.go_to(gamma);
    const Id value_gamma = gamma_to_linear(result[c], false);
    const Id gamma_end = b_.block().label;
    b_.branch(merge);
    b_.go_to(merge);
    result[c] = b_.op(OpPhi, float_[1],
                      {value_biased, biased.label, value_gamma, gamma_end, result[c], head.label});
  });

  const Id uint_6 = b_.constant_uint(6);
  const Id exponent = b_.op(OpBitFieldSExtract, int_[1], {word_3, b_.constant_uint(13), uint_6});
  const Id scale = b_.glsl(kLdexp, float_[1], {one_[1], exponent});
  each_wanted([&](uint32_t c) { result[c] = b_.exact(OpFMul, float_[1], {result[c], scale}); });
}

// How the coordinates change to the next pixel across and down, or what the shader set for it, times `scale`.
void Translation::texture_gradients(const TextureFetchInstruction& i, const Id (&coordinates)[3], const Id (&size)[3],
                                    Id scale, Id (&gradient)[2]) {
  if (i.dimension == Dimension::k1D) {
    if (i.use_register_gradients) {
      gradient[0] = b_.load(b_.access_chain(kFunction, fetch_gradients_h_, {int_0_}));
      gradient[1] = b_.load(b_.access_chain(kFunction, fetch_gradients_v_, {int_0_}));
      if (i.unnormalized) {
        for (Id& g : gradient) g = b_.exact(OpFDiv, float_[1], {g, size[0]});
      }
    } else {
      b_.capability(kCapabilityDerivativeControl);
      gradient[0] = b_.op(OpDPdxCoarse, float_[1], {coordinates[0]});
      gradient[1] = b_.op(OpDPdyCoarse, float_[1], {coordinates[0]});
    }
    for (Id& g : gradient) g = b_.exact(OpFMul, float_[1], {g, scale});
    for (Id& g : gradient) g = b_.op(OpCompositeConstruct, float_[2], {g, zero_[1]});
    return;
  }
  const uint32_t count = i.dimension == Dimension::k2D ? 2 : 3;
  const Id type = float_[count];
  if (!i.use_register_gradients) {
    const Id place = b_.op(OpCompositeConstruct, type, std::span(coordinates, count));
    b_.capability(kCapabilityDerivativeControl);
    gradient[0] = b_.op(OpDPdxCoarse, type, {place});
    gradient[1] = b_.op(OpDPdyCoarse, type, {place});
  } else if (count == 2) {
    // As the SDK does it: the vertical gradient is taken for across and the other way round.
    for (uint32_t k = 0; k < 2; ++k) {
      const Id all = b_.load(k ? fetch_gradients_h_ : fetch_gradients_v_);
      Id part[2];
      for (uint32_t c = 0; c < 2; ++c) part[c] = b_.extract(all, float_[1], c);
      if (i.unnormalized) {
        for (uint32_t c = 0; c < 2; ++c) part[c] = b_.exact(OpFDiv, float_[1], {part[c], size[c]});
      }
      gradient[k] = b_.op(OpCompositeConstruct, type, part);
    }
  } else {
    gradient[0] = b_.load(fetch_gradients_h_);
    gradient[1] = b_.load(fetch_gradients_v_);
    if (i.unnormalized && i.dimension == Dimension::k3DOrStacked) {
      for (Id& g : gradient) {
        Id part[3];
        for (uint32_t c = 0; c < 3; ++c) part[c] = b_.exact(OpFDiv, float_[1], {b_.extract(g, float_[1], c), size[c]});
        g = b_.op(OpCompositeConstruct, type, part);
      }
    }
  }
  for (Id& g : gradient) g = b_.exact(OpVectorTimesScalar, type, {g, scale});
}

// A stack of layers read as a volume: one layer, or two and what lies between them, with the border color outside.
void Translation::sample_stack(const TextureFetchInstruction& i, bool computes_lod, const TextureImages& images,
                               const Id (&coordinates)[3], Id depth, Id word_4, const Id (&detail)[2],
                               const Id (&any)[2], Id (&sampled)[2]) {
  const uint32_t constant = i.fetch_constant * 6;
  Id lod[2] = {detail[0], detail[1]};
  if (computes_lod) {
    for (uint32_t k = 0; k < 2; ++k) lod[k] = b_.swizzle(float_[2], detail[k], {0, 1});
  }

  // Whether the layers are filtered: `filter` when the constant or the distance decides.
  const bool mag_asks = i.vol_mag == Filter::kFromConstant, min_asks = i.vol_min == Filter::kFromConstant;
  const bool mag_linear = i.vol_mag == Filter::kLinear, min_linear = i.vol_min == Filter::kLinear;
  Id filter = 0;
  if (computes_lod && (mag_asks || min_asks || mag_linear != min_linear)) {
    const Id down = b_.extract(detail[1], float_[1], 2), across = b_.extract(detail[0], float_[1], 2);
    Id step = b_.glsl(kNMax, float_[1], {across, down});
    if (!i.unnormalized) step = b_.exact(OpFMul, float_[1], {step, depth});
    const Id is_far = b_.op(OpFOrdLessThan, bool_[1], {step, b_.constant_float(1.0f)});
    const Id mag = mag_asks ? test_bits(word_4, 1) : b_.constant_bool(mag_linear);
    const Id min = min_asks ? test_bits(word_4, 2) : b_.constant_bool(min_linear);
    filter = b_.select(bool_[1], is_far, min, mag);
  } else if (mag_asks) {
    filter = test_bits(word_4, 1);
  }
  Id layer = coordinates[2];
  if (filter || mag_linear) {
    const Id between = b_.exact(OpFSub, float_[1], {layer, b_.constant_float(0.5f)});
    layer = filter ? b_.select(float_[1], filter, between, layer) : between;
  }
  const Id layer_0 = b_.glsl(kFloor, float_[1], {layer});

  // The border, for a layer outside when the constant asks for one: black, white, or black of two kinds of YCbCr.
  const bool sent = config_.short_ways;
  const Id uint_3 = b_.constant_uint(3), two_bits = b_.constant_uint(2);
  const Id clamp_at = b_.constant_uint(sent ? kSentClamp : 17);
  const Id clamp_word = fetch_constant_word(sent ? constant + 5 : constant);
  const Id clamp = b_.op(OpBitFieldUExtract, uint_[1], {clamp_word, clamp_at, two_bits});
  const Id uses_border = b_.op(OpIEqual, bool_[1], {clamp, uint_3});
  const Id uint_1 = b_.constant_uint(1), layer_bits = b_.constant_uint(kLayers2D);
  const Id layers_at = b_.constant_uint(kSize2D * 2);
  const Id last_layer =
      b_.op(OpBitFieldUExtract, uint_[1], {fetch_constant_word(constant + 2), layers_at, layer_bits});
  const Id layers = b_.op(OpConvertUToF, float_[1], {b_.op(OpIAdd, uint_[1], {last_layer, uint_1})});
  const Id color = b_.op(OpBitFieldUExtract, uint_[1], {fetch_constant_word(constant + 5), uint_0_, two_bits});
  const Id is_white = b_.op(OpIEqual, bool_[1], {color, uint_1});
  const Id is_ycbcr_0 = b_.op(OpIEqual, bool_[1], {color, two_bits});
  const Id is_ycbcr_1 = b_.op(OpIEqual, bool_[1], {color, uint_3});
  const Id half = b_.constant_float(0.5f);
  auto border_component = [&](Id is_half) {
    const Id other = is_half ? b_.select(float_[1], is_half, half, zero_[1]) : zero_[1];
    return b_.select(float_[1], is_white, one_[1], other);
  };
  Id border[4];
  border[0] = border_component(is_ycbcr_0);
  border[1] = border_component(is_ycbcr_1);
  border[2] = border_component(b_.op(OpLogicalOr, bool_[1], {is_ycbcr_0, is_ycbcr_1}));
  border[3] = border_component(0);
  const Id border_color = b_.op(OpCompositeConstruct, float_[4], border);
  auto with_border = [&](Id at, Id value) {
    const Id above = b_.op(OpFOrdGreaterThanEqual, bool_[1], {at, layers});
    const Id below = b_.op(OpFOrdLessThan, bool_[1], {at, zero_[1]});
    const Id outside = b_.op(OpLogicalOr, bool_[1], {below, above});
    const Id is_border = b_.op(OpLogicalAnd, bool_[1], {uses_border, outside});
    return b_.select(float_[4], b_.smear(is_border, bool_[4]), border_color, value);
  };

  auto sample_layer = [&](Id place, Id (&out)[2]) { sample_both(images.flat, images.sampler, place, lod, any, out); };
  sample_layer(b_.op(OpCompositeConstruct, float_[3], {coordinates[0], coordinates[1], layer_0}), sampled);
  for (Id& value : sampled) value = with_border(layer_0, value);
  if (!filter && !mag_linear) return;

  Block& head = b_.block();
  Block* merge = nullptr;
  if (filter) {
    Block& linear = b_.new_block();
    merge = &b_.new_block();
    b_.selection_merge(*merge, kSelectionDontFlatten);
    b_.branch_if(filter, linear, *merge);
    b_.go_to(linear);
  }
  const Id layer_1 = b_.op(OpFAdd, float_[1], {layer_0, b_.constant_float(1.0f)});
  const Id place = b_.op(OpCompositeConstruct, float_[3], {coordinates[0], coordinates[1], layer_1});
  const Id part = b_.glsl(kFract, float_[1], {layer});
  Id filtered[2];
  sample_layer(place, filtered);
  for (uint32_t k = 0; k < 2; ++k) {
    const Id second = with_border(layer_1, filtered[k]);
    Id change = b_.exact(OpFSub, float_[4], {second, sampled[k]});
    change = b_.exact(OpVectorTimesScalar, float_[4], {change, part});
    filtered[k] = b_.exact(OpFAdd, float_[4], {sampled[k], change});
  }
  if (merge) {
    const Id linear_end = b_.block().label;
    b_.branch(*merge);
    b_.go_to(*merge);
    for (uint32_t k = 0; k < 2; ++k) {
      filtered[k] = b_.op(OpPhi, float_[4], {filtered[k], linear_end, sampled[k], head.label});
    }
  }
  for (uint32_t k = 0; k < 2; ++k) sampled[k] = filtered[k];
}

// The soft shadows of the sun (Reborn's feature, T-0118).

bool Translation::is_soft_shadow_tap(const Operand& operand) const {
  return soft_shadow_register_ != kNone && soft_shadow_components_ == 0b1111 && operand.source == Source::kRegister &&
         operand.address == Address::kAbsolute && operand.index == soft_shadow_register_ && !operand.negated &&
         !operand.absolute;
}

// In place of the game's comparison of four samples: how much of the sun the pixel sees, from how far away what
// shades it is. First the depths around the pixel are searched for what is nearer to the sun, then the shadow is
// filtered over a circle as wide as the penumbra. `original` is the game's own result, for when the feature is off.
//
// The system constant "soft_shadow", one row each: how much depth one step of the map's coordinates is in each of the
// three cascades, and w above 0 for on; how much depth one metre is in each, and the width of the penumbra per metre;
// the farthest a blocker is looked for in metres, the slope of the bias, the smallest and the largest radius in texels.
Id Translation::soft_shadow(Id receiver, bool taps_first, Id original, uint32_t component_count) {
  if (!component_count) return original;
  const Id type = float_[1];
  auto constant = [&](float value) { return b_.constant_float(value); };
  auto component = [&](Id vector, uint32_t c) { return b_.extract(vector, type, c); };
  auto add = [&](Id a, Id b) { return b_.exact(OpFAdd, type, {a, b}); };
  auto sub = [&](Id a, Id b) { return b_.exact(OpFSub, type, {a, b}); };
  auto mul = [&](Id a, Id b) { return b_.exact(OpFMul, type, {a, b}); };
  auto div = [&](Id a, Id b) { return b_.exact(OpFDiv, type, {a, b}); };
  auto dot = [&](Id a, Id b) { return b_.op(OpDot, type, {a, b}); };
  auto held = [&](Id value, Id least, Id most) {
    return b_.glsl(kFMin, type, {b_.glsl(kFMax, type, {value, least}), most});
  };

  const Id row_0 = system(kSystemSoftShadow, 0);
  If on(b_, b_.op(OpFOrdGreaterThan, bool_[1], {component(row_0, 3), zero_[1]}), kSelectionDontFlatten);
  const Id row_1 = system(kSystemSoftShadow, 1), row_2 = system(kSystemSoftShadow, 2);
  const Id place = b_.load(soft_shadow_coordinates_);
  const Id u = component(place, 0), v = component(place, 1), layer = component(place, 2);
  const Id is_first = b_.op(OpFOrdLessThan, bool_[1], {layer, constant(0.5f)});
  const Id is_second = b_.op(OpFOrdLessThan, bool_[1], {layer, constant(1.5f)});
  auto by_cascade = [&](Id row) {
    const Id third = component(row, 2), second = component(row, 1);
    const Id other = b_.select(type, is_second, second, third);
    return b_.select(type, is_first, component(row, 0), other);
  };
  const Id depth_per_uv = by_cascade(row_0);
  const Id depth_per_metre = by_cascade(row_1);
  const Id penumbra_per_metre = component(row_1, 3);
  const Id farthest = component(row_2, 0), slope = component(row_2, 1);
  const Id image = b_.load(textures_[soft_shadow_texture_].variable);
  const Id sampler = b_.load(samplers_[soft_shadow_sampler_].variable);

  b_.capability(kCapabilityImageQuery);
  const Id size = b_.op(OpImageQuerySizeLod, int_[3], {image, int_0_});
  const Id size_x = b_.op(OpConvertSToF, type, {b_.extract(size, int_[1], 0)});
  const Id size_y = b_.op(OpConvertSToF, type, {b_.extract(size, int_[1], 1)});
  const Id texel_y = div(one_[1], size_y), texel_x = div(one_[1], size_x);
  const Id texel = b_.glsl(kFMax, type, {texel_x, texel_y});
  const Id smallest = mul(component(row_2, 2), texel), largest = mul(component(row_2, 3), texel);
  const Id uv_per_depth = div(penumbra_per_metre, depth_per_uv);
  const Id bias_per_uv = mul(depth_per_uv, slope);
  const Id search = held(mul(mul(farthest, depth_per_metre), uv_per_depth), smallest, largest);

  auto gather = [&](Id tap_u, Id tap_v) {
    const Id at = b_.op(OpCompositeConstruct, float_[3], {tap_u, tap_v, layer});
    return b_.op(OpImageGather, float_[4], {sampled_image(image, sampler), at, int_0_});
  };
  auto nearer = [&](Id depths, Id than) {
    const Id all = b_.op(OpCompositeConstruct, float_[4], {than, than, than, than});
    return b_.select(float_[4], b_.op(OpFOrdLessThan, bool_[4], {depths, all}), one_[4], zero_[4]);
  };
  // The weights of the four gathered texels, as a linear filter has them.
  auto weights = [&](Id tap_u, Id tap_v) {
    auto fraction = [&](Id tap, Id texels) {
      const Id half = constant(0.5f);
      return b_.glsl(kFract, type, {sub(mul(tap, texels), half)});
    };
    const Id right = fraction(tap_u, size_x), low = fraction(tap_v, size_y);
    const Id left = sub(one_[1], right), high = sub(one_[1], low);
    const Id a = mul(left, low), b = mul(right, low), c = mul(right, high), d = mul(left, high);
    return b_.op(OpCompositeConstruct, float_[4], {a, b, c, d});
  };
  // Tap k of n on a spiral that covers a circle evenly.
  auto along = [&](Id centre, Id radius, float part) {
    const Id offset = constant(part);
    return add(centre, mul(radius, offset));
  };
  constexpr float kGoldenAngle = 2.39996323f;
  constexpr uint32_t kSearchTaps = 8, kFilterTaps = 16;

  const Id centre_depths = gather(u, v);
  const Id centre_blockers = nearer(centre_depths, receiver);
  const Id centre_shadow = dot(centre_blockers, weights(u, v));
  Id count = dot(centre_blockers, one_[4]);
  Id sum = dot(centre_blockers, centre_depths);
  for (uint32_t k = 0; k < kSearchTaps; ++k) {
    const float r = std::sqrt((float(k) + 0.5f) / float(kSearchTaps));
    const float angle = float(k) * kGoldenAngle + 0.3f;
    const Id distance = mul(search, constant(r));
    const Id tap_v = along(v, search, r * std::sin(angle));
    const Id tap_u = along(u, search, r * std::cos(angle));
    const Id depths = gather(tap_u, tap_v);
    const Id blockers = nearer(depths, sub(receiver, mul(distance, bias_per_uv)));
    count = add(count, dot(blockers, one_[4]));
    sum = add(sum, dot(blockers, depths));
  }

  If found(b_, b_.op(OpFOrdGreaterThan, bool_[1], {count, constant(0.5f)}), kSelectionDontFlatten);
  const Id blocker_depth = div(sum, count);
  const Id gap = b_.glsl(kFMax, type, {sub(receiver, blocker_depth), zero_[1]});
  const Id radius = held(mul(gap, uv_per_depth), smallest, largest);
  Id shadow = zero_[1];
  for (uint32_t k = 0; k < kFilterTaps; ++k) {
    const float r = std::sqrt((float(k) + 0.5f) / float(kFilterTaps));
    const float angle = float(k) * kGoldenAngle;
    const Id distance = mul(radius, constant(r));
    const Id tap_u = along(u, radius, r * std::cos(angle));
    const Id tap_v = along(v, radius, r * std::sin(angle));
    const Id than = sub(receiver, mul(distance, bias_per_uv));
    const Id blockers = nearer(gather(tap_u, tap_v), than);
    shadow = add(shadow, dot(blockers, weights(tap_u, tap_v)));
  }
  const Id filtered = mul(shadow, constant(1.0f / float(kFilterTaps)));
  found.end();
  const Id shaded = found.phi(filtered, centre_shadow);
  const Id value = b_.smear(taps_first ? sub(one_[1], shaded) : shaded, float_[component_count]);
  on.end();
  return on.phi(value, original);
}

}  // namespace bf_shaders::translate
