// What SPIRV-Cross's reflection finds in a module, for test_shader_info.cpp (task T-0041). reference_reflect.h says
// why this file is not a .cpp. run.py builds it with SPIRV-Cross from the main checkout's local/reborn.
#include "reference_reflect.h"

#include "spirv_cross.hpp"

namespace bf::render::draw::test {

bool reference_reflect(const uint32_t* words, size_t count, ReferenceInfo& out, std::string* error) {
  out = ReferenceInfo();
  try {
    spirv_cross::Compiler compiler(words, count);
    const spv::ExecutionModel model = compiler.get_execution_model();
    out.stage = model == spv::ExecutionModelVertex ? 1 : model == spv::ExecutionModelFragment ? 2 : 0;
    const spirv_cross::ShaderResources r = compiler.get_shader_resources();
    auto decoration = [&](spirv_cross::ID id, spv::Decoration d) { return compiler.get_decoration(id, d); };
    auto place = [&](spirv_cross::ID id) {
      return decoration(id, spv::DecorationDescriptorSet) << 16 | decoration(id, spv::DecorationBinding);
    };
    for (const auto& b : r.storage_buffers) {
      out.storage_buffers.push_back(place(b.id));
      out.storage_non_writable = compiler.get_member_decoration(b.base_type_id, 0, spv::DecorationNonWritable) != 0;
    }
    for (const auto& b : r.uniform_buffers) {
      const uint32_t at = place(b.id);
      out.uniform_buffers.push_back(at);
      if (at == (1u << 16 | 1) || at == (1u << 16 | 2)) {
        const spirv_cross::SPIRType& block = compiler.get_type(b.base_type_id);
        const spirv_cross::SPIRType& array = compiler.get_type(block.member_types[0]);
        out.float_constants_one_array = array.array.size() == 1 && array.array_size_literal[0];
        if (array.array.size() == 1) out.float_constants = array.array[0];
      }
    }
    for (const auto& b : r.separate_images) {
      ReferenceHandle h;
      h.set = decoration(b.id, spv::DecorationDescriptorSet);
      h.binding = decoration(b.id, spv::DecorationBinding);
      h.name = compiler.get_name(b.id);
      h.image = true;
      const spirv_cross::SPIRType& type = compiler.get_type(b.type_id);
      h.dim = uint32_t(type.image.dim);
      h.arrayed = type.image.arrayed;
      out.handles.push_back(h);
    }
    for (const auto& b : r.separate_samplers) {
      ReferenceHandle h;
      h.set = decoration(b.id, spv::DecorationDescriptorSet);
      h.binding = decoration(b.id, spv::DecorationBinding);
      h.name = compiler.get_name(b.id);
      out.handles.push_back(h);
    }
    out.other_resources = !r.sampled_images.empty() || !r.storage_images.empty() || !r.push_constant_buffers.empty() ||
                          !r.atomic_counters.empty() || !r.acceleration_structures.empty() ||
                          !r.subpass_inputs.empty();
    for (const auto& b : r.stage_inputs) out.inputs |= 1u << decoration(b.id, spv::DecorationLocation);
    for (const auto& b : r.stage_outputs) out.outputs |= 1u << decoration(b.id, spv::DecorationLocation);
    for (const auto& b : r.builtin_outputs) out.writes_depth |= b.builtin == spv::BuiltInFragDepth;
  } catch (const std::exception& e) {
    if (error) *error = e.what();
    return false;
  }
  return true;
}

}  // namespace bf::render::draw::test
