// Two programs, one picture in the other: the test and the measurement of split screen's way between them
// (docs/r2d/split-screen.md). This program starts itself a second time. The second draws numbered pictures into memory that
// it hands over, the first copies each into a picture of its own beside a half of its own, and looks at what it got.
//
//   two_programs [--frames N] [--width W] [--height H] [--card] [--rate N] [--work N] [--die second|first] [--resize] [--device N]
//
// --card: the first's card waits for a semaphore of the second's, and nobody waits on the processor (the trial's other way).
// --rate: the first shows so many frames a second (0: as many as it can). --work: the second clears a picture so often in
// each frame, which stands for a frame's work.
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "../pictures.h"

using namespace bf::render;
using bf::split::Link;
using Clock = std::chrono::steady_clock;

namespace {

int g_failed = 0, g_checked = 0;
void check(bool good, const char* what) {
  ++g_checked;
  if (!good) ++g_failed;
  if (!good || std::strlen(what) > 0) std::printf("%s  %s\n", good ? "ok    " : "FAILED", what);
  std::fflush(stdout);
}

struct Options {
  int frames = 600, width = 1920, height = 540, rate = 0, work = 1, device = -1;
  bool card = false, resize = false, validation = false;
  std::string die;
};

double seconds(Clock::duration d) { return std::chrono::duration<double>(d).count(); }
uint64_t now_us() {
  return uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(Clock::now().time_since_epoch()).count());
}

struct Card {
  backend::Instance instance;
  backend::Device device;
  backend::Allocator allocator;
  backend::CommandPool pool;
  bool create(const Options& o) {
    std::string error;
    backend::InstanceConfig ic;
    ic.surfaces = false;
    ic.validation = o.validation;
    backend::DeviceConfig dc;
    dc.share_pictures = true;
    dc.index = o.device;
    if (!instance.create(ic, &error) || !device.create(instance, dc, &error) || !allocator.create(device) ||
        !pool.create(device, device.graphics)) {
      std::printf("no card: %s\n", error.c_str());
      return false;
    }
    return true;
  }
};

// The picture's number in its colours, so that what comes over can be told apart.
void colour_of(uint64_t number, float (&c)[4]) {
  c[0] = float(number & 255) / 255.0f, c[1] = float(number >> 8 & 255) / 255.0f, c[2] = 0.25f, c[3] = 1.0f;
}

void clear(backend::Device& d, VkCommandBuffer cmd, VkImageView view, uint32_t w, uint32_t h, const float (&c)[4]) {
  VkRenderingAttachmentInfo to{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
  to.imageView = view;
  to.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  to.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
  to.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  std::memcpy(to.clearValue.color.float32, c, sizeof(c));
  VkRenderingInfo info{VK_STRUCTURE_TYPE_RENDERING_INFO};
  info.renderArea = {{0, 0}, {w, h}};
  info.layerCount = 1;
  info.colorAttachmentCount = 1;
  info.pColorAttachments = &to;
  d.fn.vkCmdBeginRendering(cmd, &info);
  d.fn.vkCmdEndRendering(cmd);
}

// The trial's other way: a timeline semaphore of the second's that the first's card waits for.
#if defined(_WIN32)
constexpr auto kSemaphore = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_WIN32_BIT;
#else
constexpr auto kSemaphore = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT;
#endif
template <typename F>
F call(backend::Device& d, const char* name) {
  return reinterpret_cast<F>(d.fn.vkGetDeviceProcAddr(d.handle, name));
}
VkSemaphore make_semaphore(backend::Device& d, bool out) {
  VkExportSemaphoreCreateInfo give{VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO};
  give.handleTypes = kSemaphore;
  VkSemaphoreTypeCreateInfo type{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO, out ? &give : nullptr};
  type.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
  VkSemaphoreCreateInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &type};
  VkSemaphore s = VK_NULL_HANDLE;
  d.fn.vkCreateSemaphore(d.handle, &info, nullptr, &s);
  return s;
}
uint64_t semaphore_out(backend::Device& d, Link& link, VkSemaphore s) {
#if defined(_WIN32)
  VkSemaphoreGetWin32HandleInfoKHR get{VK_STRUCTURE_TYPE_SEMAPHORE_GET_WIN32_HANDLE_INFO_KHR, nullptr, s, kSemaphore};
  HANDLE h = nullptr;
  const auto ask = call<PFN_vkGetSemaphoreWin32HandleKHR>(d, "vkGetSemaphoreWin32HandleKHR");
  return ask && ask(d.handle, &get, &h) == VK_SUCCESS ? link.give(uint64_t(uintptr_t(h))) : 0;
#else
  VkSemaphoreGetFdInfoKHR get{VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR, nullptr, s, kSemaphore};
  int f = -1;
  const auto ask = call<PFN_vkGetSemaphoreFdKHR>(d, "vkGetSemaphoreFdKHR");
  if (!ask || ask(d.handle, &get, &f) != VK_SUCCESS) return 0;
  const uint64_t given = link.give(uint64_t(f));
  Link::close_native(uint64_t(f));
  return given;
#endif
}
bool semaphore_in(backend::Device& d, Link& link, VkSemaphore s, uint64_t given) {
  uint64_t native = 0;
  if (!link.take(given, native)) return false;
#if defined(_WIN32)
  VkImportSemaphoreWin32HandleInfoKHR in{VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_WIN32_HANDLE_INFO_KHR};
  in.semaphore = s;
  in.handleType = kSemaphore;
  in.handle = reinterpret_cast<HANDLE>(uintptr_t(native));
  const auto ask = call<PFN_vkImportSemaphoreWin32HandleKHR>(d, "vkImportSemaphoreWin32HandleKHR");
  const bool good = ask && ask(d.handle, &in) == VK_SUCCESS;
  Link::close_native(native);
  return good;
#else
  VkImportSemaphoreFdInfoKHR in{VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_FD_INFO_KHR};
  in.semaphore = s;
  in.handleType = kSemaphore;
  in.fd = int(native);
  const auto ask = call<PFN_vkImportSemaphoreFdKHR>(d, "vkImportSemaphoreFdKHR");
  return ask && ask(d.handle, &in) == VK_SUCCESS;
#endif
}

int second(const Options& o) {
  Link link;
  std::string error;
  if (!link.open(&error)) {
    std::printf("second: %s\n", error.c_str());
    return 2;
  }
  Card card;
  if (!card.create(o)) return 3;
  split::Maker maker;
  if (!maker.create(card.device, link, &error)) {
    std::printf("second: %s\n", error.c_str());
    return 4;
  }
  bf::split::Block& b = *link.block();
  VkSemaphore word = VK_NULL_HANDLE;
  if (o.card) word = make_semaphore(card.device, true);
  uint64_t drawn = 0, none = 0, beat = UINT64_MAX;
  uint64_t value = 0;
  while (!(b.asks.load() & bf::split::kAskEnd)) {
    const uint32_t w = b.want_width.load(), h = b.want_height.load();
    if (!maker.ensure(w, h, VK_FORMAT_B8G8R8A8_UNORM, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, &error)) {
      std::printf("second: %s\n", error.c_str());
      return 5;
    }
    if (o.card && !b.pictures.semaphore) b.pictures.semaphore = semaphore_out(card.device, link, word);
    // Not more pictures than the first shows: one for each of its frames.
    for (const auto until = Clock::now() + std::chrono::milliseconds(50); b.first_beat.load() == beat && Clock::now() < until;) {
      if (!o.card) maker.wait_whole(0);
      std::this_thread::sleep_for(std::chrono::microseconds(100));
    }
    beat = b.first_beat.load();
    const int i = maker.begin();
    if (i < 0) {
      ++none;
      std::this_thread::sleep_for(std::chrono::microseconds(200));
      continue;
    }
    const VkCommandBuffer cmd = card.pool.begin();
    maker.record_begin(cmd, i);
    float c[4];
    colour_of(maker.number() + 1, c);
    for (int n = 0; n < o.work; ++n) clear(card.device, cmd, maker.view(i), w, h, c);
    maker.record_end(cmd, i);
    if (o.card) {
      // Told at once, with the semaphore's value; the card comes later.
      card.pool.submit(cmd);
      VkTimelineSemaphoreSubmitInfo values{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
      ++value;
      values.signalSemaphoreValueCount = 1;
      values.pSignalSemaphoreValues = &value;
      VkSubmitInfo s{VK_STRUCTURE_TYPE_SUBMIT_INFO, &values};
      s.signalSemaphoreCount = 1;
      s.pSignalSemaphores = &word;
      card.device.fn.vkQueueSubmit(card.device.graphics.handle, 1, &s, VK_NULL_HANDLE);
      maker.submitted(i, 0);  // counts as whole at once: point 0 has always passed
      maker.whole();
    } else {
      maker.submitted(i, card.pool.submit(cmd));
      maker.wait_whole(50'000'000);
    }
    ++drawn;
    if (o.die == "second" && drawn == 200) {
      std::printf("second: ends in the middle of its work\n");
      std::fflush(stdout);
#if defined(_WIN32)
      TerminateProcess(GetCurrentProcess(), 77);
#else
      _exit(77);
#endif
    }
  }
  card.device.wait_idle();
  if (word) card.device.fn.vkDestroySemaphore(card.device.handle, word, nullptr);
  maker.destroy();
  std::printf("second: %llu pictures drawn, %llu times none was free, %u warnings and %u errors\n", (unsigned long long)drawn,
              (unsigned long long)none, card.instance.warnings.load(), card.instance.errors.load());
  return card.instance.errors.load() ? 6 : 0;
}

int first(const Options& o, const std::vector<std::string>& words) {
  Link link;
  std::string error;
  check(link.make(&error), "the block that both share");
  Card card;
  if (!card.create(o)) return 3;
  const bool can = split::can_share(card.device, VK_FORMAT_B8G8R8A8_UNORM,
                                    VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
  std::printf("card: %s, %s memory with other programs\n", card.device.properties.deviceName, can ? "shares" : "SHARES NO");
  if (!can) return 9;
  bf::split::Block& b = *link.block();
  uint32_t width = uint32_t(o.width), height = uint32_t(o.height);
  b.want_width.store(width);
  b.want_height.store(height);
  Link::Start start;
  start.words = words;
  start.words.push_back("--second");
  const auto began = Clock::now();
  check(link.start(start, &error), "the second program starts");
  if (!error.empty()) std::printf("%s\n", error.c_str());
  split::Taker taker;
  check(taker.create(card.device, link, &error), "the first takes pictures");

  // The window's picture: ours above, the other's below.
  backend::Image window;
  VkImageView view = VK_NULL_HANDLE;
  const auto make_window = [&] {
    if (view) card.device.fn.vkDestroyImageView(card.device.handle, view, nullptr);
    if (window.handle) card.allocator.destroy(window);
    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = VK_FORMAT_B8G8R8A8_UNORM;
    info.extent = {width, height * 2, 1};
    info.mipLevels = info.arrayLayers = 1;
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    card.allocator.make_image(info, backend::MemoryUse::kDevice, window);
    VkImageViewCreateInfo v{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    v.image = window.handle;
    v.viewType = VK_IMAGE_VIEW_TYPE_2D;
    v.format = info.format;
    v.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    card.device.fn.vkCreateImageView(card.device.handle, &v, nullptr, &view);
  };
  make_window();
  constexpr int kLooks = 5;  // pixels of the other's half that are read back in each frame
  backend::Buffer look[2];
  for (auto& l : look) card.allocator.make_buffer(kLooks * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, backend::MemoryUse::kReadback, l);
  struct Flight {
    uint64_t point = 0, number = 0;
  } flight[2];
  VkSemaphore word = VK_NULL_HANDLE;
  uint64_t wrong = 0, seen = 0, fresh_ones = 0, skipped = 0, last = 0, frames = 0, longest_us = 0, without = 0;
  double came = 0.0;
  auto t0 = Clock::now();
  uint64_t frame_at = now_us();
  bool gone = false;
  int after = 0;
  for (int f = 0; seen < uint64_t(o.frames) && f < 2000000; ++f) {
    if (seconds(Clock::now() - began) > 120.0) {
      check(false, "the pictures came within 120 s");
      break;
    }
    if (o.rate) std::this_thread::sleep_until(t0 + std::chrono::microseconds(uint64_t(f) * 1000000 / uint64_t(o.rate)));
    const int lane = f & 1;  // `f` begins anew at the first picture
    Flight& slot = flight[lane];
    if (slot.point) {
      if (!card.device.graphics.wait(slot.point, 5'000'000'000ull)) {
        check(false, "the first's card goes on");
        break;
      }
      if (slot.number) {
        card.allocator.invalidate(look[lane].memory);
        for (int k = 0; k < kLooks; ++k) {
          const uint8_t* p = look[lane].data() + k * 4;  // BGRA
          if (uint64_t(p[2] | p[1] << 8) != (slot.number & 0xFFFF) && ++wrong <= 5)
            std::printf("picture %llu, the first's frame %d: pixel %d is %02X%02X%02X%02X\n", (unsigned long long)slot.number, f, k, p[3], p[2], p[1], p[0]);
        }
        ++seen;
      }
      slot = {};
    }
    if (!link.runs() && !gone) {
      gone = true;
      std::printf("the second ended with code %d after %llu frames of the first\n", link.exit_code(), (unsigned long long)frames);
      if (o.die != "second") {
        check(false, "the second lives");
        break;
      }
    }
    if (gone && ++after > 300) break;
    if (o.resize && seen && seen % 150 == 0 && last != seen) {
      last = seen;
      card.device.wait_idle();
      width = width == uint32_t(o.width) ? uint32_t(o.width) / 2 : uint32_t(o.width);
      make_window();
      b.want_width.store(width);
    }
    bool fresh = false;
    const uint64_t before = taker.taken();
    const int i = taker.newest(&fresh);
    if (i < 0 && !came) {
      std::this_thread::sleep_for(std::chrono::microseconds(500));
      if (!taker.error().empty()) {
        check(false, taker.error().c_str());
        break;
      }
      continue;
    }
    if (!came) {
      came = seconds(Clock::now() - began);
      t0 = Clock::now();
      f = 0;
      frame_at = now_us();
      if (o.card) {
        word = make_semaphore(card.device, false);
        check(semaphore_in(card.device, link, word, b.pictures.semaphore), "the second's semaphore");
      }
    }
    if (fresh) ++fresh_ones, skipped += before ? taker.taken() - before - 1 : 0;
    const VkCommandBuffer cmd = card.pool.begin();
    VkImageMemoryBarrier to{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    to.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    to.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    to.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    to.srcQueueFamilyIndex = to.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    to.image = window.handle;
    to.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    card.device.fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0,
                                        nullptr, 0, nullptr, 1, &to);
    const float ours[4] = {0.0f, 0.0f, 1.0f, 1.0f};
    clear(card.device, cmd, view, width, height * 2, ours);
    const bool fits = i >= 0 && taker.width() == width && taker.height() == height;
    if (i >= 0 && fresh) taker.record_begin(cmd, i);
    if (fits) {
      to.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
      to.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
      to.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
      to.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
      card.device.fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                                          nullptr, 0, nullptr, 1, &to);
      VkImageCopy copy{};
      copy.srcSubresource = copy.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
      copy.dstOffset = {0, int32_t(height), 0};
      copy.extent = {width, height, 1};
      card.device.fn.vkCmdCopyImage(cmd, taker.image(i), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, window.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                    1, &copy);
      to.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
      to.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
      to.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
      to.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
      card.device.fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                                          nullptr, 1, &to);
      VkBufferImageCopy parts[kLooks];
      const int32_t xs[kLooks] = {0, int32_t(width) - 1, 0, int32_t(width) - 1, int32_t(width) / 2};
      const int32_t ys[kLooks] = {0, 0, int32_t(height) - 1, int32_t(height) - 1, int32_t(height) / 2};
      for (int k = 0; k < kLooks; ++k) {
        parts[k] = {};
        parts[k].bufferOffset = VkDeviceSize(k) * 4;
        parts[k].imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        parts[k].imageOffset = {xs[k], ys[k] + int32_t(height), 0};
        parts[k].imageExtent = {1, 1, 1};
      }
      card.device.fn.vkCmdCopyImageToBuffer(cmd, window.handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, look[lane].handle, kLooks, parts);
      slot.number = taker.taken();
    } else {
      ++without;
    }
    if (o.card && word && i >= 0) {
      backend::Queue::Wait wait;
      wait.semaphore = word;
      wait.value = taker.taken();
      slot.point = card.pool.submit(cmd, &wait, 1);
    } else {
      slot.point = card.pool.submit(cmd);
    }
    taker.submitted(i, slot.point);
    ++frames;
    b.first_beat.fetch_add(1);
    const uint64_t now = now_us();
    longest_us = std::max(longest_us, now - frame_at);
    frame_at = now;
    if (o.die == "first" && frames == 300) {
      std::printf("the first ends in the middle of its work, the second is %u\n", link.second_pid());
      std::fflush(stdout);
#if defined(_WIN32)
      TerminateProcess(GetCurrentProcess(), 78);
#else
      kill(getpid(), SIGKILL);
#endif
    }
  }
  const double took = seconds(Clock::now() - t0);
  std::printf("%dx%d each, %s: the first picture after %.2f s; %llu frames of the first in %.2f s, %.0f a second, the longest %.1f ms; "
              "%llu new pictures of the second, %.0f a second, %llu never shown, %llu frames without one\n",
              o.width, o.height, o.card ? "the card waits" : "nobody's card waits", came, (unsigned long long)frames, took,
              double(frames) / took, double(longest_us) / 1000.0, (unsigned long long)fresh_ones, double(fresh_ones) / took,
              (unsigned long long)skipped, (unsigned long long)without);
  char line[160];
  std::snprintf(line, sizeof(line), "every pixel looked at has its picture's number (%llu pictures, %llu wrong)", (unsigned long long)seen,
                (unsigned long long)wrong);
  check(wrong == 0 && seen > 0, line);
  if (o.die == "second") {
    check(gone && link.exit_code() == 77, "the second's end is seen, with its code");
    check(after > 300, "300 more frames of the first after it");
  } else {
    link.end(5000);
    std::snprintf(line, sizeof(line), "the second ends when it is asked to, code %d", link.exit_code());
    check(!link.runs() && link.exit_code() == 0, line);
  }
  card.device.wait_idle();
  taker.destroy();
  if (word) card.device.fn.vkDestroySemaphore(card.device.handle, word, nullptr);
  for (auto& l : look) card.allocator.destroy(l);
  card.device.fn.vkDestroyImageView(card.device.handle, view, nullptr);
  card.allocator.destroy(window);
  if (o.validation) {
    std::snprintf(line, sizeof(line), "Vulkan's checker: %u warnings, %u errors", card.instance.warnings.load(), card.instance.errors.load());
    if (card.instance.validation) check(card.instance.errors.load() == 0, line);
    else std::printf("        Vulkan's checker is not on this PC: nothing was checked by it\n");
  }
  std::printf("%d checks, %d failed\n", g_checked, g_failed);
  return g_failed ? 1 : 0;
}

}  // namespace

int main(int argc, char** argv) {
  Options o;
  bool is_second = false;
  std::vector<std::string> words;
  for (int i = 1; i < argc; ++i) {
    const std::string w = argv[i];
    words.push_back(w);
    const auto number = [&] {
      words.push_back(i + 1 < argc ? argv[i + 1] : "0");
      return i + 1 < argc ? std::atoi(argv[++i]) : 0;
    };
    if (w == "--frames") o.frames = number();
    else if (w == "--width") o.width = number();
    else if (w == "--height") o.height = number();
    else if (w == "--rate") o.rate = number();
    else if (w == "--work") o.work = number();
    else if (w == "--device") o.device = number();
    else if (w == "--card") o.card = true;
    else if (w == "--resize") o.resize = true;
    else if (w == "--validation") o.validation = true;
    else if (w == "--second") is_second = true;
    else if (w == "--die" && i + 1 < argc) words.push_back(argv[i + 1]), o.die = argv[++i];
    else {
      std::printf("unknown word: %s\n", w.c_str());
      return 2;
    }
  }
  return is_second ? second(o) : first(o, words);
}
