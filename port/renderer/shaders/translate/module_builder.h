// A SPIR-V module in the making, for our shader translator (translator.h).
//
// Our own writing of what the SDK's translator uses of glslang's module builder (SPIRV/SpvBuilder.h, its notice is in
// NOTICE.md). It gives ids in the same order, finds the same types and constants again and writes the blocks in the
// same order, so the modules are the same byte for byte. Everything is kept as finished words: a block is one vector,
// not an object per instruction.
//
// A block that no branch reaches is left out of the module, as there. Standard C++20 only.
#pragma once

#include <cstdint>
#include <deque>
#include <initializer_list>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "../spirv_module.h"

namespace bf_shaders::translate {

using namespace spirv;

using Id = uint32_t;  // 0 is no id

class ModuleBuilder {
 public:
  struct Block {
    Id label = 0;
    std::vector<uint32_t> variables;  // the function's variables, in its first block
    std::vector<uint32_t> code;       // everything after the label
    std::vector<Block*> successors;   // in the order the branches name them
    Block* merge = nullptr;           // of the block's structured selection or loop
    Block* continue_target = nullptr;
    bool terminated = false;
    // For the order of the blocks (finish).
    bool visited = false, delayed = false, reachable = false;
  };

  ModuleBuilder(uint32_t version, uint32_t generator) : version_(version), generator_(generator) {}

  Id reserve() { return ++last_id_; }

  // The module's head.
  void capability(Capability c) { capabilities_.insert(c); }
  void extension(const char* name) { extensions_.insert(name); }
  Id import(const char* name);
  void entry_point(uint32_t execution_model, const char* name, std::span<const Id> interface);
  void execution_mode(ExecutionMode mode, std::initializer_list<uint32_t> values = {});
  void execution_mode_id(ExecutionMode mode, std::initializer_list<Id> values);
  // From here on every float operation says for itself what the driver may do with it. Without this the module only says
  // which ones must not be fused, and what SignedZeroInfNanPreserve asks holds for all of them. The function's execution
  // mode kFastMathDefault goes with it.
  void float_rules_each();

  // Types. The same type asked for again is the same id, except structures, arrays asked for as new and arrays
  // without a length.
  Id type_void();
  Id type_bool();
  Id type_int(bool is_signed);
  Id type_float();
  Id type_vector(Id component, uint32_t count);
  Id type_array(Id element, Id length, bool always_new);
  Id type_runtime_array(Id element);
  Id type_struct(std::span<const Id> members, const char* name);
  Id type_pointer(StorageClass storage, Id pointee);
  Id type_function(Id result);
  Id type_image(Id sampled, Dim dim, bool arrayed);
  Id type_sampler();
  Id type_sampled_image(Id image);

  // Constants. The same constant asked for again is the same id.
  Id constant_bool(bool value);
  Id constant_int(int32_t value) { return constant_scalar(type_int(true), uint32_t(value)); }
  Id constant_uint(uint32_t value) { return constant_scalar(type_int(false), value); }
  Id constant_float(float value);
  Id constant_composite(Id type, std::span<const Id> members);
  Id constant_composite(Id type, std::initializer_list<Id> members) {
    return constant_composite(type, std::span(members.begin(), members.size()));
  }

  // Names and decorations.
  void name(Id id, const char* text);
  void member_name(Id type, uint32_t member, const char* text);
  void decorate(Id id, Decoration decoration, std::initializer_list<uint32_t> values = {});
  void decorate_member(Id type, uint32_t member, Decoration decoration, std::initializer_list<uint32_t> values = {});

  // What is known of an id.
  Id type_of(Id id) const { return defined_[id].type; }
  uint32_t op_of(Id id) const { return defined_[id].op; }
  bool is_constant(Id id) const;
  Id pointee(Id pointer_type) const { return globals_[defined_[pointer_type].at + 3]; }
  // Components of a scalar or vector type, and of a value.
  uint32_t type_components(Id type) const;
  uint32_t components(Id value) const { return type_components(type_of(value)); }
  Id scalar_type(Id type) const { return op_of(type) == OpTypeVector ? globals_[defined_[type].at + 2] : type; }

  Id variable(StorageClass storage, Id type, const char* name, Id initializer = 0);

  // The one function, without parameters and without a result, and its blocks.
  Id begin_function(const char* name);
  Id function() const { return function_; }
  Block& block() { return *here_; }           // where instructions go
  void go_to(Block& block) { here_ = &block; }
  Block& new_block() {
    Block& block = blocks_.emplace_back();
    block.label = reserve();
    return block;
  }

  // Instructions at the end of the current block. `op` gives the result's id, `put` has no result.
  Id op(Op code, Id type, std::span<const uint32_t> operands) { return op_as(reserve(), code, type, operands); }
  Id op(Op code, Id type, std::initializer_list<uint32_t> operands) {
    return op_as(reserve(), code, type, std::span(operands.begin(), operands.size()));
  }
  // With an id reserved before.
  Id op_as(Id result, Op code, Id type, std::span<const uint32_t> operands);
  void put(Op code, std::span<const uint32_t> operands);
  void put(Op code, std::initializer_list<uint32_t> operands) { put(code, std::span(operands.begin(), operands.size())); }

  // An instruction of the GLSL.std.450 set that `import` brought first.
  Id glsl(Glsl function, Id type, std::initializer_list<Id> operands);
  // A float operation the driver may not fuse with another. `may_lose_sign`: with float_rules_each, the sign of its zero
  // is the driver's.
  Id exact(Op code, Id type, std::initializer_list<Id> operands, bool may_lose_sign = false);
  Id exact(Glsl function, Id type, std::initializer_list<Id> operands);

  Id load(Id pointer) { return op(OpLoad, pointee(type_of(pointer)), {pointer}); }
  void store(Id value, Id pointer) { put(OpStore, {pointer, value}); }
  Id access_chain(StorageClass storage, Id base, std::span<const Id> indices);
  Id access_chain(StorageClass storage, Id base, std::initializer_list<Id> indices) {
    return access_chain(storage, base, std::span(indices.begin(), indices.size()));
  }
  Id extract(Id composite, Id type, uint32_t index) { return op(OpCompositeExtract, type, {composite, index}); }
  Id insert(Id object, Id composite, Id type, uint32_t index) {
    return op(OpCompositeInsert, type, {object, composite, index});
  }
  // One component is taken out, more are shuffled.
  Id swizzle(Id type, Id source, std::span<const uint32_t> components);
  Id swizzle(Id type, Id source, std::initializer_list<uint32_t> components) {
    return swizzle(type, source, std::span(components.begin(), components.size()));
  }
  // A scalar in every component of a type. A scalar type gives the scalar itself.
  Id smear(Id scalar, Id type);
  Id select(Id type, Id condition, Id yes, Id no) { return op(OpSelect, type, {condition, yes, no}); }

  // Control flow.
  void branch(Block& to);
  void branch_if(Id condition, Block& yes, Block& no, std::initializer_list<uint32_t> weights = {});
  void selection_merge(Block& merge, uint32_t control);
  void loop_merge(Block& merge, Block& continue_target, uint32_t control);
  void return_if_open();

  // The finished module.
  std::vector<uint32_t> finish();

 private:
  struct Defined {
    uint32_t op = 0;
    Id type = 0;
    uint32_t at = 0;  // of types and constants: the first word in globals_
  };
  struct Known {
    Id id = 0;  // 0: an empty place
    uint32_t hash = 0;
    uint32_t at = 0;  // the first word in globals_
  };

  Id global(Op code, Id type, std::span<const uint32_t> operands);
  Id known_global(Op code, Id type, std::span<const uint32_t> operands);
  Known& place_of(uint32_t hash, Op code, Id type, std::span<const uint32_t> operands);
  void remember(Known& place, const Known& known);
  Id constant_scalar(Id type, uint32_t bits);
  void define(Id id, uint32_t code, Id type, uint32_t at) {
    if (id >= defined_.size()) defined_.resize(id + 256);
    defined_[id] = {code, type, at};
  }
  static void put_string(std::vector<uint32_t>& out, const char* text);

  uint32_t version_, generator_;
  Id last_id_ = 0;
  Id glsl_set_ = 0;
  bool float_rules_each_ = false;
  Id void_ = 0, bool_ = 0, int_ = 0, uint_ = 0, float_ = 0, sampler_ = 0;
  std::set<uint32_t> capabilities_;
  std::set<std::string> extensions_;
  std::vector<uint32_t> imports_, entry_points_, execution_modes_, names_, decorations_, globals_;
  // The types and constants made so far, by what they say: a table a power of two long, at most half full.
  std::vector<Known> known_ = std::vector<Known>(512);
  size_t known_count_ = 0;
  std::vector<Defined> defined_ = std::vector<Defined>(1024);
  std::deque<Block> blocks_;
  Block* first_ = nullptr;
  Block* here_ = nullptr;
  Id function_ = 0, function_type_ = 0;
};

// if (condition) { ... } else { ... }, structured. The first part is open after the constructor.
class If {
 public:
  // Weights tell the driver how often each part runs. 0 and 0 tell nothing.
  If(ModuleBuilder& b, Id condition, uint32_t control, uint32_t then_weight = 0, uint32_t else_weight = 0);
  // `to_merge` false: the first part does not end at the merge block (it left the function's normal way).
  void begin_else(bool to_merge = true);
  void end(bool to_merge = true);
  // At the merge block, right after `end`: the first value when the first part ran, else the second.
  Id phi(Id then_value, Id else_value);

 private:
  ModuleBuilder& b_;
  Id condition_;
  uint32_t control_, then_weight_, else_weight_;
  ModuleBuilder::Block *header_, *then_, *else_ = nullptr, *merge_;
  Id then_parent_, else_parent_;
};

// switch (selector) without a default, structured.
class Switch {
 public:
  Switch(ModuleBuilder& b, Id selector, uint32_t control);
  void begin_case(uint32_t value);
  void end();

 private:
  void end_case();

  ModuleBuilder& b_;
  Id selector_;
  uint32_t control_;
  ModuleBuilder::Block *header_, *merge_;
  std::vector<uint32_t> cases_;
  bool in_case_ = false;
};

}  // namespace bf_shaders::translate
