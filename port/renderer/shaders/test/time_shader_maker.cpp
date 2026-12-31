// How long our shaders take to make: one alone, as when a draw asks for it, and a whole game's, as at a start.
//
//   time_shader_maker <configuration text> <storage> [<prepared set>]
//
// Each shader is made several times on one thread and its best time counts, so that other work on the PC hardly shows.
// The whole list is made with 1, 2, 4, 8 and all threads, the best of three. With a prepared set the time to read that
// file is given too, for the question whether finished shaders are worth keeping on disk.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

#include "../prepared_set.h"
#include "../shader_list.h"
#include "../shader_maker.h"

using namespace bf_shaders;
using Clock = std::chrono::steady_clock;

namespace {

double Ms(Clock::time_point start) { return std::chrono::duration<double, std::milli>(Clock::now() - start).count(); }

struct Timed {
  double ms;
  TranslationKey key;
  size_t bytes;
};

void Say(const char* what, std::vector<Timed>& times) {
  std::sort(times.begin(), times.end(), [](const Timed& a, const Timed& b) { return a.ms < b.ms; });
  double sum = 0;
  for (const Timed& t : times) sum += t.ms;
  const auto at = [&](double part) { return times[size_t(part * double(times.size() - 1))].ms; };
  const Timed& last = times.back();
  std::printf("%s: %zu, mean %.3f ms, median %.3f, 95 of 100 under %.3f, 99 under %.3f, longest %.3f (%s %016llX %016llX)\n",
              what, times.size(), sum / double(times.size()), at(0.5), at(0.95), at(0.99), last.ms,
              last.key.type ? "pixel" : "vertex", (unsigned long long)last.key.hash,
              (unsigned long long)last.key.modification);
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 3) {
    std::fprintf(stderr, "time_shader_maker <configuration text> <storage> [<prepared set>]\n");
    return 2;
  }
  std::ifstream in(argv[1], std::ios::binary);
  const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  TranslatorConfig config;
  ShaderList list;
  std::string error;
  if (!ParseConfig(text, config, &error) || !AddFile(argv[2], list, &error)) {
    std::fprintf(stderr, "cannot read the configuration or the storage: %s\n", error.c_str());
    return 1;
  }
  AddForms(config, list);

  constexpr int kRepeats = 7;
  std::vector<Timed> analysed, vertex, pixel;
  for (const auto& [key, words] : list.microcode) {
    Timed t{1e9, {key.first, key.second, 0}, 0};
    for (int i = 0; i < kRepeats; ++i) {
      ShaderMaker fresh;
      fresh.Create(config, &error);
      const auto start = Clock::now();
      fresh.Add({key.first, key.second}, words.data(), words.size() * 4);
      t.ms = std::min(t.ms, Ms(start));
    }
    analysed.push_back(t);
  }
  ShaderMaker maker;
  if (!maker.Create(config, &error)) {
    std::fprintf(stderr, "%s\n", error.c_str());
    return 1;
  }
  maker.AddList(list);
  for (const auto& t : list.translations) {
    if (!list.has_microcode(t)) continue;
    Timed timed{1e9, {std::get<0>(t), std::get<1>(t), std::get<2>(t)}, 0};
    for (int i = 0; i < kRepeats; ++i) {
      std::vector<uint32_t> spirv;
      const auto start = Clock::now();
      maker.Translate(timed.key, spirv, nullptr);
      timed.ms = std::min(timed.ms, Ms(start));
      timed.bytes = spirv.size() * 4;
    }
    (timed.key.type ? pixel : vertex).push_back(timed);
  }
  Say("microcode read and analysed", analysed);
  Say("vertex translations", vertex);
  Say("pixel translations", pixel);

  std::vector<unsigned> threads = {1, 2, 4, 8, std::max(1u, std::thread::hardware_concurrency())};
  threads.erase(std::unique(threads.begin(), threads.end()), threads.end());
  for (unsigned n : threads) {
    double best = 1e9;
    size_t made = 0, bytes = 0, failed = 0;
    for (int i = 0; i < 3; ++i) {
      ShaderMaker whole;
      whole.Create(config, &error);
      PreparedSet set;
      std::vector<std::string> errors;
      const auto start = Clock::now();
      failed = MakeAll(whole, list, n, set, errors);
      best = std::min(best, Ms(start));
      made = set.size();
      bytes = size_t(whole.stats().bytes);
    }
    std::printf("the whole list on %u threads: %zu translations, %.1f MB, %.0f ms, %zu not made\n", n, made,
                double(bytes) / 1e6, best, failed);
  }
  if (argc > 3) {
    double best = 1e9;
    size_t size = 0;
    for (int i = 0; i < 3; ++i) {
      PreparedSet set;
      const auto start = Clock::now();
      if (!set.Read(argv[3], &error)) {
        std::fprintf(stderr, "%s\n", error.c_str());
        return 1;
      }
      best = std::min(best, Ms(start));
      size = set.size();
    }
    std::printf("the prepared set read from disk (cached by Windows): %zu translations, %.0f ms\n", size, best);
  }
  return 0;
}
