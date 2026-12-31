// What the tests of the sky, the weather and the night share (docs/r2d/sky.md): the device with no window, frames
// recorded and waited for, textures read back, and two pictures compared.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "../gfx/gfx.h"
#include "../shader_code.h"

namespace bf::render::weather::test {

extern int g_checks, g_failures;
void expect(bool ok, const std::string& what);

struct Options {
  bool validation = true;
  int32_t device = -1;
  std::vector<std::string> rest;  // what the harness does not know
};
Options options(int argc, char** argv);

// The device, one command pool and one context of the layer. A frame is recorded into one command buffer, submitted and
// waited for.
class Gpu {
 public:
  bool create(const Options& options);
  ~Gpu();
  // Records with `record`, submits and waits. Returns false when the GPU did not finish.
  bool frame(const std::function<void(gfx::IDeviceContext&)>& record);
  // The same without the wait. The point is passed later.
  bool submit(const std::function<void(gfx::IDeviceContext&)>& record);
  void wait();
  // Warnings and errors of the validation layer, checked at the end. Prints what the tests came to.
  int finish();

  backend::Instance instance;
  std::unique_ptr<backend::Device> device;
  backend::Allocator allocator;
  backend::CommandPool pool;
  gfx::IRenderDevice gfx;
  std::unique_ptr<gfx::IDeviceContext> context;

 private:
  bool flush();
  uint64_t point_ = 0;
};

gfx::RefCntAutoPtr<gfx::IShader> shader(gfx::IRenderDevice& device, std::span<const ShaderCode> codes, const char* name);

// A picture on the CPU: four floats a texel, whatever the texture's format is.
struct Picture {
  uint32_t width = 0, height = 0;
  std::vector<float> texels;
  const float* at(uint32_t x, uint32_t y) const { return &texels[(size_t(y) * width + x) * 4]; }
};
// Reads one level of one layer (or one slice of a volume). Waits for the GPU.
bool read(Gpu& gpu, gfx::ITexture* texture, Picture& out, uint32_t level = 0, uint32_t layer = 0);
double held_mb();  // the PC's memory this program has been promised
double processor_ms();  // the processor's time this program has had, on all its threads
float half_to_float(uint16_t half);

struct Difference {
  double mean = 0;       // of the absolute difference over all texels and the channels asked for
  double worst = 0;
  double scale = 0;      // the mean of the first picture's absolute values
  uint64_t over = 0;     // texels with a channel that differs by more than the limit
  uint64_t texels = 0;
  uint32_t worst_x = 0, worst_y = 0;
};
Difference compare(const Picture& a, const Picture& b, uint32_t channels, float limit);
void write_ppm(const std::string& path, const Picture& picture, float gain = 1.0f, bool gamma = false);

}  // namespace bf::render::weather::test
