// The recommended settings table (recommended_settings.h, bf/hardware/recommended-settings.txt): GPU and processor
// names, as Vulkan and the processor name them on Windows and Linux, to the preset and upscaler they should get, the
// fallbacks for GPUs the table does not know, and the caps.
// Build (no game, no SDK): clang++ -std=c++20 -I bf/src bf/tests/recommended_settings_tests.cpp -o recommended_tests
// Run from the repository's root (or give the table's path): recommended_tests [table] [--list]
// --list prints every gpu line with what it gives at 1080p, 1440p, 4K and 3440 x 1440 (docs/RECOMMENDED-SETTINGS.md).
#include "recommended_settings.h"

#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>

using namespace bf1943::recommended;

namespace {
int failures = 0, checks = 0;
constexpr uint64_t kGiB = 1ull << 30;

Hardware Gpu(const char* name, GpuKind kind, double vram_gib, uint32_t vendor, const char* cpu = "AMD Ryzen 7 7800X3D 8-Core Processor",
             int threads = 16, uint32_t vulkan = (1u << 22) | (3u << 12)) {
  Hardware h;
  h.gpu_name = name;
  h.kind = kind;
  h.vram_bytes = uint64_t(vram_gib * double(kGiB));
  h.vendor_id = vendor;
  h.cpu_name = cpu;
  h.cpu_threads = threads;
  h.cpu_cores = threads / 2;
  h.vulkan_api = vulkan;
  return h;
}
constexpr uint32_t kNv = 0x10DE, kAmd = 0x1002, kIntel = 0x8086;
constexpr GpuKind kD = GpuKind::kDiscrete, kI = GpuKind::kIntegrated;

void Expect(const Table& t, const Hardware& hw, const char* preset, const char* upscaler, bool from_table = true,
            const char* mode = "quality") {
  ++checks;
  const Recommendation r = Recommend(t, hw);
  const bool ok =
      r.preset == PresetIndex(preset) && r.upscaler == upscaler && r.from_table == from_table && r.mode == mode;
  if (!ok) {
    std::printf("FAIL %s / %s at %dx%d: %s %s %s (%s), want %s %s %s (%s)\n", hw.gpu_name.c_str(), hw.cpu_name.c_str(),
                r.out_w, r.out_h, kPresetNames[r.preset], r.upscaler.c_str(), r.mode.c_str(),
                r.from_table ? "table" : "fallback", preset, upscaler, mode, from_table ? "table" : "fallback");
    std::printf("     why: %s\n", r.why.c_str());
    ++failures;
  }
}
Hardware At(Hardware h, int w, int h_, bool fill = true) {
  h.out_w = w, h.out_h = h_, h.fill_screen = fill;
  return h;
}
// "Ultra" at Quality, "High B" at Balanced, "Medium P" at Performance.
std::string Short(const Recommendation& r) {
  std::string s = kPresetNames[r.preset];
  if (r.mode == "balanced") s += " B";
  if (r.mode == "performance") s += " P";
  return s;
}
}  // namespace

int main(int argc, char** argv) {
  const char* path = "bf/hardware/recommended-settings.txt";
  bool list = false;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--list")) list = true;
    else path = argv[i];
  }
  std::ifstream f(path, std::ios::binary);
  if (!f) {
    std::printf("cannot read %s\n", path);
    return 2;
  }
  std::stringstream text;
  text << f.rdbuf();
  const Table t = Parse(text.str());
  for (const std::string& e : t.errors) std::printf("TABLE ERROR %s\n", e.c_str()), ++failures;
  if (list) {
    // Each line as a GPU of its own (a discrete one with enough memory, the caps left out): B = the upscaler at
    // Balanced, P = at Performance.
    std::printf("| GPU line | Score | 1080p | 1440p | 4K | 3440 x 1440 |\n|---|---|---|---|---|---|\n");
    for (const Rule& r : t.gpus) {
      Table one = t;
      one.gpus = {r};
      one.vram_caps.clear(), one.thread_caps.clear();
      Hardware h = Gpu("x", kD, 16, 0);
      h.gpu_name = r.words.empty() ? "" : r.text;
      Hardware probe;
      probe.gpu_name = "probe";
      auto at = [&](int w, int hh) {
        Table tt = one;
        tt.gpus[0].words = {"*"}, tt.gpus[0].not_words.clear();
        return Short(Recommend(tt, At(h, w, hh)));
      };
      std::printf("| %s | %s | %s | %s | %s | %s |\n", r.text.c_str(), r.score >= 0 ? ScoreText(r.score).c_str() : "-",
                  at(1920, 1080).c_str(), at(2560, 1440).c_str(), at(3840, 2160).c_str(), at(3440, 1440).c_str());
    }
    return 0;
  }

  // ---- this PC and the ROG Ally (measured)
  Expect(t, Gpu("NVIDIA GeForce RTX 4070 Ti", kD, 12, kNv), "Ultra", "dlss");
  Expect(t, Gpu("AMD Radeon Graphics (RADV PHOENIX)", kI, 4, kAmd, "AMD Ryzen Z1 Extreme", 16), "Low", "fsr");
  Expect(t, Gpu("AMD Radeon(TM) Graphics", kI, 4, kAmd, "AMD Ryzen Z1 Extreme", 16), "Low", "fsr");  // the Ally on Windows
  Expect(t, Gpu("AMD Radeon(TM) Graphics", kI, 4, kAmd, "AMD Ryzen Z1", 12), "Potato", "fsr");
  // Steam Deck (Linux and Windows names)
  Expect(t, Gpu("AMD Custom GPU 0405 (RADV VANGOGH)", kI, 1, kAmd, "AMD Custom APU 0405", 8), "Potato", "fsr");
  Expect(t, Gpu("AMD Custom GPU 0932", kI, 1, kAmd, "AMD Custom APU 0932", 8), "Potato", "fsr");

  // ---- NVIDIA
  Expect(t, Gpu("NVIDIA GeForce RTX 4090", kD, 24, kNv), "Ultra", "dlss");
  Expect(t, Gpu("NVIDIA GeForce RTX 5070", kD, 12, kNv), "Ultra", "dlss");
  Expect(t, Gpu("NVIDIA GeForce RTX 4070 Ti SUPER", kD, 16, kNv), "Ultra", "dlss");
  Expect(t, Gpu("NVIDIA GeForce RTX 4060 Ti", kD, 8, kNv), "Ultra", "dlss");
  Expect(t, Gpu("NVIDIA GeForce RTX 4060", kD, 8, kNv), "High", "dlss");
  Expect(t, Gpu("NVIDIA GeForce RTX 3060", kD, 12, kNv), "High", "dlss");
  Expect(t, Gpu("NVIDIA GeForce RTX 3050", kD, 8, kNv), "Medium", "dlss");
  Expect(t, Gpu("NVIDIA GeForce RTX 2060", kD, 6, kNv), "High", "dlss");
  Expect(t, Gpu("NVIDIA GeForce GTX 1660 SUPER", kD, 6, kNv), "Medium", "fsr");
  Expect(t, Gpu("NVIDIA GeForce GTX 1060 6GB", kD, 6, kNv), "Medium", "fsr");
  Expect(t, Gpu("NVIDIA GeForce GTX 1060 3GB", kD, 3, kNv), "Medium", "fsr");
  Expect(t, Gpu("NVIDIA GeForce GTX 1050 Ti", kD, 4, kNv), "Low", "fsr");
  Expect(t, Gpu("NVIDIA GeForce GTX 1050", kD, 2, kNv), "Potato", "fsr");  // score 9, under Low's 10
  Expect(t, Gpu("NVIDIA GeForce GT 1030", kD, 2, kNv), "Potato", "fsr");
  Expect(t, Gpu("NVIDIA GeForce GTX 970", kD, 4, kNv), "Low", "fsr");
  Expect(t, Gpu("NVIDIA GeForce GTX 980 Ti", kD, 6, kNv), "Medium", "fsr");
  // laptops
  Expect(t, Gpu("NVIDIA GeForce RTX 4060 Laptop GPU", kD, 8, kNv), "High", "dlss");
  Expect(t, Gpu("NVIDIA GeForce RTX 4050 Laptop GPU", kD, 6, kNv), "High", "dlss");
  Expect(t, Gpu("NVIDIA GeForce RTX 3050 Laptop GPU", kD, 4, kNv), "Medium", "dlss");
  Expect(t, Gpu("NVIDIA GeForce RTX 2060 with Max-Q Design", kD, 6, kNv), "Medium", "dlss");
  Expect(t, Gpu("NVIDIA GeForce GTX 1650 Ti", kD, 4, kNv), "Low", "fsr");
  Expect(t, Gpu("NVIDIA GeForce MX450", kD, 2, kNv), "Potato", "fsr");
  // a future model: the family line
  Expect(t, Gpu("NVIDIA GeForce RTX 6070", kD, 16, kNv), "Ultra", "dlss");

  // ---- AMD
  Expect(t, Gpu("AMD Radeon RX 7900 XTX", kD, 24, kAmd), "Ultra", "fsr");
  Expect(t, Gpu("AMD Radeon RX 7900 XT", kD, 20, kAmd), "Ultra", "fsr");
  Expect(t, Gpu("AMD Radeon RX 9070 XT", kD, 16, kAmd), "Ultra", "fsr");
  Expect(t, Gpu("AMD Radeon RX 6700 XT (RADV NAVI22)", kD, 12, kAmd), "Ultra", "fsr");
  Expect(t, Gpu("AMD Radeon RX 6600", kD, 8, kAmd), "High", "fsr");
  Expect(t, Gpu("AMD Radeon RX 5700 XT", kD, 8, kAmd), "High", "fsr");
  Expect(t, Gpu("AMD Radeon RX 580 Series", kD, 8, kAmd), "Medium", "fsr");
  Expect(t, Gpu("AMD Radeon RX 570 Series", kD, 4, kAmd), "Low", "fsr");
  Expect(t, Gpu("AMD Radeon RX 6500 XT", kD, 4, kAmd), "Medium", "fsr");
  Expect(t, Gpu("AMD Radeon RX 6800M", kD, 12, kAmd), "High", "fsr");
  // integrated
  Expect(t, Gpu("AMD Radeon 780M Graphics", kI, 2, kAmd, "AMD Ryzen 7 7840U w/ Radeon 780M Graphics"), "Low", "fsr");
  Expect(t, Gpu("AMD Radeon(TM) Graphics", kI, 2, kAmd, "AMD Ryzen 7 8840HS w/ Radeon 780M Graphics"), "Low", "fsr");
  Expect(t, Gpu("AMD Radeon 890M Graphics", kI, 4, kAmd, "AMD Ryzen AI 9 HX 370 w/ Radeon 890M"), "Low", "fsr");
  Expect(t, Gpu("AMD Radeon(TM) Graphics", kI, 2, kAmd, "AMD Ryzen 7 6800U with Radeon Graphics"), "Potato", "fsr");  // 680M: 9
  Expect(t, Gpu("AMD Radeon(TM) Graphics", kI, 2, kAmd, "AMD Ryzen 7 5800U with Radeon Graphics"), "Potato", "fsr");
  Expect(t, Gpu("AMD Radeon(TM) Graphics", kI, 0.5, kAmd, "AMD Ryzen 7 7800X3D 8-Core Processor"), "Potato", "fsr");
  Expect(t, Gpu("AMD Radeon 8060S Graphics", kI, 32, kAmd, "AMD RYZEN AI MAX+ 395 w/ Radeon 8060S"), "High", "fsr");

  // ---- Intel
  Expect(t, Gpu("Intel(R) Arc(TM) A770 Graphics", kD, 16, kIntel), "High", "xess");
  Expect(t, Gpu("Intel(R) Arc(TM) B580 Graphics", kD, 12, kIntel), "High", "xess");
  Expect(t, Gpu("Intel(R) Arc(tm) A750 Graphics (DG2)", kD, 8, kIntel), "High", "xess");
  Expect(t, Gpu("Intel(R) Arc(TM) A380 Graphics", kD, 6, kIntel), "Low", "xess");
  Expect(t, Gpu("Intel(R) Arc(TM) 140V GPU (16GB)", kI, 8, kIntel, "Intel(R) Core(TM) Ultra 7 258V"), "Low", "xess");
  Expect(t, Gpu("Intel(R) Arc(TM) Graphics", kI, 8, kIntel, "Intel(R) Core(TM) Ultra 7 155H"), "Low", "fsr");
  Expect(t, Gpu("Intel(R) Iris(R) Xe Graphics", kI, 2, kIntel, "11th Gen Intel(R) Core(TM) i7-1165G7 @ 2.80GHz"), "Potato", "fsr");
  Expect(t, Gpu("Intel(R) UHD Graphics 620", kI, 1, kIntel, "Intel(R) Core(TM) i5-8250U CPU @ 1.60GHz"), "Potato", "fsr");
  Expect(t, Gpu("Intel(R) UHD Graphics 770", kI, 1, kIntel, "13th Gen Intel(R) Core(TM) i5-13600K"), "Potato", "fsr");

  // ---- not in the table: the fallback lines
  Expect(t, Gpu("Some Future GPU 9000", kD, 16, 0x1234), "High", "fsr", false);
  Expect(t, Gpu("Some Future GPU 9000", kD, 8, 0x1234), "Medium", "fsr", false);
  Expect(t, Gpu("Some Old GPU", kD, 8, 0x1234, "x", 16, (1u << 22) | (1u << 12)), "Low", "fsr", false);
  Expect(t, Gpu("Some Old GPU", kD, 2, 0x1234), "Potato", "fsr", false);
  Expect(t, Gpu("AMD Radeon Graphics (RADV GFX1999)", kI, 2, kAmd, "AMD Ryzen Something New"), "Low", "fsr", false);
  Expect(t, Gpu("Intel(R) Graphics (XYZ)", kI, 2, kIntel, "Intel(R) Core(TM) Ultra 9 999X"), "Potato", "fsr", false);
  Expect(t, Gpu("llvmpipe (LLVM 15.0.7, 256 bits)", GpuKind::kCpu, 2, 0x10005), "Potato", "fsr", false);
  Expect(t, Gpu("", GpuKind::kUnknown, 0, 0, "", 0, 0), "Potato", "fsr", false);  // nothing found at all

  // ---- caps: graphics memory (discrete only) and processor threads
  Expect(t, Gpu("NVIDIA GeForce RTX 3050 6GB", kD, 6, kNv), "Medium", "dlss");
  Expect(t, Gpu("NVIDIA GeForce RTX 4070 Ti", kD, 12, kNv, "Intel(R) Core(TM) i3-7100 CPU", 4), "Medium", "dlss");
  Expect(t, Gpu("NVIDIA GeForce RTX 4070 Ti", kD, 12, kNv, "Intel(R) Pentium(R) CPU G4560", 3), "Low", "dlss");
  Expect(t, Gpu("NVIDIA GeForce GTX 1060 3GB", kD, 2.9, kNv), "Low", "fsr");  // under 3 GB: at most Low

  // ---- the screen's resolution: the upscaler deeper first (Quality, Balanced, Performance), then a lower preset
  {
    const Hardware ti = Gpu("NVIDIA GeForce RTX 4070 Ti", kD, 12, kNv);
    Expect(t, At(ti, 1920, 1080), "Ultra", "dlss");
    Expect(t, At(ti, 2560, 1440), "Ultra", "dlss");                        // x0.75: 75
    Expect(t, At(ti, 3840, 2160), "Ultra", "dlss", true, "balanced");      // Quality x0.5 = 50; Balanced x0.57
    Expect(t, At(ti, 3440, 1440), "Ultra", "dlss");                        // ultrawide, Fill screen: 2293 x 960 drawn
    const Hardware r4060 = Gpu("NVIDIA GeForce RTX 4060", kD, 8, kNv);
    Expect(t, At(r4060, 1920, 1080), "High", "dlss");
    Expect(t, At(r4060, 2560, 1440), "High", "dlss");                      // 37.5
    Expect(t, At(r4060, 3840, 2160), "High", "dlss", true, "performance"); // 1920 x 1080 drawn: 33.3
    const Hardware r1060 = Gpu("NVIDIA GeForce GTX 1060 6GB", kD, 6, kNv);
    Expect(t, At(r1060, 2560, 1440), "Medium", "fsr", true, "performance");  // 1280 x 720 drawn again
    Expect(t, At(r1060, 3840, 2160), "Low", "fsr", true, "balanced");    // 19 x 0.57
    const Hardware xe = Gpu("Intel(R) Iris(R) Xe Graphics", kI, 2, kIntel, "11th Gen Intel(R) Core(TM) i7-1165G7 @ 2.80GHz");
    Expect(t, At(xe, 1920, 1080), "Potato", "fsr");                        // every mode draws 1280 x 720: Quality
    Expect(t, At(xe, 3840, 2160), "Potato", "fsr", true, "performance");   // the fewest pixels
    // The ROG Ally's own screen (1920 x 1080) and a 1280 x 800 handheld: 1280 x 720 or less drawn, as at 1080p.
    const Hardware ally = Gpu("AMD Radeon Graphics (RADV PHOENIX)", kI, 4, kAmd, "AMD Ryzen Z1 Extreme", 16);
    Expect(t, At(ally, 1920, 1080), "Low", "fsr");
    Expect(t, At(ally, 1280, 800), "Low", "fsr");
    Expect(t, At(ally, 2560, 1600), "Low", "fsr", true, "performance");    // a 1600p external screen
    // Drawn sizes as the renderer makes them.
    int w = 0, h = 0;
    ++checks;
    DrawnSize(3840, 2160, true, 1.5, &w, &h);
    if (w != 2560 || h != 1440) std::printf("FAIL DrawnSize 4K Quality %dx%d\n", w, h), ++failures;
    ++checks;
    DrawnSize(1920, 1080, true, 2.0, &w, &h);
    if (w != 1280 || h != 720) std::printf("FAIL DrawnSize 1080p Performance %dx%d\n", w, h), ++failures;
    ++checks;
    DrawnSize(3440, 1440, false, 1.5, &w, &h);
    if (w != 1707 || h != 960) std::printf("FAIL DrawnSize ultrawide letterbox %dx%d\n", w, h), ++failures;
  }

  // ---- words: whole words, exclusions, the trademark marks
  {
    const std::vector<std::string> w = Words("Intel(R) Arc(TM) A770 Graphics");
    ++checks;
    if (w != std::vector<std::string>{"intel", "arc", "a770", "graphics"}) std::printf("FAIL Words\n"), ++failures;
  }
  std::printf("%d of %d checks passed\n", checks - failures, checks);
  return failures ? 1 : 0;
}
