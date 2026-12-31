// The shaders to make before a draw asks for them: the microcode of each and the translations a run met.
//
// They come from NativeXRenderer's storage files (storage_reader.h), which Reborn's shader_prep.cpp writes from the
// shipped list and the player's own game files at the first start and which its runs add to. The reader checks every
// microcode against its hash.
//
// Both setup tools read their inputs with this (setup/shader_setup.cpp with the SDK's translator, setup/make_set.cpp
// with ours), so both make the same list. Standard C++20 and xxHash's header.
#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "storage_reader.h"
#include "translator_config.h"

namespace bf_shaders {

struct ShaderList {
  using Shader = std::pair<uint8_t, uint64_t>;                 // type and hash
  using Translation = std::tuple<uint8_t, uint64_t, uint64_t>;  // type, hash and modification

  std::map<Shader, std::vector<uint32_t>> microcode;  // big endian dwords, as in guest memory
  std::set<Translation> translations;

  // What was read, for a tool's report.
  uint64_t files = 0;        // files read or tried
  uint64_t unreadable = 0;   // no storage of the known version
  uint64_t unnamed = 0;      // a folder's files whose name the code page cannot hold
  uint64_t cut_short = 0;    // storages whose last record was cut short
  uint64_t damaged = 0;      // storages with a wrong record: what came before it counts (D407)
  // What AddForms did.
  uint64_t nan_clip_added = 0, nan_clip_dropped = 0, param_gen_added = 0;

  // Whether the microcode of a translation's shader is there.
  bool has_microcode(const Translation& t) const {
    return microcode.count({std::get<0>(t), std::get<1>(t)}) != 0;
  }
};

// Adds one storage file. False with an `error` when it cannot be read.
bool AddFile(const std::filesystem::path& path, ShaderList& list, std::string* error);

// Adds what a storage held (ReadStorage, or ShaderStore::Open).
void AddContents(const StorageContents& contents, ShaderList& list);

// Adds files, and every storage in folders. What cannot be read is named in `errors` and passed over.
void AddInputs(const std::vector<std::filesystem::path>& inputs, ShaderList& list, std::vector<std::string>& errors);

// Adds the other forms a draw of this configuration asks for (modification.h):
// - With clip distances, each vertex translation that clips bad positions, beside the one listed. Format 2 (Reborn
//   0.4.8.7) has them for plain vertex shaders with no point size, format 3 (0.4.8.12, D411) for point and rectangle
//   lists too. The listed one stays: a draw that is a point list with a shader that writes no point size asks for it in
//   format 2, and a run with the clip off asks for it in any.
// - Without clip distances a listed one that clips is replaced by the one that does not (format 3), since no draw of
//   such a device asks for it.
// - Format 3: the four forms of a pixel shader that reads its pixel position: at the texel's centre or not (D164, the
//   run's setting, whatever the list says), in a view drawn smaller for an upscaler or not (D802).
void AddForms(const TranslatorConfig& config, ShaderList& list);

}  // namespace bf_shaders
