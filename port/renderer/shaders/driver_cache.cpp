// See driver_cache.h.
#ifndef XXH_INLINE_ALL
#define XXH_INLINE_ALL
#endif
#include <xxhash.h>

#include "driver_cache.h"

#include <cstdio>
#include <cstdlib>
#include <fstream>

#include "whole_file.h"

namespace bf_shaders {

namespace {

// VkPipelineCacheHeaderVersionOne: its size, the version, the card's maker and number, the driver's identifier.
constexpr size_t kHeaderBytes = 32;
constexpr uint32_t kHeaderVersion = 1;

// Behind the driver's results: what they were made for.
struct Behind {
  char mark[8] = {'B', 'F', 's', 'e', 't', 'g', '0', '1'};
  uint64_t setting = 0;
};

std::string TextOf(uint64_t key) {
  char text[20];
  std::snprintf(text, sizeof(text), "%016llX", static_cast<unsigned long long>(key));
  return text;
}

}  // namespace

std::string CardAndDriver::text() const {
  char part[40];
  std::snprintf(part, sizeof(part), "driver %04X:%04X %08X ", unsigned(vendor), unsigned(device),
                unsigned(driver_version));
  std::string out = part;
  for (uint8_t byte : cache_uuid) {
    std::snprintf(part, sizeof(part), "%02X", unsigned(byte));
    out += part;
  }
  return out;
}

CacheOwner OwnerOf(const std::vector<uint8_t>& data, const CardAndDriver& card) {
  if (data.empty()) return CacheOwner::kNone;
  if (data.size() < kHeaderBytes) return CacheOwner::kDamaged;
  uint32_t header[4];
  std::memcpy(header, data.data(), sizeof(header));
  if (header[0] < kHeaderBytes || header[0] > data.size() || header[1] != kHeaderVersion) return CacheOwner::kDamaged;
  if (header[2] != card.vendor || header[3] != card.device) return CacheOwner::kOtherCard;
  return std::memcmp(data.data() + sizeof(header), card.cache_uuid, sizeof(card.cache_uuid)) ? CacheOwner::kOtherDriver
                                                                                             : CacheOwner::kOurs;
}

const char* CacheOwnerName(CacheOwner owner) {
  switch (owner) {
    case CacheOwner::kNone: return "none";
    case CacheOwner::kOurs: return "this card and driver";
    case CacheOwner::kOtherCard: return "another card";
    case CacheOwner::kOtherDriver: return "another driver of this card";
    case CacheOwner::kOtherSetting: return "another setting";
    default: return "damaged";
  }
}

CacheOwner DriverCacheOwner(const std::filesystem::path& path, const CardAndDriver& card, uint64_t setting) {
  std::error_code error;
  if (!std::filesystem::exists(path, error)) return CacheOwner::kNone;
  std::ifstream file;
  std::vector<uint8_t> head(kHeaderBytes);
  if (!OpenFile(path, file) || !file.seekg(0) ||
      !file.read(reinterpret_cast<char*>(head.data()), std::streamsize(head.size()))) {
    return CacheOwner::kDamaged;
  }
  const CacheOwner owner = OwnerOf(head, card);
  if (owner != CacheOwner::kOurs || !setting) return owner;
  Behind wanted, found{};
  wanted.setting = setting;
  const bool made_for = file.seekg(-std::streamoff(sizeof(found)), std::ios::end) &&
                        file.read(reinterpret_cast<char*>(&found), sizeof(found)) &&
                        !std::memcmp(&found, &wanted, sizeof(found));
  return made_for ? owner : CacheOwner::kOtherSetting;
}

CacheOwner ReadDriverCache(const std::filesystem::path& path, const CardAndDriver& card, std::vector<uint8_t>& data,
                           uint64_t setting) {
  data.clear();
  CacheOwner owner = DriverCacheOwner(path, card, setting);
  if (owner != CacheOwner::kOurs) return owner;
  if (!ReadFile(path, data)) data.clear();
  owner = data.empty() ? CacheOwner::kDamaged : OwnerOf(data, card);
  if (owner != CacheOwner::kOurs) data = {};
  if (setting && !data.empty()) data.resize(data.size() - sizeof(Behind));
  return owner;
}

bool WriteDriverCache(const std::filesystem::path& path, const void* data, size_t bytes, uint64_t setting) {
  Behind behind;
  behind.setting = setting;
  return ReplaceFile(path, {std::span<const uint8_t>(static_cast<const uint8_t*>(data), bytes),
                            std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&behind), setting ? sizeof(behind) : 0)});
}

void DriverPipelines::Open(const std::filesystem::path& path, const CardAndDriver& card, uint64_t setting) {
  std::lock_guard<std::mutex> hold(lock_);
  path_ = path;
  card_ = card.text();
  if (setting) card_ += " for " + TextOf(setting);
  keys_.clear();
  std::ifstream in(path);
  std::string line;
  auto next = [&] {
    if (!std::getline(in, line)) return false;
    if (!line.empty() && line.back() == '\r') line.pop_back();  // written on Windows, read elsewhere
    return true;
  };
  begun_ = next() && line == card_;
  while (begun_ && next()) {
    if (!line.empty()) keys_.insert(std::strtoull(line.c_str(), nullptr, 16));
  }
}

uint64_t DriverPipelines::KeyOf(const StoredPipeline& record) {
  StoredPipeline plain = record;
  plain.state.shaders[0] = plain.state.shaders[1] = 0;
  plain.state.depth_bias = plain.state.depth_bias || plain.state.depth_bias_slope != 0.0f;
  plain.state.depth_bias_slope = 0.0f;
  return XXH3_64bits(&plain, sizeof(plain));
}

bool DriverPipelines::has(uint64_t key) const {
  std::lock_guard<std::mutex> hold(lock_);
  return keys_.contains(key);
}

void DriverPipelines::add(std::span<const StoredPipeline> records) {
  std::vector<uint64_t> keys;
  for (const StoredPipeline& record : records) keys.push_back(KeyOf(record));
  add(keys);
}

void DriverPipelines::add(std::span<const uint64_t> keys) {
  std::lock_guard<std::mutex> hold(lock_);
  if (path_.empty()) return;
  std::string lines;
  for (const uint64_t key : keys) {
    if (keys_.insert(key).second) lines += TextOf(key) + "\n";
  }
  if (lines.empty()) return;
  std::error_code error;
  std::filesystem::create_directories(path_.parent_path(), error);
  std::ofstream out(path_, begun_ ? std::ios::app : std::ios::trunc);
  if (!begun_) out << card_ << "\n";
  out << lines;
  begun_ = bool(out.flush());
}

void DriverPipelines::clear() {
  std::lock_guard<std::mutex> hold(lock_);
  keys_.clear();
  begun_ = false;
}

size_t DriverPipelines::size() const {
  std::lock_guard<std::mutex> hold(lock_);
  return keys_.size();
}

}  // namespace bf_shaders
