#pragma once
// Recommended settings for this PC (TekRantGaming, 17 Dec 2026: "a table of GPU/CPU with recommended settings for each
// ... the UI shows recommended for your hardware under each of our presets for the one that it recommends for you ...
// the game [launches] with the recommended settings selected on first start up from a new install and this one time if
// players update to this version"). docs/RECOMMENDED-SETTINGS.md has the method, the measurements and the sources.
//
// The table is data, not code: bf/hardware/recommended-settings.txt, built into the program (CMakeLists.txt,
// recommended_table.cpp) and read here. Pure lookup only (no API calls, no game), so it is unit tested with GPU and
// processor names (bf/tests/recommended_settings_tests.cpp) and listed by the same code the game runs.
//
// The table's lines (columns split by '|', '#' starts a comment, blank lines are skipped):
//   revision | <n>                 the recommended settings revision: raising it applies the recommendation once more
//                                  to every player (never the version string, so test builds and hotfixes do not)
//   need | <preset> | <score>      the score a GPU needs for that preset (the highest preset it reaches wins)
//   vram | <MB> | <preset>         a discrete GPU with less graphics memory than that: at most the preset
//   threads | <n> | <preset>       a processor with fewer threads than that: at most the preset
//   gpu | <words> | <score or preset> [| upscaler=<u>] [| <note>]
//                                  a GPU by name: every word must be one of the name's words (a word ending in '*' is
//                                  a word's start, '!word' must not be there). An integrated GPU's name is matched with
//                                  the processor's name after it, so "AMD Radeon(TM) Graphics" on an "AMD Ryzen Z1
//                                  Extreme" finds the Z1 Extreme's line. The first line that matches wins.
//   fallback | <conditions> | <preset>
//                                  any GPU no gpu line knows: the first line whose conditions all hold. Conditions:
//                                  integrated, discrete, nvidia, amd, intel, apple, vram>=<GB>, vulkan>=<major.minor>,
//                                  any
//   resolution | <exponent>        how a GPU's score falls with the pixels the renderer draws: the score at 1920 x 1080
//                                  (1280 x 720 drawn, the upscaler at Quality) times (1280 x 720 / drawn pixels) to
//                                  this power (Recommend)
//   upscaler | <words> | <dlss|xess|fsr>
//                                  the temporal upscaler the Medium, High and Ultra presets take on this GPU (where it
//                                  runs: the renderer's own answer decides, BestTemporal), first line that matches;
//                                  Potato and Low keep their AMD FSR 1 (NVIDIA NIS on NVIDIA cards that run it).

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

namespace bf1943::recommended {

// The presets, in the Graphics page's order (GraphicsPresets in game_menu.cpp has the same names).
inline constexpr const char* kPresetNames[] = {"Potato", "Low", "Medium", "High", "Ultra"};
inline constexpr int kPresetCount = 5;

enum class GpuKind { kUnknown, kIntegrated, kDiscrete, kVirtual, kCpu };

// What the game found at its start (hardware_info.cpp): the GPU the game's Vulkan device is made on and the processor.
struct Hardware {
  std::string gpu_name;
  uint32_t vendor_id = 0;  // PCI vendor: 0x10DE NVIDIA, 0x1002 AMD, 0x8086 Intel, 0x106B Apple
  uint32_t device_id = 0;
  GpuKind kind = GpuKind::kUnknown;
  uint64_t vram_bytes = 0;    // the largest device-local heap (an integrated GPU's is its share of the RAM)
  uint32_t vulkan_api = 0;    // the device's Vulkan version (VK_MAKE_API_VERSION)
  std::string cpu_name;
  int cpu_cores = 0, cpu_threads = 0;
  // The picture the game shows (the screen in fullscreen, the window's inside otherwise), in pixels; 0: 1920 x 1080.
  int out_w = 0, out_h = 0;
  bool fill_screen = true;  // native_x_renderer_fill_screen: a wider screen draws wider (DrawnSize)
};

struct Rule {
  int line = 0;
  std::string text;                    // the line's match words as written, for the log
  std::vector<std::string> words;      // all must be there
  std::vector<std::string> not_words;  // none may be there
  double score = -1;                   // gpu: the GPU's score (-1: a preset instead)
  int preset = -1;                     // gpu (when given as a preset), vram, threads, fallback
  std::string upscaler;                // gpu's upscaler= option, upscaler lines
  uint64_t number = 0;                 // vram: MB; threads: count
};

struct Table {
  int revision = 0;
  double need[kPresetCount] = {0, 0, 0, 0, 0};
  double pixel_exponent = 0.5;  // resolution line
  std::vector<Rule> gpus, fallbacks, upscalers, vram_caps, thread_caps;
  std::vector<std::string> errors;  // lines that could not be read (the tests fail on any)
};

struct Recommendation {
  int preset = 2;                // index into kPresetNames
  std::string upscaler = "fsr";  // for the temporal presets: dlss, xess or fsr
  double score = -1;             // the matched GPU's score (-1: a fixed preset or a fallback)
  bool from_table = false;       // a gpu line knew this GPU (false: a fallback line)
  std::string mode = "quality";  // the upscaler's mode for this picture: quality, balanced or performance (the preset's
                                 // temporal upscaler on Medium to Ultra, AMD FSR 1 on Potato and Low)
  int out_w = 1920, out_h = 1080;    // the picture it is for
  int drawn_w = 1280, drawn_h = 720;  // what the renderer draws for it in that mode
  std::string why;               // the line that decided, the resolution and the caps, for the log
};

inline std::string Lower(std::string_view s) {
  std::string out(s);
  for (char& c : out) c = char(std::tolower(static_cast<unsigned char>(c)));
  return out;
}

// A name's words: lower case, split at anything that is not a letter or digit, with the trademark marks dropped
// ("Intel(R) Arc(TM) A770 Graphics" -> intel arc a770 graphics; "AMD Radeon RX 7900 XTX (RADV NAVI31)" -> amd radeon rx
// 7900 xtx radv navi31).
inline std::vector<std::string> Words(std::string_view name) {
  std::vector<std::string> out;
  std::string word;
  const std::string low = Lower(name);
  auto flush = [&] {
    if (!word.empty() && word != "r" && word != "tm" && word != "c") out.push_back(word);
    word.clear();
  };
  for (char c : low) {
    if (std::isalnum(static_cast<unsigned char>(c))) word += c;
    else flush();
  }
  flush();
  return out;
}

inline bool HasWord(const std::vector<std::string>& name, const std::string& want) {
  if (!want.empty() && want.back() == '*') {
    const std::string start = want.substr(0, want.size() - 1);
    if (start.empty()) return true;
    for (const std::string& w : name)
      if (w.rfind(start, 0) == 0) return true;
    return false;
  }
  return std::find(name.begin(), name.end(), want) != name.end();
}

inline bool Matches(const Rule& r, const std::vector<std::string>& name) {
  if (r.words.empty()) return false;
  for (const std::string& w : r.words)
    if (!HasWord(name, w)) return false;
  for (const std::string& w : r.not_words)
    if (HasWord(name, w)) return false;
  return true;
}

inline int PresetIndex(std::string_view name) {
  const std::string low = Lower(name);
  for (int i = 0; i < kPresetCount; ++i)
    if (low == Lower(kPresetNames[i])) return i;
  return -1;
}

inline std::string Trim(std::string_view s) {
  size_t a = 0, b = s.size();
  while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
  while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
  return std::string(s.substr(a, b - a));
}

inline bool ParseNumber(const std::string& s, double* out) {
  if (s.empty()) return false;
  char* end = nullptr;
  *out = std::strtod(s.c_str(), &end);
  return end && !*end;
}

// The table's text (recommended-settings.txt) read.
inline Table Parse(std::string_view text) {
  Table t;
  int line_no = 0;
  size_t at = 0;
  while (at <= text.size()) {
    size_t end = text.find('\n', at);
    if (end == std::string_view::npos) end = text.size();
    std::string line(text.substr(at, end - at));
    at = end + 1;
    ++line_no;
    if (const size_t hash = line.find('#'); hash != std::string::npos) line.erase(hash);
    if (Trim(line).empty()) {
      if (end == text.size()) break;
      continue;
    }
    std::vector<std::string> cols;
    for (size_t p = 0;;) {
      const size_t bar = line.find('|', p);
      cols.push_back(Trim(std::string_view(line).substr(p, bar == std::string::npos ? std::string::npos : bar - p)));
      if (bar == std::string::npos) break;
      p = bar + 1;
    }
    const std::string kind = Lower(cols[0]);
    auto bad = [&](const char* why) { t.errors.push_back("line " + std::to_string(line_no) + ": " + why + ": " + line); };
    auto words_of = [&](Rule& r, const std::string& col) {
      r.text = col;
      std::string word;
      for (size_t i = 0; i <= col.size(); ++i) {
        const char c = i < col.size() ? col[i] : ' ';
        if (std::isspace(static_cast<unsigned char>(c))) {
          if (word == "*") {
            r.words.push_back("*");  // any word: matches every name
          } else if (!word.empty()) {
            if (word[0] == '!') {
              for (const std::string& w : Words(word.substr(1))) r.not_words.push_back(w);
            } else {
              const bool prefix = word.back() == '*';
              std::vector<std::string> ws = Words(prefix ? word.substr(0, word.size() - 1) : word);
              if (prefix && !ws.empty()) ws.back() += '*';
              for (const std::string& w : ws) r.words.push_back(w);
            }
          }
          word.clear();
        } else {
          word += c;
        }
      }
    };
    Rule r;
    r.line = line_no;
    double number = 0;
    if (kind == "revision" && cols.size() >= 2 && ParseNumber(cols[1], &number)) {
      t.revision = int(number);
    } else if (kind == "resolution" && cols.size() >= 2 && ParseNumber(cols[1], &number) && number > 0 && number <= 2) {
      t.pixel_exponent = number;
    } else if (kind == "need" && cols.size() >= 3 && PresetIndex(cols[1]) >= 0 && ParseNumber(cols[2], &number)) {
      t.need[PresetIndex(cols[1])] = number;
    } else if ((kind == "vram" || kind == "threads") && cols.size() >= 3 && ParseNumber(cols[1], &number) &&
               PresetIndex(cols[2]) >= 0) {
      r.number = uint64_t(number), r.preset = PresetIndex(cols[2]), r.text = cols[1];
      (kind == "vram" ? t.vram_caps : t.thread_caps).push_back(r);
    } else if (kind == "gpu" && cols.size() >= 3) {
      words_of(r, cols[1]);
      if (ParseNumber(cols[2], &number)) r.score = number;
      else r.preset = PresetIndex(cols[2]);
      for (size_t c = 3; c < cols.size(); ++c)
        if (cols[c].rfind("upscaler=", 0) == 0) r.upscaler = Lower(cols[c].substr(9));
      if (r.words.empty() || (r.score < 0 && r.preset < 0)) bad("a gpu line needs words and a score or a preset");
      else t.gpus.push_back(r);
    } else if (kind == "fallback" && cols.size() >= 3 && PresetIndex(cols[2]) >= 0) {
      r.text = cols[1];
      for (const std::string& w : [&] {
             std::vector<std::string> out;
             std::string word;
             for (char c : cols[1] + " ")
               if (std::isspace(static_cast<unsigned char>(c))) {
                 if (!word.empty()) out.push_back(Lower(word));
                 word.clear();
               } else {
                 word += c;
               }
             return out;
           }())
        r.words.push_back(w);
      r.preset = PresetIndex(cols[2]);
      t.fallbacks.push_back(r);
    } else if (kind == "upscaler" && cols.size() >= 3) {
      words_of(r, cols[1]);
      r.upscaler = Lower(cols[2]);
      if (r.upscaler != "dlss" && r.upscaler != "xess" && r.upscaler != "fsr") bad("the upscaler is dlss, xess or fsr");
      else if (r.words.empty()) bad("an upscaler line needs words (* for any)");
      else t.upscalers.push_back(r);
    } else {
      bad("not understood");
    }
    if (end == text.size()) break;
  }
  for (int i = 1; i < kPresetCount; ++i)
    if (t.need[i] < t.need[i - 1]) t.errors.push_back("need: each preset needs at least the one before's score");
  if (t.revision <= 0) t.errors.push_back("no revision line");
  return t;
}

inline const char* VendorWord(uint32_t vendor_id) {
  switch (vendor_id) {
    case 0x10DE: return "nvidia";
    case 0x1002: case 0x1022: return "amd";
    case 0x8086: return "intel";
    case 0x106B: return "apple";
    default: return "";
  }
}

// The words a GPU is matched by: its own, and for an integrated GPU the processor's after them.
inline std::vector<std::string> MatchWords(const Hardware& hw) {
  std::vector<std::string> w = Words(hw.gpu_name);
  if (hw.kind == GpuKind::kIntegrated)
    for (const std::string& c : Words(hw.cpu_name)) w.push_back(c);
  // The vendor's word where the name has none (Linux drivers name some GPUs without it).
  if (const std::string v = VendorWord(hw.vendor_id); !v.empty() && !HasWord(w, v)) w.push_back(v);
  return w;
}

inline bool FallbackHolds(const Rule& r, const Hardware& hw) {
  const std::string vendor = VendorWord(hw.vendor_id);
  for (const std::string& c : r.words) {
    if (c == "any") continue;
    if (c == "integrated" && hw.kind != GpuKind::kIntegrated) return false;
    if (c == "discrete" && hw.kind != GpuKind::kDiscrete) return false;
    if ((c == "nvidia" || c == "amd" || c == "intel" || c == "apple") && vendor != c) return false;
    if (c.rfind("vram>=", 0) == 0 && double(hw.vram_bytes) < std::atof(c.c_str() + 6) * 1024.0 * 1024.0 * 1024.0)
      return false;
    if (c.rfind("vulkan>=", 0) == 0) {
      const double want = std::atof(c.c_str() + 8);
      const uint32_t major = (hw.vulkan_api >> 22) & 0x7F, minor = (hw.vulkan_api >> 12) & 0x3FF;
      if (double(major) + double(minor) / 10.0 + 1e-6 < want) return false;
    }
  }
  return true;
}

inline std::string ScoreText(double s) {
  std::string out = std::to_string(s);
  if (const size_t dot = out.find('.'); dot != std::string::npos) {
    while (!out.empty() && out.back() == '0') out.pop_back();
    if (!out.empty() && out.back() == '.') out.pop_back();
  }
  return out;
}

// The upscaler modes the recommendation steps through, and their ratio per axis (kUpscalerModes in game_menu.cpp).
inline constexpr const char* kModeNames[] = {"quality", "balanced", "performance"};
inline constexpr double kModeRatios[] = {1.5, 1.7, 2.0};

// What NativeXRenderer draws for an output (game_menu.cpp DrawnSizeFor, renderer.cpp D37/D157): the game's 1280 x 720
// at the largest scale that fits, divided by the ratio, never below 1280 x 720; with Fill screen a wider screen gets the
// game's width times its aspect over 16:9.
inline void DrawnSize(int out_w, int out_h, bool fill, double ratio, int* w, int* h) {
  const double ow = double(std::max(out_w, 1)), oh = double(std::max(out_h, 1));
  const double aspect = (ow / oh) / (16.0 / 9.0);
  const double factor = fill && (aspect > 1.01 || aspect < 0.99) ? aspect : 1.0;
  const double fit = std::min(ow / (1280.0 * factor), oh / 720.0);
  const double scale = std::max(1.0, fit / std::max(ratio, 1.0));
  *w = int(1280.0 * factor * scale + 0.5), *h = int(720.0 * scale + 0.5);
}

inline int PresetForScore(const Table& t, double score) {
  int p = 0;
  for (int i = 0; i < kPresetCount; ++i)
    if (score >= t.need[i]) p = i;
  return p;
}

// The recommendation for this PC: the GPU's line (or the fallback), then the caps (graphics memory, processor
// threads), then the temporal upscaler for the presets that have one.
inline Recommendation Recommend(const Table& t, const Hardware& hw) {
  Recommendation rec;
  const std::vector<std::string> words = MatchWords(hw);
  const Rule* gpu = nullptr;
  for (const Rule& r : t.gpus)
    if (Matches(r, words)) {
      gpu = &r;
      break;
    }
  if (gpu) {
    rec.from_table = true;
    if (gpu->score >= 0) {
      rec.score = gpu->score;
      rec.preset = PresetForScore(t, gpu->score);
      rec.why = "table line " + std::to_string(gpu->line) + " \"" + gpu->text + "\": score " + ScoreText(gpu->score);
    } else {
      rec.preset = gpu->preset;
      rec.why = "table line " + std::to_string(gpu->line) + " \"" + gpu->text + "\": " + kPresetNames[gpu->preset];
    }
  } else {
    rec.preset = 1;
    rec.why = "no table line knows it; no fallback line holds: Low";
    for (const Rule& r : t.fallbacks)
      if (FallbackHolds(r, hw)) {
        rec.preset = r.preset;
        rec.why = "not in the table; fallback line " + std::to_string(r.line) + " \"" + r.text + "\"";
        break;
      }
  }
  // Graphics memory: only a discrete GPU's (an integrated GPU's heap is a share of the RAM the driver can grow).
  if (hw.kind == GpuKind::kDiscrete && hw.vram_bytes > 0) {
    const uint64_t mb = hw.vram_bytes / (1024 * 1024);
    for (const Rule& c : t.vram_caps)
      if (mb < c.number && rec.preset > c.preset) {
        rec.preset = c.preset;
        rec.why += "; at most " + std::string(kPresetNames[c.preset]) + " with " + std::to_string(mb) +
                   " MB of graphics memory (line " + std::to_string(c.line) + ")";
      }
  }
  if (hw.cpu_threads > 0)
    for (const Rule& c : t.thread_caps)
      if (uint64_t(hw.cpu_threads) < c.number && rec.preset > c.preset) {
        rec.preset = c.preset;
        rec.why += "; at most " + std::string(kPresetNames[c.preset]) + " with " + std::to_string(hw.cpu_threads) +
                   " processor threads (line " + std::to_string(c.line) + ")";
      }
  // The screen's resolution (TekRantGaming, 17 Dec 2026: "one card might play this game amazing at 1080p and okay at
  // 1440, but then abysmal at 4K"). The scores and needs are for 1920 x 1080, where the renderer draws 1280 x 720 (the
  // upscaler at Quality; it never draws less). A bigger picture draws more pixels, and the GPU's score falls with them
  // (the resolution line's power). The upscaler goes deeper first (Quality, Balanced, Performance), and the preset
  // drops only when the deepest mode is still not enough. Potato takes the mode that brings the GPU to Low's need.
  {
    rec.out_w = hw.out_w > 0 && hw.out_h > 0 ? hw.out_w : 1920;
    rec.out_h = hw.out_w > 0 && hw.out_h > 0 ? hw.out_h : 1080;
    // The GPU's level at 1080p: its score, or for a preset given by a line (or a fallback) its preset's need.
    const double level = rec.score >= 0 ? rec.score : t.need[rec.preset];
    const int top = rec.preset;
    auto factor = [&](int m, int* dw, int* dh) {
      DrawnSize(rec.out_w, rec.out_h, hw.fill_screen, kModeRatios[m], dw, dh);
      const double px = double(*dw) * double(*dh);
      return px <= 1280.0 * 720.0 ? 1.0 : std::pow(1280.0 * 720.0 / px, t.pixel_exponent);
    };
    bool found = false;
    for (int p = top; p >= 0 && !found; --p) {
      const double want = p == 0 ? t.need[std::min(1, kPresetCount - 1)] : t.need[p];
      // Potato when no mode reaches Low's need: the first mode that draws the fewest pixels (at 1080p all draw the
      // same 1280 x 720, so Quality).
      int least = 0;
      for (int m = 1, w0 = 0, h0 = 0, w1 = 0, h1 = 0; m < 3; ++m) {
        factor(least, &w0, &h0), factor(m, &w1, &h1);
        if (double(w1) * h1 < double(w0) * h0) least = m;
      }
      for (int m = 0; m < 3 && !found; ++m) {
        int dw = 0, dh = 0;
        double f = factor(m, &dw, &dh);
        if (level * f + 1e-9 >= want || (p == 0 && m == 2)) {
          if (p == 0 && level * f + 1e-9 < want) m = least, f = factor(m, &dw, &dh);
          rec.preset = p, rec.mode = kModeNames[m], rec.drawn_w = dw, rec.drawn_h = dh, found = true;
          if (p != top || m != 0 || f < 1.0)
            rec.why += "; at " + std::to_string(rec.out_w) + " x " + std::to_string(rec.out_h) + ": " +
                       kPresetNames[p] + " with the upscaler at " + kModeNames[m] + " (drawn " + std::to_string(dw) +
                       " x " + std::to_string(dh) + ", the score x" + ScoreText(double(int(f * 100 + 0.5)) / 100) + ")";
        }
      }
    }
  }
  // The temporal upscaler: the GPU line's own, else the first upscaler line that matches ('*' alone: any GPU).
  rec.upscaler = "fsr";
  if (gpu && !gpu->upscaler.empty()) {
    rec.upscaler = gpu->upscaler;
  } else {
    for (const Rule& r : t.upscalers) {
      const bool any = r.words.size() == 1 && r.words[0] == "*";
      if (any || Matches(r, words)) {
        rec.upscaler = r.upscaler;
        break;
      }
    }
  }
  return rec;
}

}  // namespace bf1943::recommended
