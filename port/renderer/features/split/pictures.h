// Split screen's pictures on the card (docs/r2d/split-screen.md): the second game draws into images whose memory it hands
// to the first (Maker), and the first draws them beside its own (Taker). ../../../platform/split/link.h has the rest.
//
// Nobody's card ever waits for the other program. A picture is told to be whole by the processor, once the second's card is
// through with it, and it is given back by the processor, once the first's card is through with the frame that read it. So a
// program that dies leaves the other one nothing to wait for (docs/r2d/core.md, "Nothing waits for a word"). A picture is
// told some 0.1 ms later that way than a semaphore between the two would tell it, which the trial measured.
//
// Host C++20 with the Vulkan headers. Device::create needs DeviceConfig::share_pictures. One thread at a time, but
// Maker::whole and wait_whole from any.
#pragma once
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "../../../platform/split/link.h"
#include "../../backend/backend.h"

namespace bf::render::split {

// Whether this card can hand such an image to another program on it, and take one.
bool can_share(const backend::Device& device, VkFormat format, VkImageUsageFlags usage);

class Maker {
 public:
  Maker() = default;
  Maker(const Maker&) = delete;
  Maker& operator=(const Maker&) = delete;
  ~Maker() { destroy(); }

  bool create(backend::Device& device, bf::split::Link& link, std::string* error);
  void destroy();  // the card must be done with every picture

  // Pictures of this size and format, made anew when they are others. False when there is no memory or the card cannot.
  bool ensure(uint32_t width, uint32_t height, VkFormat format, VkImageUsageFlags usage, std::string* error);
  // A picture to draw into, or -1: the first has them all. The oldest one that is whole and was never shown goes first.
  int begin();
  VkImage image(int i) const { return pictures_[uint32_t(i)].image; }
  VkImageView view(int i) const { return pictures_[uint32_t(i)].view; }
  uint32_t width() const { return width_; }
  uint32_t height() const { return height_; }
  VkFormat format() const { return format_; }
  // Into `cmd`: from nothing to VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, and from there into the first's hands.
  void record_begin(VkCommandBuffer cmd, int i);
  void record_end(VkCommandBuffer cmd, int i);
  // It is in the submit with `point` of the graphics queue. `whole` tells the first of each that the card is through with.
  void submitted(int i, uint64_t point);
  void whole();
  // Waits so long at most until the card is through with the oldest that was submitted, and tells it.
  bool wait_whole(uint64_t timeout_ns);
  // It is not drawn after all.
  void give_up(int i);
  uint64_t number() const { return number_; }  // of the last one submitted
  bf::split::Link* link() const { return link_; }

 private:
  struct Picture {
    VkImage image = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    uint64_t handle = 0;  // Windows: ours, which the first copies
    uint64_t last = 0;    // the last submit that draws it
  };
  bool make_one(Picture& out, bf::split::Made& made, uint32_t index, std::string* error);
  void end_one(Picture& p);
  struct Under {
    int picture = 0;
    uint64_t point = 0, number = 0;
  };
  backend::Device* device_ = nullptr;
  bf::split::Link* link_ = nullptr;
  uint32_t width_ = 0, height_ = 0;
  VkFormat format_ = VK_FORMAT_UNDEFINED;
  VkImageUsageFlags usage_ = 0;
  Picture pictures_[bf::split::kPictures];
  std::vector<Picture> old_;
  std::mutex lock_;  // of under_
  std::vector<Under> under_;
  uint64_t number_ = 0;
};

class Taker {
 public:
  Taker() = default;
  Taker(const Taker&) = delete;
  Taker& operator=(const Taker&) = delete;
  ~Taker() { destroy(); }

  bool create(backend::Device& device, bf::split::Link& link, std::string* error);
  void destroy();  // the card must be done with every frame

  // The picture for the frame that is recorded now: the newest whole one, or the one before again when there is no newer.
  // -1: there is none. `fresh`: whether it is another one than last time.
  int newest(bool* fresh = nullptr);
  VkImage image(int i) const { return pictures_[uint32_t(i)].image; }
  VkImageView view(int i) const { return pictures_[uint32_t(i)].view; }
  uint32_t width() const { return made_.width; }
  uint32_t height() const { return made_.height; }
  VkFormat format() const { return VkFormat(made_.format); }
  // Into `cmd`, once for each picture that is `fresh`: into our hands. It is in VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL then.
  void record_begin(VkCommandBuffer cmd, int i);
  // The frame that reads picture `i` is in the submit with `point`. Pictures that no frame reads any more go back.
  void submitted(int i, uint64_t point);
  uint64_t taken() const { return last_number_; }
  const std::string& error() const { return error_; }  // why the last pictures could not be used
  // The second program has ended or another one begins: what we have of it goes, once the card is through.
  void forget();

 private:
  struct Picture {
    VkImage image = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    uint64_t last = 0;  // the last submit that reads it
    bool ours = false;
  };
  bool import_all();
  bool import_one(Picture& out, uint32_t index);
  void end_one(Picture& p);
  void give_back(bool all);
  backend::Device* device_ = nullptr;
  bf::split::Link* link_ = nullptr;
  bf::split::Made made_;
  uint32_t generation_ = 0;
  uint32_t second_ = 0;  // the program that made them
  Picture pictures_[bf::split::kPictures];
  std::vector<Picture> old_;
  int current_ = -1;
  uint64_t last_number_ = 0;
  std::string error_;
};

}  // namespace bf::render::split
