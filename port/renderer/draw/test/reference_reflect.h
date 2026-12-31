// The reference of test_shader_info.cpp: what SPIRV-Cross's reflection finds in a module (task T-0041, item 3).
//
// The implementation, spirv_cross_reference.cc, includes SPIRV-Cross, which lies only in the main checkout's
// local/reborn (DiligentCore's copy, the library NativeXRenderer's shaders are reflected with today). The compile
// check cannot reach local/ outside the SDK, so that file is not a .cpp: run.py builds it with SPIRV-Cross.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace bf::render::draw::test {

struct ReferenceHandle {
  uint32_t set = 0, binding = 0;
  std::string name;
  bool image = false;     // a sampled image; else a sampler
  uint32_t dim = 0;       // SPIR-V's Dim of an image
  bool arrayed = false;
};

struct ReferenceInfo {
  int stage = 0;  // 1 vertex, 2 fragment, 0 anything else
  std::vector<uint32_t> storage_buffers;  // set << 16 | binding of each
  bool storage_non_writable = false;      // member 0 of the last storage buffer is NonWritable
  std::vector<uint32_t> uniform_buffers;  // set << 16 | binding of each
  uint32_t float_constants = 0;           // the array length of member 0 of binding 1 or 2 of set 1
  bool float_constants_one_array = true;
  std::vector<ReferenceHandle> handles;   // separate images and samplers
  bool other_resources = false;           // combined or storage images, push constants, and so on
  uint32_t inputs = 0, outputs = 0;       // location bits of the stage inputs and outputs
  bool writes_depth = false;              // a FragDepth builtin output
};

// False when SPIRV-Cross refuses the module (`error` says why).
bool reference_reflect(const uint32_t* words, size_t count, ReferenceInfo& out, std::string* error);

}  // namespace bf::render::draw::test
