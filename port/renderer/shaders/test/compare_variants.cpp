// Our motion, snow and tint shaders (variants.h) against NativeXRenderer's own (spirv_patch.cpp of the private copy of
// Reborn 0.4.8.12), word for word, for every translation of a prepared set. Built and run by run.py.
//
//   compare_variants <prepared set> [<folder for some of the modules, for spirv-val>]
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#include "../prepared_set.h"
#include "../variants.h"
#include "module_folder.h"

// NativeXRenderer's, as its spirv_patch.h declares them.
namespace native_x_renderer::spirv {
std::vector<uint32_t> MakeMotionVertexShader(const uint32_t* words, size_t word_count, uint32_t previous_location,
                                             uint32_t current_location);
std::vector<uint32_t> MakeSnowPixelShader(const uint32_t* words, size_t word_count, const float weights[3],
                                          float cover_gain, float cover_most, float shade_power, float shade_least);
std::vector<uint32_t> MakeTintPixelShader(const uint32_t* words, size_t word_count, uint32_t fetch_constant);
}  // namespace native_x_renderer::spirv

namespace nxr = native_x_renderer::spirv;

namespace {

unsigned long long g_equal = 0, g_differ = 0;

struct Count {
  const char* name;
  unsigned made = 0, not_possible = 0, differ = 0;
};

void compare(Count& count, const std::vector<uint32_t>& ours, const std::vector<uint32_t>& theirs,
             const bf_shaders::TranslationKey& key) {
  if (ours == theirs) {
    ++g_equal;
    ++(ours.empty() ? count.not_possible : count.made);
    return;
  }
  ++g_differ;
  if (count.differ++ < 5) {
    size_t at = 0;
    while (at < ours.size() && at < theirs.size() && ours[at] == theirs[at]) ++at;
    std::printf("%s: shader %016llX modification %016llX differs at word %zu (%zu words, theirs %zu)\n", count.name,
                (unsigned long long)key.hash, (unsigned long long)key.modification, at, ours.size(), theirs.size());
  }
}

void keep(const std::filesystem::path& folder, const char* name, const bf_shaders::TranslationKey& key,
          const std::vector<uint32_t>& module) {
  if (folder.empty() || module.empty()) return;
  char file[80];
  std::snprintf(file, sizeof(file), "%s_%016llX_%016llX.spv", name, (unsigned long long)key.hash,
                (unsigned long long)key.modification);
  bf_shaders::test::put_module(folder, file, module);
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) return 2;
  bf_shaders::PreparedSet set;
  std::string error;
  if (!set.Read(argv[1], &error)) {
    std::printf("%s\n", error.c_str());
    return 1;
  }
  std::filesystem::path folder;
  if (argc > 2) std::filesystem::create_directories(folder = argv[2]);

  Count motion{"motion vertex shader"}, old_places{"motion vertex shader at 30 and 31"}, snow{"snow pixel shader"},
      tint{"tint pixel shader"};
  unsigned wrong_binding = 0;
  for (const auto& [key, spirv] : set.records()) {
    std::vector<uint32_t> words(spirv.size() / 4);
    std::memcpy(words.data(), spirv.data(), words.size() * 4);
    keep(folder, "plain", key, words);
    if (key.type == uint8_t(bf_shaders::ShaderType::kVertex)) {
      const std::vector<uint32_t> ours = bf_shaders::MakeMotionVertexShader(words.data(), words.size());
      compare(motion, ours, nxr::MakeMotionVertexShader(words.data(), words.size(), 24, 25), key);
      compare(old_places, bf_shaders::MakeMotionVertexShader(words.data(), words.size(), 30, 31),
              nxr::MakeMotionVertexShader(words.data(), words.size(), 30, 31), key);
      keep(folder, "motion", key, ours);
      // A binding of the caller's choice changes one word: the binding.
      bf_shaders::MotionBinding free, fixed;
      bf_shaders::MakeMotionVertexShader(words.data(), words.size(), 24, 25, &free);
      fixed.binding = 40;
      const std::vector<uint32_t> placed = bf_shaders::MakeMotionVertexShader(words.data(), words.size(), 24, 25, &fixed);
      size_t changed = 0;
      for (size_t i = 0; i < ours.size() && i < placed.size(); ++i) {
        if (ours[i] == placed[i]) continue;
        ++changed;
        if (ours[i] != free.binding || placed[i] != 40) ++wrong_binding;
      }
      if (placed.size() != ours.size() || (!ours.empty() && (changed != 1 || fixed.set != free.set))) ++wrong_binding;
    } else {
      const std::vector<uint32_t> ours = bf_shaders::MakeSnowPixelShader(words.data(), words.size());
      const bf_shaders::SnowLook look;
      compare(snow, ours,
              nxr::MakeSnowPixelShader(words.data(), words.size(), look.weights, 0.6f, 0.9f, 0.3f, 0.45f), key);
      keep(folder, "snow", key, ours);
      for (uint32_t fetch = 0; fetch < 32; ++fetch) {
        const std::vector<uint32_t> tinted = bf_shaders::MakeTintPixelShader(words.data(), words.size(), fetch);
        compare(tint, tinted, nxr::MakeTintPixelShader(words.data(), words.size(), fetch), key);
        if (fetch == key.hash % 4) keep(folder, "tint", key, tinted);
      }
    }
  }
  for (const Count& c : {motion, old_places, snow, tint}) {
    std::printf("%s: %u made, %u not possible, %u differ from NativeXRenderer's\n", c.name, c.made, c.not_possible,
                c.differ);
  }
  std::printf("a motion shader's binding chosen by the caller: %u wrong\n", wrong_binding);
  if (!folder.empty()) bf_shaders::test::say_modules();
  std::printf("variants: %llu equal word for word, %llu differ\n", g_equal, g_differ);
  return g_differ || wrong_binding || !motion.made || !snow.made || !tint.made ? 1 : 0;
}
