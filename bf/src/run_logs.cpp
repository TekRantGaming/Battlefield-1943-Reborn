// The logs folder: one file per run, the last runs kept (run_logs.h).
#include "run_logs.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <map>
#include <mutex>
#include <string_view>

#include <fmt/format.h>
#include <rex/cvar.h>
#include <rex/logging.h>

REXCVAR_DEFINE_INT32(bf_log_runs, 10, "BF1943",
                     "The logs folder: how many runs' logs are kept (this one included); the oldest go at the start");
REXCVAR_DEFINE_INT32(bf_log_runs_mb, 300, "BF1943",
                     "The logs folder: the most its runs' logs may take, in MB (the newest two runs are always kept)");

namespace bf1943 {
const char* BfVersion();  // pipeline_upload.cpp
}  // namespace bf1943

namespace bf1943::run_logs {

namespace {

constexpr std::string_view kPrefix = "bf1943_";

std::atomic<bool> g_on{false};
fs::path g_this_run;
char g_this_name[160] = "";  // read by the crash handlers
std::string g_started;       // "2026-12-02 14:03:11 (UTC+01:00)"
int g_earlier = 0;           // earlier runs kept at the start
int g_pruned = 0;            // runs removed at the start
int g_moved = 0;             // older logs moved into the folder
std::string g_link_note;     // why bf1943.log is not this run's log, when it is not

std::mutex g_mutex;          // the phase below
int g_phase = -1;            // the last banner's phase
int g_rounds = 0;
std::string g_server, g_server_kind;

std::tm LocalTime(std::time_t t) {
  std::tm tm{};
#if defined(_WIN32)
  localtime_s(&tm, &t);
#else
  localtime_r(&t, &tm);
#endif
  return tm;
}

std::string Format(const std::tm& tm, const char* f) {
  char b[64] = {};
  std::strftime(b, sizeof(b), f, &tm);
  return b;
}

// A file name's run key: "bf1943_<date>_<time>" (up to the third '_'), or "" for a file that is not a run's.
std::string RunKey(const std::string& name) {
  if (name.rfind(kPrefix, 0) != 0 || name.size() < 12 || name.substr(name.size() - 4) != ".log") return {};
  size_t at = kPrefix.size();
  for (int i = 0; i < 2; ++i) {
    at = name.find('_', at);
    if (at == std::string::npos) return {};
    ++at;
  }
  const std::string key = name.substr(0, at - 1);
  // bf1943_YYYY-MM-DD_HH-MM-SS, perhaps with a letter after the seconds (two runs in one second)
  if (key.size() < kPrefix.size() + 19) return {};
  return key;
}

// "2026-12-02 04:40:31" from a log's first line ("2026-12-02 04:40:31.361 I core ..." since SDK v0.11, "[2026-11-26
// 10:00:00.000] ..." before), empty when it is not one.
std::string FirstLineTime(const fs::path& file) {
  std::ifstream in(file, std::ios::binary);
  std::string line;
  if (!std::getline(in, line)) return {};
  if (!line.empty() && line[0] == '[') line.erase(0, 1);
  if (line.size() < 19) return {};
  const std::string t = line.substr(0, 19);
  for (size_t i = 0; i < t.size(); ++i) {
    const char c = t[i];
    const bool digit = c >= '0' && c <= '9';
    const bool ok = (i == 4 || i == 7) ? c == '-' : i == 10 ? c == ' ' : (i == 13 || i == 16) ? c == ':' : digit;
    if (!ok) return {};
  }
  return t;
}

// A file's last change as local time, for the logs that have no first line to read.
std::string FileTime(const fs::path& file) {
  std::error_code ec;
  const auto ft = fs::last_write_time(file, ec);
  if (ec) return {};
  const auto sys = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
      ft - fs::file_time_type::clock::now() + std::chrono::system_clock::now());
  return Format(LocalTime(std::chrono::system_clock::to_time_t(sys)), "%Y-%m-%d %H:%M:%S");
}

// "2026-12-02 04:40:31" -> "2026-12-02_04-40-31"
std::string Stamp(std::string t) {
  for (char& c : t) c = c == ' ' ? '_' : c == ':' ? '-' : c;
  return t;
}

// "2026-12-02 04:40:31" (local time) as a time, 0 when it is not one.
std::time_t ToTime(const std::string& t) {
  std::tm tm{};
  if (std::sscanf(t.c_str(), "%d-%d-%d %d:%d:%d", &tm.tm_year, &tm.tm_mon, &tm.tm_mday, &tm.tm_hour, &tm.tm_min,
                  &tm.tm_sec) != 6)
    return 0;
  tm.tm_year -= 1900, tm.tm_mon -= 1, tm.tm_isdst = -1;
  const std::time_t out = std::mktime(&tm);
  return out < 0 ? 0 : out;
}

// A free name in the folder for a run that started at `stamp`: bf1943_<stamp>[b..]_<version>.log
fs::path FreeName(const fs::path& folder, const std::string& stamp, const std::string& version) {
  std::error_code ec;
  std::vector<std::string> keys;
  for (const auto& e : fs::directory_iterator(folder, ec)) keys.push_back(RunKey(e.path().filename().string()));
  for (char extra = 0; extra <= 'z' - 'b' + 1; ++extra) {
    const std::string key = std::string(kPrefix) + stamp + (extra ? std::string(1, char('b' + extra - 1)) : std::string());
    if (std::find(keys.begin(), keys.end(), key) == keys.end()) return folder / (key + "_" + version + ".log");
  }
  return folder / (std::string(kPrefix) + stamp + "x_" + version + ".log");
}

// Moves a file, or copies and removes it (another drive, a file a program holds open).
bool MoveFile(const fs::path& from, const fs::path& to) {
  std::error_code ec;
  fs::rename(from, to, ec);
  if (!ec) return true;
  ec.clear();
  if (!fs::copy_file(from, to, fs::copy_options::overwrite_existing, ec) || ec) return false;
  fs::remove(from, ec);
  return true;
}

// A second name of a file that is in the folder (bf1943.log as an earlier run's): only the name goes.
bool IsSecondName(const fs::path& file) {
  std::error_code ec;
  const auto links = fs::hard_link_count(file, ec);
  return !ec && links > 1;
}

// The logs of the versions before the folder, moved in as runs of their own (named by their first line's time):
// bf1943.log with its rotated parts (bf1943.1.log ...: older parts of the same run when written in turn before it;
// parts left from earlier runs come in as runs of their own), and bf1943.previous.log (the run before it, alone).
void MoveOlderLogs(const fs::path& user_dir, const fs::path& folder) {
  std::error_code ec;
  for (const char* name : {"bf1943.log", "bf1943.previous.log"}) {
    const fs::path main = user_dir / name;
    if (!fs::exists(main, ec)) continue;
    if (IsSecondName(main)) {  // bf1943.log as the last run's second name: that run is in the folder already
      fs::remove(main, ec);
      continue;
    }
    const bool parts = std::string_view(name) == "bf1943.log";
    if (fs::file_size(main, ec) == 0 || ec) {
      fs::remove(main, ec);
      continue;
    }
    std::string when = FirstLineTime(main);
    // Its parts: bf1943.N.log, N up to 30 (the "small" log size kept 20), the higher N the older. A part is this run's
    // when it was last written as the file after it began (a rotation ends one file and starts the next); the parts
    // after the first that is not are leftovers of earlier runs, and go.
    std::vector<std::pair<int, fs::path>> found, own;
    if (parts)
      for (int n = 1; n <= 30; ++n) {
        const fs::path part = user_dir / ("bf1943." + std::to_string(n) + ".log");
        if (fs::exists(part, ec)) found.push_back({n, part});
      }
    std::string next_start = when;
    for (const auto& [n, part] : found) {
      const std::time_t end = ToTime(FileTime(part)), next = ToTime(next_start);
      if (end <= 0 || next <= 0 || (end > next ? end - next : next - end) > 120) break;
      own.push_back({n, part});
      next_start = FirstLineTime(part);
    }
    if (!own.empty() && !next_start.empty()) when = next_start;  // the oldest part's first line: the run's start
    if (when.empty()) when = FileTime(main);
    if (when.empty()) when = "0000-00-00 00:00:00";
    const fs::path target = FreeName(folder, Stamp(when), "older");
    if (MoveFile(main, target)) ++g_moved;
    const std::string stem = target.stem().string();
    for (const auto& [n, part] : own) MoveFile(part, folder / (stem + "." + std::to_string(n) + ".log"));
    // Another run's leftover part: in as a run of its own (the count and the size prune it like any other).
    for (const auto& [n, part] : found)
      if (fs::exists(part, ec)) {
        std::string t = FirstLineTime(part);
        if (t.empty()) t = FileTime(part);
        if (!t.empty() && MoveFile(part, FreeName(folder, Stamp(t), "older"))) ++g_moved;
        else fs::remove(part, ec);
      }
  }
}

// The folder's runs, newest first (by their key: the start time sorts as text).
std::vector<Run> ListIn(const fs::path& folder) {
  std::map<std::string, std::vector<fs::path>, std::greater<>> by_key;
  std::error_code ec;
  for (const auto& e : fs::directory_iterator(folder, ec)) {
    if (!e.is_regular_file(ec)) continue;
    const std::string key = RunKey(e.path().filename().string());
    if (!key.empty()) by_key[key].push_back(e.path());
  }
  std::vector<Run> runs;
  for (auto& [key, files] : by_key) {
    Run r;
    // The run's log is its shortest name; its parts are "<its stem>.<n>.log", the higher n the older.
    std::sort(files.begin(), files.end(), [](const fs::path& a, const fs::path& b) {
      return a.filename().string().size() < b.filename().string().size();
    });
    r.file = files.front();
    const std::string stem = r.file.stem().string();
    std::vector<std::pair<int, fs::path>> parts;
    for (size_t i = 1; i < files.size(); ++i) {
      const std::string s = files[i].stem().string();
      int n = 0;
      if (s.size() > stem.size() + 1 && s.rfind(stem + ".", 0) == 0) n = std::atoi(s.c_str() + stem.size() + 1);
      parts.push_back({n, files[i]});
    }
    std::sort(parts.begin(), parts.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    for (const auto& p : parts) r.files.push_back(p.second);
    r.files.push_back(r.file);
    for (const fs::path& f : r.files) r.bytes += fs::file_size(f, ec);
    const std::string date_time = key.substr(kPrefix.size(), 19);  // YYYY-MM-DD_HH-MM-SS
    r.when = date_time.substr(0, 10) + " " + date_time.substr(11, 2) + ":" + date_time.substr(14, 2) + ":" +
             date_time.substr(17, 2);
    const std::string name = r.file.stem().string();
    r.version = name.size() > key.size() + 1 ? name.substr(key.size() + 1) : std::string();
    r.this_run = !g_this_run.empty() && r.file == g_this_run;
    runs.push_back(std::move(r));
  }
  return runs;
}

// The oldest runs removed: at most `keep` stay, then while all of them take more than `budget` bytes, the oldest go,
// down to the newest `floor` runs.
void Prune(const fs::path& folder, int keep, uintmax_t budget, int floor) {
  std::vector<Run> runs = ListIn(folder);
  uintmax_t total = 0;
  for (const Run& r : runs) total += r.bytes;
  std::error_code ec;
  for (size_t i = runs.size(); i-- > 0;) {
    const bool over_count = int(i) >= keep;
    const bool over_size = total > budget && int(i) >= floor;
    if (!over_count && !over_size) break;
    bool gone = true;
    for (const fs::path& f : runs[i].files) gone = fs::remove(f, ec) && gone;
    total -= runs[i].bytes;
    if (gone) ++g_pruned;
  }
}

}  // namespace

fs::path Folder(const fs::path& user_dir) { return user_dir / "logs"; }
bool On() { return g_on.load(); }
fs::path ThisRun() { return g_this_run; }
const char* ThisRunName() { return g_this_name; }

fs::path Prepare(const fs::path& user_dir, const std::string& tag) {
  const fs::path folder = Folder(user_dir);
  std::error_code ec;
  fs::create_directories(folder, ec);
  if (ec) return {};  // no folder: the SDK's own choice stands
  const std::time_t now = std::time(nullptr);
  const std::tm tm = LocalTime(now);
  std::string z = Format(tm, "%z");  // +0100
  if (z.size() == 5) z = z.substr(0, 3) + ":" + z.substr(3);
  g_started = Format(tm, "%Y-%m-%d %H:%M:%S") + (z.empty() ? std::string() : " (UTC" + z + ")");
  MoveOlderLogs(user_dir, folder);
  // This run's file, made first so the count and the size below include it.
  const int keep = std::clamp(REXCVAR_GET(bf_log_runs), 1, 100);
  const uintmax_t budget = uintmax_t(std::clamp(REXCVAR_GET(bf_log_runs_mb), 10, 100000)) * 1024 * 1024;
  std::string version = BfVersion();
  for (char& c : version)
    if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '.' || c == '-')) c = '-';
  if (!tag.empty()) version += "-" + tag;
  const fs::path file = FreeName(folder, Format(tm, "%Y-%m-%d_%H-%M-%S"), version);
  { std::ofstream make(file, std::ios::app); }
  g_this_run = file;
  // The oldest runs go: the last `keep` stay (this one among them), then the size: this run and the one before always stay.
  Prune(folder, keep, budget, 2);
  int earlier = 0;
  for (const Run& r : ListIn(folder)) earlier += r.file != file;
  g_earlier = earlier;
  // bf1943.log: this run's file under its old name (a hard link: the same file, nothing written twice).
  const fs::path latest = user_dir / "bf1943.log";
  fs::remove(latest, ec);
  ec.clear();
  fs::create_hard_link(file, latest, ec);
  if (ec) g_link_note = ec.message();
  const std::string name = file.filename().string();
  std::snprintf(g_this_name, sizeof(g_this_name), "%s", name.c_str());
  g_on = true;
  return file;
}

std::vector<Run> List(const fs::path& user_dir) { return ListIn(Folder(user_dir)); }

bool Previous(const fs::path& user_dir, Run& out) {
  for (Run& r : List(user_dir))
    if (!r.this_run) {
      out = std::move(r);
      return true;
    }
  return false;
}

Reached Scan(const Run& run) {
  Reached r;
  // Read in blocks (a run's log can be 25 MB and more), its parts oldest first; a needle across two blocks is found by
  // keeping the end of the last block.
  static constexpr std::string_view kMatch[] = {"BF run ===== IN THE MATCH: ", "BF scene: now playing (", "BF scene: now deploy screen ("};
  static constexpr std::string_view kCrash[] = {"BF crash report: ", "BF hang report: "};
  static constexpr std::string_view kClosed[] = {"BF run ===== THE GAME CLOSED", "BF diagnostics: the game closed"};
  constexpr size_t kBlock = 1 << 20, kKeep = 256;
  std::string carry;
  for (const fs::path& f : run.files) {
    std::ifstream in(f, std::ios::binary);
    std::string buf(kBlock, '\0');
    while (in) {
      in.read(buf.data(), std::streamsize(buf.size()));
      const size_t got = size_t(in.gcount());
      if (!got) break;
      std::string text = carry + buf.substr(0, got);
      if (!r.match)
        for (std::string_view n : kMatch)
          if (const size_t at = text.find(n); at != std::string::npos) {
            const size_t from = at + n.size();
            const size_t end = text.find_first_of(n.back() == '(' ? ")\r\n" : " \r\n", from);
            if (end != std::string::npos) {
              r.match = true;
              r.map = text.substr(from, end - from);
              if (n.back() == ' ') r.map = text.substr(from, text.find_first_of("\r\n", from) - from);
              if (const size_t on = r.map.find(" on "); on != std::string::npos) r.map.resize(on);
              if (const size_t eq = r.map.find(" ====="); eq != std::string::npos) r.map.resize(eq);
              break;
            }
          }
      if (!r.crashed)
        for (std::string_view n : kCrash) r.crashed = r.crashed || text.find(n) != std::string::npos;
      for (std::string_view n : kClosed) r.closed = r.closed || text.find(n) != std::string::npos;
      carry = text.size() > kKeep ? text.substr(text.size() - kKeep) : text;
    }
  }
  return r;
}

std::string Describe(const Reached& r, bool this_run) {
  std::string s = r.match ? "a match" + (r.map.empty() ? std::string() : " on " + r.map) : std::string("menus only");
  if (r.crashed) s += ", crashed";
  else if (r.closed) s += ", closed normally";
  else if (this_run) s += ", running now";
  else s += ", no normal close (killed, or the PC stopped)";
  return s;
}

void LogHeader() {
  if (!On()) return;
  REXLOG_INFO("BF run ====================================================================");
  REXLOG_INFO("BF run: 1943 Reborn {} ({} build), started {}", BfVersion(),
#if defined(BF_DEV_TOOLS)
              "dev",
#else
              "release",
#endif
              g_started);
  REXLOG_INFO("BF run: this log is logs{}{}{}; {} earlier run(s) kept there (the last {}, at most {} MB){}{}; crash and "
              "hang reports go to crashes (named crash- or hang-<date>-<time>, and they name this log)",
#if defined(_WIN32)
              "\\",
#else
              "/",
#endif
              g_this_name,
              g_link_note.empty() ? " (bf1943.log beside the logs folder is the same file)"
                                  : " (bf1943.log could not be made as its second name: " + g_link_note + ")",
              g_earlier, std::clamp(REXCVAR_GET(bf_log_runs), 1, 100), std::clamp(REXCVAR_GET(bf_log_runs_mb), 10, 100000),
              g_pruned ? fmt::format("; {} older run(s) removed now", g_pruned) : std::string(),
              g_moved ? fmt::format("; {} log(s) of an older version moved in", g_moved) : std::string());
  REXLOG_INFO("BF run ====================================================================");
}

void NoteJoin(const std::string& server, const std::string& map, const std::string& kind) {
  {
    std::lock_guard lock(g_mutex);
    g_server = server, g_server_kind = kind;
  }
  REXLOG_INFO("BF run ===== JOINING: {}{}{} =====", server.empty() ? std::string("a server") : "\"" + server + "\"",
              map.empty() ? std::string() : " \xC2\xB7 " + map, kind.empty() ? std::string() : " \xC2\xB7 " + kind);
}

void NoteScene(int scene, const std::string& map) {
  // diagnostics::Scene: kStarting, kMenus, kLoading, kDeploy, kPlaying, kPaused, kTutorial, kRoundEnd
  enum { kStarting, kMenus, kLoading, kDeploy, kPlaying, kPaused, kTutorial, kRoundEnd };
  enum Phase { kPhaseMenus, kPhaseLoading, kPhaseMatch, kPhaseRoundEnd, kPhaseTutorial };
  int phase;
  switch (scene) {
    case kMenus: phase = kPhaseMenus; break;
    case kLoading: phase = kPhaseLoading; break;
    case kDeploy: case kPlaying: case kPaused: phase = kPhaseMatch; break;
    case kRoundEnd: phase = kPhaseRoundEnd; break;
    case kTutorial: phase = kPhaseTutorial; break;
    default: return;  // starting: the header says it
  }
  std::string line, server;
  {
    std::lock_guard lock(g_mutex);
    if (phase == g_phase) return;
    const int was = g_phase;
    g_phase = phase;
    server = g_server;
    switch (phase) {
      case kPhaseMenus:
        line = was < 0 ? "MAIN MENU" : was == kPhaseTutorial ? "BACK IN THE MENUS (the tutorial ended)"
                                                             : "BACK IN THE MENUS (left the match)";
        if (was >= 0 && was != kPhaseTutorial) g_server.clear(), g_rounds = 0;
        break;
      case kPhaseLoading: line = "LOADING A MAP" + (map.empty() ? std::string() : ": " + map); break;
      case kPhaseMatch:
        line = (was == kPhaseRoundEnd ? "NEXT ROUND: " : "IN THE MATCH: ") + (map.empty() ? std::string("map not known") : map) +
               (server.empty() ? std::string() : " on \"" + server + "\"");
        break;
      case kPhaseRoundEnd:
        line = fmt::format("ROUND OVER (round {}){}", ++g_rounds, map.empty() ? std::string() : ": " + map);
        break;
      default: line = "TUTORIAL"; break;
    }
  }
  REXLOG_INFO("BF run ===== {} =====", line);
}

void NoteClosed() { REXLOG_INFO("BF run ===== THE GAME CLOSED NORMALLY ====="); }

}  // namespace bf1943::run_logs
