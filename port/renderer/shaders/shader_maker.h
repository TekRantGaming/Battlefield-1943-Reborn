// The shaders of a run, made in the program when they are first asked for: no ReXGlue, and no file of prepared shaders.
//
// The maker keeps the microcode and the analysis of every shader it was given, by key, and translates any form of them
// with our own translator (translate/). A renderer that has a PreparedSet needs three calls:
//
//   maker.Create(ConfigFor(device, scale, scale, soft_shadow_fetch_constant), &error);   // once the device is there
//   set.SetConfig(maker.config_text(), maker.config_hash());  set.SetSource(&maker);
//   maker.Add({type, hash}, microcode, bytes);   // where a draw's microcode is hashed. A known shader costs one look
//
// From then on the set's Find and FindAnalysis answer for all of them. A translation takes about 0.6 ms on one thread
// (VERIFIED, the mean of the game's shaders), so what a match first meets can be made at the draw. A start gives the
// maker the shaders of the storage (shader_store.h), which Reborn's shader_prep.cpp fills at a first start, and makes
// their translations beforehand (MakeAll). The renderer's pipeline threads may call Translate themselves.
//
// With a store (SetStore) each shader and translation that was not known before is kept on disk for the next start.
//
// Threads: Add, AddList, Analysis and Translate may be called by several at once. Create belongs to the start.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <shared_mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "prepared_set.h"
#include "shader_list.h"
#include "translate/translator.h"
#include "translator_config.h"

namespace bf_shaders {

class ShaderMaker final : public ShaderSource {
 public:
  // Forgets every shader. False with an `error` for a configuration our translator does not make shaders for.
  bool Create(const TranslatorConfig& config, std::string* error);
  const TranslatorConfig& config() const { return config_; }
  const std::string& config_text() const { return config_text_; }
  uint64_t config_hash() const { return config_hash_; }

  // The microcode of a shader as guest memory has it (big endian dwords); it is copied and analyzed. The caller has
  // made the key's hash from these bytes (keys.h). True when the shader is known now, also from before. False with an
  // `error` for bytes that are no program: the shader is refused from then on.
  bool Add(const ShaderKey& key, const void* microcode, size_t bytes, std::string* error = nullptr);
  // Every shader of a list. Returns how many are no program.
  size_t AddList(const ShaderList& list);

  // Who keeps new shaders and the translations that draws ask for (a ShaderStore; null: nobody). It must stay until
  // another is set. Before the first draw, and after the list of the store itself was added.
  void SetStore(ShaderKeeper* store) { store_ = store; }

  Answer Analysis(const ShaderKey& key, ShaderAnalysis& out) const override;
  // For a draw: the translation is kept in the store too.
  Answer Translate(const TranslationKey& key, std::vector<uint8_t>& spirv) const override;
  // The same with words, why a translation was refused, and nothing for the store.
  Answer Translate(const TranslationKey& key, std::vector<uint32_t>& spirv, std::string* error) const;

  // For the log.
  struct Stats {
    uint64_t shaders = 0;          // with microcode
    uint64_t refused_shaders = 0;  // whose microcode is no program
    uint64_t made = 0, refused = 0;  // translations
    uint64_t bytes = 0;            // of SPIR-V
    double ms = 0.0, longest_ms = 0.0;  // the time in the translator, of all threads
  };
  Stats stats() const;

 private:
  // A shader without a program is refused. It never moves or goes until Create or the end.
  using Shader = std::unique_ptr<const translate::Program>;
  const Shader* find(const ShaderKey& key) const;

  TranslatorConfig config_;
  std::string config_text_;
  uint64_t config_hash_ = 0;
  std::unique_ptr<const translate::Translator> translator_;
  std::atomic<ShaderKeeper*> store_{nullptr};

  mutable std::shared_mutex lock_;  // guards shaders_ (its values stay as they are once in)
  std::unordered_map<ShaderKey, Shader, ShaderKeyHash> shaders_;
  std::atomic<uint64_t> refused_shaders_{0};
  mutable std::atomic<uint64_t> made_{0}, refused_{0}, bytes_{0}, time_ns_{0}, longest_ns_{0};
};

// Makes every translation of a list whose microcode is known into `set`, on `threads` threads (0: as many as the
// machine has), with every analysis. Returns how many could not be made; `errors` gets the first of them. For the
// setup tool, and for a start that wants everything ready before the first draw.
size_t MakeAll(ShaderMaker& maker, const ShaderList& list, unsigned threads, PreparedSet& set,
               std::vector<std::string>& errors);

}  // namespace bf_shaders
