// What the graphics driver made of the pipelines, kept between runs: its own results (Vulkan's pipeline cache), and the
// pipelines it refused. Both count for one card and one driver only.
//
//   std::vector<uint8_t> data;
//   const CardAndDriver card = CardOf(physical_device_properties);
//   const CacheOwner owner = ReadDriverCache(folder / "5841097E.vkcache", card, data, setting);
//   ... VkPipelineCacheCreateInfo with `data`, which is empty unless the owner is kOurs ...
//   WriteDriverCache(folder / "5841097E.vkcache", bytes, size, setting);  // of vkGetPipelineCacheData, on any thread
//
//   DriverPipelines failed;
//   failed.Open(folder / "5841097E.failed", card);
//   if (failed.has(record)) ...                                        // before a pipeline is made
//   failed.add(record);                                                // when the driver refused one
//
// The names and places are NativeXRenderer's (D135, D402), and so is the list's first line, so an update from an older
// Reborn finds its files. Standard C++20 and xxHash's header, no Vulkan header.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <span>
#include <string>
#include <unordered_set>
#include <vector>

#include "storage_reader.h"

namespace bf_shaders {

struct CardAndDriver {
  uint32_t vendor = 0, device = 0, driver_version = 0;
  uint8_t cache_uuid[16] = {};
  // "driver 10DE:2782 94A3C000 ...": the first line of the list of refused pipelines.
  std::string text() const;
};
// From a VkPhysicalDeviceProperties.
template <typename Properties>
CardAndDriver CardOf(const Properties& properties) {
  CardAndDriver card{properties.vendorID, properties.deviceID, properties.driverVersion, {}};
  static_assert(sizeof(properties.pipelineCacheUUID) == sizeof(card.cache_uuid));
  std::memcpy(card.cache_uuid, properties.pipelineCacheUUID, sizeof(card.cache_uuid));
  return card;
}

// Whose a cache file is, by the header that every driver writes (VkPipelineCacheHeaderVersionOne). A driver would drop
// another's data without a word, and the start would then take as long as a first one with nothing to say why.
enum class CacheOwner : uint8_t { kNone, kOurs, kOtherCard, kOtherDriver, kOtherSetting, kDamaged };
CacheOwner OwnerOf(const std::vector<uint8_t>& data, const CardAndDriver& card);  // kNone: no data
const char* CacheOwnerName(CacheOwner owner);
// Reads the file. `data` stays empty unless it is ours.
//
// `setting`: what the pipelines were made for beside the card, the shaders' configuration for one. It stands behind the
// driver's results, and a file made for another setting, or with none, is not read (kOtherSetting). Without that the
// results of every render scale that a player tried stayed in the file, about 100 MB each, and each start read them all.
// 0: the file has no setting.
CacheOwner ReadDriverCache(const std::filesystem::path& path, const CardAndDriver& card, std::vector<uint8_t>& data,
                           uint64_t setting = 0);
// The same answer from the head and the end of the file, without the results.
CacheOwner DriverCacheOwner(const std::filesystem::path& path, const CardAndDriver& card, uint64_t setting = 0);
// Puts the file in place in one step. False when the disk did not take it: the old one stays.
bool WriteDriverCache(const std::filesystem::path& path, const void* data, size_t bytes, uint64_t setting = 0);

// A list of pipelines that counts for one card and one driver: those that it refused, which are not tried again at every
// start and never go into the storage (D402), or those that it has in a store of its own. Under another driver the list
// begins anew: that one may take them, and has none of them. Any thread.
class DriverPipelines {
 public:
  // Reads the list. Without a file, or with one of another card, driver or setting, it is empty.
  void Open(const std::filesystem::path& path, const CardAndDriver& card, uint64_t setting = 0);
  // A pipeline goes by its record or by another number that stays the same from run to run (matched_list.h: HashOf). The
  // depth bias of a record does not count but for whether there is one: the driver makes the same of it.
  bool has(const StoredPipeline& record) const { return has(KeyOf(record)); }
  bool has(uint64_t key) const;
  void add(std::span<const uint64_t> keys);  // written at once
  void add(const StoredPipeline& record) { add(std::span<const StoredPipeline>(&record, 1)); }
  void add(std::span<const StoredPipeline> records);
  static uint64_t KeyOf(const StoredPipeline& record);
  void clear();  // with the next `add` the file begins anew
  size_t size() const;

 private:
  mutable std::mutex lock_;
  std::filesystem::path path_;
  std::string card_;    // the first line
  bool begun_ = false;  // the file has it
  std::unordered_set<uint64_t> keys_;
};

}  // namespace bf_shaders
