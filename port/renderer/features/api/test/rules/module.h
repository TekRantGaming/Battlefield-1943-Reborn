// What a SPIR-V module says of itself: which pictures and buffers it reads and writes, which features it needs, and what
// it takes from the stage before it and gives to the one after it. Read once, when the module is made.
#pragma once
#include "rules.h"

#include <algorithm>
#include <map>
#include <vector>

namespace rules {

enum class Number : uint8_t { kNone, kFloat, kInt, kUint };
inline const char* number_name(Number n) {
  return n == Number::kFloat ? "floats" : n == Number::kInt ? "whole numbers with a sign" : n == Number::kUint ? "whole numbers" : "nothing";
}
enum class Kind : uint8_t { kUniform, kStorage, kPicture, kStoragePicture, kSampler, kPictureAndSampler, kInPlace };
inline const char* kind_name(Kind k) {
  static constexpr const char* kNames[] = {"a uniform buffer", "a storage buffer", "a picture", "a picture to write", "a sampler", "a picture with its sampler",
                                           "a target read in place"};
  return kNames[int(k)];
}
struct Used {  // a picture, a sampler or a buffer that a shader reads or writes
  uint32_t set, binding;
  Kind kind;
  bool reads, writes;
  Stages stages;
  Number number;  // of a picture: what a texel is made of
  int view;       // of a picture: the kind of view it needs (VkImageViewType), and 16 with more samples than one
  bool buffer() const { return kind <= Kind::kStorage; }
  bool storage() const { return kind == Kind::kStoragePicture; }
  bool in_place() const { return kind == Kind::kInPlace; }
};
struct Passed {  // what goes from one stage to the next at one place
  Number number = Number::kNone;
  uint32_t components = 0;
};
struct Module {
  std::vector<Used> used;
  std::map<uint32_t, Passed> in, out;  // by location. Of `in` only what the shader reads
  VkShaderStageFlags stage = 0;
  bool push = false;  // it reads push constants
};

// need(has, what): a feature that the module asks for.
template <class Need>
Module* read_module(const uint32_t* code, size_t words, const VkPhysicalDeviceFeatures& f, bool float16, Need need) {
  auto* made = new Module;
  if (words < 5) return made;
  struct Id {
    uint32_t type = 0, set = ~0u, binding = ~0u;
    uint32_t root = 0;      // the variable that a pointer or a picture comes from
    uint32_t element = 0;   // of an array or a pointer: the type in it
    uint32_t components = 1, places = 1, location = ~0u, component = 0, value = 0;
    int variable = -1;      // its storage class
    int view = -1;
    Number number = Number::kNone;
    bool sampled = false, storage = false, opaque = false, combined = false, buffer = false, old_storage = false;  // of a type
    bool in_place = false;  // too: the pass' own target
    bool no_write = false, no_read = false, reads = false, writes = false;
    std::vector<uint32_t> members;
    std::map<uint32_t, uint32_t> locations;  // of a structure's members
  };
  std::vector<Id> ids(code[3] + 1);
  auto id = [&](uint32_t n) -> Id& { return ids[std::min<size_t>(n, ids.size() - 1)]; };
  auto root = [&](uint32_t n) -> Id& { return id(id(n).root); };
  auto comes_from = [&](uint32_t made_id, uint32_t from) { id(made_id).root = id(from).root; };
  auto like = [&](uint32_t made_id, uint32_t from) {
    Id &a = id(made_id), &b = id(from);
    a.sampled = b.sampled, a.storage = b.storage, a.opaque = b.opaque, a.combined = b.combined, a.view = b.view, a.number = b.number;
    a.in_place = b.in_place;
    a.components = b.components, a.places = b.places, a.old_storage = b.old_storage, a.element = from;
  };
  Stages stages = 0;
  for (size_t i = 5; i < words && code[i] >> 16; i += code[i] >> 16) {
    const uint32_t* w = code + i;
    const uint32_t count = w[0] >> 16;
    switch (w[0] & 0xFFFF) {
      case 17:  // OpCapability
        switch (w[1]) {
          case 2: need(f.geometryShader, "geometryShader"); break;
          case 3: need(f.tessellationShader, "tessellationShader"); break;
          case 9: need(float16, "shaderFloat16"); break;
          case 10: need(f.shaderFloat64, "shaderFloat64"); break;
          case 11: need(f.shaderInt64, "shaderInt64"); break;
          case 22: need(f.shaderInt16, "shaderInt16"); break;
          case 25: need(f.shaderImageGatherExtended, "shaderImageGatherExtended"); break;
          case 27: need(f.shaderStorageImageMultisample, "shaderStorageImageMultisample"); break;
          case 28: need(f.shaderUniformBufferArrayDynamicIndexing, "shaderUniformBufferArrayDynamicIndexing"); break;
          case 29: need(f.shaderSampledImageArrayDynamicIndexing, "shaderSampledImageArrayDynamicIndexing"); break;
          case 30: need(f.shaderStorageBufferArrayDynamicIndexing, "shaderStorageBufferArrayDynamicIndexing"); break;
          case 31: need(f.shaderStorageImageArrayDynamicIndexing, "shaderStorageImageArrayDynamicIndexing"); break;
          case 32: need(f.shaderClipDistance, "shaderClipDistance"); break;
          case 33: need(f.shaderCullDistance, "shaderCullDistance"); break;
          case 34: case 45: need(f.imageCubeArray, "imageCubeArray"); break;
          case 35: need(f.sampleRateShading, "sampleRateShading"); break;
          case 49: need(f.shaderStorageImageExtendedFormats, "shaderStorageImageExtendedFormats"); break;
          case 55: need(f.shaderStorageImageReadWithoutFormat, "shaderStorageImageReadWithoutFormat"); break;
          case 56: need(f.shaderStorageImageWriteWithoutFormat, "shaderStorageImageWriteWithoutFormat"); break;
          case 57: need(f.multiViewport, "multiViewport"); break;
          default: break;
        }
        break;
      case 15:  // OpEntryPoint: vertex, the two of tessellation, geometry, fragment, compute
        if (w[1] < 6) stages |= Stages(VK_PIPELINE_STAGE_VERTEX_SHADER_BIT) << (w[1] == 5 ? 8 : w[1]), made->stage |= 1u << w[1];
        break;
      case 71:  // OpDecorate
        if (w[2] == 33 && count > 3) id(w[1]).binding = w[3];
        if (w[2] == 34 && count > 3) id(w[1]).set = w[3];
        if (w[2] == 30 && count > 3) id(w[1]).location = w[3];
        if (w[2] == 31 && count > 3) id(w[1]).component = w[3];
        if (w[2] == 24) id(w[1]).no_write = true;
        if (w[2] == 25) id(w[1]).no_read = true;
        if (w[2] == 3) id(w[1]).old_storage = true;  // BufferBlock: a storage buffer as SPIR-V 1.0 writes it
        break;
      case 72:  // OpMemberDecorate
        if (w[3] == 30 && count > 4) id(w[1]).locations[w[2]] = w[4];
        break;
      case 21: id(w[1]).number = w[3] ? Number::kInt : Number::kUint; break;
      case 22: id(w[1]).number = Number::kFloat; break;
      case 23: id(w[1]).number = id(w[2]).number, id(w[1]).components = w[3]; break;
      case 24: like(w[1], w[2]), id(w[1]).places = w[3]; break;
      case 25: {  // OpTypeImage: with a sampler, without one, or the texels of a buffer
        Id& t = id(w[1]);
        t.opaque = true, t.sampled = w[7] == 1 && w[3] != 5, t.storage = w[7] == 2 && w[3] < 5, t.number = id(w[2]).number;
        t.in_place = w[3] == 6;
        if (t.in_place) t.view = int(VK_IMAGE_VIEW_TYPE_2D) | (w[6] ? 16 : 0);
        if (w[3] < 4) t.view = int(w[5] ? (w[3] == 3 ? 6 : w[3] + 4) : w[3]) | (w[6] ? 16 : 0);
        break;
      }
      case 26: id(w[1]).opaque = true; break;                                  // a sampler
      case 27: like(w[1], w[2]), id(w[1]).combined = true; break;              // a picture with its sampler
      case 28: like(w[1], w[2]), id(w[1]).places = id(w[2]).places * std::max(id(w[3]).value, 1u); break;  // an array
      case 29: like(w[1], w[2]); break;
      case 30: id(w[1]).members.assign(w + 2, w + count); break;
      case 32: like(w[1], w[3]), id(w[1]).buffer = w[2] == 2 || w[2] == 12, id(w[1]).old_storage |= w[2] == 12; break;  // a pointer
      case 43: case 50: id(w[2]).value = w[3]; break;                          // a constant
      case 59: id(w[2]).variable = int(w[3]), id(w[2]).type = w[1], id(w[2]).root = w[2]; break;  // OpVariable
      case 86:  // a picture and a sampler become one
        root(w[4]).reads = true;
        [[fallthrough]];
      case 60: case 65: case 66: case 67: case 70: case 83: case 100: comes_from(w[2], w[3]); break;  // pointers, copies, pictures
      case 61:  // OpLoad: of a picture itself, or of what lies in a buffer
        if (id(root(w[3]).type).opaque) comes_from(w[2], w[3]);
        else root(w[3]).reads = true;
        break;
      case 62: case 99: case 228: root(w[1]).writes = true; break;  // OpStore, OpImageWrite, OpAtomicStore
      case 63: root(w[1]).writes = true, root(w[2]).reads = true; break;  // OpCopyMemory
      case 57:  // a call: what it does with a pointer is not followed
        for (uint32_t k = 4; k < count; ++k) root(w[k]).reads = root(w[k]).writes = true;
        break;
      default:
        if (const uint32_t op = w[0] & 0xFFFF; (op >= 87 && op <= 98) || (op >= 227 && op <= 242)) {  // samples and reads, atomics
          root(w[3]).reads = true;
          if (op > 228) root(w[3]).writes = true;
        }
        break;
    }
  }
  auto pass = [&](std::map<uint32_t, Passed>& to, uint32_t location, uint32_t component, const Id& t) {
    for (uint32_t k = 0; k < t.places; ++k) {
      Passed& p = to[location + k];
      p = {t.number, std::max(p.components, component + t.components)};  // several may share a place
    }
  };
  for (const Id& v : ids) {
    if (v.variable < 0) continue;
    const Id& t = id(v.type);
    if (v.variable == 9) made->push |= v.reads;
    if (v.variable == 1 || v.variable == 3) {
      if (v.variable == 1 && !v.reads) continue;
      std::map<uint32_t, Passed>& to = v.variable == 1 ? made->in : made->out;
      const Id* what = &id(t.element);
      // A geometry shader sees each of its inputs once for every corner.
      if (v.variable == 1 && made->stage & VK_SHADER_STAGE_GEOMETRY_BIT && what->element) what = &id(what->element);
      if (v.location != ~0u) {
        pass(to, v.location, v.component, *what);
      } else {
        for (const auto& [member, location] : what->locations)
          if (member < what->members.size()) pass(to, location, 0, id(what->members[member]));
      }
      continue;
    }
    if (v.set == ~0u || v.binding == ~0u) continue;
    const bool sampler = t.opaque && !t.sampled && !t.storage && t.view < 0;
    const bool reads = v.reads && !v.no_read, writes = v.writes && !v.no_write && !t.sampled && !sampler && !t.in_place;
    if (!(reads || writes) || !(t.sampled || t.storage || t.in_place || sampler || (t.buffer && !t.opaque))) continue;
    const Kind kind = t.in_place ? Kind::kInPlace
                      : t.combined ? Kind::kPictureAndSampler : t.sampled ? Kind::kPicture : t.storage ? Kind::kStoragePicture
                      : sampler ? Kind::kSampler : t.old_storage ? Kind::kStorage : Kind::kUniform;
    made->used.push_back({v.set, v.binding, kind, reads, writes, stages, t.number, t.view});
  }
  return made;
}

}  // namespace rules
