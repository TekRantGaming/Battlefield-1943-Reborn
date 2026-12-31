// The mips of the event's pictures by tables (event/mips.h) and the reading of its files (event/files.h).
//
// The tables must give every byte the curve itself gives: asked for every float from 0 to 1 and both curves, then for
// whole pictures of many sizes beside the way they were ported first, which stands below. The files are read from a
// folder whose name no code page has.
//
// It also times both ways.
//
// Usage: bf_event_mips_test
#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "../files.h"
#include "../mips.h"

using namespace bf::render::event;

namespace {

// NativeXRenderer 0.4.8.14's christmas_textures.cpp and christmas_models.cpp (MIT, LICENSE-NativeXRenderer in the folder
// above).
namespace first {

float to_linear(uint8_t v) {
  const float c = v / 255.0f;
  return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}
uint8_t to_srgb(float c) {
  c = std::clamp(c, 0.0f, 1.0f);
  const float s = c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
  return uint8_t(std::lround(s * 255.0f));
}
float to_linear_22(uint8_t v) { return std::pow(v / 255.0f, 2.2f); }
uint8_t to_srgb_22(float v) {
  return uint8_t(std::clamp(std::pow(std::max(v, 0.0f), 1.0f / 2.2f) * 255.0f + 0.5f, 0.0f, 255.0f));
}

template <class Light, class Byte>
Mips mips(std::vector<uint8_t> top, uint32_t w, uint32_t h, bool srgb, Light light, Byte byte) {
  Mips levels;
  levels.push_back(std::move(top));
  while ((w > 1 || h > 1) && levels.size() < 14) {
    const uint32_t nw = std::max(1u, w / 2), nh = std::max(1u, h / 2);
    const std::vector<uint8_t>& up = levels.back();
    std::vector<uint8_t> down(size_t(nw) * nh * 4);
    for (uint32_t y = 0; y < nh; ++y)
      for (uint32_t x = 0; x < nw; ++x)
        for (uint32_t c = 0; c < 4; ++c) {
          float sum = 0.0f;
          for (uint32_t dy = 0; dy < 2; ++dy)
            for (uint32_t dx = 0; dx < 2; ++dx) {
              const uint32_t sx = std::min(x * 2 + dx, w - 1), sy = std::min(y * 2 + dy, h - 1);
              const uint8_t v = up[(size_t(sy) * w + sx) * 4 + c];
              sum += srgb && c < 3 ? light(v) : float(v);
            }
          sum *= 0.25f;
          down[(size_t(y) * nw + x) * 4 + c] = srgb && c < 3 ? byte(sum) : uint8_t(std::min(sum + 0.5f, 255.0f));
        }
    levels.push_back(std::move(down));
    w = nw, h = nh;
  }
  return levels;
}

}  // namespace first

uint32_t g_checks = 0, g_failures = 0;
void check(bool good, const char* what) {
  ++g_checks;
  if (good) return;
  ++g_failures;
  std::printf("FAILED: %s\n", what);
}

double ms_since(std::chrono::steady_clock::time_point from) {
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
}

// Every float from 0 to 1, on four threads.
void every_light(const LightCurve& curve, uint8_t (*byte)(float), const char* what) {
  const uint32_t end = std::bit_cast<uint32_t>(1.0f) + 1;
  std::atomic<uint64_t> wrong{0};
  std::atomic<uint32_t> next{0};
  std::vector<std::thread> threads;
  for (int t = 0; t < 4; ++t)
    threads.emplace_back([&] {
      constexpr uint32_t kPart = 1u << 20;
      for (uint32_t from = next.fetch_add(kPart); from < end; from = next.fetch_add(kPart)) {
        uint64_t bad = 0;
        for (uint32_t bits = from; bits < std::min(from + kPart, end); ++bits) {
          const float light = std::bit_cast<float>(bits);
          bad += curve.byte(light) != byte(light);
        }
        wrong += bad;
      }
    });
  for (std::thread& t : threads) t.join();
  std::printf("%s: %u lights asked for, %llu with another byte\n", what, end, static_cast<unsigned long long>(wrong.load()));
  check(!wrong, what);
}

std::vector<uint8_t> picture(std::mt19937& random, uint32_t w, uint32_t h, uint32_t kind) {
  std::vector<uint8_t> out(size_t(w) * h * 4);
  for (size_t i = 0; i < out.size(); ++i)
    out[i] = kind == 0   ? uint8_t(random())
             : kind == 1 ? uint8_t(random() % 12)                              // the dark, where the curves are steepest
             : kind == 2 ? uint8_t(255 - random() % 4)
                         : uint8_t(int(i / 4 % w) * 255 / int(std::max(w, 2u) - 1));  // a slope
  return out;
}

}  // namespace

int main() {
  every_light(srgb_curve(), first::to_srgb, "the curve of sRGB");
  every_light(gamma_curve(), first::to_srgb_22, "the curve of 2.2");
  bool same = true;
  for (uint32_t v = 0; v < 256; ++v)
    same = same && srgb_curve().light(uint8_t(v)) == first::to_linear(uint8_t(v)) &&
           gamma_curve().light(uint8_t(v)) == first::to_linear_22(uint8_t(v));
  check(same, "the light of the 256 bytes");

  std::mt19937 random(20261224);
  uint32_t pictures = 0, others = 0;
  const auto compare = [&](uint32_t w, uint32_t h, uint32_t kind) {
    const std::vector<uint8_t> top = picture(random, w, h, kind);
    others += make_mips(top, w, h, &srgb_curve()) != first::mips(top, w, h, true, first::to_linear, first::to_srgb);
    others += make_mips(top, w, h, &gamma_curve()) != first::mips(top, w, h, true, first::to_linear_22, first::to_srgb_22);
    others += make_mips(top, w, h, nullptr) != first::mips(top, w, h, false, first::to_linear, first::to_srgb);
    pictures += 3;
  };
  for (const uint32_t size : {1u, 2u, 4u, 128u, 256u, 512u})
    for (uint32_t kind = 0; kind < 4; ++kind) compare(size, size, kind);
  for (int i = 0; i < 200; ++i) compare(1 + random() % 70, 1 + random() % 70, random() % 4);
  std::printf("%u pictures with their mips, %u of them other than before\n", pictures, others);
  check(!others, "whole pictures");

  // The photos: 17 layers of 512 x 512, each with a picture of colours and one of plain values.
  const std::vector<uint8_t> top = picture(random, 512, 512, 0);
  const auto old_from = std::chrono::steady_clock::now();
  size_t kept = 0;
  for (int i = 0; i < 4; ++i) {
    kept += first::mips(top, 512, 512, true, first::to_linear, first::to_srgb).size();
    kept += first::mips(top, 512, 512, false, first::to_linear, first::to_srgb).size();
  }
  const double old_ms = ms_since(old_from) / 4.0 * 17.0;
  const auto new_from = std::chrono::steady_clock::now();
  for (int i = 0; i < 17; ++i) {
    kept += make_mips(top, 512, 512, &srgb_curve()).size();
    kept += make_mips(top, 512, 512, nullptr).size();
  }
  const double new_ms = ms_since(new_from);
  std::printf("the mips of 17 layers: %.0f ms as before, %.0f ms by the tables (%zu levels)\n", old_ms, new_ms, kept);

  // A folder with letters of three alphabets.
  std::error_code none;
  const std::filesystem::path folder =
      std::filesystem::temp_directory_path() / (std::u8string(u8"bf event \u96ea \u0436 \u00e9 ") + char8_t('0' + random() % 10));
  std::filesystem::create_directories(folder, none);
  const std::filesystem::path file = folder / "one.bin";
  std::vector<uint8_t> bytes(100000);
  for (uint8_t& b : bytes) b = uint8_t(random());
  std::ofstream(file, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
  check(read_file(file) == bytes, "a file in a folder of any name");
  check(read_file(folder / "none.bin").empty(), "a file that is not there");
  check(read_file(folder).empty(), "a folder instead of a file");
  check(path_text(file).find("\xe9\x9b\xaa \xd0\xb6 \xc3\xa9") != std::string::npos, "its path for the log");
  std::filesystem::remove(file, none);
  std::filesystem::remove(folder, none);
  check(!event_folder().empty() && event_folder().filename() == "christmas", "the folder of the event's files");

  std::printf("%u checks, %u failed\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
