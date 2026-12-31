// See storage_reader.h. What is right and what is damage in a file is NativeXRenderer's judgement (PipelineStorage::Open
// of Reborn 0.4.8.12, D407), so both programs take the same records from one file.
#include "storage_reader.h"

#include <cstring>
#include <utility>

#ifndef XXH_INLINE_ALL
#define XXH_INLINE_ALL
#endif
#include <xxhash.h>

#include "whole_file.h"

namespace bf_shaders {

namespace {

template <typename T>
bool Take(const std::vector<uint8_t>& in, size_t& pos, T& value) {
  if (in.size() - pos < sizeof(T)) return false;
  std::memcpy(&value, in.data() + pos, sizeof(T));
  pos += sizeof(T);
  return true;
}

enum class Record { kWhole, kCutShort, kDamaged };

Record TakeShader(const std::vector<uint8_t>& data, size_t& pos, StorageContents& out) {
  StoredShader shader;
  uint32_t dwords = 0;
  if (!Take(data, pos, shader.type) || !Take(data, pos, dwords) || !Take(data, pos, shader.hash) ||
      data.size() - pos < size_t(dwords) * 4) {
    return Record::kCutShort;
  }
  const size_t bytes = size_t(dwords) * 4;
  if (shader.type > 1 || !dwords || XXH3_64bits(data.data() + pos, bytes) != shader.hash) return Record::kDamaged;
  shader.ucode.resize(dwords);
  std::memcpy(shader.ucode.data(), data.data() + pos, bytes);
  pos += bytes;
  out.shaders.push_back(std::move(shader));
  return Record::kWhole;
}

Record TakeTranslation(const std::vector<uint8_t>& data, size_t& pos, StorageContents& out) {
  StoredTranslation t;
  if (!Take(data, pos, t.type) || !Take(data, pos, t.hash) || !Take(data, pos, t.modification)) return Record::kCutShort;
  if (t.type > 1) return Record::kDamaged;
  out.translations.push_back(t);
  return Record::kWhole;
}

Record TakePipeline(const std::vector<uint8_t>& data, size_t& pos, StorageContents& out) {
  StoredPipeline p;
  if (!Take(data, pos, p)) return Record::kCutShort;
  const uint8_t samples = p.state.samples;
  if ((samples != 1 && samples != 2 && samples != 4 && samples != 8) || p.state.color_count > 4 || !p.vertex_hash) {
    return Record::kDamaged;
  }
  p.state.shaders[0] = p.state.shaders[1] = 0;
  out.pipelines.push_back(p);
  return Record::kWhole;
}

}  // namespace

bool ReadStorage(const std::filesystem::path& path, StorageContents& out, std::string* error) {
  std::vector<uint8_t> data;
  if (!ReadFile(path, data)) {
    if (error) *error = path.string() + ": missing";
    return false;
  }
  uint32_t header[4] = {};
  if (data.size() >= sizeof(header)) std::memcpy(header, data.data(), sizeof(header));
  out.bytes = data.size();
  if (header[0] != kStorageHeader[0] || header[1] != kStorageHeader[1] || header[2] != kStorageHeader[2]) {
    if (error) *error = path.string() + ": not a storage file of version 2";
    return false;
  }
  size_t pos = sizeof(header);
  out.good_bytes = pos;
  while (pos < data.size()) {
    const uint8_t tag = data[pos++];
    const Record record = tag == kStoredShaderTag        ? TakeShader(data, pos, out)
                          : tag == kStoredTranslationTag ? TakeTranslation(data, pos, out)
                          : tag == kStoredPipelineTag    ? TakePipeline(data, pos, out)
                                                         : Record::kDamaged;
    if (record != Record::kWhole) {
      (record == Record::kDamaged ? out.damaged : out.cut_short) = true;
      break;
    }
    out.good_bytes = pos;
  }
  return true;
}

}  // namespace bf_shaders
