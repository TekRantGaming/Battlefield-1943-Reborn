// NativeXRenderer - see capture.h.

#include "capture.h"

#include <rex/logging.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "GraphicsAccessories.hpp"
#include "RefCntAutoPtr.hpp"
#include "Texture.h"

namespace native_x_renderer {

using namespace Diligent;

namespace {

// A 24-bit BMP of `rgba` rows (top first), BGRA or RGBA as `bgra` says.
void WriteBmp(const std::string& path, const std::vector<uint8_t>& pixels, uint32_t width, uint32_t height,
              uint32_t stride, bool bgra) {
  const uint32_t row = (width * 3 + 3) & ~3u;
  const uint32_t size = 54 + row * height;
  std::vector<uint8_t> out(size, 0);
  auto u32 = [&](size_t at, uint32_t v) { std::memcpy(&out[at], &v, 4); };
  auto u16 = [&](size_t at, uint16_t v) { std::memcpy(&out[at], &v, 2); };
  out[0] = 'B', out[1] = 'M';
  u32(2, size);
  u32(10, 54);
  u32(14, 40);
  u32(18, width);
  u32(22, uint32_t(-int32_t(height)));  // top down
  u16(26, 1);
  u16(28, 24);
  u32(34, row * height);
  for (uint32_t y = 0; y < height; ++y) {
    const uint8_t* src = pixels.data() + size_t(y) * stride;
    uint8_t* dst = out.data() + 54 + size_t(y) * row;
    for (uint32_t x = 0; x < width; ++x, src += 4, dst += 3) {
      dst[0] = bgra ? src[0] : src[2];
      dst[1] = src[1];
      dst[2] = bgra ? src[2] : src[0];
    }
  }
  std::ofstream f(path, std::ios::binary);
  f.write(reinterpret_cast<const char*>(out.data()), std::streamsize(out.size()));
}

}  // namespace

struct FrameCapture::Impl {
  IRenderDevice* device = nullptr;
  std::string dir;
  std::string request_file;
  std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
  struct Burst {
    double at = 0;
    uint32_t count = 8;
  };
  std::vector<Burst> bursts;  // by time, the next first
  uint32_t left = 0;          // frames still to take in the running burst
  uint32_t burst_index = 0, frame_in_burst = 0;
  struct Slot {
    RefCntAutoPtr<ITexture> staging;
    uint64_t frame = 0;  // the device frame it was copied in
    bool pending = false;
    std::string name;
  };
  static constexpr uint32_t kSlots = 12;
  std::array<Slot, kSlots> slots;
  uint32_t next_slot = 0;
  uint32_t check_every = 0;
  // The writer thread.
  struct Job {
    std::string path;
    std::vector<uint8_t> pixels;
    uint32_t width = 0, height = 0, stride = 0;
    bool bgra = false;
  };
  std::mutex mutex;
  std::condition_variable wake;
  std::deque<Job> jobs;
  bool stop = false;
  std::thread writer;
  uint32_t written = 0, dropped = 0;

  void Writer() {
    for (;;) {
      Job job;
      {
        std::unique_lock lock(mutex);
        wake.wait(lock, [&] { return stop || !jobs.empty(); });
        if (jobs.empty()) return;
        job = std::move(jobs.front());
        jobs.pop_front();
      }
      WriteBmp(job.path, job.pixels, job.width, job.height, job.stride, job.bgra);
    }
  }
};

bool FrameCapture::Initialize(IRenderDevice* device) {
  const char* spec = std::getenv("NXR_CAPTURE");
  const char* file = std::getenv("NXR_CAPTURE_FILE");
  if ((!spec || !*spec) && (!file || !*file)) return false;
  impl_ = new Impl;
  impl_->device = device;
  const char* dir = std::getenv("NXR_CAPTURE_DIR");
  impl_->dir = dir && *dir ? dir : ".";
  std::error_code ec;
  std::filesystem::create_directories(impl_->dir, ec);
  if (file && *file) impl_->request_file = file;
  if (spec && *spec) {
    std::string s(spec);
    size_t at = 0;
    while (at < s.size()) {
      size_t end = s.find(',', at);
      if (end == std::string::npos) end = s.size();
      std::string item = s.substr(at, end - at);
      Impl::Burst burst;
      size_t x = item.find('x');
      burst.at = std::atof(item.substr(0, x).c_str());
      if (x != std::string::npos) burst.count = uint32_t(std::clamp(std::atoi(item.c_str() + x + 1), 1, 600));
      impl_->bursts.push_back(burst);
      at = end + 1;
    }
    std::sort(impl_->bursts.begin(), impl_->bursts.end(),
              [](const Impl::Burst& a, const Impl::Burst& b) { return a.at < b.at; });
  }
  impl_->writer = std::thread([this] { impl_->Writer(); });
  enabled_ = true;
  REXLOG_INFO("[native_x_renderer] frame capture (D803): {} burst(s) asked for{}, into {}", impl_->bursts.size(),
              impl_->request_file.empty() ? "" : ", and on request by " + impl_->request_file, impl_->dir);
  return true;
}

FrameCapture::~FrameCapture() {
  if (!impl_) return;
  {
    std::lock_guard lock(impl_->mutex);
    impl_->stop = true;
  }
  impl_->wake.notify_all();
  if (impl_->writer.joinable()) impl_->writer.join();
  // The staging textures and the fence go with the process (the device may be gone).
  impl_->slots = {};
}

void FrameCapture::OnPresent(IDeviceContext* context, ITextureView* back_buffer, uint64_t presenting,
                             uint64_t completed) {
  if (!enabled_ || !impl_ || !back_buffer) return;
  Impl& m = *impl_;
  // Finished copies to the writer: their frame done on the GPU.
  for (Impl::Slot& slot : m.slots) {
    if (!slot.pending || slot.frame > completed) continue;
    const TextureDesc& desc = slot.staging->GetDesc();
    MappedTextureSubresource mapped;
    context->MapTextureSubresource(slot.staging, 0, 0, MAP_READ, MAP_FLAG_DO_NOT_WAIT, nullptr, mapped);
    if (mapped.pData) {
      Impl::Job job;
      job.path = slot.name;
      job.width = desc.Width;
      job.height = desc.Height;
      job.stride = uint32_t(mapped.Stride);
      job.bgra = desc.Format == TEX_FORMAT_BGRA8_UNORM || desc.Format == TEX_FORMAT_BGRA8_UNORM_SRGB;
      job.pixels.assign(static_cast<const uint8_t*>(mapped.pData),
                        static_cast<const uint8_t*>(mapped.pData) + size_t(mapped.Stride) * desc.Height);
      context->UnmapTextureSubresource(slot.staging, 0, 0);
      {
        std::lock_guard lock(m.mutex);
        m.jobs.push_back(std::move(job));
      }
      m.wake.notify_one();
      ++m.written;
    }
    slot.pending = false;
  }
  // A burst to start?
  if (!m.left) {
    const double now = std::chrono::duration<double>(std::chrono::steady_clock::now() - m.start).count();
    if (!m.bursts.empty() && now >= m.bursts.front().at) {
      m.left = m.bursts.front().count;
      m.bursts.erase(m.bursts.begin());
    } else if (!m.request_file.empty() && ++m.check_every >= 10) {
      m.check_every = 0;
      std::ifstream f(m.request_file);
      if (f) {
        uint32_t count = 8;
        f >> count;
        f.close();
        std::error_code ec;
        std::filesystem::remove(m.request_file, ec);
        m.left = std::clamp(count, 1u, 600u);
      }
    }
    if (m.left) {
      ++m.burst_index;
      m.frame_in_burst = 0;
      REXLOG_INFO("[native_x_renderer] frame capture: burst {} of {} frames at {:.2f} s", m.burst_index, m.left, now);
    }
  }
  if (!m.left) return;
  ITexture* source = back_buffer->GetTexture();
  const TextureDesc& source_desc = source->GetDesc();
  Impl::Slot& slot = m.slots[m.next_slot];
  if (slot.pending) {
    ++m.dropped;  // the writer fell behind: this frame is not taken
    --m.left;
    ++m.frame_in_burst;
    return;
  }
  m.next_slot = (m.next_slot + 1) % Impl::kSlots;
  if (!slot.staging || slot.staging->GetDesc().Width != source_desc.Width ||
      slot.staging->GetDesc().Height != source_desc.Height || slot.staging->GetDesc().Format != source_desc.Format) {
    slot.staging.Release();
    TextureDesc desc;
    desc.Name = "NativeXRenderer frame capture";
    desc.Type = RESOURCE_DIM_TEX_2D;
    desc.Width = source_desc.Width;
    desc.Height = source_desc.Height;
    desc.Format = source_desc.Format;
    desc.Usage = USAGE_STAGING;
    desc.CPUAccessFlags = CPU_ACCESS_READ;
    m.device->CreateTexture(desc, nullptr, &slot.staging);
    if (!slot.staging) {
      m.left = 0;
      return;
    }
  }
  CopyTextureAttribs copy{source, RESOURCE_STATE_TRANSITION_MODE_TRANSITION, slot.staging,
                          RESOURCE_STATE_TRANSITION_MODE_TRANSITION};
  context->CopyTexture(copy);
  // The back buffer is presented next: back in the state the swap chain expects.
  StateTransitionDesc back{source, RESOURCE_STATE_UNKNOWN, RESOURCE_STATE_RENDER_TARGET, STATE_TRANSITION_FLAG_UPDATE_STATE};
  context->TransitionResourceStates(1, &back);
  slot.frame = presenting;
  slot.pending = true;
  char name[64];
  std::snprintf(name, sizeof(name), "/burst%02u_%03u.bmp", m.burst_index, m.frame_in_burst);
  slot.name = m.dir + name;
  ++m.frame_in_burst;
  --m.left;
}

}  // namespace native_x_renderer
