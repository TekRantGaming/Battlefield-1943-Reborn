// This PC's hardware and its recommended graphics preset (hardware_info.h).

#include "hardware_info.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <utility>

#include <rex/logging.h>

#include "gpu_preference.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86)
#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
#else
#include <cpuid.h>
#endif
#define BF_HAVE_CPUID 1
#endif
#if defined(__APPLE__)
#include <sys/sysctl.h>
#endif

namespace bf1943 {

extern const char* const kRecommendedSettingsText;  // recommended_table.cpp (generated from the table)

const recommended::Table& RecommendedTable() {
  static const recommended::Table table = [] {
    recommended::Table t = recommended::Parse(kRecommendedSettingsText);
    for (const std::string& e : t.errors) REXLOG_WARN("BF recommended: the table: {}", e);
    return t;
  }();
  return table;
}

namespace {
std::string Squeeze(std::string s) {
  std::string out;
  for (char c : s) {
    if (c == '\0') break;
    if (std::isspace(static_cast<unsigned char>(c))) {
      if (!out.empty() && out.back() != ' ') out += ' ';
    } else {
      out += c;
    }
  }
  while (!out.empty() && out.back() == ' ') out.pop_back();
  return out;
}
}  // namespace

void DetectProcessor(std::string* name, int* cores, int* threads) {
  name->clear();
  *cores = 0;
  *threads = int(std::thread::hardware_concurrency());
#if defined(BF_HAVE_CPUID)
  {
    unsigned int regs[12] = {};
    bool ok = true;
    for (unsigned int i = 0; i < 3 && ok; ++i) {
#if defined(_MSC_VER) && !defined(__clang__)
      int r[4];
      __cpuid(r, int(0x80000002u + i));
      std::memcpy(regs + i * 4, r, sizeof(r));
#else
      unsigned int a = 0, b = 0, c = 0, d = 0;
      ok = __get_cpuid(0x80000002u + i, &a, &b, &c, &d) != 0;
      regs[i * 4] = a, regs[i * 4 + 1] = b, regs[i * 4 + 2] = c, regs[i * 4 + 3] = d;
#endif
    }
    if (ok) {
      char brand[49] = {};
      std::memcpy(brand, regs, 48);
      *name = Squeeze(brand);
    }
  }
#endif
#if defined(_WIN32)
  DWORD bytes = 0;
  GetLogicalProcessorInformationEx(RelationProcessorCore, nullptr, &bytes);
  if (bytes) {
    std::string buffer(bytes, '\0');
    auto* info = reinterpret_cast<SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(buffer.data());
    if (GetLogicalProcessorInformationEx(RelationProcessorCore, info, &bytes))
      for (DWORD at = 0; at < bytes;) {
        auto* e = reinterpret_cast<SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(buffer.data() + at);
        if (e->Relationship == RelationProcessorCore) ++*cores;
        if (!e->Size) break;
        at += e->Size;
      }
  }
#elif defined(__APPLE__)
  {
    int value = 0;
    size_t size = sizeof(value);
    if (sysctlbyname("hw.physicalcpu", &value, &size, nullptr, 0) == 0) *cores = value;
    char brand[128] = {};
    size = sizeof(brand) - 1;
    if (name->empty() && sysctlbyname("machdep.cpu.brand_string", brand, &size, nullptr, 0) == 0) *name = Squeeze(brand);
  }
#else
  {
    // Linux: the distinct (package, core) pairs in /proc/cpuinfo; its "model name" where cpuid gave none.
    std::ifstream f("/proc/cpuinfo");
    std::string line, package = "0";
    std::set<std::pair<std::string, std::string>> seen;
    auto value = [](const std::string& l) {
      const size_t colon = l.find(':');
      return colon == std::string::npos ? std::string() : Squeeze(l.substr(colon + 1));
    };
    while (std::getline(f, line)) {
      if (line.rfind("physical id", 0) == 0) package = value(line);
      else if (line.rfind("core id", 0) == 0) seen.insert({package, value(line)});
      else if (line.rfind("model name", 0) == 0 && name->empty()) *name = value(line);
    }
    *cores = int(seen.size());
  }
#endif
  if (*cores <= 0) *cores = *threads;
}

namespace {
std::once_flag g_once;
recommended::Hardware g_hardware;
recommended::Recommendation g_recommendation;
int g_start_w = 0, g_start_h = 0;
bool g_start_fill = true;

void Detect(int player_vulkan_device) {
  recommended::Hardware& hw = g_hardware;
  VulkanGpu gpu;
  const bool found = GameVulkanGpu(player_vulkan_device, &gpu);
  if (found) {
    hw.gpu_name = gpu.name;
    hw.vendor_id = gpu.vendor_id, hw.device_id = gpu.device_id;
    hw.kind = gpu.type == 1   ? recommended::GpuKind::kIntegrated
              : gpu.type == 2 ? recommended::GpuKind::kDiscrete
              : gpu.type == 3 ? recommended::GpuKind::kVirtual
              : gpu.type == 4 ? recommended::GpuKind::kCpu
                              : recommended::GpuKind::kUnknown;
    hw.vram_bytes = gpu.local_memory;
    hw.vulkan_api = gpu.api_version;
  }
  DetectProcessor(&hw.cpu_name, &hw.cpu_cores, &hw.cpu_threads);
  hw.out_w = g_start_w, hw.out_h = g_start_h, hw.fill_screen = g_start_fill;
  const recommended::Table& table = RecommendedTable();
  g_recommendation = recommended::Recommend(table, hw);
  static const char* kKinds[] = {"unknown", "integrated", "discrete", "virtual", "software"};
  REXLOG_INFO("BF recommended: GPU {} ({:04X}:{:04X}, {}, {} MB, Vulkan {}.{}{}); processor {} ({} cores, {} threads)",
              found ? hw.gpu_name : std::string("not found"), hw.vendor_id, hw.device_id, kKinds[int(hw.kind)],
              hw.vram_bytes / (1024 * 1024), (hw.vulkan_api >> 22) & 0x7F, (hw.vulkan_api >> 12) & 0x3FF,
              player_vulkan_device >= 0 ? ", the player's vulkan_device" : "",
              hw.cpu_name.empty() ? std::string("not named") : hw.cpu_name, hw.cpu_cores, hw.cpu_threads);
  REXLOG_INFO("BF recommended: {} preset, the upscaler at {} ({} for the temporal presets) for {} x {}{} (table "
              "revision {}): {}",
              recommended::kPresetNames[g_recommendation.preset], g_recommendation.mode, g_recommendation.upscaler,
              g_recommendation.out_w, g_recommendation.out_h, g_start_w > 0 ? "" : ", the screen not known yet",
              table.revision, g_recommendation.why);
}
}  // namespace

void SetStartPicture(int width, int height, bool fill_screen) {
  g_start_w = width > 0 && height > 0 ? width : 0;
  g_start_h = width > 0 && height > 0 ? height : 0;
  g_start_fill = fill_screen;
}

recommended::Recommendation RecommendationAt(int width, int height, bool fill_screen) {
  static std::mutex mutex;
  static int last_w = -1, last_h = -1;
  static bool last_fill = true;
  static recommended::Recommendation last;
  const recommended::Hardware& base = ThisPcHardware();
  std::lock_guard lock(mutex);
  if (width == last_w && height == last_h && fill_screen == last_fill) return last;
  recommended::Hardware hw = base;
  hw.out_w = width, hw.out_h = height, hw.fill_screen = fill_screen;
  last = recommended::Recommend(RecommendedTable(), hw);
  last_w = width, last_h = height, last_fill = fill_screen;
  REXLOG_INFO("BF recommended: at {} x {}: {} preset, the upscaler at {} (the label only; no setting changes): {}",
              last.out_w, last.out_h, recommended::kPresetNames[last.preset], last.mode, last.why);
  return last;
}

const recommended::Hardware& ThisPcHardware(int player_vulkan_device) {
  std::call_once(g_once, Detect, player_vulkan_device);
  return g_hardware;
}

const recommended::Recommendation& ThisPcRecommendation(int player_vulkan_device) {
  std::call_once(g_once, Detect, player_vulkan_device);
  return g_recommendation;
}

}  // namespace bf1943
