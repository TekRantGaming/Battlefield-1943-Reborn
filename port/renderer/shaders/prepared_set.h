// The prepared shader set (task T-0043): every translation the game draws with, made once by the setup tool, read
// by the game process, which then translates nothing. Since task T-0169 it also keeps each shader's analysis
// (analysis.h), keyed by type and microcode hash, so that a draw chooses its modification without ReXGlue.
//
// A translation is keyed by its shader's type, the XXH3 of its microcode as the GPU gets it (keys.h) and the
// translator's modification bits. Its value is the SPIR-V the translator made for it, as the translator gave it.
// The whole set belongs to one translator configuration (translator_config.h): the SPIR-V depends on it, so a set
// made for another configuration is never used.
//
// The file (version 2): a header, the configuration as text, the translation records, the analysis records, then a
// checksum of everything before it. A file cut short or changed, or one of version 1 (no analysis), is refused as a
// whole. Host byte order (little endian on every PC we build for).
//
// A set can also be filled as it is used. SetSource gives it what makes a shader it does not hold (shader_maker.h, our
// own translator). Then no file is needed: Find and FindAnalysis answer for every shader whose microcode the source
// knows, and the set keeps what was made.
//
// Plain C++20 with the standard library only. No ReXGlue, no NativeXRenderer.

#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "analysis.h"

namespace bf_shaders {

// 0 is the vertex shader and 1 the pixel shader, as the SDK's xenos::ShaderType and NativeXRenderer's storage.
enum class ShaderType : uint8_t { kVertex = 0, kPixel = 1 };

struct TranslationKey {
  uint8_t type = 0;
  uint64_t hash = 0;          // XXH3_64 of the microcode, big endian dwords as in guest memory
  uint64_t modification = 0;  // the translator's modification bits for this draw
  bool operator==(const TranslationKey& other) const {
    return type == other.type && hash == other.hash && modification == other.modification;
  }
};

struct TranslationKeyHash {
  size_t operator()(const TranslationKey& key) const {
    uint64_t h = key.hash ^ (key.modification * 0x9E3779B97F4A7C15ull) ^ (uint64_t(key.type) << 61);
    h ^= h >> 33;
    h *= 0xFF51AFD7ED558CCDull;
    h ^= h >> 33;
    return size_t(h);
  }
};

// The key of an analysis record: the shader's type and microcode hash.
struct ShaderKey {
  uint8_t type = 0;
  uint64_t hash = 0;
  bool operator==(const ShaderKey& other) const { return type == other.type && hash == other.hash; }
};

struct ShaderKeyHash {
  size_t operator()(const ShaderKey& key) const {
    uint64_t h = key.hash ^ (uint64_t(key.type) << 61);
    h ^= h >> 33;
    h *= 0xC4CEB9FE1A85EC53ull;
    h ^= h >> 33;
    return size_t(h);
  }
};

// What makes a shader that a set does not hold.
class ShaderSource {
 public:
  enum class Answer : uint8_t {
    kMade,
    kUnknown,  // the shader's microcode is not there yet, so it is worth asking again
    kRefused,  // it cannot be made, however often it is asked for
  };
  virtual ~ShaderSource() = default;
  virtual Answer Analysis(const ShaderKey& key, ShaderAnalysis& out) const = 0;
  virtual Answer Translate(const TranslationKey& key, std::vector<uint8_t>& spirv) const = 0;
};

// Who keeps the shaders a run met for the next one (shader_store.h). Any thread may call it.
class ShaderKeeper {
 public:
  virtual ~ShaderKeeper() = default;
  virtual void AddShader(const ShaderKey& key, const void* microcode, size_t bytes) = 0;
  virtual void AddTranslation(const TranslationKey& key) = 0;
};

// Threads: the calls belong to one thread at a time, the const ones too, since a set with a source keeps what Find and
// FindAnalysis made.
class PreparedSet {
 public:
  // The configuration text (translator_config.h) and its hash.
  void SetConfig(const std::string& text, uint64_t hash) {
    config_text_ = text;
    config_hash_ = hash;
  }
  const std::string& config_text() const { return config_text_; }
  uint64_t config_hash() const { return config_hash_; }

  // What makes the records the set lacks from now on, null for none. It must live until the next SetSource or the
  // set's end.
  void SetSource(const ShaderSource* source) {
    source_ = source;
    refused_.clear();
    refused_analyses_.clear();
  }

  // Adds or replaces one translation.
  void Add(const TranslationKey& key, std::vector<uint8_t> spirv) { records_[key] = std::move(spirv); }
  // nullptr when the set has no such translation and its source, if any, cannot make it. The vector stays where it is
  // until its record is replaced or dropped, or a file is read.
  const std::vector<uint8_t>* Find(const TranslationKey& key) const {
    auto it = records_.find(key);
    if (it != records_.end()) return &it->second;
    return source_ ? Make(key) : nullptr;
  }
  // Frees one translation, for a caller that has made its shader module and does not ask for it at every draw. A
  // source makes it again when it is asked for after all.
  void Drop(const TranslationKey& key) { records_.erase(key); }
  // Gives one translation away without a copy, as Drop. Empty when there is none.
  std::vector<uint8_t> GiveAway(const TranslationKey& key) {
    const auto at = records_.find(key);
    if (at == records_.end()) return {};
    std::vector<uint8_t> spirv = std::move(at->second);
    records_.erase(at);
    return spirv;
  }
  size_t size() const { return records_.size(); }
  size_t count(ShaderType type) const;
  const std::unordered_map<TranslationKey, std::vector<uint8_t>, TranslationKeyHash>& records() const {
    return records_;
  }

  // Adds or replaces the analysis of one shader.
  void AddAnalysis(const ShaderKey& key, const ShaderAnalysis& analysis) { analyses_[key] = analysis; }
  // nullptr when the set has no analysis of that shader and its source, if any, cannot give it.
  const ShaderAnalysis* FindAnalysis(const ShaderKey& key) const {
    auto it = analyses_.find(key);
    if (it != analyses_.end()) return &it->second;
    return source_ ? MakeAnalysis(key) : nullptr;
  }
  size_t analysis_count() const { return analyses_.size(); }
  size_t analysis_count(ShaderType type) const;
  const std::unordered_map<ShaderKey, ShaderAnalysis, ShaderKeyHash>& analyses() const { return analyses_; }

  // Records are written sorted by key, so the same set always gives the same file.
  bool Write(const std::filesystem::path& path, std::string* error) const;
  // Replaces what the set holds. False (and an empty set) for a missing, short, changed or other version file.
  bool Read(const std::filesystem::path& path, std::string* error);

 private:
  const std::vector<uint8_t>* Make(const TranslationKey& key) const;
  const ShaderAnalysis* MakeAnalysis(const ShaderKey& key) const;

  std::string config_text_;
  uint64_t config_hash_ = 0;
  const ShaderSource* source_ = nullptr;
  // Mutable: Find and FindAnalysis keep what the source made.
  mutable std::unordered_map<TranslationKey, std::vector<uint8_t>, TranslationKeyHash> records_;
  mutable std::unordered_map<ShaderKey, ShaderAnalysis, ShaderKeyHash> analyses_;
  // What the source refused, so that a draw does not ask for it again.
  mutable std::unordered_set<TranslationKey, TranslationKeyHash> refused_;
  mutable std::unordered_set<ShaderKey, ShaderKeyHash> refused_analyses_;
};

// FNV-1a, 64 bits: the file's checksum and the configuration's hash. Not XXH3, so that this file needs no
// library. It only has to notice a changed file, not resist one made on purpose.
uint64_t Fnv1a64(const void* data, size_t size, uint64_t seed = 0xCBF29CE484222325ull);

}  // namespace bf_shaders
