// What a translated shader binds (task T-0041). shader_info.h says what is read and why.
#include "shader_info.h"

#include <algorithm>
#include <cstring>

namespace bf::render::draw {

namespace {

// SPIR-V's numbers (the SPIR-V specification, section 3).
constexpr uint32_t kMagic = 0x07230203;
enum Op : uint32_t {
  kOpName = 5,
  kOpEntryPoint = 15,
  kOpTypeImage = 25,
  kOpTypeSampler = 26,
  kOpTypeArray = 28,
  kOpTypeRuntimeArray = 29,
  kOpTypeStruct = 30,
  kOpTypePointer = 32,
  kOpConstant = 43,
  kOpVariable = 59,
  kOpDecorate = 71,
  kOpMemberDecorate = 72,
};
enum Decoration : uint32_t {
  kBuiltIn = 11,
  kNonWritable = 24,
  kLocation = 30,
  kBinding = 33,
  kDescriptorSet = 34,
};
enum StorageClass : uint32_t {
  kUniformConstant = 0,
  kInput = 1,
  kUniform = 2,
  kOutput = 3,
  kStorageBuffer = 12,
};
enum : uint32_t { kModelVertex = 0, kModelFragment = 4 };
enum : uint32_t { kBuiltInFragDepth = 22 };
enum : uint32_t { kDim2D = 1, kDim3D = 2, kDimCube = 3 };

constexpr uint32_t kNone = UINT32_MAX;

struct Id {
  uint32_t op = 0;         // the instruction that made it (a type, a constant, a variable)
  uint32_t a = 0, b = 0;   // pointer: storage class, pointee; variable: pointer type, storage class; array:
                           // element, length; constant: value; image: dim, arrayed; struct: first member
  uint32_t set = kNone, binding = kNone, location = kNone, builtin = kNone;
  bool member0_non_writable = false;
  std::string name;
};

// A literal string at `words`, at most `count` words.
std::string literal(const uint32_t* words, size_t count) {
  std::string text;
  for (size_t i = 0; i < count; ++i) {
    for (uint32_t k = 0; k < 4; ++k) {
      const char c = char((words[i] >> (8 * k)) & 0xFF);
      if (!c) return text;
      text.push_back(c);
    }
  }
  return text;
}

bool fail(std::string* error, const std::string& text) {
  if (error) *error = text;
  return false;
}

// A decimal number at `p`, moved past it. False when there is none.
bool number(const char*& p, uint32_t& out) {
  if (*p < '0' || *p > '9') return false;
  uint64_t value = 0;
  while (*p >= '0' && *p <= '9') {
    value = value * 10 + uint32_t(*p++ - '0');
    if (value > 0xFFFFFFFFu) return false;
  }
  out = uint32_t(value);
  return true;
}

bool parse_texture(const std::string& name, TextureBinding& out) {
  constexpr char kPrefix[] = "xe_texture";
  if (name.compare(0, sizeof(kPrefix) - 1, kPrefix)) return false;
  const char* p = name.c_str() + sizeof(kPrefix) - 1;
  if (!number(p, out.fetch_constant) || *p++ != '_') return false;
  if (!std::strncmp(p, "2d_", 3)) {
    out.dimension = TextureDimension::k2D;
    p += 3;
  } else if (!std::strncmp(p, "3d_", 3)) {
    out.dimension = TextureDimension::k3D;
    p += 3;
  } else if (!std::strncmp(p, "cube_", 5)) {
    out.dimension = TextureDimension::kCube;
    p += 5;
  } else {
    return false;
  }
  if ((*p != 'u' && *p != 's') || p[1]) return false;
  out.is_signed = *p == 's';
  return true;
}

int filter(char c) {
  switch (c) {
    case 'p': return 0;
    case 'l': return 1;
    case 'b': return 2;
    case 'f': return 3;
    default: return -1;
  }
}

bool parse_sampler(const std::string& name, SamplerBinding& out) {
  constexpr char kPrefix[] = "xe_sampler";
  if (name.compare(0, sizeof(kPrefix) - 1, kPrefix)) return false;
  const char* p = name.c_str() + sizeof(kPrefix) - 1;
  if (!number(p, out.fetch_constant) || *p++ != '_') return false;
  const int mag = filter(p[0]);
  const int min = mag < 0 ? -1 : filter(p[1]);
  const int mip = min < 0 ? -1 : filter(p[2]);
  if (mip < 0) return false;
  out.mag_filter = uint8_t(mag);
  out.min_filter = uint8_t(min);
  out.mip_filter = uint8_t(mip);
  p += 3;
  out.aniso_filter = 7;  // kUseFetchConst: no suffix
  if (!*p) return true;
  if (p[0] != '_' || p[1] != 'a') return false;
  p += 2;
  uint32_t ratio = 0;
  if (!number(p, ratio) || *p) return false;
  // "_a0" is off; "_aN" is the filter whose largest ratio is N to 1 (1 << (filter - 1)).
  if (ratio == 0) {
    out.aniso_filter = 0;
    return true;
  }
  for (uint32_t f = 1; f <= 5; ++f) {
    if (ratio == 1u << (f - 1)) {
      out.aniso_filter = uint8_t(f);
      return true;
    }
  }
  return false;
}

}  // namespace

std::string texture_name(const TextureBinding& binding) {
  const char* dimension = binding.dimension == TextureDimension::k3D     ? "3d"
                          : binding.dimension == TextureDimension::kCube ? "cube"
                                                                         : "2d";
  return "xe_texture" + std::to_string(binding.fetch_constant) + "_" + dimension + (binding.is_signed ? "_s" : "_u");
}

std::string sampler_name(const SamplerBinding& binding) {
  static const char kFilters[] = {'p', 'l', 'b', 'f'};
  std::string name = "xe_sampler" + std::to_string(binding.fetch_constant) + "_";
  name += kFilters[binding.mag_filter & 3];
  name += kFilters[binding.min_filter & 3];
  name += kFilters[binding.mip_filter & 3];
  if (binding.aniso_filter != 7) {
    name += binding.aniso_filter ? "_a" + std::to_string(1u << (binding.aniso_filter - 1)) : std::string("_a0");
  }
  return name;
}

bool read_shader_info(const uint32_t* words, size_t count, ShaderInfo& out, std::string* error) {
  out = ShaderInfo();
  if (count < 5 || words[0] != kMagic) return fail(error, "not SPIR-V");
  out.version = words[1];
  const uint32_t bound = words[3];
  if (!bound || bound > (1u << 22)) return fail(error, "id bound out of range");
  std::vector<Id> ids(bound);
  auto id = [&](uint32_t n) -> Id* { return n < bound ? &ids[n] : nullptr; };

  uint32_t model = kNone;
  for (size_t at = 5; at < count;) {
    const uint32_t op = words[at] & 0xFFFF;
    const uint32_t length = words[at] >> 16;
    if (!length || at + length > count) return fail(error, "instruction past the end");
    const uint32_t* w = words + at;
    switch (op) {
      case kOpName:
        if (length >= 3 && id(w[1])) id(w[1])->name = literal(w + 2, length - 2);
        break;
      case kOpEntryPoint:
        if (length < 3) return fail(error, "short OpEntryPoint");
        if (model != kNone) return fail(error, "more than one entry point");
        model = w[1];
        break;
      case kOpDecorate:
        if (length >= 3 && id(w[1])) {
          Id& target = *id(w[1]);
          const uint32_t value = length >= 4 ? w[3] : 0;
          switch (w[2]) {
            case kDescriptorSet: target.set = value; break;
            case kBinding: target.binding = value; break;
            case kLocation: target.location = value; break;
            case kBuiltIn: target.builtin = value; break;
            default: break;
          }
        }
        break;
      case kOpMemberDecorate:
        if (length >= 4 && id(w[1]) && w[2] == 0 && w[3] == kNonWritable) id(w[1])->member0_non_writable = true;
        break;
      case kOpTypeImage:
        if (length < 9 || !id(w[1])) return fail(error, "bad OpTypeImage");
        id(w[1])->op = op;
        id(w[1])->a = w[3];  // Dim
        id(w[1])->b = w[5];  // Arrayed
        break;
      case kOpTypeSampler:
      case kOpTypeRuntimeArray:
        if (length < 2 || !id(w[1])) return fail(error, "bad type");
        id(w[1])->op = op;
        if (op == kOpTypeRuntimeArray && length >= 3) id(w[1])->a = w[2];
        break;
      case kOpTypeArray:
        if (length < 4 || !id(w[1])) return fail(error, "bad OpTypeArray");
        id(w[1])->op = op;
        id(w[1])->a = w[2];
        id(w[1])->b = w[3];
        break;
      case kOpTypeStruct:
        if (length < 2 || !id(w[1])) return fail(error, "bad OpTypeStruct");
        id(w[1])->op = op;
        id(w[1])->a = length >= 3 ? w[2] : kNone;
        break;
      case kOpTypePointer:
        if (length < 4 || !id(w[1])) return fail(error, "bad OpTypePointer");
        id(w[1])->op = op;
        id(w[1])->a = w[2];
        id(w[1])->b = w[3];
        break;
      case kOpConstant:
        if (length >= 4 && id(w[2])) {
          id(w[2])->op = op;
          id(w[2])->a = w[3];
        }
        break;
      case kOpVariable:
        if (length < 4 || !id(w[2])) return fail(error, "bad OpVariable");
        id(w[2])->op = op;
        id(w[2])->a = w[1];
        id(w[2])->b = w[3];
        break;
      default:
        break;
    }
    at += length;
  }
  if (model == kModelVertex) {
    out.stage = ShaderStage::kVertex;
  } else if (model == kModelFragment) {
    out.stage = ShaderStage::kPixel;
  } else {
    return fail(error, "an entry point other than vertex or fragment");
  }
  const uint32_t texture_set = out.texture_set();

  // The pointee of a variable.
  auto pointee = [&](const Id& variable) -> Id* {
    Id* pointer = id(variable.a);
    if (!pointer || pointer->op != kOpTypePointer) return nullptr;
    return id(pointer->b);
  };

  for (uint32_t n = 1; n < bound; ++n) {
    const Id& v = ids[n];
    if (v.op != kOpVariable) continue;
    const uint32_t storage = v.b;
    if (storage == kInput || storage == kOutput) {
      if (v.builtin != kNone) {
        if (storage == kOutput && v.builtin == kBuiltInFragDepth) out.writes_depth = true;
        continue;
      }
      if (v.location == kNone) continue;
      if (v.location >= 32) return fail(error, "a location over 31: " + v.name);
      (storage == kInput ? out.inputs : out.outputs) |= 1u << v.location;
      continue;
    }
    if (v.set == kNone) {
      if (v.binding != kNone) return fail(error, "a binding without a set: " + v.name);
      continue;
    }
    if (v.binding == kNone) return fail(error, "a set without a binding: " + v.name);
    Id* type = pointee(v);
    if (!type) return fail(error, "a resource with no pointer type: " + v.name);
    if (v.set == kSetSharedMemory) {
      if (v.binding != 0) return fail(error, "set 0 binding " + std::to_string(v.binding) + " (the EDRAM buffer)");
      if (type->op == kOpTypeArray) {  // of a device whose storage buffers are smaller than the guest memory
        Id* length = id(type->b);
        out.memory_parts = length && length->op == kOpConstant ? length->a : 0;
        type = id(type->a);
        if (!type || (out.memory_parts != 2 && out.memory_parts != 4)) {
          return fail(error, "the guest memory split into " + std::to_string(out.memory_parts) + " buffers");
        }
      }
      if (type->op != kOpTypeStruct || (storage != kStorageBuffer && storage != kUniform)) {
        return fail(error, "the guest memory is not a buffer: " + v.name);
      }
      out.shared_memory = true;
      out.shared_memory_writable = !type->member0_non_writable;
    } else if (v.set == kSetConstants) {
      const bool previous = v.binding == kConstantsPrevious && out.stage == ShaderStage::kVertex &&
                            v.name == "xe_uniform_float_constants_previous";
      if ((v.binding >= kConstantsCount && !previous) || storage != kUniform || type->op != kOpTypeStruct) {
        return fail(error, "an unknown constant buffer: " + v.name);
      }
      if (out.constants & (1u << v.binding)) return fail(error, "a constant binding twice: " + v.name);
      out.constants |= 1u << v.binding;
      if (v.binding == kConstantsFloatVertex || v.binding == kConstantsFloatPixel) {
        if ((v.binding == kConstantsFloatVertex) != (out.stage == ShaderStage::kVertex)) {
          return fail(error, "the float constants of the other stage: " + v.name);
        }
        Id* array = id(type->a);
        Id* length = array && array->op == kOpTypeArray ? id(array->b) : nullptr;
        if (!length || length->op != kOpConstant || !length->a) return fail(error, "float constants with no size");
        out.float_constants = length->a;
      }
    } else if (v.set == kSetTexturesVertex || v.set == kSetTexturesPixel) {
      if (v.set != texture_set) return fail(error, "textures of the other stage: " + v.name);
      if (storage != kUniformConstant) return fail(error, "a texture binding that is not a handle: " + v.name);
      if (type->op == kOpTypeImage) {
        TextureBinding t;
        if (!parse_texture(v.name, t)) return fail(error, "a texture name the translator does not give: " + v.name);
        t.binding = v.binding;
        const bool arrayed = type->b != 0;
        const bool fits = t.dimension == TextureDimension::k2D     ? type->a == kDim2D && arrayed
                          : t.dimension == TextureDimension::k3D   ? type->a == kDim3D && !arrayed
                                                                   : type->a == kDimCube && !arrayed;
        if (!fits) return fail(error, "a texture whose name and type disagree: " + v.name);
        out.textures.push_back(t);
      } else if (type->op == kOpTypeSampler) {
        SamplerBinding s;
        if (!parse_sampler(v.name, s)) return fail(error, "a sampler name the translator does not give: " + v.name);
        s.binding = v.binding;
        out.samplers.push_back(s);
      } else {
        return fail(error, "a resource of a texture set that is neither image nor sampler: " + v.name);
      }
    } else {
      return fail(error, "descriptor set " + std::to_string(v.set) + ": " + v.name);
    }
  }

  // The translator's order: textures at 0 to T minus 1 in the order it met them, samplers after them.
  std::sort(out.textures.begin(), out.textures.end(),
            [](const TextureBinding& a, const TextureBinding& b) { return a.binding < b.binding; });
  std::sort(out.samplers.begin(), out.samplers.end(),
            [](const SamplerBinding& a, const SamplerBinding& b) { return a.binding < b.binding; });
  for (size_t i = 0; i < out.textures.size(); ++i) {
    if (out.textures[i].binding != i) return fail(error, "texture bindings with a gap or twice");
  }
  for (size_t i = 0; i < out.samplers.size(); ++i) {
    if (out.samplers[i].binding != out.textures.size() + i) return fail(error, "sampler bindings out of order");
  }
  for (const TextureBinding& t : out.textures) out.texture_mask |= 1u << (t.fetch_constant & 31);
  for (const SamplerBinding& s : out.samplers) out.sampler_mask |= 1u << (s.fetch_constant & 31);
  return true;
}

}  // namespace bf::render::draw
