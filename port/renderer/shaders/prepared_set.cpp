// The prepared shader set (task T-0043): see prepared_set.h.

#include "prepared_set.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <iterator>

namespace bf_shaders {

namespace {

constexpr uint32_t kMagic = 0x53504642;  // "BFPS"
// Bump when what a record means changes. 2: the analysis records (task T-0169).
constexpr uint32_t kVersion = 2;

struct Header {
  uint32_t magic, version, config_size, analysis_count;
  uint64_t config_hash, record_count;
};
static_assert(sizeof(Header) == 32, "the header is stored as bytes");

template <typename T>
void Put(std::vector<uint8_t>& out, const T& value) {
  const uint8_t* bytes = reinterpret_cast<const uint8_t*>(&value);
  out.insert(out.end(), bytes, bytes + sizeof(T));
}

template <typename T>
bool Take(const std::vector<uint8_t>& in, size_t& pos, size_t end, T& value) {
  if (end - pos < sizeof(T)) return false;
  std::memcpy(&value, in.data() + pos, sizeof(T));
  pos += sizeof(T);
  return true;
}

// One analysis record: its key, then every field in the order of ShaderAnalysis, bools as one byte.
void PutAnalysis(std::vector<uint8_t>& out, const ShaderKey& key, const ShaderAnalysis& a) {
  Put(out, key.type);
  Put(out, key.hash);
  for (uint64_t v : a.float_bitmap) Put(out, v);
  Put(out, a.loop_bitmap);
  for (uint32_t v : a.bool_bitmap) Put(out, v);
  for (uint32_t v : a.vertex_fetch_bitmap) Put(out, v);
  Put(out, a.float_count);
  Put(out, uint8_t(a.float_dynamic_addressing));
  Put(out, a.register_static_address_bound);
  Put(out, uint8_t(a.uses_register_dynamic_addressing));
  Put(out, a.writes_interpolators);
  Put(out, a.writes_point_size_edge_flag_kill_vertex);
  Put(out, a.writes_color_targets);
  Put(out, uint8_t(a.kills_pixels));
  Put(out, uint8_t(a.writes_depth));
  Put(out, uint8_t(a.uses_texture_fetch_instruction_results));
  Put(out, a.memexport_eM_written);
}

bool TakeBool(const std::vector<uint8_t>& in, size_t& pos, size_t end, bool& value) {
  uint8_t byte = 0;
  if (!Take(in, pos, end, byte) || byte > 1) return false;
  value = byte != 0;
  return true;
}

bool TakeAnalysis(const std::vector<uint8_t>& in, size_t& pos, size_t end, ShaderKey& key, ShaderAnalysis& a) {
  bool good = Take(in, pos, end, key.type) && Take(in, pos, end, key.hash);
  for (uint64_t& v : a.float_bitmap) good = good && Take(in, pos, end, v);
  good = good && Take(in, pos, end, a.loop_bitmap);
  for (uint32_t& v : a.bool_bitmap) good = good && Take(in, pos, end, v);
  for (uint32_t& v : a.vertex_fetch_bitmap) good = good && Take(in, pos, end, v);
  return good && Take(in, pos, end, a.float_count) && TakeBool(in, pos, end, a.float_dynamic_addressing) &&
         Take(in, pos, end, a.register_static_address_bound) &&
         TakeBool(in, pos, end, a.uses_register_dynamic_addressing) && Take(in, pos, end, a.writes_interpolators) &&
         Take(in, pos, end, a.writes_point_size_edge_flag_kill_vertex) && Take(in, pos, end, a.writes_color_targets) &&
         TakeBool(in, pos, end, a.kills_pixels) && TakeBool(in, pos, end, a.writes_depth) &&
         TakeBool(in, pos, end, a.uses_texture_fetch_instruction_results) && Take(in, pos, end, a.memexport_eM_written);
}

bool KeyLess(const TranslationKey& a, const TranslationKey& b) {
  if (a.type != b.type) return a.type < b.type;
  if (a.hash != b.hash) return a.hash < b.hash;
  return a.modification < b.modification;
}

}  // namespace

uint64_t Fnv1a64(const void* data, size_t size, uint64_t seed) {
  const uint8_t* bytes = static_cast<const uint8_t*>(data);
  uint64_t h = seed;
  for (size_t i = 0; i < size; ++i) {
    h ^= bytes[i];
    h *= 0x100000001B3ull;
  }
  return h;
}

size_t PreparedSet::count(ShaderType type) const {
  size_t n = 0;
  for (const auto& record : records_) n += record.first.type == uint8_t(type);
  return n;
}

size_t PreparedSet::analysis_count(ShaderType type) const {
  size_t n = 0;
  for (const auto& record : analyses_) n += record.first.type == uint8_t(type);
  return n;
}

const std::vector<uint8_t>* PreparedSet::Make(const TranslationKey& key) const {
  if (refused_.count(key)) return nullptr;
  std::vector<uint8_t> spirv;
  switch (source_->Translate(key, spirv)) {
    case ShaderSource::Answer::kMade: return &records_.emplace(key, std::move(spirv)).first->second;
    case ShaderSource::Answer::kRefused: refused_.insert(key); break;
    case ShaderSource::Answer::kUnknown: break;
  }
  return nullptr;
}

const ShaderAnalysis* PreparedSet::MakeAnalysis(const ShaderKey& key) const {
  if (refused_analyses_.count(key)) return nullptr;
  ShaderAnalysis analysis;
  switch (source_->Analysis(key, analysis)) {
    case ShaderSource::Answer::kMade: return &analyses_.emplace(key, analysis).first->second;
    case ShaderSource::Answer::kRefused: refused_analyses_.insert(key); break;
    case ShaderSource::Answer::kUnknown: break;
  }
  return nullptr;
}

bool PreparedSet::Write(const std::filesystem::path& path, std::string* error) const {
  std::vector<const TranslationKey*> keys;
  keys.reserve(records_.size());
  for (const auto& record : records_) keys.push_back(&record.first);
  std::sort(keys.begin(), keys.end(), [](const TranslationKey* a, const TranslationKey* b) { return KeyLess(*a, *b); });

  std::vector<const ShaderKey*> shader_keys;
  shader_keys.reserve(analyses_.size());
  for (const auto& record : analyses_) shader_keys.push_back(&record.first);
  std::sort(shader_keys.begin(), shader_keys.end(), [](const ShaderKey* a, const ShaderKey* b) {
    return a->type != b->type ? a->type < b->type : a->hash < b->hash;
  });

  std::vector<uint8_t> out;
  Header header{kMagic, kVersion, uint32_t(config_text_.size()), uint32_t(shader_keys.size()), config_hash_,
                uint64_t(keys.size())};
  Put(out, header);
  out.insert(out.end(), config_text_.begin(), config_text_.end());
  for (const TranslationKey* key : keys) {
    const std::vector<uint8_t>& spirv = records_.at(*key);
    Put(out, key->type);
    Put(out, key->hash);
    Put(out, key->modification);
    Put(out, uint32_t(spirv.size()));
    out.insert(out.end(), spirv.begin(), spirv.end());
  }
  for (const ShaderKey* key : shader_keys) PutAnalysis(out, *key, analyses_.at(*key));
  Put(out, Fnv1a64(out.data(), out.size()));

  std::error_code ec;
  if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);
  // Written beside it, then moved over it, so a reader never sees half a file.
  std::filesystem::path partial = path;
  partial += ".partial";
  {
    std::ofstream file(partial, std::ios::binary | std::ios::trunc);
    file.write(reinterpret_cast<const char*>(out.data()), std::streamsize(out.size()));
    if (!file) {
      if (error) *error = "cannot write " + partial.string();
      return false;
    }
  }
  std::filesystem::rename(partial, path, ec);
  if (ec) {
    if (error) *error = "cannot move " + partial.string() + " to " + path.string() + ": " + ec.message();
    return false;
  }
  return true;
}

bool PreparedSet::Read(const std::filesystem::path& path, std::string* error) {
  records_.clear();
  analyses_.clear();
  refused_.clear();
  refused_analyses_.clear();
  config_text_.clear();
  config_hash_ = 0;
  auto fail = [&](const std::string& why) {
    records_.clear();
    analyses_.clear();
    config_text_.clear();
    config_hash_ = 0;
    if (error) *error = path.string() + ": " + why;
    return false;
  };
  std::vector<uint8_t> data;
  {
    std::ifstream file(path, std::ios::binary);
    if (!file) return fail("missing");
    data.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
  }
  if (data.size() < sizeof(Header) + sizeof(uint64_t)) return fail("too short");
  const size_t end = data.size() - sizeof(uint64_t);
  uint64_t checksum = 0;
  std::memcpy(&checksum, data.data() + end, sizeof(checksum));
  if (checksum != Fnv1a64(data.data(), end)) return fail("checksum differs (cut short or changed)");

  size_t pos = 0;
  Header header{};
  Take(data, pos, end, header);
  if (header.magic != kMagic) return fail("not a prepared set");
  if (header.version != kVersion) return fail("another version of the format");
  if (end - pos < header.config_size) return fail("configuration cut short");
  config_text_.assign(reinterpret_cast<const char*>(data.data() + pos), header.config_size);
  pos += header.config_size;
  config_hash_ = header.config_hash;
  for (uint64_t i = 0; i < header.record_count; ++i) {
    TranslationKey key;
    uint32_t size = 0;
    if (!Take(data, pos, end, key.type) || !Take(data, pos, end, key.hash) || !Take(data, pos, end, key.modification) ||
        !Take(data, pos, end, size) || end - pos < size) {
      return fail("record cut short");
    }
    records_[key].assign(data.begin() + std::ptrdiff_t(pos), data.begin() + std::ptrdiff_t(pos + size));
    pos += size;
  }
  for (uint32_t i = 0; i < header.analysis_count; ++i) {
    ShaderKey key;
    ShaderAnalysis analysis;
    if (!TakeAnalysis(data, pos, end, key, analysis)) return fail("analysis record cut short or changed");
    if (!analyses_.emplace(key, analysis).second) return fail("an analysis record twice");
  }
  if (pos != end) return fail("bytes after the last record");
  return true;
}

}  // namespace bf_shaders
