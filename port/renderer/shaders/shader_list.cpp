// See shader_list.h.
#include "shader_list.h"

#include <exception>
#include <system_error>

#include "modification.h"
#include "storage_reader.h"

namespace bf_shaders {

namespace {

// Modification::vertex::output_point_parameters.
constexpr uint64_t kVertexOutputPointParameters = uint64_t(1) << 16;

}  // namespace

bool AddFile(const std::filesystem::path& path, ShaderList& list, std::string* error) {
  ++list.files;
  StorageContents contents;
  if (!ReadStorage(path, contents, error)) {
    ++list.unreadable;
    return false;
  }
  AddContents(contents, list);
  return true;
}

void AddContents(const StorageContents& contents, ShaderList& list) {
  list.cut_short += contents.cut_short;
  list.damaged += contents.damaged;
  for (const StoredShader& shader : contents.shaders) {
    list.microcode.emplace(ShaderList::Shader(shader.type, shader.hash), shader.ucode);
  }
  for (const StoredTranslation& t : contents.translations) list.translations.emplace(t.type, t.hash, t.modification);
}

void AddInputs(const std::vector<std::filesystem::path>& inputs, ShaderList& list, std::vector<std::string>& errors) {
  auto add = [&](const std::filesystem::path& path) {
    std::string error;
    if (!AddFile(path, list, &error)) errors.push_back(error);
  };
  for (const std::filesystem::path& input : inputs) {
    std::error_code ec;
    if (!std::filesystem::is_directory(input, ec)) {
      add(input);
      continue;
    }
    for (auto it = std::filesystem::recursive_directory_iterator(input, ec);
         !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
      std::error_code no_file;
      if (!it->is_regular_file(no_file)) continue;
      // A name the code page cannot hold makes string() throw (a folder of local/ has one, an emoji in a Vulkan
      // loader test file, task T-0253). Such a file is not ours.
      try {
        if (it->path().extension() == ".pipelines") add(it->path());
      } catch (const std::exception&) {
        ++list.unnamed;
      }
    }
  }
}

void AddForms(const TranslatorConfig& config, ShaderList& list) {
  const bool clips = config.format >= 2 && config.features.clip_distance;
  std::vector<ShaderList::Translation> added, dropped;
  for (const auto& t : list.translations) {
    const auto& [type, hash, modification] = t;
    if (type != 0) continue;
    const bool listed = (modification & kVertexNanClip) != 0;
    const uint32_t host_type = uint32_t(modification >> 32) & 0xF;
    if (clips && !listed) {
      const bool wanted = config.format >= 3 ? NanClipCovers(host_type)
                                             : host_type == kHostVertex && !(modification & kVertexOutputPointParameters);
      if (wanted && list.has_microcode(t)) added.emplace_back(type, hash, modification | kVertexNanClip);
    } else if (config.format >= 3 && !clips && listed) {
      dropped.push_back(t);
      added.emplace_back(type, hash, modification & ~kVertexNanClip);
    }
  }
  for (const auto& t : dropped) list.nan_clip_dropped += list.translations.erase(t);
  for (const auto& t : added) {
    const bool fresh = list.translations.insert(t).second;
    if (clips) list.nan_clip_added += fresh;
  }
  if (config.format < 3) return;
  added.clear();
  for (const auto& t : list.translations) {
    const auto& [type, hash, modification] = t;
    if (type != 1 || !(modification & kPixelParamGenEnable) || !list.has_microcode(t)) continue;
    const uint64_t plain = modification & ~(kPixelParamGenTexelCentre | kPixelParamGenReduced);
    for (uint64_t centre : {uint64_t(0), kPixelParamGenTexelCentre}) {
      for (uint64_t reduced : {uint64_t(0), kPixelParamGenReduced}) {
        if (reduced && config.scale_sent) continue;  // the shader without it is the same
        added.emplace_back(type, hash, plain | centre | reduced);
      }
    }
  }
  for (const auto& t : added) list.param_gen_added += list.translations.insert(t).second;
}

}  // namespace bf_shaders
