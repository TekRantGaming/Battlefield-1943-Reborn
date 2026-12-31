// A SPIR-V module in the making: see module_builder.h.

#include "module_builder.h"

#include <algorithm>
#include <bit>
#include <cstring>
#include <utility>

namespace bf_shaders::translate {

namespace {

uint32_t FirstWord(size_t words, uint32_t code) { return uint32_t(words) << 16 | code; }

uint32_t HashOf(uint32_t code, uint32_t type, std::span<const uint32_t> operands) {
  uint32_t hash = (code ^ type << 16) * 0x9E3779B1u;
  for (const uint32_t word : operands) hash = (std::rotl(hash, 13) ^ word) * 0x9E3779B1u;
  return hash ^ hash >> 15;
}

}  // namespace

void ModuleBuilder::put_string(std::vector<uint32_t>& out, const char* text) {
  const size_t length = std::strlen(text), at = out.size();
  out.resize(at + length / 4 + 1, 0);  // with its nul, whole words
  for (size_t i = 0; i < length; ++i) out[at + i / 4] |= uint32_t(uint8_t(text[i])) << (8 * (i % 4));
}

// The head.

Id ModuleBuilder::import(const char* name) {
  const size_t at = imports_.size();
  const Id id = reserve();
  imports_.push_back(0);
  imports_.push_back(id);
  put_string(imports_, name);
  imports_[at] = FirstWord(imports_.size() - at, OpExtInstImport);
  if (!glsl_set_) glsl_set_ = id;
  return id;
}

void ModuleBuilder::entry_point(uint32_t execution_model, const char* name, std::span<const Id> interface) {
  const size_t at = entry_points_.size();
  entry_points_.push_back(0);
  entry_points_.push_back(execution_model);
  entry_points_.push_back(function_);
  put_string(entry_points_, name);
  entry_points_.insert(entry_points_.end(), interface.begin(), interface.end());
  entry_points_[at] = FirstWord(entry_points_.size() - at, OpEntryPoint);
}

void ModuleBuilder::execution_mode(ExecutionMode mode, std::initializer_list<uint32_t> values) {
  execution_modes_.push_back(FirstWord(3 + values.size(), OpExecutionMode));
  execution_modes_.push_back(function_);
  execution_modes_.push_back(mode);
  execution_modes_.insert(execution_modes_.end(), values);
}

void ModuleBuilder::execution_mode_id(ExecutionMode mode, std::initializer_list<Id> values) {
  execution_modes_.push_back(FirstWord(3 + values.size(), OpExecutionModeId));
  execution_modes_.push_back(function_);
  execution_modes_.push_back(mode);
  execution_modes_.insert(execution_modes_.end(), values);
}

void ModuleBuilder::float_rules_each() {
  float_rules_each_ = true;
  capability(kCapabilityFloatControls2);
  extension("SPV_KHR_float_controls2");
}

// Types and constants.

Id ModuleBuilder::global(Op code, Id type, std::span<const uint32_t> operands) {
  const Id id = reserve();
  define(id, code, type, uint32_t(globals_.size()));
  globals_.push_back(FirstWord(2 + (type != 0) + operands.size(), code));
  if (type) globals_.push_back(type);
  globals_.push_back(id);
  globals_.insert(globals_.end(), operands.begin(), operands.end());
  return id;
}

// Where a type or constant stands in the table, or the empty place it would get.
ModuleBuilder::Known& ModuleBuilder::place_of(uint32_t hash, Op code, Id type, std::span<const uint32_t> operands) {
  const uint32_t head = FirstWord(2 + (type != 0) + operands.size(), code);
  for (size_t i = hash;; ++i) {
    Known& known = known_[i & (known_.size() - 1)];
    if (!known.id) return known;
    if (known.hash != hash) continue;
    const uint32_t* words = globals_.data() + known.at;
    if (words[0] != head || (type && words[1] != type)) continue;
    if (std::equal(operands.begin(), operands.end(), words + 2 + (type != 0))) return known;
  }
}

void ModuleBuilder::remember(Known& place, const Known& known) {
  place = known;
  if (2 * ++known_count_ < known_.size()) return;
  std::vector<Known> wider(2 * known_.size());
  for (const Known& k : known_) {
    if (!k.id) continue;
    size_t i = k.hash & (wider.size() - 1);
    while (wider[i].id) i = (i + 1) & (wider.size() - 1);
    wider[i] = k;
  }
  known_ = std::move(wider);
}

Id ModuleBuilder::known_global(Op code, Id type, std::span<const uint32_t> operands) {
  const uint32_t hash = HashOf(code, type, operands);
  Known& place = place_of(hash, code, type, operands);
  if (place.id) return place.id;
  const uint32_t at = uint32_t(globals_.size());
  const Id id = global(code, type, operands);
  remember(place, {id, hash, at});
  return id;
}

Id ModuleBuilder::type_void() { return void_ ? void_ : void_ = global(OpTypeVoid, 0, {}); }
Id ModuleBuilder::type_bool() { return bool_ ? bool_ : bool_ = global(OpTypeBool, 0, {}); }
Id ModuleBuilder::type_sampler() { return sampler_ ? sampler_ : sampler_ = global(OpTypeSampler, 0, {}); }

Id ModuleBuilder::type_int(bool is_signed) {
  Id& id = is_signed ? int_ : uint_;
  const uint32_t operands[] = {32, is_signed ? 1u : 0u};
  return id ? id : id = global(OpTypeInt, 0, operands);
}

Id ModuleBuilder::type_float() {
  const uint32_t operands[] = {32};
  return float_ ? float_ : float_ = global(OpTypeFloat, 0, operands);
}

Id ModuleBuilder::type_vector(Id component, uint32_t count) {
  const uint32_t operands[] = {component, count};
  return known_global(OpTypeVector, 0, operands);
}

Id ModuleBuilder::type_array(Id element, Id length, bool always_new) {
  const uint32_t operands[] = {element, length};
  if (!always_new) return known_global(OpTypeArray, 0, operands);
  const uint32_t hash = HashOf(OpTypeArray, 0, operands);
  Known& place = place_of(hash, OpTypeArray, 0, operands);
  const uint32_t at = uint32_t(globals_.size());
  const Id id = global(OpTypeArray, 0, operands);
  if (!place.id) remember(place, {id, hash, at});  // one asked for later without `always_new` finds the first
  return id;
}

Id ModuleBuilder::type_runtime_array(Id element) {
  const uint32_t operands[] = {element};
  return global(OpTypeRuntimeArray, 0, operands);
}

Id ModuleBuilder::type_struct(std::span<const Id> members, const char* text) {
  const Id id = global(OpTypeStruct, 0, members);
  name(id, text);
  return id;
}

Id ModuleBuilder::type_pointer(StorageClass storage, Id pointee) {
  const uint32_t operands[] = {storage, pointee};
  return known_global(OpTypePointer, 0, operands);
}

Id ModuleBuilder::type_function(Id result) {
  const uint32_t operands[] = {result};
  return known_global(OpTypeFunction, 0, operands);
}

Id ModuleBuilder::type_image(Id sampled, Dim dim, bool arrayed) {
  // Not a depth image, not multisampled, used with a sampler, no format.
  const uint32_t operands[] = {sampled, dim, 0, arrayed ? 1u : 0u, 0, 1, 0};
  return known_global(OpTypeImage, 0, operands);
}

Id ModuleBuilder::type_sampled_image(Id image) {
  const uint32_t operands[] = {image};
  return known_global(OpTypeSampledImage, 0, operands);
}

Id ModuleBuilder::constant_bool(bool value) {
  return known_global(value ? OpConstantTrue : OpConstantFalse, type_bool(), {});
}

Id ModuleBuilder::constant_scalar(Id type, uint32_t bits) {
  const uint32_t operands[] = {bits};
  return known_global(OpConstant, type, operands);
}

Id ModuleBuilder::constant_float(float value) { return constant_scalar(type_float(), std::bit_cast<uint32_t>(value)); }

Id ModuleBuilder::constant_composite(Id type, std::span<const Id> members) {
  return known_global(OpConstantComposite, type, members);
}

bool ModuleBuilder::is_constant(Id id) const {
  const uint32_t code = op_of(id);
  return code >= OpConstantTrue && code <= OpConstantComposite;
}

uint32_t ModuleBuilder::type_components(Id type) const {
  return op_of(type) == OpTypeVector ? globals_[defined_[type].at + 3] : 1;
}

// Names and decorations.

void ModuleBuilder::name(Id id, const char* text) {
  const size_t at = names_.size();
  names_.push_back(0);
  names_.push_back(id);
  put_string(names_, text);
  names_[at] = FirstWord(names_.size() - at, OpName);
}

void ModuleBuilder::member_name(Id type, uint32_t member, const char* text) {
  const size_t at = names_.size();
  names_.push_back(0);
  names_.push_back(type);
  names_.push_back(member);
  put_string(names_, text);
  names_[at] = FirstWord(names_.size() - at, OpMemberName);
}

void ModuleBuilder::decorate(Id id, Decoration decoration, std::initializer_list<uint32_t> values) {
  decorations_.push_back(FirstWord(3 + values.size(), OpDecorate));
  decorations_.push_back(id);
  decorations_.push_back(decoration);
  decorations_.insert(decorations_.end(), values);
}

void ModuleBuilder::decorate_member(Id type, uint32_t member, Decoration decoration,
                                    std::initializer_list<uint32_t> values) {
  decorations_.push_back(FirstWord(4 + values.size(), OpMemberDecorate));
  decorations_.push_back(type);
  decorations_.push_back(member);
  decorations_.push_back(decoration);
  decorations_.insert(decorations_.end(), values);
}

Id ModuleBuilder::variable(StorageClass storage, Id type, const char* text, Id initializer) {
  const Id pointer = type_pointer(storage, type), id = reserve();
  define(id, OpVariable, pointer, 0);
  std::vector<uint32_t>& out = storage == kFunction ? first_->variables : globals_;
  out.push_back(FirstWord(initializer ? 5 : 4, OpVariable));
  out.push_back(pointer);
  out.push_back(id);
  out.push_back(storage);
  if (initializer) out.push_back(initializer);
  if (text) name(id, text);
  return id;
}

// The function and its instructions.

Id ModuleBuilder::begin_function(const char* text) {
  function_type_ = type_function(type_void());
  function_ = reserve();
  first_ = here_ = &new_block();
  name(function_, text);
  return function_;
}

Id ModuleBuilder::op_as(Id result, Op code, Id type, std::span<const uint32_t> operands) {
  define(result, code, type, 0);
  std::vector<uint32_t>& out = here_->code;
  out.push_back(FirstWord(3 + operands.size(), code));
  out.push_back(type);
  out.push_back(result);
  out.insert(out.end(), operands.begin(), operands.end());
  return result;
}

void ModuleBuilder::put(Op code, std::span<const uint32_t> operands) {
  std::vector<uint32_t>& out = here_->code;
  out.push_back(FirstWord(1 + operands.size(), code));
  out.insert(out.end(), operands.begin(), operands.end());
  if (code >= OpBranch && code <= OpUnreachable) here_->terminated = true;
}

Id ModuleBuilder::glsl(Glsl function, Id type, std::initializer_list<Id> operands) {
  const Id id = reserve();
  define(id, OpExtInst, type, 0);
  std::vector<uint32_t>& out = here_->code;
  out.push_back(FirstWord(5 + operands.size(), OpExtInst));
  out.push_back(type);
  out.push_back(id);
  out.push_back(glsl_set_);
  out.push_back(function);
  out.insert(out.end(), operands);
  return id;
}

Id ModuleBuilder::exact(Op code, Id type, std::initializer_list<Id> operands, bool may_lose_sign) {
  const Id id = op(code, type, operands);
  if (float_rules_each_) {
    decorate(id, kFastMathMode, {may_lose_sign ? kFastNoSignedZero : kFastNothing});
  } else {
    decorate(id, kNoContraction);
  }
  return id;
}

Id ModuleBuilder::exact(Glsl function, Id type, std::initializer_list<Id> operands) {
  const Id id = glsl(function, type, operands);
  if (float_rules_each_) {
    decorate(id, kFastMathMode, {kFastNothing});
  } else {
    decorate(id, kNoContraction);
  }
  return id;
}

Id ModuleBuilder::access_chain(StorageClass storage, Id base, std::span<const Id> indices) {
  Id type = pointee(type_of(base));
  for (const Id index : indices) {
    const uint32_t* words = globals_.data() + defined_[type].at;
    // A structure's member is named by a constant. Of an array and a vector every element has the one type.
    type = op_of(type) == OpTypeStruct ? words[2 + globals_[defined_[index].at + 3]] : words[2];
  }
  type = type_pointer(storage, type);
  const Id id = reserve();
  define(id, OpAccessChain, type, 0);
  std::vector<uint32_t>& out = here_->code;
  out.push_back(FirstWord(4 + indices.size(), OpAccessChain));
  out.push_back(type);
  out.push_back(id);
  out.push_back(base);
  out.insert(out.end(), indices.begin(), indices.end());
  return id;
}

Id ModuleBuilder::swizzle(Id type, Id source, std::span<const uint32_t> components) {
  if (components.size() == 1) return extract(source, type, components[0]);
  uint32_t operands[6] = {source, source};
  std::copy(components.begin(), components.end(), operands + 2);
  return op(OpVectorShuffle, type, std::span(operands, 2 + components.size()));
}

Id ModuleBuilder::smear(Id scalar, Id type) {
  const uint32_t count = type_components(type);
  if (count == 1) return scalar;
  const uint32_t operands[] = {scalar, scalar, scalar, scalar};
  return op(OpCompositeConstruct, type, std::span(operands, count));
}

// Control flow.

void ModuleBuilder::branch(Block& to) {
  put(OpBranch, {to.label});
  here_->successors.push_back(&to);
}

void ModuleBuilder::branch_if(Id condition, Block& yes, Block& no, std::initializer_list<uint32_t> weights) {
  uint32_t operands[5] = {condition, yes.label, no.label};
  std::copy(weights.begin(), weights.end(), operands + 3);
  put(OpBranchConditional, std::span(operands, 3 + weights.size()));
  here_->successors.push_back(&yes);
  here_->successors.push_back(&no);
}

void ModuleBuilder::selection_merge(Block& merge, uint32_t control) {
  put(OpSelectionMerge, {merge.label, control});
  here_->merge = &merge;
}

void ModuleBuilder::loop_merge(Block& merge, Block& continue_target, uint32_t control) {
  put(OpLoopMerge, {merge.label, continue_target.label, control});
  here_->merge = &merge;
  here_->continue_target = &continue_target;
}

void ModuleBuilder::return_if_open() {
  if (!here_->terminated) put(OpReturn, {});
}

// The finished module.

std::vector<uint32_t> ModuleBuilder::finish() {
  std::vector<uint32_t> out = {kMagic, version_, generator_, last_id_ + 1, 0};
  for (const uint32_t c : capabilities_) out.insert(out.end(), {FirstWord(2, OpCapability), c});
  for (const std::string& name : extensions_) {
    const size_t at = out.size();
    out.push_back(0);
    put_string(out, name.c_str());
    out[at] = FirstWord(out.size() - at, OpExtension);
  }
  auto add = [&](const std::vector<uint32_t>& words) { out.insert(out.end(), words.begin(), words.end()); };
  add(imports_);
  out.insert(out.end(), {FirstWord(3, OpMemoryModel), 0, 1});  // logical, GLSL450
  add(entry_points_);
  add(execution_modes_);
  add(names_);
  add(decorations_);
  add(globals_);
  out.insert(out.end(), {FirstWord(5, OpFunction), void_, function_, 0, function_type_});

  // The blocks in an order a person can read: a merge block and a continue block come after everything that leads
  // to them, and what nothing leads to is written only where a structure needs it.
  auto visit = [&](auto& self, Block& block, bool by_branch) -> void {
    if (by_branch) block.reachable = true;
    if (block.visited || block.delayed) return;
    out.insert(out.end(), {FirstWord(2, OpLabel), block.label});
    add(block.variables);
    add(block.code);
    block.visited = true;
    if (block.merge) block.merge->delayed = true;
    if (block.continue_target) block.continue_target->delayed = true;
    if (by_branch) {
      for (Block* next : block.successors) self(self, *next, true);
    }
    for (Block* late : {block.continue_target, block.merge}) {
      if (!late) continue;
      late->delayed = false;
      self(self, *late, late->reachable);
    }
  };
  visit(visit, *first_, true);
  out.push_back(FirstWord(1, OpFunctionEnd));
  return out;
}

// if and switch.

If::If(ModuleBuilder& b, Id condition, uint32_t control, uint32_t then_weight, uint32_t else_weight)
    : b_(b), condition_(condition), control_(control), then_weight_(then_weight), else_weight_(else_weight),
      header_(&b.block()), then_(&b.new_block()), merge_(&b.new_block()), then_parent_(header_->label),
      else_parent_(header_->label) {
  b.go_to(*then_);
}

void If::begin_else(bool to_merge) {
  if (to_merge && !b_.block().terminated) {
    then_parent_ = b_.block().label;
    b_.branch(*merge_);
  }
  else_ = &b_.new_block();
  b_.go_to(*else_);
}

void If::end(bool to_merge) {
  if (to_merge && !b_.block().terminated) {
    (else_ ? else_parent_ : then_parent_) = b_.block().label;
    b_.branch(*merge_);
  }
  b_.go_to(*header_);
  b_.selection_merge(*merge_, control_);
  ModuleBuilder::Block& other = else_ ? *else_ : *merge_;
  if (then_weight_ || else_weight_) {
    b_.branch_if(condition_, *then_, other, {then_weight_, else_weight_});
  } else {
    b_.branch_if(condition_, *then_, other);
  }
  b_.go_to(*merge_);
}

Id If::phi(Id then_value, Id else_value) {
  return b_.op(OpPhi, b_.type_of(then_value), {then_value, then_parent_, else_value, else_parent_});
}

Switch::Switch(ModuleBuilder& b, Id selector, uint32_t control)
    : b_(b), selector_(selector), control_(control), header_(&b.block()), merge_(&b.new_block()) {}

void Switch::end_case() {
  if (in_case_ && !b_.block().terminated) b_.branch(*merge_);
  in_case_ = false;
}

void Switch::begin_case(uint32_t value) {
  end_case();
  ModuleBuilder::Block& block = b_.new_block();
  cases_.push_back(value);
  cases_.push_back(block.label);
  header_->successors.push_back(&block);
  b_.go_to(block);
  in_case_ = true;
}

void Switch::end() {
  end_case();
  b_.go_to(*header_);
  b_.selection_merge(*merge_, control_);
  std::vector<uint32_t> operands = {selector_, merge_->label};
  operands.insert(operands.end(), cases_.begin(), cases_.end());
  b_.put(OpSwitch, operands);
  header_->successors.push_back(merge_);
  b_.go_to(*merge_);
}

}  // namespace bf_shaders::translate
