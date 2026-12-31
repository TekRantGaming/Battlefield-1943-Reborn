// The test of what a translated shader binds (task T-0041, item 3): our read_shader_info against SPIRV-Cross's
// reflection, on every translation of a prepared set of T-0043 (the game's own shaders, translated by the SDK).
//
// SPIRV-Cross is the library DiligentCore reflects NativeXRenderer's shaders with today (the copy in its ThirdParty
// folder, under local/reborn, never committed), called through spirv_cross_reference.cc (reference_reflect.h). For each module both must find the same stage, the same guest
// memory binding and whether it is written, the same constant buffers, the same size of the float constants, the
// same textures and samplers at the same bindings (our names of them equal to the module's names, our dimension
// equal to the image type's), the same input and output locations and the same depth output.
//
// Usage: test_shader_info --set <file.bfps>. Exit code 0 when every module agrees.
#include "../src/shader_info.h"
#include "../../shaders/prepared_set.h"

#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "reference_reflect.h"

using namespace bf::render::draw;

namespace {

int g_failures = 0;
uint64_t g_checks = 0;

void expect(bool ok, const std::string& what, uint64_t hash) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    if (g_failures <= 40) std::printf("FAIL %016llX: %s\n", (unsigned long long)hash, what.c_str());
  }
}

}  // namespace

int main(int argc, char** argv) {
  const char* path = nullptr;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--set") && i + 1 < argc) path = argv[++i];
  }
  if (!path) {
    std::printf("usage: test_shader_info --set <file.bfps>\n");
    return 2;
  }
  bf_shaders::PreparedSet set;
  std::string error;
  if (!set.Read(path, &error)) {
    std::printf("FAIL the set: %s\n", error.c_str());
    return 2;
  }
  uint64_t vertex = 0, pixel = 0, textures = 0, samplers = 0, depth = 0, writable = 0, refused = 0;
  uint32_t most_textures = 0, most_floats = 0;
  std::map<uint32_t, uint64_t> constant_sets;
  for (const auto& [key, bytes] : set.records()) {
    std::vector<uint32_t> words(bytes.size() / 4);
    std::memcpy(words.data(), bytes.data(), words.size() * 4);
    ShaderInfo ours;
    std::string why;
    const bool read = read_shader_info(words.data(), words.size(), ours, &why);
    expect(read, "read: " + why, key.hash);
    if (!read) {
      ++refused;
      continue;
    }

    // The reference.
    test::ReferenceInfo ref;
    std::string ref_error;
    const bool reflected = test::reference_reflect(words.data(), words.size(), ref, &ref_error);
    expect(reflected, "SPIRV-Cross: " + ref_error, key.hash);
    if (!reflected) continue;
    const ShaderStage stage = ref.stage == 1 ? ShaderStage::kVertex : ref.stage == 2 ? ShaderStage::kPixel
                                                                                     : ShaderStage::kNone;
    expect(ours.stage == stage, "stage", key.hash);
    expect(uint32_t(ours.stage == ShaderStage::kPixel) == key.type, "stage and key", key.hash);

    expect(ref.storage_buffers.size() <= 1 && (ref.storage_buffers.empty() || ref.storage_buffers[0] == 0),
           "the only storage buffer is set 0 binding 0", key.hash);
    const bool shared = !ref.storage_buffers.empty();
    expect(ours.shared_memory == shared, "guest memory bound", key.hash);
    expect(ours.shared_memory_writable == (shared && !ref.storage_non_writable), "guest memory written", key.hash);

    uint32_t constants = 0;
    for (uint32_t at : ref.uniform_buffers) {
      expect(at >> 16 == kSetConstants, "constants in set 1", key.hash);
      constants |= 1u << (at & 0xFFFF);
    }
    expect(ref.float_constants_one_array, "float constants are one array", key.hash);
    expect(ours.constants == constants, "constant buffers", key.hash);
    expect(ours.float_constants == ref.float_constants, "float constant count", key.hash);
    ++constant_sets[constants];

    // Textures and samplers by binding.
    std::map<uint32_t, const test::ReferenceHandle*> handles;
    const uint32_t texture_set = stage == ShaderStage::kVertex ? kSetTexturesVertex : kSetTexturesPixel;
    for (const test::ReferenceHandle& h : ref.handles) {
      expect(h.set == texture_set, "textures and samplers in the stage's set", key.hash);
      expect(handles.emplace(h.binding, &h).second, "one resource a binding", key.hash);
    }
    expect(!ref.other_resources, "no other kind of resource", key.hash);
    expect(handles.size() == ours.textures.size() + ours.samplers.size(), "texture and sampler count", key.hash);
    for (const TextureBinding& t : ours.textures) {
      auto found = handles.find(t.binding);
      const bool there = found != handles.end() && found->second->image;
      expect(there, "a texture at its binding", key.hash);
      if (!there) continue;
      const test::ReferenceHandle& h = *found->second;
      expect(texture_name(t) == h.name, "texture name " + h.name, key.hash);
      const bool fits = t.dimension == TextureDimension::k2D   ? h.dim == 1 && h.arrayed
                        : t.dimension == TextureDimension::k3D ? h.dim == 2 && !h.arrayed
                                                               : h.dim == 3 && !h.arrayed;
      expect(fits, "texture dimension", key.hash);
    }
    for (const SamplerBinding& s : ours.samplers) {
      auto found = handles.find(s.binding);
      const bool there = found != handles.end() && !found->second->image;
      expect(there, "a sampler at its binding", key.hash);
      if (there) expect(sampler_name(s) == found->second->name, "sampler name " + found->second->name, key.hash);
    }

    expect(ours.inputs == ref.inputs, "input locations", key.hash);
    expect(ours.outputs == ref.outputs, "output locations", key.hash);
    expect(ours.writes_depth == ref.writes_depth, "depth output", key.hash);

    (stage == ShaderStage::kVertex ? vertex : pixel) += 1;
    textures += ours.textures.size();
    samplers += ours.samplers.size();
    depth += ours.writes_depth;
    writable += ours.shared_memory_writable;
    if (ours.textures.size() > most_textures) most_textures = uint32_t(ours.textures.size());
    if (ours.float_constants > most_floats) most_floats = ours.float_constants;
  }
  std::printf("shader info: %zu modules (%llu vertex, %llu pixel), %llu refused, %llu textures (at most %u in one), "
              "%llu samplers, at most %u float constants, %llu write depth, %llu write guest memory\n",
              set.size(), (unsigned long long)vertex, (unsigned long long)pixel, (unsigned long long)refused,
              (unsigned long long)textures, most_textures, (unsigned long long)samplers, most_floats,
              (unsigned long long)depth, (unsigned long long)writable);
  for (const auto& [mask, count] : constant_sets) {
    std::printf("  constant buffers 0x%02X: %llu modules\n", mask, (unsigned long long)count);
  }
  std::printf("test_shader_info: %llu checks, %d failures\n", (unsigned long long)g_checks, g_failures);
  return g_failures ? 1 : 0;
}
