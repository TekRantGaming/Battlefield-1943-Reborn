// The pages before the game on our present (task T-0210). pregame.h says what is done and where the rules come from.
#include "pregame.h"

namespace bf::render::present {

bool PreGame::create(backend::Device& device, backend::Allocator& allocator, backend::CommandPool& pool,
                     backend::Surface& surface, uint32_t width, uint32_t height, const PresenterConfig& config,
                     std::string* error) {
  destroy();
  device_ = &device;
  pool_ = &pool;
  // The passes' NIS modules are not used here; their block sizes are NVIDIA's whatever the GPU.
  if (!passes_.create(device, allocator, pool, NisArch::kNvidia, error) ||
      !overlay_.create(device, allocator, passes_, error) ||
      !presenter_.create(device, surface, width, height, config, error)) {
    destroy();
    return false;
  }
  return true;
}

bool PreGame::frame(uint32_t width, uint32_t height, const DrawOverlays& draw, VkBuffer copy_to) {
  if (!device_) return false;
  if (!presenter_.update_size(width, height)) return false;  // minimized: nothing to show
  VkCommandBuffer cmd = pool_->begin();
  PassTarget target;
  const bool shown = presenter_.begin(cmd, target);
  if (shown) {
    static constexpr float kBlack[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    passes_.clear(cmd, target, kBlack);
    if (draw) draw(cmd, target, overlay_);
    presenter_.end(cmd, copy_to);
  }
  const backend::Queue::Wait wait = presenter_.wait();
  const VkSemaphore signal = presenter_.signal();
  const uint64_t point = shown ? pool_->submit(cmd, &wait, 1, &signal, 1) : pool_->submit(cmd);
  point_ = point;
  passes_.close(point);
  overlay_.close(point);
  if (!shown) {
    presenter_.hidden(point);
    return false;
  }
  presenter_.present(point);
  ++frames_;
  return true;
}

void PreGame::destroy() {
  if (device_) device_->graphics.wait_idle();
  presenter_.destroy();
  overlay_.destroy();
  passes_.destroy();
  device_ = nullptr;
  pool_ = nullptr;
  frames_ = 0;
}

}  // namespace bf::render::present
