// Split screen's pictures on the card (pictures.h).
#include "pictures.h"

#include <algorithm>
#include <cstring>
#include <utility>

namespace bf::render::split {

using bf::split::Block;
using bf::split::Hands;
using bf::split::kPictures;
using bf::split::Made;

namespace {

#if defined(BF_VK_WIN32)
constexpr VkExternalMemoryHandleTypeFlagBits kKind = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;
#else
constexpr VkExternalMemoryHandleTypeFlagBits kKind = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT;
#endif

bool fail(std::string* error, std::string why) {
  if (error) *error = std::move(why);
  return false;
}

template <typename F>
F device_call(const backend::Device& device, const char* name) {
  return reinterpret_cast<F>(device.fn.vkGetDeviceProcAddr(device.handle, name));
}

VkImageCreateInfo image_info(uint32_t width, uint32_t height, VkFormat format, VkImageUsageFlags usage,
                             VkExternalMemoryImageCreateInfo& external) {
  external = {VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};
  external.handleTypes = kKind;
  VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, &external};
  info.imageType = VK_IMAGE_TYPE_2D;
  info.format = format;
  info.extent = {width, height, 1};
  info.mipLevels = info.arrayLayers = 1;
  info.samples = VK_SAMPLE_COUNT_1_BIT;
  info.tiling = VK_IMAGE_TILING_OPTIMAL;
  info.usage = usage;
  return info;
}

VkImageView make_view(const backend::Device& device, VkImage image, VkFormat format) {
  VkImageViewCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
  info.image = image;
  info.viewType = VK_IMAGE_VIEW_TYPE_2D;
  info.format = format;
  info.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  VkImageView view = VK_NULL_HANDLE;
  device.fn.vkCreateImageView(device.handle, &info, nullptr, &view);
  return view;
}

void who(const backend::Device& device, uint8_t (&uuid)[16], uint8_t (&driver)[16]) {
  VkPhysicalDeviceIDProperties id{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
  VkPhysicalDeviceProperties2 all{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &id};
  device.fn.vkGetPhysicalDeviceProperties2(device.physical, &all);
  std::memcpy(uuid, id.deviceUUID, 16);
  std::memcpy(driver, id.driverUUID, 16);
}

void barrier(const backend::Device& device, VkCommandBuffer cmd, VkImage image, VkImageLayout from, VkImageLayout to,
             VkPipelineStageFlags before, VkAccessFlags wrote, VkPipelineStageFlags after, VkAccessFlags reads,
             uint32_t from_family, uint32_t to_family) {
  VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  b.srcAccessMask = wrote;
  b.dstAccessMask = reads;
  b.oldLayout = from;
  b.newLayout = to;
  b.srcQueueFamilyIndex = from_family;
  b.dstQueueFamilyIndex = to_family;
  b.image = image;
  b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  device.fn.vkCmdPipelineBarrier(cmd, before, after, 0, 0, nullptr, 0, nullptr, 1, &b);
}

template <typename Picture>
void end_picture(const backend::Device& device, Picture& p) {
  if (p.view) device.fn.vkDestroyImageView(device.handle, p.view, nullptr);
  if (p.image) device.fn.vkDestroyImage(device.handle, p.image, nullptr);
  if (p.memory) device.fn.vkFreeMemory(device.handle, p.memory, nullptr);
  p = Picture{};
}

}  // namespace

bool can_share(const backend::Device& device, VkFormat format, VkImageUsageFlags usage) {
  if (!device.features.share_pictures) return false;
  VkPhysicalDeviceExternalImageFormatInfo external{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO};
  external.handleType = kKind;
  VkPhysicalDeviceImageFormatInfo2 info{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2, &external};
  info.format = format;
  info.type = VK_IMAGE_TYPE_2D;
  info.tiling = VK_IMAGE_TILING_OPTIMAL;
  info.usage = usage;
  VkExternalImageFormatProperties can{VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES};
  VkImageFormatProperties2 out{VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2, &can};
  const auto ask = device.fn.vkGetPhysicalDeviceImageFormatProperties2;
  if (!ask || ask(device.physical, &info, &out) != VK_SUCCESS) return false;
  constexpr VkExternalMemoryFeatureFlags kBoth =
      VK_EXTERNAL_MEMORY_FEATURE_EXPORTABLE_BIT | VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT;
  return (can.externalMemoryProperties.externalMemoryFeatures & kBoth) == kBoth;
}

// ---- the second game ----

bool Maker::create(backend::Device& device, bf::split::Link& link, std::string* error) {
  if (!link.block()) return fail(error, "no link to the first game");
  if (!device.features.share_pictures) return fail(error, "this card hands no memory to another program");
  device_ = &device;
  link_ = &link;
  return true;
}

void Maker::destroy() {
  if (!device_) return;
  if (Block* const b = link_->block()) b->made.fetch_or(1);  // their handles end here: the first takes none until there are others
  for (Picture& p : pictures_) end_one(p);
  for (Picture& p : old_) end_one(p);
  old_.clear();
  under_.clear();
  device_ = nullptr;
}

void Maker::end_one(Picture& p) {
#if defined(_WIN32)
  bf::split::Link::close_native(p.handle);
#endif
  end_picture(*device_, p);
}

bool Maker::make_one(Picture& out, Made& made, uint32_t index, std::string* error) {
  const auto& fn = device_->fn;
  VkExternalMemoryImageCreateInfo external;
  const VkImageCreateInfo info = image_info(width_, height_, format_, usage_, external);
  if (const VkResult r = fn.vkCreateImage(device_->handle, &info, nullptr, &out.image); r != VK_SUCCESS)
    return fail(error, std::string("vkCreateImage: ") + backend::result_name(r));
  VkMemoryRequirements needs;
  fn.vkGetImageMemoryRequirements(device_->handle, out.image, &needs);
  VkPhysicalDeviceMemoryProperties types;
  fn.vkGetPhysicalDeviceMemoryProperties(device_->physical, &types);
  uint32_t type = UINT32_MAX;
  for (uint32_t i = 0; i < types.memoryTypeCount && type == UINT32_MAX; ++i)
    if ((needs.memoryTypeBits >> i & 1) && (types.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) type = i;
  if (type == UINT32_MAX) return fail(error, "no memory of the card for it");
  VkMemoryDedicatedAllocateInfo alone{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
  alone.image = out.image;
  VkExportMemoryAllocateInfo out_of{VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO, &alone};
  out_of.handleTypes = kKind;
  VkMemoryAllocateInfo want{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &out_of};
  want.allocationSize = needs.size;
  want.memoryTypeIndex = type;
  VkResult r = fn.vkAllocateMemory(device_->handle, &want, nullptr, &out.memory);
  if (r == VK_SUCCESS) r = fn.vkBindImageMemory(device_->handle, out.image, out.memory, 0);
  if (r != VK_SUCCESS) return fail(error, std::string("its memory: ") + backend::result_name(r));
  out.view = make_view(*device_, out.image, format_);
  uint64_t given = 0;
#if defined(BF_VK_WIN32)
  VkMemoryGetWin32HandleInfoKHR get{VK_STRUCTURE_TYPE_MEMORY_GET_WIN32_HANDLE_INFO_KHR};
  get.memory = out.memory;
  get.handleType = kKind;
  HANDLE handle = nullptr;
  const auto ask = device_call<PFN_vkGetMemoryWin32HandleKHR>(*device_, "vkGetMemoryWin32HandleKHR");
  if (!ask || ask(device_->handle, &get, &handle) != VK_SUCCESS) return fail(error, "no handle of its memory");
  out.handle = uint64_t(uintptr_t(handle));
  given = link_->give(out.handle);
#else
  VkMemoryGetFdInfoKHR get{VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR};
  get.memory = out.memory;
  get.handleType = kKind;
  int file = -1;
  const auto ask = device_call<PFN_vkGetMemoryFdKHR>(*device_, "vkGetMemoryFdKHR");
  if (!ask || ask(device_->handle, &get, &file) != VK_SUCCESS) return fail(error, "no handle of its memory");
  given = link_->give(uint64_t(file));
  bf::split::Link::close_native(uint64_t(file));
#endif
  if (!given || !out.view) return fail(error, "its memory could not be handed over");
  made.memory[index] = given;
  made.memory_type = type;
  made.bytes = needs.size;
  return true;
}

bool Maker::ensure(uint32_t width, uint32_t height, VkFormat format, VkImageUsageFlags usage, std::string* error) {
  whole();
  std::erase_if(old_, [&](Picture& p) {
    if (!device_->graphics.passed(p.last)) return false;
    end_one(p);
    return true;
  });
  usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
  if (width == width_ && height == height_ && format == format_ && usage == usage_ && pictures_[0].image) return true;
  if (!width || !height) return fail(error, "no size");
  if (!can_share(*device_, format, usage)) return fail(error, "this card shares no picture of this kind");
  Block& b = *link_->block();
  const uint32_t before = b.made.load();
  b.made.store(before | 1);  // the first leaves them alone from here on
  {
    std::lock_guard<std::mutex> hold(lock_);
    under_.clear();
  }
  for (Picture& p : pictures_)
    if (p.image) old_.push_back(std::exchange(p, Picture{}));
  width_ = width, height_ = height, format_ = format, usage_ = usage;
  Made made;
  made.width = width, made.height = height, made.format = uint32_t(format), made.usage = usage;
  who(*device_, made.device, made.driver);
  for (uint32_t i = 0; i < kPictures; ++i) {
    b.hands[i].store(uint32_t(Hands::kFree));
    b.number[i].store(0);
    if (!make_one(pictures_[i], made, i, error)) {
      for (Picture& p : pictures_) end_one(p);
      width_ = height_ = 0;
      return false;  // `made` stays odd: there are none
    }
  }
  b.pictures = made;
  b.made.store((before | 1) + 1);
  return true;
}

int Maker::begin() {
  whole();
  Block& b = *link_->block();
  if (!pictures_[0].image) return -1;
  int oldest = -1;
  uint64_t first = UINT64_MAX;
  uint32_t ready = 0;
  for (uint32_t i = 0; i < kPictures; ++i) {
    uint32_t hands = b.hands[i].load();
    if (hands == uint32_t(Hands::kFree)) {
      b.hands[i].store(uint32_t(Hands::kDrawn));  // nobody else takes a free one
      return int(i);
    }
    if (hands == uint32_t(Hands::kReady)) {
      ++ready;
      if (const uint64_t n = b.number[i].load(); n < first) first = n, oldest = int(i);
    }
  }
  uint32_t expected = uint32_t(Hands::kReady);  // the newest stays for the first game
  if (ready > 1 && b.hands[uint32_t(oldest)].compare_exchange_strong(expected, uint32_t(Hands::kDrawn))) return oldest;
  return -1;
}

void Maker::record_begin(VkCommandBuffer cmd, int i) {
  barrier(*device_, cmd, image(i), VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
          VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
          VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED);
}

void Maker::record_end(VkCommandBuffer cmd, int i) {
  barrier(*device_, cmd, image(i), VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
          VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_ACCESS_MEMORY_WRITE_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0,
          device_->graphics.family, VK_QUEUE_FAMILY_EXTERNAL);
}

void Maker::submitted(int i, uint64_t point) {
  pictures_[uint32_t(i)].last = point;
  std::lock_guard<std::mutex> hold(lock_);
  under_.push_back({i, point, ++number_});
}

void Maker::whole() {
  Block& b = *link_->block();
  std::lock_guard<std::mutex> hold(lock_);
  while (!under_.empty() && device_->graphics.passed(under_.front().point)) {
    const Under u = under_.front();
    under_.erase(under_.begin());
    b.number[uint32_t(u.picture)].store(u.number);
    b.hands[uint32_t(u.picture)].store(uint32_t(Hands::kReady));
    b.shown.store(u.number);
  }
}

bool Maker::wait_whole(uint64_t timeout_ns) {
  uint64_t point = 0;
  {
    std::lock_guard<std::mutex> hold(lock_);
    if (!under_.empty()) point = under_.front().point;
  }
  if (point && !device_->graphics.wait(point, timeout_ns)) return false;
  whole();
  return true;
}

void Maker::give_up(int i) { link_->block()->hands[uint32_t(i)].store(uint32_t(Hands::kFree)); }

// ---- the first game ----

bool Taker::create(backend::Device& device, bf::split::Link& link, std::string* error) {
  if (!link.block()) return fail(error, "no link to the second game");
  if (!device.features.share_pictures) return fail(error, "this card takes no memory of another program");
  device_ = &device;
  link_ = &link;
  return true;
}

void Taker::destroy() {
  if (!device_) return;
  give_back(true);
  for (Picture& p : pictures_) end_one(p);
  for (Picture& p : old_) end_one(p);
  old_.clear();
  device_ = nullptr;
}

void Taker::end_one(Picture& p) { end_picture(*device_, p); }

void Taker::forget() {
  if (!device_) return;
  for (Picture& p : pictures_)
    if (p.image) old_.push_back(std::exchange(p, Picture{}));
  current_ = -1;
  generation_ = 0;
  last_number_ = 0;
  made_ = Made{};
}

bool Taker::import_one(Picture& out, uint32_t index) {
  const auto& fn = device_->fn;
  VkExternalMemoryImageCreateInfo external;
  const VkImageCreateInfo info = image_info(made_.width, made_.height, VkFormat(made_.format), made_.usage, external);
  if (fn.vkCreateImage(device_->handle, &info, nullptr, &out.image) != VK_SUCCESS) return fail(&error_, "vkCreateImage refused it");
  VkMemoryRequirements needs;
  fn.vkGetImageMemoryRequirements(device_->handle, out.image, &needs);
  // The same picture on the same card, so it lies there the same way. A driver may still name another size for it when the two
  // programs asked it for other features: it is taken as long as it fits into what the second made.
  if (needs.size > made_.bytes || !(needs.memoryTypeBits >> made_.memory_type & 1))
    return fail(&error_, "the same image has another size here (" + std::to_string(needs.size) + " bytes and not " +
                             std::to_string(made_.bytes) + ", memory " + std::to_string(made_.memory_type) + " of " +
                             std::to_string(needs.memoryTypeBits) + ")");
  uint64_t native = 0;
  if (!link_->take(made_.memory[index], native)) return fail(&error_, "the memory's handle did not come");
  VkMemoryDedicatedAllocateInfo alone{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
  alone.image = out.image;
#if defined(BF_VK_WIN32)
  VkImportMemoryWin32HandleInfoKHR in{VK_STRUCTURE_TYPE_IMPORT_MEMORY_WIN32_HANDLE_INFO_KHR, &alone};
  in.handleType = kKind;
  in.handle = reinterpret_cast<HANDLE>(uintptr_t(native));
#else
  VkImportMemoryFdInfoKHR in{VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR, &alone};
  in.handleType = kKind;
  in.fd = int(native);
#endif
  VkMemoryAllocateInfo want{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &in};
  want.allocationSize = made_.bytes;
  want.memoryTypeIndex = made_.memory_type;
  const VkResult r = fn.vkAllocateMemory(device_->handle, &want, nullptr, &out.memory);
#if defined(_WIN32)
  bf::split::Link::close_native(native);  // Windows: the memory holds what it needs
#else
  if (r != VK_SUCCESS) bf::split::Link::close_native(native);  // Linux: it is Vulkan's once it was taken
#endif
  if (r != VK_SUCCESS) return fail(&error_, std::string("the memory could not be taken: ") + backend::result_name(r));
  if (fn.vkBindImageMemory(device_->handle, out.image, out.memory, 0) != VK_SUCCESS) return fail(&error_, "vkBindImageMemory failed");
  out.view = make_view(*device_, out.image, VkFormat(made_.format));
  return out.view != VK_NULL_HANDLE;
}

bool Taker::import_all() {
  Block& b = *link_->block();
  const uint32_t now = b.made.load();
  if (!now || now & 1) return pictures_[0].image && b.second_pid.load() == second_;
  if (now == generation_ && b.second_pid.load() == second_) return pictures_[0].image != VK_NULL_HANDLE;
  const Made made = b.pictures;
  const uint32_t second = b.second_pid.load();
  if (b.made.load() != now) return false;  // the next frame
  forget();
  made_ = made, generation_ = now, second_ = second;
  uint8_t card[16], driver[16];
  who(*device_, card, driver);
  if (std::memcmp(card, made.device, 16) || std::memcmp(driver, made.driver, 16))
    return fail(&error_, "the second game runs on another card");
  for (uint32_t i = 0; i < kPictures; ++i)
    if (!import_one(pictures_[i], i)) {
      for (Picture& p : pictures_) end_one(p);
      backend::log(1, "split screen: the second game's picture cannot be shown: %s", error_.c_str());
      return false;
    }
  error_.clear();
  return true;
}

void Taker::give_back(bool all) {
  Block& b = *link_->block();
  for (uint32_t i = 0; i < kPictures; ++i) {
    Picture& p = pictures_[i];
    if (!p.ours || (!all && (int(i) == current_ || !device_->graphics.passed(p.last)))) continue;
    p.ours = false;
    uint32_t expected = uint32_t(Hands::kTaken);
    b.hands[i].compare_exchange_strong(expected, uint32_t(Hands::kFree));
  }
  std::erase_if(old_, [&](Picture& p) {
    if (!all && !device_->graphics.passed(p.last)) return false;
    end_one(p);
    return true;
  });
}

int Taker::newest(bool* fresh) {
  if (fresh) *fresh = false;
  give_back(false);
  if (!import_all()) return -1;
  Block& b = *link_->block();
  if (b.made.load() != generation_) return current_;  // others are being made
  for (;;) {
    int best = -1;
    uint64_t number = last_number_;
    for (uint32_t i = 0; i < kPictures; ++i)
      if (b.hands[i].load() == uint32_t(Hands::kReady) && b.number[i].load() > number) number = b.number[i].load(), best = int(i);
    if (best < 0) return current_;
    uint32_t expected = uint32_t(Hands::kReady);
    if (!b.hands[uint32_t(best)].compare_exchange_strong(expected, uint32_t(Hands::kTaken))) continue;
    current_ = best;
    last_number_ = number;
    pictures_[uint32_t(best)].ours = true;
    pictures_[uint32_t(best)].last = UINT64_MAX;  // until `submitted`
    b.taken.store(number);
    if (fresh) *fresh = true;
    return best;
  }
}

void Taker::record_begin(VkCommandBuffer cmd, int i) {
  barrier(*device_, cmd, image(i), VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
          VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT, VK_QUEUE_FAMILY_EXTERNAL, device_->graphics.family);
}

void Taker::submitted(int i, uint64_t point) {
  if (i >= 0) pictures_[uint32_t(i)].last = point;
}

}  // namespace bf::render::split
