// The map file reader against damaged and hostile files: a map a server hands to players' games is read by
// maps::Load in every player's game, so no file may crash, hang or slip a map past Unsound. Seed files (saved maps)
// are given on the command line; each round takes one, damages it a few ways (bytes flipped, cut, repeated, numbers
// and tokens swapped for awkward ones, deep nesting, long lines) and reads it. A map that loads must be sound, save,
// and load again to the same text.
// map_file_fuzz.exe <rounds> <seed> <file.bfmap>...   (rounds below zero: that many light rounds, one small change each)
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#include "map_file.h"

namespace fs = std::filesystem;
using bf1943::maps::Map;

namespace {
std::string ReadAll(const fs::path& p) {
  std::ifstream f(p, std::ios::binary);
  std::stringstream ss;
  ss << f.rdbuf();
  return ss.str();
}
void WriteAll(const fs::path& p, const std::string& s) {
  std::ofstream f(p, std::ios::binary | std::ios::trunc);
  f << s;
}

const char* kTokens[] = {"nan", "-nan", "inf", "-inf", "1e400", "-1e400", "1e-400", "9223372036854775807",
                         "-9223372036854775808", "18446744073709551616", "0x7fffffff", "-0", "0.0", "1e5", "99999.9",
                         "100001", "\"\"", "\"\\u0000\"", "\"\\uD800\"", "[]", "{}", "[[object]]", "[[vehicle]]",
                         "[[flag]]", "[[flag.spawn]]", "[world]", "[area]", "[editor]", "true", "false",
                         "1979-05-27T07:32:00Z", "'''", "\"\"\"", "#", "=", ",", "]", "[", "\n", "\r\n", "\t", "\\",
                         "format = 999", "format = 0", "type = \"\"", "letter = \"AA\"", "pos = [1, 2]",
                         "pos = [1, 2, 3, 4]", "rot = [\"a\", 1, 2]", "id = \"../../x\"", "id = \"CON\""};

// light: one change a round, a token or a byte only (more damaged files still load, so what reads a loaded map is
// reached more often).
bool g_light = false;

std::string Damage(std::string s, std::mt19937& r) {
  auto pick = [&](size_t n) { return n ? size_t(r() % n) : 0; };
  const int moves = g_light ? 1 : 1 + int(r() % 4);
  for (int m = 0; m < moves; ++m) {
    switch (g_light ? (r() % 3 == 0 ? 0 : 4) : r() % 10) {
      case 0:  // a byte changed
        if (!s.empty()) s[pick(s.size())] = char(r() & 0xff);
        break;
      case 1:  // cut short
        s.resize(pick(s.size() + 1));
        break;
      case 2: {  // a stretch taken out
        const size_t a = pick(s.size() + 1), n = pick(s.size() - a + 1) % 400;
        s.erase(a, n);
        break;
      }
      case 3: {  // a stretch repeated (many objects, a section twice)
        const size_t a = pick(s.size() + 1), n = pick(s.size() - a + 1) % 2000;
        const std::string part = s.substr(a, n);
        const int times = 1 + int(r() % 8);
        for (int k = 0; k < times; ++k) s.insert(a, part);
        break;
      }
      case 4:
      case 5: {  // a token where a number or word was
        const size_t a = pick(s.size() + 1);
        size_t b = a;
        while (b < s.size() && (isalnum(static_cast<unsigned char>(s[b])) || s[b] == '.' || s[b] == '-')) ++b;
        s.replace(a, b - a, kTokens[pick(sizeof(kTokens) / sizeof(kTokens[0]))]);
        break;
      }
      case 6: {  // deep nesting (a stack's worth)
        const int depth = 50 + int(r() % 20000);
        std::string deep = "\nx = " + std::string(size_t(depth), '[') + "1" + std::string(size_t(depth), ']') + "\n";
        if (r() % 2) deep = "\nx = " + [&] {
          std::string t;
          for (int k = 0; k < depth; ++k) t += "{a = ";
          t += "1";
          for (int k = 0; k < depth; ++k) t += "}";
          return t;
        }() + "\n";
        s.insert(pick(s.size() + 1), deep);
        break;
      }
      case 7: {  // a very long line or string
        const size_t n = 1000 + pick(2000000);
        s.insert(pick(s.size() + 1), "\nname = \"" + std::string(n, char('a' + r() % 26)) + "\"\n");
        break;
      }
      case 8: {  // many tables of one kind
        const int n = 1 + int(r() % 3000);
        std::string t;
        for (int k = 0; k < n; ++k) t += "\n[[object]]\ntype = \"x\"\npos = [1.0, 2.0, 3.0]\n";
        s += t;
        break;
      }
      default: {  // a line moved
        const size_t a = s.find('\n', pick(s.size() + 1));
        if (a == std::string::npos) break;
        const size_t b = s.find('\n', a + 1);
        const std::string line = s.substr(a, (b == std::string::npos ? s.size() : b) - a);
        s.erase(a, line.size());
        s.insert(pick(s.size() + 1), line);
        break;
      }
    }
  }
  return s;
}
}  // namespace

int main(int argc, char** argv) {
  if (argc == 3 && std::string(argv[1]) == "load") {  // map_file_fuzz.exe load <file>: one file read (to cut one down)
    Map m;
    std::string why;
    const bool ok = bf1943::maps::Load(argv[2], m, &why);
    std::printf("%s %s\n", ok ? "loaded" : "refused", why.c_str());
    return 0;
  }
  if (argc < 4) {
    std::fprintf(stderr, "map_file_fuzz.exe <rounds> <seed> <file.bfmap>...\n");
    return 2;
  }
  int rounds = std::atoi(argv[1]);
  if (rounds < 0) g_light = true, rounds = -rounds;  // a negative count: the light rounds
  std::mt19937 r(unsigned(std::atoi(argv[2])));
  std::vector<std::string> seeds;
  for (int i = 3; i < argc; ++i) {
    seeds.push_back(ReadAll(argv[i]));
    if (seeds.back().empty()) {  // a seed that is not there would make every round a refusal: no test at all
      std::fprintf(stderr, "no seed file %s\n", argv[i]);
      return 2;
    }
  }
  const fs::path dir = fs::temp_directory_path() / "bf_map_file_fuzz";
  fs::create_directories(dir);
  const fs::path file = dir / "fuzz.bfmap", again = dir / "again.bfmap";
  int loaded = 0, refused = 0, bad = 0;
  double slowest = 0;
  for (int k = 0; k < rounds; ++k) {
    const std::string text = Damage(seeds[size_t(r() % seeds.size())], r);
    WriteAll(file, text);
    Map m;
    std::string why;
    const auto t0 = std::chrono::steady_clock::now();
    const bool ok = bf1943::maps::Load(file, m, &why);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    if (ms > slowest) slowest = ms;
    if (ms > 2000) {
      std::printf("SLOW round %d: %.0f ms (%zu bytes)\n", k, ms, text.size());
      WriteAll(dir / ("slow_" + std::to_string(k) + ".bfmap"), text), ++bad;
    }
    if (!ok) {
      ++refused;
      continue;
    }
    ++loaded;
    const std::string unsound = bf1943::maps::Unsound(m);
    std::string why2;
    Map m2;
    const bool saved = bf1943::maps::Save(again, m, &why2);
    const bool reread = saved && bf1943::maps::Load(again, m2, &why2);
    if (!unsound.empty() || !saved || !reread || bf1943::maps::ToText(m) != bf1943::maps::ToText(m2)) {
      std::printf("BAD round %d: %s%s%s\n", k, unsound.c_str(), saved ? "" : " (not saved)",
                  reread ? (bf1943::maps::ToText(m) != bf1943::maps::ToText(m2) ? " (text changed on reload)" : "")
                         : (" (not read again: " + why2 + ")").c_str());
      WriteAll(dir / ("bad_" + std::to_string(k) + ".bfmap"), text), ++bad;
    }
  }
  std::printf("%d rounds: %d loaded, %d refused, %d bad, slowest %.0f ms\n", rounds, loaded, refused, bad, slowest);
  return bad ? 1 : 0;
}
