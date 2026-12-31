#include "harness.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string_view>

#ifdef _WIN32
#include <psapi.h>  // (backend/vk.h has windows.h)
// (after windows.h)
#include <dbghelp.h>
#else
#include <sys/resource.h>
#include <unistd.h>
#endif

#include "full_power.h"

namespace bf::render::weather::test {

namespace {

#ifdef _WIN32
// A test that is ended by a fault names the place, from its .pdb: the functions that were called, the last first.
LONG WINAPI name_the_place(EXCEPTION_POINTERS* info) {
  const HANDLE process = GetCurrentProcess();
  SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME);
  SymInitialize(process, nullptr, TRUE);
  CONTEXT at = *info->ContextRecord;
  STACKFRAME64 frame{};
  frame.AddrPC.Offset = at.Rip, frame.AddrFrame.Offset = at.Rbp, frame.AddrStack.Offset = at.Rsp;
  frame.AddrPC.Mode = frame.AddrFrame.Mode = frame.AddrStack.Mode = AddrModeFlat;
  std::printf("FAIL ended by 0x%08lX in\n", info->ExceptionRecord->ExceptionCode);
  for (int i = 0; i < 24 && StackWalk64(IMAGE_FILE_MACHINE_AMD64, process, GetCurrentThread(), &frame, &at, nullptr,
                                        SymFunctionTableAccess64, SymGetModuleBase64, nullptr);
       ++i) {
    alignas(SYMBOL_INFO) char room[sizeof(SYMBOL_INFO) + 512] = {};
    SYMBOL_INFO* const symbol = reinterpret_cast<SYMBOL_INFO*>(room);
    symbol->SizeOfStruct = sizeof(SYMBOL_INFO), symbol->MaxNameLen = 511;
    IMAGEHLP_LINE64 line{};
    line.SizeOfStruct = sizeof(line);
    DWORD64 into = 0;
    DWORD column = 0;
    const bool named = SymFromAddr(process, frame.AddrPC.Offset, &into, symbol);
    const bool lined = SymGetLineFromAddr64(process, frame.AddrPC.Offset, &column, &line);
    std::printf("  %s %s:%lu\n", named ? symbol->Name : "?", lined ? line.FileName : "", lined ? line.LineNumber : 0ul);
  }
  return EXCEPTION_EXECUTE_HANDLER;
}
#endif

}  // namespace

int g_checks = 0, g_failures = 0;

void expect(bool ok, const std::string& what) {
  ++g_checks;
  if (ok) return;
  ++g_failures;
  std::printf("FAIL %s\n", what.c_str());
}

Options options(int argc, char** argv) {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  // Below the other programs: the driver translates shaders on every processor there is, and a game that is tested or
  // played beside this must not wait for it.
#ifdef _WIN32
  SetUnhandledExceptionFilter(name_the_place);
  SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS);
#else
  if (nice(5) == -1) std::printf("the priority stays as it was\n");
#endif
  ask_for_full_power();
  Options o;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--no-validation")) o.validation = false;
    else if (!std::strcmp(argv[i], "--device") && i + 1 < argc) o.device = int32_t(std::atoi(argv[++i]));
    else o.rest.push_back(argv[i]);
  }
  return o;
}

namespace {

// What Vulkan's loader says on a Linux PC that has Mesa's driver for Windows' Direct3D 12 among its drivers: it cannot run
// there, and the loader leaves it out. This one line is counted as harmless, by its whole text but the driver's folder.
std::atomic<uint32_t> g_left_out{0};

bool is_left_out_driver(std::string_view line) {
  constexpr std::string_view kBegins =
      "vulkan: terminator_CreateInstance: Received return code -9 from call to vkCreateInstance in ICD ";
  constexpr std::string_view kEnds = "/libvulkan_dzn.so. Skipping this driver.";
  return line.starts_with(kBegins) && line.ends_with(kEnds) && line.find(' ', kBegins.size()) == line.size() - kEnds.size() + kEnds.find(' ');
}

void log_line(int level, const char* text) {
  static const char* const kLevels[] = {"info", "warning", "error"};
  const bool harmless = level == 1 && is_left_out_driver(text);
  g_left_out += harmless;
  std::fprintf(stderr, "[backend %s] %s%s\n", kLevels[std::clamp(level, 0, 2)], text, harmless ? " (known, harmless)" : "");
}

}  // namespace

bool Gpu::create(const Options& options) {
  g_left_out = 0;
  backend::set_log(log_line);
  backend::InstanceConfig ic;
  ic.application = "bf weather test";
  ic.validation = options.validation;
  ic.debug_utils = true;
  ic.surfaces = false;
  std::string error;
  if (!instance.create(ic, &error)) {
    std::printf("FAIL instance: %s\n", error.c_str());
    return false;
  }
  device = std::make_unique<backend::Device>();
  backend::DeviceConfig dc;
  dc.index = options.device;
  if (!device->create(instance, dc, &error)) {
    std::printf("FAIL device: %s\n", error.c_str());
    return false;
  }
  std::printf("device: %s\n", device->properties.deviceName);
  if (!allocator.create(*device) || !pool.create(*device, device->graphics)) {
    std::printf("FAIL set up: %s\n", error.c_str());
    return false;
  }
  gfx.create(*device, allocator, device->graphics);
  context = std::make_unique<gfx::IDeviceContext>(gfx);
  context->set_flush([this] { flush(); });
  return true;
}

Gpu::~Gpu() {
  if (!device) return;
  device->wait_idle();
  context.reset();
  gfx.shutdown();
}

bool Gpu::flush() {
  const VkCommandBuffer cmd = context->command_buffer();
  context->end();
  point_ = pool.submit(cmd);
  if (!point_) return false;
  gfx.submitted(point_);
  const bool done = pool.queue().wait(point_, 20'000'000'000ull);
  if (!done) std::printf("FAIL the GPU did not finish a submit in 20 seconds\n");
  gfx.collect();
  context->begin(pool.begin());
  return done;
}

bool Gpu::submit(const std::function<void(gfx::IDeviceContext&)>& record) {
  const VkCommandBuffer cmd = pool.begin();
  if (!cmd) return false;
  context->begin(cmd);
  record(*context);
  const VkCommandBuffer last = context->command_buffer();
  context->end();
  point_ = pool.submit(last);
  if (!point_) return false;
  gfx.submitted(point_);
  gfx.collect();
  return true;
}

void Gpu::wait() {
  if (point_ && !pool.queue().wait(point_, 20'000'000'000ull)) {
    ++g_failures;
    std::printf("FAIL the GPU did not finish in 20 seconds\n");
  }
}

bool Gpu::frame(const std::function<void(gfx::IDeviceContext&)>& record) {
  if (!submit(record)) {
    ++g_failures;
    std::printf("FAIL a submit\n");
    return false;
  }
  wait();
  return !device->lost();
}

int Gpu::finish() {
  device->wait_idle();
  if (instance.validation)
    std::printf("validation layer: on, %u warnings, %u errors\n", instance.warnings.load(), instance.errors.load());
  else
    std::printf("validation layer: %s\n", instance.validation_present ? "off" : "absent on this PC (not installed)");
  expect(!device->lost(), "the device is there to the end");
  // (Vulkan's loader warns of a layer that a variable of the environment adds: run.py --rules.)
  const bool quiet = instance.warnings.load() == g_left_out.load() || std::getenv("VK_INSTANCE_LAYERS");
  expect(quiet && instance.errors.load() == 0, "no message from the layer or the driver");
  std::printf("%s: %d checks, %d failed\n", g_failures ? "FAILED" : "PASSED", g_checks, g_failures);
  return g_failures ? 1 : 0;
}

gfx::RefCntAutoPtr<gfx::IShader> shader(gfx::IRenderDevice& device, std::span<const ShaderCode> codes, const char* name) {
  gfx::RefCntAutoPtr<gfx::IShader> out;
  for (const ShaderCode& code : codes) {
    if (std::strcmp(code.name, name)) continue;
    gfx::ShaderCreateInfo info;
    info.Desc.Name = code.name;
    info.Desc.ShaderType = code.type;
    info.ByteCode = code.words;
    info.ByteCodeSize = code.bytes;
    device.CreateShader(info, &out);
  }
  expect(out != nullptr, std::string("shader ") + name);
  return out;
}

#ifdef _WIN32
double held_mb() {
  PROCESS_MEMORY_COUNTERS_EX held = {};
  K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&held), sizeof(held));
  return double(held.PrivateUsage) / double(1 << 20);
}

double processor_ms() {
  FILETIME made, gone, kernel = {}, user = {};
  GetProcessTimes(GetCurrentProcess(), &made, &gone, &kernel, &user);
  const auto number = [](const FILETIME& t) { return uint64_t(t.dwHighDateTime) << 32 | t.dwLowDateTime; };
  return double(number(kernel) + number(user)) / 1e4;
}
#else
double held_mb() {
  unsigned long pages[7] = {};  // (statm: the sixth is what the program has asked for, its stacks with it)
  if (std::FILE* f = std::fopen("/proc/self/statm", "r")) {
    for (unsigned long& each : pages)
      if (std::fscanf(f, "%lu", &each) != 1) break;
    std::fclose(f);
  }
  return double(pages[5]) * double(sysconf(_SC_PAGESIZE)) / double(1 << 20);
}

double processor_ms() {
  rusage used{};
  getrusage(RUSAGE_SELF, &used);
  const auto ms = [](const timeval& t) { return double(t.tv_sec) * 1e3 + double(t.tv_usec) / 1e3; };
  return ms(used.ru_utime) + ms(used.ru_stime);
}
#endif

float half_to_float(uint16_t half) {
  const uint32_t sign = uint32_t(half & 0x8000u) << 16;
  uint32_t exponent = (half >> 10) & 31u, fraction = half & 1023u;
  uint32_t bits;
  if (exponent == 31) {
    bits = sign | 0x7F800000u | (fraction << 13);
  } else if (exponent) {
    bits = sign | ((exponent + 112u) << 23) | (fraction << 13);
  } else if (fraction) {
    exponent = 113;
    while (!(fraction & 1024u)) fraction <<= 1, --exponent;
    bits = sign | (exponent << 23) | ((fraction & 1023u) << 13);
  } else {
    bits = sign;
  }
  float out;
  std::memcpy(&out, &bits, 4);
  return out;
}

namespace {

// A small float of `mantissa` bits with no sign (the parts of R11G11B10).
float small_float(uint32_t bits, uint32_t mantissa) {
  const uint32_t exponent = bits >> mantissa, fraction = bits & ((1u << mantissa) - 1u);
  if (exponent == 31) return fraction ? NAN : INFINITY;
  const float part = float(fraction) / float(1u << mantissa);
  return exponent ? std::ldexp(1.0f + part, int(exponent) - 15) : std::ldexp(part, -14);
}

uint32_t texel_size(gfx::TEXTURE_FORMAT format) {
  switch (format) {
    case gfx::TEX_FORMAT_R8_UNORM: return 1;
    case gfx::TEX_FORMAT_RG8_UNORM:
    case gfx::TEX_FORMAT_R16_UNORM:
    case gfx::TEX_FORMAT_R16_SNORM:
    case gfx::TEX_FORMAT_R16_FLOAT: return 2;
    case gfx::TEX_FORMAT_RGBA16_FLOAT:
    case gfx::TEX_FORMAT_RGBA16_UNORM:
    case gfx::TEX_FORMAT_RG32_FLOAT: return 8;
    case gfx::TEX_FORMAT_RGBA32_FLOAT: return 16;
    default: return 4;
  }
}

void texel(gfx::TEXTURE_FORMAT format, const uint8_t* p, float* out) {
  out[0] = out[1] = out[2] = 0.0f, out[3] = 1.0f;
  auto u16 = [&](int i) { uint16_t v; std::memcpy(&v, p + i * 2, 2); return v; };
  auto f32 = [&](int i) { float v; std::memcpy(&v, p + i * 4, 4); return v; };
  uint32_t word = 0;
  switch (format) {
    case gfx::TEX_FORMAT_R8_UNORM: out[0] = p[0] / 255.0f; break;
    case gfx::TEX_FORMAT_RG8_UNORM: for (int i = 0; i < 2; ++i) out[i] = p[i] / 255.0f; break;
    case gfx::TEX_FORMAT_RGBA8_UNORM:
    case gfx::TEX_FORMAT_RGBA8_UNORM_SRGB: for (int i = 0; i < 4; ++i) out[i] = p[i] / 255.0f; break;
    case gfx::TEX_FORMAT_R16_UNORM: out[0] = u16(0) / 65535.0f; break;
    case gfx::TEX_FORMAT_R16_SNORM: out[0] = std::max(float(int16_t(u16(0))) / 32767.0f, -1.0f); break;
    case gfx::TEX_FORMAT_R16_FLOAT: out[0] = half_to_float(u16(0)); break;
    case gfx::TEX_FORMAT_RG16_FLOAT: for (int i = 0; i < 2; ++i) out[i] = half_to_float(u16(i)); break;
    case gfx::TEX_FORMAT_RGBA16_FLOAT: for (int i = 0; i < 4; ++i) out[i] = half_to_float(u16(i)); break;
    case gfx::TEX_FORMAT_RGBA16_UNORM: for (int i = 0; i < 4; ++i) out[i] = u16(i) / 65535.0f; break;
    case gfx::TEX_FORMAT_D32_FLOAT:
    case gfx::TEX_FORMAT_R32_FLOAT: out[0] = f32(0); break;
    case gfx::TEX_FORMAT_RG32_FLOAT: for (int i = 0; i < 2; ++i) out[i] = f32(i); break;
    case gfx::TEX_FORMAT_RGBA32_FLOAT: for (int i = 0; i < 4; ++i) out[i] = f32(i); break;
    case gfx::TEX_FORMAT_R32_UINT: std::memcpy(&word, p, 4), out[0] = float(word); break;
    case gfx::TEX_FORMAT_R11G11B10_FLOAT:
      std::memcpy(&word, p, 4);
      out[0] = small_float(word & 2047u, 6), out[1] = small_float((word >> 11) & 2047u, 6), out[2] = small_float(word >> 22, 5);
      break;
    case gfx::TEX_FORMAT_RGB10A2_UNORM:
      std::memcpy(&word, p, 4);
      for (int i = 0; i < 3; ++i) out[i] = float((word >> (10 * i)) & 1023u) / 1023.0f;
      out[3] = float(word >> 30) / 3.0f;
      break;
    default: break;
  }
}

}  // namespace

bool read(Gpu& gpu, gfx::ITexture* texture, Picture& out, uint32_t level, uint32_t layer) {
  using namespace gfx;
  const TextureDesc& from = texture->GetDesc();
  const bool volume = from.Type == RESOURCE_DIM_TEX_3D;
  TextureDesc desc;
  desc.Name = "read back";
  desc.Type = RESOURCE_DIM_TEX_2D;
  desc.Width = std::max(1u, from.Width >> level), desc.Height = std::max(1u, from.Height >> level);
  desc.Format = from.Format;
  desc.Usage = USAGE_STAGING;
  desc.CPUAccessFlags = CPU_ACCESS_READ;
  RefCntAutoPtr<ITexture> staging;
  gpu.gfx.CreateTexture(desc, nullptr, &staging);
  if (!staging) return false;
  bool ok = gpu.frame([&](IDeviceContext& c) {
    CopyTextureAttribs copy;
    copy.pSrcTexture = texture, copy.SrcMipLevel = level, copy.SrcSlice = volume ? 0 : layer;
    Box box(0, desc.Width, 0, desc.Height, layer, layer + 1);
    if (volume) copy.pSrcBox = &box;
    copy.pDstTexture = staging;
    c.CopyTexture(copy);
  });
  if (!ok) return false;
  out.width = desc.Width, out.height = desc.Height;
  out.texels.assign(size_t(out.width) * out.height * 4, 0.0f);
  ok = false;
  gpu.frame([&](IDeviceContext& c) {
    MappedTextureSubresource mapped;
    c.MapTextureSubresource(staging, 0, 0, MAP_READ, MAP_FLAG_DO_NOT_WAIT, nullptr, mapped);
    if (!mapped.pData) return;
    const uint32_t size = texel_size(desc.Format);
    for (uint32_t y = 0; y < out.height; ++y)
      for (uint32_t x = 0; x < out.width; ++x)
        texel(desc.Format, static_cast<const uint8_t*>(mapped.pData) + y * mapped.Stride + size_t(x) * size,
              &out.texels[(size_t(y) * out.width + x) * 4]);
    c.UnmapTextureSubresource(staging, 0, 0);
    ok = true;
  });
  return ok;
}

Difference compare(const Picture& a, const Picture& b, uint32_t channels, float limit) {
  Difference d;
  if (a.width != b.width || a.height != b.height || a.texels.empty()) {
    d.mean = d.worst = INFINITY, d.over = 1;
    return d;
  }
  d.texels = uint64_t(a.width) * a.height;
  uint64_t count = 0;
  for (uint32_t y = 0; y < a.height; ++y) {
    for (uint32_t x = 0; x < a.width; ++x) {
      const float *p = a.at(x, y), *q = b.at(x, y);
      bool over = false;
      for (uint32_t i = 0; i < 4; ++i) {
        if (!(channels & (1u << i))) continue;
        ++count;
        const bool pn = !std::isfinite(p[i]), qn = !std::isfinite(q[i]);
        const double diff = pn && qn ? 0.0 : pn || qn ? 1e9 : std::fabs(double(p[i]) - double(q[i]));
        d.mean += diff;
        if (!pn) d.scale += std::fabs(double(p[i]));
        if (diff > d.worst) d.worst = diff, d.worst_x = x, d.worst_y = y;
        over |= diff > limit;
      }
      d.over += over;
    }
  }
  d.mean /= double(std::max<uint64_t>(count, 1)), d.scale /= double(std::max<uint64_t>(count, 1));
  return d;
}

void write_ppm(const std::string& path, const Picture& picture, float gain, bool gamma) {
  std::FILE* f = std::fopen(path.c_str(), "wb");
  if (!f) return;
  std::fprintf(f, "P6\n%u %u\n255\n", picture.width, picture.height);
  std::vector<uint8_t> row(size_t(picture.width) * 3);
  for (uint32_t y = 0; y < picture.height; ++y) {
    for (uint32_t x = 0; x < picture.width; ++x)
      for (uint32_t i = 0; i < 3; ++i) {
        float v = std::clamp(picture.at(x, y)[i] * gain, 0.0f, 1.0f);
        if (gamma) v = std::pow(v, 1.0f / 2.2f);
        row[x * 3 + i] = uint8_t(std::isfinite(v) ? v * 255.0f + 0.5f : 255.0f);
      }
    std::fwrite(row.data(), 1, row.size(), f);
  }
  std::fclose(f);
}

}  // namespace bf::render::weather::test
