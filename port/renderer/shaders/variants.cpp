// Shaders made from a finished translation: see variants.h, also for the notice of NativeXRenderer.
#include "variants.h"

#include <algorithm>
#include <cstring>
#include <map>
#include <string>
#include <unordered_map>
#include <unordered_set>

#include "spirv_module.h"

namespace bf_shaders {

namespace {

using namespace spirv;

uint32_t bits_of(float value) {
  uint32_t bits;
  std::memcpy(&bits, &value, sizeof(bits));
  return bits;
}

// What the changes need to know of a module's declarations.
struct Declarations {
  uint32_t type_void = 0, type_bool = 0, type_int = 0, type_uint = 0, type_float = 0, type_vec3 = 0, type_vec4 = 0;
  uint32_t glsl = 0;                // the import of GLSL.std.450
  uint32_t entry_point = 0;         // the function of the last entry point
  uint32_t fragment_entry_point = 0;
  size_t first_function = 0;        // where the declarations end
  std::unordered_map<uint32_t, uint32_t> function_types;
  std::unordered_map<uint32_t, std::string> names;
  struct Pointer {
    uint32_t storage = 0, pointee = 0;
  };
  std::unordered_map<uint32_t, Pointer> pointers;
  std::map<uint32_t, uint32_t> variables;  // variable -> its pointer type
  std::unordered_map<uint32_t, std::vector<uint32_t>> structs;
  std::unordered_map<uint32_t, uint32_t> sets, bindings, locations;
  struct Member {
    uint32_t structure = 0, index = 0;
    bool found = false;
  };
  Member position;     // the member decorated as the built in position
  Member soft_shadow;  // the member of that name

  bool read(const uint32_t* words, size_t word_count) {
    return ForEach(words, word_count, [this](const Instruction& i) { note(i); });
  }

  void note(const Instruction& i) {
    switch (i.op()) {
      case OpExtInstImport:
        if (i.count >= 3 && i.string(1) == "GLSL.std.450") glsl = i.operand(0);
        break;
      case OpEntryPoint:
        if (i.count < 3) break;
        entry_point = i.operand(1);
        if (i.operand(0) == kExecutionModelFragment) fragment_entry_point = i.operand(1);
        break;
      case OpName:
        if (i.count >= 3) names[i.operand(0)] = i.string(1);
        break;
      case OpMemberName:
        if (i.count >= 4 && i.string(2) == "soft_shadow") soft_shadow = {i.operand(0), i.operand(1), true};
        break;
      case OpTypeVoid: type_void = i.operand(0); break;
      case OpTypeBool: type_bool = i.operand(0); break;
      case OpTypeFloat:
        if (i.operand(1) == 32) type_float = i.operand(0);
        break;
      case OpTypeInt:
        if (i.operand(1) != 32) break;
        if (!type_int) type_int = i.operand(0);  // the first of either sign
        if (!i.operand(2)) type_uint = i.operand(0);
        break;
      case OpTypeVector:
        if (!type_float || i.operand(1) != type_float) break;
        if (i.operand(2) == 3) type_vec3 = i.operand(0);
        if (i.operand(2) == 4) type_vec4 = i.operand(0);
        break;
      case OpTypeStruct: structs[i.operand(0)].assign(i.words + 2, i.words + i.count); break;
      case OpTypePointer:
        if (i.count >= 4) pointers[i.operand(0)] = {i.operand(1), i.operand(2)};
        break;
      case OpVariable:
        if (i.count >= 4) variables[i.operand(1)] = i.operand(0);
        break;
      case OpDecorate:
        if (i.count < 4) break;
        if (i.operand(1) == kDescriptorSet) sets[i.operand(0)] = i.operand(2);
        if (i.operand(1) == kBinding) bindings[i.operand(0)] = i.operand(2);
        if (i.operand(1) == kLocation) locations[i.operand(0)] = i.operand(2);
        break;
      case OpMemberDecorate:
        if (i.count >= 5 && i.operand(2) == kBuiltIn && i.operand(3) == kBuiltInPosition) {
          position = {i.operand(0), i.operand(1), true};
        }
        break;
      case OpFunction:
        if (!first_function) first_function = i.at;
        if (i.count >= 5) function_types[i.operand(1)] = i.operand(3);
        break;
      default: break;
    }
  }

  // What a variable of a storage class points to, 0 for another class.
  uint32_t pointee(uint32_t variable, uint32_t storage) const {
    const auto type = variables.find(variable);
    if (type == variables.end()) return 0;
    const auto pointer = pointers.find(type->second);
    return pointer != pointers.end() && pointer->second.storage == storage ? pointer->second.pointee : 0;
  }
  uint32_t named(std::string_view name) const {
    for (const auto& [id, text] : names) {
      if (text == name) return id;
    }
    return 0;
  }
};

// Types and constants the changes add at the end of a module's declarations.
class Additions : public Writer {
 public:
  explicit Additions(uint32_t& bound) : bound_(bound) {}
  uint32_t vector3(Declarations& d) {
    if (!d.type_vec3) add(OpTypeVector, {d.type_vec3 = bound_++, d.type_float, 3});
    return d.type_vec3;
  }
  uint32_t unsigned_int(Declarations& d) {
    if (!d.type_uint) add(OpTypeInt, {d.type_uint = bound_++, 32, 0});
    return d.type_uint;
  }
  uint32_t constant(uint32_t type, uint32_t value) {
    const uint32_t id = bound_++;
    add(OpConstant, {type, id, value});
    return id;
  }

 private:
  uint32_t& bound_;
};

}  // namespace

std::vector<uint32_t> MakeMotionVertexShader(const uint32_t* words, size_t word_count, uint32_t previous_location,
                                             uint32_t current_location, MotionBinding* binding_out) {
  Declarations d;
  if (word_count < kHeaderWords || words[1] < 0x00010400 || !d.read(words, word_count)) return {};

  const uint32_t constants = d.named("xe_uniform_float_constants");
  const auto block = d.structs.find(d.pointee(constants, kUniform));
  const auto constants_set = d.sets.find(constants);
  const auto entry_type = d.function_types.find(d.entry_point);
  if (block == d.structs.end() || block->second.size() != 1 || constants_set == d.sets.end() || !d.position.found ||
      entry_type == d.function_types.end() || !d.type_void || !d.type_bool || !d.type_vec4 || !d.type_int) {
    return {};
  }
  uint32_t position = 0;
  for (const auto& [variable, type] : d.variables) {
    const uint32_t output = d.pointee(variable, kOutput);
    if (!output) continue;
    if (output == d.position.structure) position = variable;
    const auto location = d.locations.find(variable);
    if (location != d.locations.end() &&
        (location->second == previous_location || location->second == current_location)) {
      return {};
    }
  }
  if (!position) return {};

  const uint32_t set = constants_set->second;
  uint32_t binding = binding_out ? binding_out->binding : kNextFreeBinding;
  if (binding == kNextFreeBinding) {
    binding = 0;
    for (const auto& [variable, variable_set] : d.sets) {
      const auto used = d.bindings.find(variable);
      if (variable_set == set && used != d.bindings.end()) binding = std::max(binding, used->second + 1);
    }
  }

  uint32_t bound = words[kBoundWord];
  const uint32_t block_previous = bound++, block_pointer = bound++, constants_previous = bound++;
  const uint32_t bool_pointer = bound++, yes = bound++, no = bound++, use_previous = bound++;
  const uint32_t output_pointer = bound++, output_previous = bound++, output_current = bound++;
  const uint32_t position_index = bound++, new_entry = bound++;

  // The module again in its sections (specification, 2.4). A load of a float constant becomes both loads and a choice
  // between them by a private flag, which the new entry point sets around its two calls.
  Writer preamble, debug, processed, annotations, globals, functions;
  std::unordered_map<uint32_t, uint32_t> twins;  // a pointer into the constants -> the same into the last frame's
  bool in_functions = false, possible = true;
  ForEach(words, word_count, [&](const Instruction& i) {
    if (!possible) return;
    in_functions |= i.op() == OpFunction;
    if (in_functions) {
      if ((i.op() == OpAccessChain || i.op() == OpInBoundsAccessChain) && i.count >= 4 && i.operand(2) == constants) {
        const uint32_t twin = bound++;
        functions.copy(i);
        functions.copy_with(i, {{1, twin}, {2, constants_previous}});
        twins[i.operand(1)] = twin;
        return;
      }
      if (i.op() == OpLoad && i.count >= 4 && twins.count(i.operand(2))) {
        const uint32_t now = bound++, before = bound++, flag = bound++;
        functions.copy_with(i, {{1, now}});
        functions.copy_with(i, {{1, before}, {2, twins[i.operand(2)]}});
        functions.add(OpLoad, {d.type_bool, flag, use_previous});
        functions.add(OpSelect, {i.operand(0), i.operand(1), flag, before, now});
        return;
      }
      for (uint32_t n = 0; n < i.operands(); ++n) {
        // Another use of the constants, or a literal number of the same value: no motion shader, which is safe.
        if (i.operand(n) == constants || twins.count(i.operand(n))) possible = false;
      }
      functions.copy(i);
      return;
    }
    switch (i.op()) {
      case OpCapability: case OpExtension: case OpExtInstImport: case OpMemoryModel: preamble.copy(i); break;
      case OpEntryPoint: {
        // Since SPIR-V 1.4 the interface names every global variable the entry point uses.
        const size_t at = preamble.words.size();
        preamble.copy_with(i, {{1, new_entry}});
        preamble.words.insert(preamble.words.end(),
                              {constants_previous, use_previous, output_previous, output_current});
        preamble.words[at] = uint32_t(preamble.words.size() - at) << 16 | OpEntryPoint;
        break;
      }
      case OpExecutionMode: case OpExecutionModeId:
        preamble.copy_with(i, {{0, i.operand(0) == d.entry_point ? new_entry : i.operand(0)}});
        break;
      case OpSourceContinued: case OpSource: case OpSourceExtension: case OpName: case OpMemberName: case OpString:
        debug.copy(i);
        break;
      case OpModuleProcessed: processed.copy(i); break;
      case OpDecorate: case OpMemberDecorate: case OpDecorationGroup: case OpGroupDecorate: case OpGroupMemberDecorate:
      case OpDecorateId: case OpDecorateString: case OpMemberDecorateString:
        annotations.copy(i);
        break;
      default: globals.copy(i); break;
    }
  });
  if (!possible || twins.empty()) return {};

  debug.name(block_previous, "XeFloatConstantsPrevious");
  debug.name(constants_previous, "xe_uniform_float_constants_previous");
  debug.name(output_previous, "xe_out_motion_previous");
  debug.name(output_current, "xe_out_motion_current");
  annotations.add(OpDecorate, {block_previous, kBlock});
  annotations.add(OpMemberDecorate, {block_previous, 0, kOffset, 0});
  annotations.add(OpDecorate, {constants_previous, kDescriptorSet, set});
  annotations.add(OpDecorate, {constants_previous, kBinding, binding});
  annotations.add(OpDecorate, {output_previous, kLocation, previous_location});
  annotations.add(OpDecorate, {output_current, kLocation, current_location});
  // The array type and its stride are the first block's.
  globals.add(OpTypeStruct, {block_previous, block->second[0]});
  globals.add(OpTypePointer, {block_pointer, kUniform, block_previous});
  globals.add(OpVariable, {block_pointer, constants_previous, kUniform});
  globals.add(OpTypePointer, {bool_pointer, kPrivate, d.type_bool});
  globals.add(OpConstantTrue, {d.type_bool, yes});
  globals.add(OpConstantFalse, {d.type_bool, no});
  globals.add(OpVariable, {bool_pointer, use_previous, kPrivate, no});
  globals.add(OpTypePointer, {output_pointer, kOutput, d.type_vec4});
  globals.add(OpVariable, {output_pointer, output_previous, kOutput});
  globals.add(OpVariable, {output_pointer, output_current, kOutput});
  globals.add(OpConstant, {d.type_int, position_index, d.position.index});

  const uint32_t label = bound++, call_previous = bound++, call_current = bound++, position_pointer = bound++;
  const uint32_t position_previous = bound++, position_current = bound++;
  functions.add(OpFunction, {d.type_void, new_entry, 0, entry_type->second});
  functions.add(OpLabel, {label});
  functions.add(OpStore, {use_previous, yes});
  functions.add(OpFunctionCall, {d.type_void, call_previous, d.entry_point});
  functions.add(OpAccessChain, {output_pointer, position_pointer, position, position_index});
  functions.add(OpLoad, {d.type_vec4, position_previous, position_pointer});
  functions.add(OpStore, {output_previous, position_previous});
  functions.add(OpStore, {use_previous, no});
  functions.add(OpFunctionCall, {d.type_void, call_current, d.entry_point});
  functions.add(OpLoad, {d.type_vec4, position_current, position_pointer});
  functions.add(OpStore, {output_current, position_current});
  functions.add(OpReturn, {});
  functions.add(OpFunctionEnd, {});

  std::vector<uint32_t> module(words, words + kHeaderWords);
  module[kBoundWord] = bound;
  for (const Writer* section : {&preamble, &debug, &processed, &annotations, &globals, &functions}) {
    module.insert(module.end(), section->words.begin(), section->words.end());
  }
  if (binding_out) *binding_out = {set, binding};
  return module;
}

std::vector<uint32_t> MakeSnowPixelShader(const uint32_t* words, size_t word_count, const SnowLook& look) {
  Declarations d;
  if (!d.read(words, word_count)) return {};
  if (!d.fragment_entry_point || !d.type_float || !d.type_vec4 || !d.glsl || !d.first_function) return {};
  uint32_t output = 0;
  for (const auto& [variable, location] : d.locations) {
    if (location == 0 && d.pointee(variable, kOutput) == d.type_vec4) output = variable;
  }
  if (!output) return {};  // a shader that writes only depth

  uint32_t bound = words[kBoundWord];
  Additions more(bound);
  const uint32_t vec3 = more.vector3(d);
  const auto number = [&](float value) { return more.constant(d.type_float, bits_of(value)); };
  const uint32_t weight[3] = {number(look.weights[0]), number(look.weights[1]), number(look.weights[2])};
  const uint32_t white[3] = {number(0.90f), number(0.93f), number(0.98f)};  // snow, a little blue
  const uint32_t gain = number(look.cover_gain), most = number(look.cover_most), power = number(look.shade_power);
  const uint32_t least = number(look.shade_least), zero = number(0.0f), one = number(1.0f), tiny = number(1e-3f);
  const uint32_t weights = bound++, snow = bound++;
  more.add(OpConstantComposite, {vec3, weights, weight[0], weight[1], weight[2]});
  more.add(OpConstantComposite, {vec3, snow, white[0], white[1], white[2]});

  Writer out;
  out.words.reserve(word_count + more.words.size() + 64);
  out.words.assign(words, words + kHeaderWords);
  bool in_entry_point = false, changed = false;
  ForEach(words, word_count, [&](const Instruction& i) {
    if (i.at == d.first_function) out.words.insert(out.words.end(), more.words.begin(), more.words.end());
    if (i.op() == OpFunction) in_entry_point = i.operand(1) == d.fragment_entry_point;
    if (in_entry_point && i.op() == OpReturn) {
      const uint32_t value = bound++, rgb = bound++, brightness = bound++, alpha = bound++, gained = bound++;
      const uint32_t added = bound++, cover = bound++, divisor = bound++, own = bound++, positive = bound++;
      const uint32_t raised = bound++, clamped = bound++, shade = bound++, amount = bound++, colour = bound++;
      const uint32_t result = bound++;
      const uint32_t f = d.type_float;
      out.add(OpLoad, {d.type_vec4, value, output});
      out.add(OpVectorShuffle, {vec3, rgb, value, value, 0, 1, 2});
      out.add(OpDot, {f, brightness, rgb, weights});
      out.add(OpCompositeExtract, {f, alpha, value, 3});
      out.add(OpFMul, {f, gained, brightness, gain});
      out.add(OpExtInst, {f, added, d.glsl, kFMin, gained, most});
      out.add(OpExtInst, {f, cover, d.glsl, kFMax, alpha, added});
      out.add(OpExtInst, {f, divisor, d.glsl, kFMax, cover, tiny});
      out.add(OpFDiv, {f, own, brightness, divisor});
      out.add(OpExtInst, {f, positive, d.glsl, kFMax, own, zero});
      out.add(OpExtInst, {f, raised, d.glsl, kPow, positive, power});
      out.add(OpExtInst, {f, clamped, d.glsl, kFClamp, raised, zero, one});
      out.add(OpExtInst, {f, shade, d.glsl, kFMix, least, one, clamped});
      out.add(OpFMul, {f, amount, shade, cover});
      out.add(OpVectorTimesScalar, {vec3, colour, snow, amount});
      out.add(OpCompositeConstruct, {d.type_vec4, result, colour, cover});
      out.add(OpStore, {output, result});
      changed = true;
    }
    if (i.op() == OpFunctionEnd) in_entry_point = false;
    out.copy(i);
  });
  if (!changed) return {};
  out.words[kBoundWord] = bound;
  return out.words;
}

std::vector<uint32_t> MakeTintPixelShader(const uint32_t* words, size_t word_count, uint32_t fetch_constant) {
  Declarations d;
  if (!d.read(words, word_count)) return {};
  const std::string prefix = "xe_texture" + std::to_string(fetch_constant) + "_";
  uint32_t system = 0;
  std::unordered_set<uint32_t> textures, images, sampled;
  for (const auto& [variable, type] : d.variables) {
    const auto name = d.names.find(variable);
    if (name == d.names.end()) continue;
    if (name->second == "xe_uniform_system_constants") system = variable;
    if (name->second.compare(0, prefix.size(), prefix) == 0) textures.insert(variable);
  }
  if (!d.type_float || !d.type_vec4 || !d.glsl || !system || !d.soft_shadow.found || textures.empty() ||
      !d.first_function) {
    return {};
  }

  uint32_t bound = words[kBoundWord];
  Additions more(bound);
  const uint32_t vec3 = more.vector3(d), uint = more.unsigned_int(d);
  const uint32_t member = bound++, row_index = bound++, pointer_type = bound++;
  more.add(OpConstant, {uint, member, d.soft_shadow.index});
  more.add(OpConstant, {uint, row_index, 3});
  more.add(OpTypePointer, {pointer_type, kUniform, d.type_vec4});

  Writer out;
  out.words.reserve(word_count + more.words.size() + 256);
  out.words.assign(words, words + kHeaderWords);
  bool changed = false;
  ForEach(words, word_count, [&](const Instruction& i) {
    if (i.at == d.first_function) out.words.insert(out.words.end(), more.words.begin(), more.words.end());
    bool of_texture = false;
    switch (i.op()) {
      case OpLoad:
        if (i.count >= 4 && textures.count(i.operand(2))) images.insert(i.operand(1));
        break;
      case OpSampledImage:
        if (i.count >= 5 && images.count(i.operand(2))) sampled.insert(i.operand(1));
        break;
      case OpImageSampleImplicitLod: case OpImageSampleExplicitLod: case OpImageSampleProjImplicitLod:
      case OpImageSampleProjExplicitLod:
        of_texture = i.count >= 5 && sampled.count(i.operand(2));
        break;
      case OpImageFetch: of_texture = i.count >= 5 && images.count(i.operand(2)); break;
      default: break;
    }
    if (!of_texture || i.operand(0) != d.type_vec4) {
      out.copy(i);
      return;
    }
    // The sample gets an id of its own, and what uses it finds the changed one under the old id.
    const uint32_t raw = bound++, pointer = bound++, row = bound++, rgb = bound++, target = bound++;
    const uint32_t amount = bound++, amounts = bound++, mixed = bound++;
    out.copy_with(i, {{1, raw}});
    out.add(OpAccessChain, {pointer_type, pointer, system, member, row_index});
    out.add(OpLoad, {d.type_vec4, row, pointer});
    out.add(OpVectorShuffle, {vec3, rgb, raw, raw, 0, 1, 2});
    out.add(OpVectorShuffle, {vec3, target, row, row, 0, 1, 2});
    out.add(OpCompositeExtract, {d.type_float, amount, row, 3});
    out.add(OpCompositeConstruct, {vec3, amounts, amount, amount, amount});
    out.add(OpExtInst, {vec3, mixed, d.glsl, kFMix, rgb, target, amounts});
    out.add(OpVectorShuffle, {d.type_vec4, i.operand(1), mixed, raw, 0, 1, 2, 6});
    changed = true;
  });
  if (!changed) return {};
  out.words[kBoundWord] = bound;
  return out.words;
}

std::vector<uint32_t> MakeWaterPixelShader(const uint32_t* words, size_t word_count, uint32_t input_location) {
  Declarations d;
  if (!d.read(words, word_count)) return {};
  const uint32_t system = d.named("xe_uniform_system_constants");
  uint32_t input = 0, output = 0;
  for (const auto& [variable, location] : d.locations) {
    if (location == input_location && d.type_vec4 && d.pointee(variable, kInput) == d.type_vec4) input = variable;
    if (location == 0 && d.type_vec4 && d.pointee(variable, kOutput) == d.type_vec4) output = variable;
  }
  if (!d.fragment_entry_point || !d.type_float || !d.glsl || !d.first_function || !system || !d.soft_shadow.found || !input ||
      !output) {
    return {};
  }

  uint32_t bound = words[kBoundWord];
  Additions more(bound);
  const uint32_t vec3 = more.vector3(d), uint = more.unsigned_int(d), vec4 = d.type_vec4, f = d.type_float;
  const uint32_t member = more.constant(uint, d.soft_shadow.index), pointer_type = bound++;
  const uint32_t row_index[3] = {more.constant(uint, 1), more.constant(uint, 2), more.constant(uint, 3)};
  more.add(OpTypePointer, {pointer_type, kUniform, vec4});
  const uint32_t one = more.constant(f, bits_of(1.0f)), zero = more.constant(f, 0), parts = more.constant(f, bits_of(2048.0f));
  const uint32_t ones3 = bound++, ones4 = bound++;
  more.add(OpConstantComposite, {vec3, ones3, one, one, one});
  more.add(OpConstantComposite, {vec4, ones4, one, one, one, one});

  Writer out;
  out.words.reserve(word_count + more.words.size() + 256);
  out.words.assign(words, words + kHeaderWords);
  bool in_entry_point = false, changed = false;
  ForEach(words, word_count, [&](const Instruction& i) {
    if (i.at == d.first_function) out.words.insert(out.words.end(), more.words.begin(), more.words.end());
    if (i.op() == OpFunction) in_entry_point = i.operand(1) == d.fragment_entry_point;
    if (in_entry_point && i.op() == OpReturn) {
      const auto made = [&](uint32_t op, uint32_t type, std::initializer_list<uint32_t> operands) {
        const uint32_t id = bound++;
        std::vector<uint32_t> all = {type, id};
        all.insert(all.end(), operands);
        out.words.push_back(uint32_t(all.size() + 1) << 16 | op);
        out.words.insert(out.words.end(), all.begin(), all.end());
        return id;
      };
      const auto row = [&](int at) { return made(OpLoad, vec4, {made(OpAccessChain, pointer_type, {system, member, row_index[at]})}); };
      const uint32_t given = made(OpLoad, vec4, {input});
      const uint32_t at = made(OpVectorTimesScalar, vec4, {made(OpVectorShuffle, vec4, {given, given, 0, 1, 0, 1}), parts});
      // How far within the two places of a row the pixel is, in 2048ths and one more; less than 0 outside of both.
      const auto within = [&](uint32_t two) {
        const uint32_t begin = made(OpExtInst, vec4, {d.glsl, kFloor, two});
        const uint32_t size = made(OpVectorTimesScalar, vec4, {made(OpExtInst, vec4, {d.glsl, kFract, two}), parts});
        const uint32_t from = made(OpFSub, vec4, {at, begin}), left = made(OpFSub, vec4, {size, from});
        const uint32_t least = made(OpFAdd, vec4, {made(OpExtInst, vec4, {d.glsl, kFMin, from, left}), ones4});
        uint32_t of[4];
        for (uint32_t n = 0; n < 4; ++n) of[n] = made(OpCompositeExtract, f, {least, n});
        const uint32_t first = made(OpExtInst, f, {d.glsl, kFMin, of[0], of[1]});
        return made(OpExtInst, f, {d.glsl, kFMax, first, made(OpExtInst, f, {d.glsl, kFMin, of[2], of[3]})});
      };
      const uint32_t first = within(row(1)), second = within(row(2));
      const uint32_t inside = made(OpExtInst, f, {d.glsl, kStep, zero, made(OpExtInst, f, {d.glsl, kFMax, first, second})});
      const uint32_t amounts = made(OpCompositeConstruct, vec3, {inside, inside, inside});
      const uint32_t light = row(0), factor = made(OpVectorShuffle, vec3, {light, light, 0, 1, 2});
      const uint32_t by = made(OpExtInst, vec3, {d.glsl, kFMix, ones3, factor, amounts});
      const uint32_t value = made(OpLoad, vec4, {output});
      const uint32_t colour = made(OpFMul, vec3, {made(OpVectorShuffle, vec3, {value, value, 0, 1, 2}), by});
      out.add(OpStore, {output, made(OpVectorShuffle, vec4, {colour, value, 0, 1, 2, 6})});
      changed = true;
    }
    if (i.op() == OpFunctionEnd) in_entry_point = false;
    out.copy(i);
  });
  if (!changed) return {};
  out.words[kBoundWord] = bound;
  return out.words;
}

}  // namespace bf_shaders
