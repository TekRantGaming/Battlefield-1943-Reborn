// Players' careers on our dedicated servers (careers.h).
//
// The engine's part, read from the generated code (21 Dec 2026, docs/STATS.md):
//   sub_823D2710  the server's own small stats backend is asked for a player's values: (r3 backend, r4 the player's id: its name at + 8).
//                 It makes an empty values object at backend + 120.
//   sub_823CF6B8  that backend hands the object over (r3 backend); the server gives it to the player's score record:
//   sub_82410BE0  (r3 scoring, r4 player, r5 values, r6 flag). Our values are written into the object before that.
//   sub_821DC178  a value goes up: (r3 values, r4 the name, an eastl string, f1 by how much)
//   sub_821DC048  a value is set. Medals' own progress is always set, never added.
//   sub_8240E230  a kill: (r3 server, r4 victim, r5 killer), and every medal it counts for: sub_82401EE0 (r4 the player).
// A player's score record: scoring + 8 is the table by player index; +44 points still owed (points while there are no
// values, a bug of a server without a stats backend), +56 the values object, 0 for none.
//
// Kills of bots count as the original counts any kill: points, rank, stamps, postcards (TekRantGaming, 22 Dec 2026: "I still
// want bot kills to actually still grant progression. That's for medals, XP, badges, whatever, all of it"). Only the number
// "kills" is players' alone, with a counter of its own for bots (r_botkills), so both can be seen. A death by a bot is no
// death (its "deaths" stays), so K/D is between players.

#include "careers.h"
#include "server_list.h"  // JsonField; winsock2.h
#include "ctf.h"
#include "server_stats.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <deque>
#include <fstream>
#include <functional>
#include <future>
#include <map>
#include <mutex>
#include <random>
#include <set>
#include <thread>
#include <unordered_map>

#include "bf1943_pch.h"
#include "guest_readable.h"

#include <fmt/format.h>
#include <bf/reborn/player_file.h>  // ours: to_the_disk
#include <bf/reborn/rush.h>  // ours
#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xmemory.h>

#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <netdb.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

REXCVAR_DECLARE(bool, server);
REXCVAR_DECLARE(int32_t, bf_world_event);
REXCVAR_DECLARE(std::string, user_data_root);
REXCVAR_DEFINE_STRING(bf_careers_backend, "", "BF1943/Server",
                      "A LAN match: the main backend (host:port) its players' careers come from and go to, by a link of its "
                      "own; empty: by the server's host");

namespace bf1943 {
bool BotIsPlayer(uint32_t player);                                        // bots.cpp
const char* BfVersion();                                                  // pipeline_upload.cpp
void StatsFileTurn();                                                     // server_stats.cpp
}  // namespace bf1943

namespace {
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

constexpr auto kMessageEvery = std::chrono::seconds(10);
constexpr auto kSendAgain = std::chrono::seconds(10);
constexpr size_t kMostWaiting = 5000;    // messages kept for a backend that does not answer
constexpr int64_t kLongest = 1800;       // seconds one of them covers at most while they wait (joined: a match without the internet)
constexpr size_t kMostText = 40000;       // a message stays well under the backend's 64 KB line
constexpr auto kRemember = std::chrono::minutes(10);  // a player who left, for the same career when they are back
constexpr uint32_t kLocalBackend = 0x8201DAB8;

using Values = std::map<std::string, double>;

struct Row {
  std::string who;      // the pass, or a LAN player's voucher (a JSON line)
  std::string name;     // for the host's own dashboard, which reads the same file (server/dashboard.py)
  Values add, top, set;
  bool empty() const { return add.empty() && top.empty() && set.empty(); }
};
struct Career {
  std::string pass, voucher, kind;
  Values now;                  // as the player's game has them, kept over a map change
  Row row;                     // what changed since the last message
  bool arrived = false;        // the backend's career came
  bool given = false;          // and the player's game has it
  bool based = false;          // a LAN match: it began from this PC's copy (kept_*.json), the backend had not answered
  bool away = false;           // not on the server now (left, or the map changes)
  bool changed = false;        // since this PC's copy was written
  Clock::time_point came{}, first{}, seen{};  // the career; on the server: since when, and last
  Clock::time_point noted{};   // a LAN match: their game's last note (it says it again every 15 s while it is there)
  Values clear;                // what the player before them had, still in the game's values: to be taken out of them
  bool ready() const { return arrived || based; }
};
struct Message {
  std::string stream;
  int64_t n = 0, from = 0, at = 0;  // what was earned from .. at
  std::string kind;
  std::vector<Row> rows;
};
using MessagePtr = std::shared_ptr<Message>;  // the writer (Worker) shares them: changed only through Own

std::mutex g_mutex;
std::map<std::string, Career> g_careers;                  // by the name played under
struct Noted {
  std::string voucher;
  Clock::time_point at{};
};
std::map<std::string, Noted> g_vouchers;                  // a LAN match's players' notes, by name: good for every join
std::unordered_map<uint32_t, std::string> g_values;       // a values object -> its player
std::map<std::string, Values> g_kept;                     // this PC's copies of LAN players' careers: key + "_" + kind
std::deque<MessagePtr> g_out;
bool g_save = false;                                      // g_out changed: the worker writes it
std::atomic<bool> g_linked{false};                        // a LAN match: the main backend answers
std::atomic<int64_t> g_ahead{INT64_MIN};                  // its clock less ours, once it said
std::string g_stream;
int64_t g_number = 0;
bool g_older = false;                                     // a match hosted from the game: earlier results are not with the backend yet
bool g_loaded = false, g_reborn = false, g_world_known = false;
Clock::time_point g_sent{};
std::atomic<uint32_t> g_server{0};
std::atomic<uint32_t> g_backend{0};                       // the engine's own stats backend, from its first question
#if defined(BF_DEV_TOOLS)
std::atomic<uint32_t> g_dev_player{0};
thread_local bool g_dev_given = false, g_dev_kill = false;
#endif
thread_local bool g_ours = false;                         // we write the values, not the game
thread_local bool g_asking = false;                       // our own question for a player's values
thread_local uint32_t g_bot_kill = 0, g_bot_death = 0;    // the player, while a kill with a bot is handled

int64_t Now() {
#if defined(BF_DEV_TOOLS)
  static const int64_t wrong = [] { const char* v = std::getenv("BF_DEV_CLOCK"); return v ? std::atoll(v) : 0; }();
#else
  constexpr int64_t wrong = 0;
#endif
  return wrong + std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

// ---- JSON, as little as this needs

std::string Quote(const std::string& s) {
  std::string out = "\"";
  for (char c : s) {
    if (c == '"' || c == '\\') out += '\\';
    if (static_cast<unsigned char>(c) >= 32) out += c;
  }
  return out + "\"";
}
std::string Number(double x) {
  if (x == std::floor(x) && std::abs(x) < 1e15) return std::to_string((long long)x);
  return fmt::format("{:.6g}", x);
}
std::string Object(const Values& v) {
  std::string out;
  for (const auto& [k, x] : v) out += (out.empty() ? "" : ", ") + Quote(k) + ": " + Number(x);
  return "{" + out + "}";
}
// The numbers of the flat object after "name": {"kills": 5, ...}
Values Numbers(const std::string& json, const std::string& name) {
  Values out;
  size_t at = json.find("\"" + name + "\":");
  if (at == std::string::npos || (at = json.find('{', at)) == std::string::npos) return out;
  const size_t end = json.find('}', at);
  while (end != std::string::npos && out.size() < 1000) {
    const size_t a = json.find('"', at), b = a == std::string::npos ? a : json.find('"', a + 1);
    if (b == std::string::npos || b > end) break;
    const size_t colon = json.find(':', b);
    if (colon == std::string::npos || colon > end) break;
    const double x = std::strtod(json.c_str() + colon + 1, nullptr);
    if (std::isfinite(x)) out[json.substr(a + 1, b - a - 1)] = x;
    at = json.find(',', colon);
    if (at == std::string::npos || at > end) break;
  }
  return out;
}

// The original's values that are set, not counted (server/career_keys.py SET); dates are kept by the latest.
bool IsSet(const std::string& k) {
  static const char* const names[] = {"accuracy", "elo", "elo0", "elo1", "form", "kdratio", "level", "rank", "score",
                                      "slevel", "spm", "spm0", "spm1", "sveteran", "veteran", "webvet"};
  return std::any_of(std::begin(names), std::end(names), [&](const char* n) { return k == n; });
}
bool IsTop(const std::string& k) { return k.ends_with("_01") || k == "gm_coralsea" || k == "r_streak"; }

// A value of somebody who has none (server/career_keys.py DEFAULTS).
double Nothing(const std::string& k) {
  return k == "elo" || k == "elo0" || k == "elo1" ? 1000.0 : k == "rank" || k == "srank" ? -1.0 : k == "form" ? 2.0 : 0.0;
}

// ---- the messages, kept on disk until they are confirmed

fs::path Folder() {
  const std::string root = REXCVAR_GET(user_data_root);
  return root.empty() ? fs::path() : fs::path(root) / "careers";
}
fs::path OutFile() { return Folder().empty() ? fs::path() : Folder() / "waiting.jsonl"; }
// The account's public key of a pass or a voucher.
std::string KeyOf(const std::string& who) { return who.starts_with("{") ? bf1943::JsonField(who, "key") : who.substr(0, who.find('.')); }
// now: when it is sent, by the clock `at` is from.
std::string Line(const Message& m, const std::vector<Row>& rows, int64_t now = 0) {
  std::string out;
  for (const Row& r : rows) {
    out += (out.empty() ? "" : ", ") + (r.who.starts_with("{") ? "{\"voucher\": " + r.who : "{\"pass\": " + Quote(r.who));
    if (!r.name.empty()) out += ", \"name\": " + Quote(r.name);
    if (!r.add.empty()) out += ", \"add\": " + Object(r.add);
    if (!r.top.empty()) out += ", \"top\": " + Object(r.top);
    if (!r.set.empty()) out += ", \"set\": " + Object(r.set);
    out += "}";
  }
  return fmt::format("{{\"op\": \"career_put\", \"stream\": {}, \"n\": {}, \"from\": {}, \"at\": {}, {}\"kind\": {}, \"rows\": [{}]}}",
                     Quote(m.stream), m.n, m.from, m.at, now ? fmt::format("\"now\": {}, ", now) : std::string(), Quote(m.kind), out);
}
bool ReadMessage(const std::string& line, Message& m) {
  if (bf1943::JsonField(line, "op") != "career_put") return false;
  m.stream = bf1943::JsonField(line, "stream"), m.kind = bf1943::JsonField(line, "kind");
  m.n = std::atoll(bf1943::JsonField(line, "n").c_str()), m.at = std::atoll(bf1943::JsonField(line, "at").c_str());
  m.from = std::atoll(bf1943::JsonField(line, "from").c_str());
  // Each row starts at its "pass" or "voucher", as Line writes them.
  size_t at = line.find("\"rows\":");
  const auto next = [&](size_t from) { return std::min(line.find("{\"pass\":", from), line.find("{\"voucher\":", from)); };
  for (at = at == std::string::npos ? at : next(at); at != std::string::npos;) {
    const size_t until = next(at + 1);
    std::string part = line.substr(at, until == std::string::npos ? until : until - at);
    Row r;
    if (part.starts_with("{\"voucher\":")) {
      const size_t a = part.find('{', 1), b = part.find('}', a);
      if (b == std::string::npos) break;
      r.who = part.substr(a, b - a + 1), part.erase(0, b + 1);
    } else {
      r.who = bf1943::JsonField(part, "pass");
    }
    r.add = Numbers(part, "add"), r.top = Numbers(part, "top"), r.set = Numbers(part, "set");
    if (!r.who.empty() && !r.empty()) m.rows.push_back(std::move(r));
    at = until;
  }
  return !m.stream.empty() && m.n > 0 && !m.rows.empty();
}
bool WriteFile(const fs::path& file, const std::string& text) {  // whole or not at all
  std::error_code ec;
  fs::create_directories(file.parent_path(), ec);
  const fs::path fresh = fs::path(file).concat(".new");
  {
    std::ofstream f(fresh, std::ios::binary | std::ios::trunc);
    f << text;
    f.close();
    if (!f) return false;
  }
  bf::reborn::to_the_disk(fresh);  // ours: a PC that loses its power keeps the old one or this one. On the writer's thread
  fs::rename(fresh, file, ec);
  return !ec;
}
bool Save(const fs::path& file, const std::deque<MessagePtr>& out) {  // never under g_mutex: the game's tick waits for that
  if (file.empty()) return true;
  std::error_code ec;
  if (out.empty()) {
    fs::remove(file, ec);
    return !ec;
  }
  std::string text;
  for (const MessagePtr& m : out) text += Line(*m, m->rows) + '\n';
  return WriteFile(file, text);
}
std::deque<MessagePtr> Load(const fs::path& file) {
  std::deque<MessagePtr> out;
  std::ifstream f(file, std::ios::binary);
  std::string line;
  while (out.size() < kMostWaiting && std::getline(f, line)) {
    Message m;
    if (ReadMessage(line, m)) out.push_back(std::make_shared<Message>(std::move(m)));
  }
  return out;
}
Message& Own(MessagePtr& m) {  // to change one: the writer may have it
  if (m.use_count() > 1) m = std::make_shared<Message>(*m);
  return *m;
}
std::string KeptName(const std::string& key, const std::string& kind) { return "kept_" + key.substr(0, 16) + "_" + kind + ".json"; }
void LoadOnce() {  // under g_mutex
  if (g_loaded) return;
  g_loaded = true;
  g_out = Load(OutFile());
  if (!g_out.empty()) REXLOG_INFO("BF careers: {} messages of an earlier run wait for the backend", g_out.size());
  std::random_device rd;
  g_stream = fmt::format("{:08x}{:08x}{:08x}", uint32_t(rd()), uint32_t(rd()), uint32_t(rd()));
}

// What changed for a player: under g_mutex.
void Changed(Career& c, const std::string& key, double by) {
  if (IsTop(key)) return;
  double& x = c.row.add[key];
  x += by;
  if (x == 0) c.row.add.erase(key);
  if (by <= 0 || (key != "kills" && key != "deaths" && key != "wins" && key != "losses")) return;
  if (const std::string map = bf1943::server_stats::MapNow(); !map.empty()) c.row.add["r_" + map + "_" + key] += by;  // by map
}
void Taken(Career& c, const std::string& key, double value) {
  const auto it = c.now.find(key);
  const double had = it == c.now.end() ? 0 : it->second;
  c.now[key] = value;
  if (IsTop(key)) {
    if (value > had) c.row.top[key] = value;
  } else if (IsSet(key)) {
    if (value != had || it == c.now.end()) c.row.set[key] = value;
  } else if (value != had) {
    Changed(c, key, value - had);
  }
}

bool RebornNow() { return g_reborn || REXCVAR_GET(bf_world_event) != 0 || bf1943::ctf::On() || bf::reborn::rush::on(); }  // under g_mutex
const char* KindNow() { return RebornNow() ? "reborn" : "classic"; }

size_t SizeOf(const Row& r) { return Object(r.add).size() + Object(r.top).size() + Object(r.set).size() + r.who.size() + 100; }
void JoinRow(Row& into, const Row& more) {
  for (const auto& [k, x] : more.add) into.add[k] += x;
  for (const auto& [k, x] : more.top) into.top[k] = std::max(into.top[k], x);
  for (const auto& [k, x] : more.set) into.set[k] = x;
}
// While the backend does not answer: joined to the message before, which was never sent (only the first is on its way), so a
// long match without the internet is a message for each half hour and not hundreds.
bool JoinLast(const std::string& kind, const std::vector<Row>& rows) {
  if (g_out.size() <= 3) return false;
  const Message& last = *g_out.back();
  if (last.stream != g_stream || last.kind != kind || Now() - last.from > kLongest) return false;
  auto all = std::make_shared<Message>(last);
  for (const Row& r : rows) {
    const auto it = std::find_if(all->rows.begin(), all->rows.end(), [&](const Row& x) { return x.who == r.who; });
    if (it == all->rows.end()) all->rows.push_back(r);
    else JoinRow(*it, r);
  }
  size_t text = 0;
  for (const Row& r : all->rows) text += SizeOf(r);
  if (text > kMostText || all->rows.size() > 64) return false;
  all->at = Now();
  g_out.back() = std::move(all);
  return true;
}

// Every 10 s, and when a player left: what changed becomes messages.
void MakeMessages(bool all) {  // under g_mutex
  LoadOnce();
  static Clock::time_point last{};
  static int64_t last_at = Now();
  const auto now = Clock::now();
  if (!all && now - last < kMessageEvery) return;
  last = now;
  for (auto& [name, counts] : bf1943::server_stats::TakeCounts()) {
    const auto it = g_careers.find(name);
    if (it == g_careers.end()) continue;
    Career& c = it->second;
    for (const auto& [k, n] : counts) {
      const std::string key = "r_" + k;
      if (!IsTop(key)) c.row.add[key] += double(n), c.now[key] += double(n);
      else c.row.top[key] = std::max(c.row.top[key], double(n)), c.now[key] = std::max(c.now[key], double(n));
    }
  }
  const std::string kind = KindNow();
  std::vector<Row> rows;
  size_t text = 0;
  const auto send = [&] {
    text = 0;
    if (rows.empty()) return;
    g_save = true;
    if (!JoinLast(kind, rows)) {
      if (g_out.size() >= kMostWaiting) g_out.pop_front();
      g_out.push_back(std::make_shared<Message>(Message{g_stream, ++g_number, std::min(last_at, Now()), Now(), kind, std::move(rows)}));
    }
    rows.clear();
  };
  for (auto& [name, c] : g_careers) {
    const std::string& who = c.pass.empty() ? c.voucher : c.pass;
    if (c.row.empty() || who.empty()) continue;  // (nobody we know: a game from before 0.4.8.13 in a LAN match)
    c.row.who = who, c.row.name = name;
    c.changed = true;
    const size_t size = SizeOf(c.row);
    if (text + size > kMostText || rows.size() == 64) send();
    text += size;
    rows.push_back(std::move(c.row));
    c.row = {};
  }
  send();
  last_at = Now();
}

// A LAN match's player by their game's note. Somebody else may come under the name of one who left (different keys): what the
// first earned goes out as theirs, and the second begins with nothing of it. The engine may put one in the other's place within
// one tick, so the notes tell: the first one's game says no more, the second's does. joined: the player just came.
void WhoIsIt(const std::string& name, Career& c, bool joined) {  // under g_mutex
  const auto v = g_vouchers.find(name);
  if (v == g_vouchers.end()) return;
  const std::string who = c.pass.empty() ? c.voucher : c.pass;
  if (!who.empty() && KeyOf(who) != KeyOf(v->second.voucher)) {
    if (v->second.at <= c.noted || Clock::now() - c.noted < std::chrono::seconds(joined || c.away ? 16 : 35)) return;
    if (!c.row.empty()) MakeMessages(true);
    Career next;
    if (c.given) next.clear = std::move(c.now);
    next.first = c.first, next.seen = c.seen, next.away = c.away;
    c = std::move(next);
    REXLOG_INFO("BF careers: another player under a name that was here before");
  }
  if (c.voucher.empty()) c.voucher = v->second.voucher, c.noted = v->second.at;
}

// A LAN match without an answer from the main backend: a player goes on from this PC's own copy of their career.
void FromKept(Career& c) {  // under g_mutex
  if (c.arrived || c.based || c.voucher.empty() || !bf1943::careers::OwnLink()) return;
  c.based = true, c.kind = KindNow();
  const auto it = g_kept.find(KeyOf(c.voucher) + "_" + c.kind);
  if (it == g_kept.end() || it->second.empty()) return;
  Values values = it->second;
  for (const auto& [k, x] : c.now) values[k] = IsSet(k) ? x : IsTop(k) ? std::max(values[k], x) : values[k] + x;
  c.now = std::move(values), c.given = false;
  REXLOG_INFO("BF careers: a player goes on from this PC's copy of their {} career ({} values)", c.kind, c.now.size());
}

// ---- the disk, on a thread of its own: the game's tick never waits for it

void WriteWaiting() {
  static std::mutex one;  // the worker, and a flush as the match ends
  std::lock_guard only(one);
  std::deque<MessagePtr> out;
  std::map<std::string, Values> kept;  // the file's name -> the values
  bool save;
  {
    std::lock_guard lock(g_mutex);
    save = std::exchange(g_save, false);
    if (save) out = g_out;
    if (bf1943::careers::OwnLink()) {
      for (auto& [name, c] : g_careers) {
        const std::string& who = c.pass.empty() ? c.voucher : c.pass;
        if (!std::exchange(c.changed, false) || who.empty() || c.kind != KindNow() || !(c.arrived || c.based)) continue;
        Values v = c.now;
        v["score"] = 0;
        for (const char* k : {"sc_general", "sc_team", "sc_bonus", "sc_squad", "sc_objective"})
          if (const auto it = v.find(k); it != v.end()) v["score"] += it->second;
        g_kept[KeyOf(who) + "_" + c.kind] = v;
        kept[KeptName(KeyOf(who), c.kind)] = std::move(v);
      }
    }
  }
  for (const auto& [name, v] : kept)
    WriteFile(Folder() / name, fmt::format("{{\"at\": {}, \"values\": {}}}\n", Now(), Object(v)));
  if (save && !Save(OutFile(), out)) {
    static int said = 0;
    if (said++ < 5) REXLOG_WARN("BF careers: {} could not be written", OutFile().string());
    std::lock_guard lock(g_mutex);
    g_save = true;  // again in a moment
  }
}
void Worker() {
  const fs::path stop = Folder() / "flush";  // its host's game, or the server manager, is about to end this server
  for (int turn = 0;; ++turn) {
    std::error_code ec;
    const bool flush = fs::exists(stop, ec);
    if (flush) {
      std::lock_guard lock(g_mutex);
      MakeMessages(true);
    }
    WriteWaiting();
    if (turn % 4 == 0 || flush) bf1943::StatsFileTurn();
    if (flush) fs::remove(stop, ec);
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
  }
}

// ---- guest memory

uint32_t L32(const uint8_t* base, uint32_t a) {
  const uint8_t* p = base + a;
  return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}
void S32(uint8_t* base, uint32_t a, uint32_t v) {
  for (int i = 0; i < 4; ++i) base[a + i] = uint8_t(v >> (24 - 8 * i));
}
bool Readable(uint32_t address, uint32_t size) {
  if (address < 0x00100000u || address + size < address) return false;
  auto* state = rex::system::kernel_state();
  rex::memory::Memory* memory = state ? state->memory() : nullptr;
  return memory && bf1943::GuestCommittedReadable(memory, address, size);
}
std::string Eastl(const uint8_t* base, uint32_t obj) {
  if (!Readable(obj, 8)) return {};
  const uint32_t b = L32(base, obj), e = L32(base, obj + 4);
  if (!b || e <= b || e - b > 64 || !Readable(b, e - b)) return {};
  std::string s(reinterpret_cast<const char*>(base + b), e - b);
  if (const size_t z = s.find('\0'); z != std::string::npos) s.resize(z);
  return s;
}
// A real player's name, "" for a bot and for one the game marks (+532: no score record).
std::string NameOf(const uint8_t* base, uint32_t player) {
  if (!Readable(player, 0x220) || base[player + 532] || bf1943::BotIsPlayer(player)) return {};
  return Eastl(base, player + 0x18);
}
void CallAt(PPCContext& ctx, uint8_t* base, uint32_t target) { REX_CALL_INDIRECT_FUNC(target); }
// The player's score record, 0 for none.
uint32_t Record(PPCContext& ctx, uint8_t* base, uint32_t scoring, uint32_t player) {
  if (!Readable(scoring, 16) || !Readable(player, 4) || !Readable(L32(base, player), 48)) return 0;
  const PPCContext saved = ctx;
  ctx.r3.u64 = player;
  CallAt(ctx, base, L32(base, L32(base, player) + 44));  // its index
  const uint32_t index = ctx.r3.u32, table = L32(base, scoring + 8), end = L32(base, scoring + 12);
  ctx = saved;
  if (!table || end < table || index >= (end - table) / 4 || !Readable(table + index * 4, 4)) return 0;
  const uint32_t record = L32(base, table + index * 4);
  return Readable(record, 1096) ? record : 0;
}
}  // namespace

REX_EXTERN(__imp__sub_821DC048);
REX_EXTERN(__imp__sub_823CF6B8);
REX_EXTERN(__imp__sub_823D2710);
#if defined(BF_DEV_TOOLS)
REX_EXTERN(sub_8240E230);
#endif
void AskForValues(PPCContext& ctx, uint8_t* base);  // below, with the hooks

namespace {
// The career into the player's values object, by the engine's own setter.
void Write(PPCContext& ctx, uint8_t* base, uint32_t values, const Values& career) {
  const PPCContext saved = ctx;
  const uint32_t frame = (saved.r1.u32 - 512) & ~15u, text = frame + 160, string = frame + 128;
  g_ours = true;
  for (const auto& [key, x] : career) {
    if (key.size() > 63 || key.starts_with("r_")) continue;
    std::memcpy(base + text, key.c_str(), key.size() + 1);
    S32(base, string, text), S32(base, string + 4, text + uint32_t(key.size())), S32(base, string + 8, text + uint32_t(key.size()) + 1);
    ctx = saved;
    ctx.r1.u64 = frame, ctx.r3.u64 = values, ctx.r4.u64 = string, ctx.f1.f64 = double(float(x));
    __imp__sub_821DC048(ctx, base);
  }
  g_ours = false;
  ctx = saved;
}

// The backend's career (arrived, maybe after the player's first points) into `c`: what it has not counted yet is on top of it.
void Arrive(Career& c, const std::string& line, bool again) {  // under g_mutex
  Row all;
  all.add = Numbers(line, "values");
  for (auto it = all.add.begin(); it != all.add.end();) {
    if (!IsSet(it->first) && !IsTop(it->first)) ++it;
    else (IsSet(it->first) ? all.set : all.top)[it->first] = it->second, it = all.add.erase(it);
  }
  c.pass = bf1943::JsonField(line, "pass"), c.kind = bf1943::JsonField(line, "kind");
  const std::string key = KeyOf(c.pass);
  for (const MessagePtr& m : g_out)
    for (const Row& r : m->rows)
      if ((m->kind == "reborn") == (c.kind == "reborn") && KeyOf(r.who) == key) JoinRow(all, r);
  JoinRow(all, c.row);
  Values values = std::move(all.add);
  values.merge(all.top), values.merge(all.set);
  // Back within minutes, or earlier matches on this PC the backend does not know yet: what the player had is not taken away.
  if (again || (c.based && g_older))
    for (const auto& [k, x] : c.now)
      if (!IsSet(k)) values[k] = std::max(values[k], x);
  c.now = std::move(values);
  c.arrived = true, c.given = false, c.based = false, c.came = Clock::now();
}

void Note(const std::string& line) {
  const std::string op = bf1943::JsonField(line, "op");
  if (op == "career_ok") {
    std::lock_guard lock(g_mutex);
    LoadOnce();
    if (g_out.empty() || bf1943::JsonField(line, "stream") != g_out.front()->stream ||
        std::atoll(bf1943::JsonField(line, "n").c_str()) != g_out.front()->n)
      return;
    if (const std::string why = bf1943::JsonField(line, "why"); !why.empty() && why != "again")
      REXLOG_WARN("BF careers: the backend did not take message {}: {}", g_out.front()->n, why);
    g_out.pop_front();
    g_sent = {};
    g_save = true;
  } else if (op == "career") {
    const std::string name = bf1943::JsonField(line, "name"), pass = bf1943::JsonField(line, "pass");
    if (name.empty() || pass.empty()) return;
    const std::string key = KeyOf(pass);
    std::lock_guard lock(g_mutex);
    // The backend knows what a server on the network counts for (a customised one is Reborn's); it says so with each career.
    if (!bf1943::careers::OwnLink() && bf1943::JsonField(line, "kind") == "reborn" && !std::exchange(g_reborn, true))
      REXLOG_INFO("BF careers: this server counts for Reborn");
    Career& c = g_careers[name];
    const bool here = !c.away && Clock::now() - c.seen < std::chrono::seconds(5);
    const std::string& who = c.pass.empty() ? c.voucher : c.pass;
    const bool other = here && !who.empty() && KeyOf(who) != key;
    if (other && bf1943::careers::OwnLink()) {
      // For somebody else who was here, or will be, under the name of the player who is here now: theirs stays.
    } else if (here && c.arrived && !other) {
      c.pass = pass;  // (asked twice)
    } else {
      if (other && !c.row.empty()) MakeMessages(true);
      // Back after they left: the same career goes on (what the last visit earned may still be on its way there).
      const bool again = !here && c.arrived && KeyOf(c.pass) == key && c.kind == bf1943::JsonField(line, "kind");
      if (other || (!here && !again)) c = Career{};
      Arrive(c, line, again);
      REXLOG_INFO("BF careers: a {} career of {} values for a player", c.kind, c.now.size());
    }
    // Messages made before a LAN player's pass came go under it now.
    for (MessagePtr& m : g_out) {
      const auto theirs = [&](const Row& r) { return r.who.starts_with("{") && KeyOf(r.who) == key; };
      if (std::none_of(m->rows.begin(), m->rows.end(), theirs)) continue;
      for (Row& r : Own(m).rows)
        if (theirs(r)) r.who = pass, g_save = true;
    }
  } else if (op == "career_voucher") {
    const std::string text = bf1943::JsonField(line, "signed"), key = bf1943::JsonField(line, "key"), sig = bf1943::JsonField(line, "sig");
    const size_t a = text.find('|'), b = a == std::string::npos ? a : text.find('|', a + 1), e = b == std::string::npos ? b : text.find('|', b + 1);
    if (e == std::string::npos || key.size() != 64 || sig.size() != 128 || key.find_first_not_of("0123456789abcdef") != std::string::npos) return;
    std::map<std::string, Values> kept;  // this PC's copies, read here: not on the game's tick
    for (const char* kind : {"classic", "reborn"}) {
      std::ifstream f(Folder() / KeptName(key, kind), std::ios::binary);
      const std::string all((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
      if (!all.empty()) kept[key + "_" + kind] = Numbers(all, "values");
    }
    std::lock_guard lock(g_mutex);
    if (g_kept.size() > 256) g_kept.clear();
    for (auto& [k, v] : kept) g_kept.try_emplace(k, std::move(v));
    if (g_vouchers.size() >= 256) g_vouchers.clear();
    const std::string of = text.substr(b + 1, e - b - 1);
    Noted& noted = g_vouchers[of];
    std::string& voucher = noted.voucher;
    noted.at = Clock::now();
    if (const auto c = g_careers.find(of); c != g_careers.end())
      if (const std::string& who = c->second.pass.empty() ? c->second.voucher : c->second.pass; !who.empty() && KeyOf(who) == key)
        c->second.noted = noted.at;
    const std::string was = std::exchange(voucher, "{\"op\": \"career_voucher\", \"key\": " + Quote(key) + ", \"signed\": " + Quote(text) +
                                                       ", \"sig\": " + Quote(sig) + "}");
    if (was.empty() || was == voucher || KeyOf(was) != key) return;
    // Signed again (their PC's clock was wrong): what waits under the first note goes under this one.
    for (auto& [name, c] : g_careers)
      if (c.voucher == was) c.voucher = voucher;
    for (MessagePtr& m : g_out) {
      if (std::none_of(m->rows.begin(), m->rows.end(), [&](const Row& r) { return r.who == was; })) continue;
      for (Row& r : Own(m).rows)
        if (r.who == was) r.who = voucher, g_save = true;
    }
  } else if (op == "career_kind") {
    if (const std::string kind = bf1943::JsonField(line, "kind"); !kind.empty()) bf1943::careers::WorldIs(kind != "reborn");
  }
}

// ---- a LAN match's own link to the main backend

#if defined(_WIN32)
using Socket = SOCKET;
constexpr Socket kNone = INVALID_SOCKET;
void Close(Socket s) { closesocket(s); }
#else
using Socket = int;
constexpr Socket kNone = -1;
void Close(Socket s) { close(s); }
#endif
struct Link {
  Socket s = kNone;
  std::string in;
  ~Link() { Drop(); }
  void Drop() {
    if (s != kNone) Close(s);
    s = kNone, in.clear();
  }
  bool Open(const std::string& target) {
    Drop();
#if defined(_WIN32)
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
#endif
    const size_t colon = target.rfind(':');
    addrinfo hints{}, *found = nullptr;
    hints.ai_family = AF_INET, hints.ai_socktype = SOCK_STREAM;
    if (colon == std::string::npos ||
        getaddrinfo(target.substr(0, colon).c_str(), target.substr(colon + 1).c_str(), &hints, &found) || !found)
      return false;
    s = socket(found->ai_family, found->ai_socktype, found->ai_protocol);
    const bool ok = s != kNone && connect(s, found->ai_addr, int(found->ai_addrlen)) == 0;
    freeaddrinfo(found);
    if (!ok) Drop();
    return ok;
  }
  bool Send(const std::string& line) {
    const std::string out = line + "\n";
    for (size_t at = 0; at < out.size();) {
      const auto n = send(s, out.data() + at, int(out.size() - at), 0);
      if (n <= 0) return false;
      at += size_t(n);
    }
    return true;
  }
  // The next line, within `ms`: 1 one, 0 none yet, -1 the link closed.
  int Read(std::string& line, int ms) {
    for (;;) {
      if (const size_t nl = in.find('\n'); nl != std::string::npos) {
        line = in.substr(0, nl), in.erase(0, nl + 1);
        return 1;
      }
      fd_set read;
      FD_ZERO(&read);
      FD_SET(s, &read);
      timeval tv{ms / 1000, (ms % 1000) * 1000};
      if (select(int(s) + 1, &read, nullptr, nullptr, &tv) <= 0) return 0;
      char buffer[8192];
      const auto n = recv(s, buffer, sizeof(buffer), 0);
      if (n <= 0 || in.size() > (1u << 20)) return -1;
      in.append(buffer, size_t(n));
    }
  }
};
// The backend's clock less ours, from its answer to Hello; INT64_MIN when it does not say.
int64_t Ahead(const std::string& line) {
  const int64_t now = std::atoll(bf1943::JsonField(line, "now").c_str());
  return now > 0 ? now - Now() : INT64_MIN;
}
std::string Hello(bool reborn) {
  return std::string("{\"op\": \"career_link\", \"name\": \"LAN match\", \"kind\": ") + (reborn ? "\"reborn\"" : "\"classic\"") +
         ", \"version\": " + Quote(bf1943::BfVersion()) + "}";
}

void OwnLinkThread(std::string target) {
  Link link;
  std::map<std::string, Clock::time_point> asked;  // each voucher -> when it was sent
  for (int wait = 5;;) {
    std::string line;
    bool known, reborn;
    {
      std::lock_guard lock(g_mutex);
      known = g_world_known, reborn = g_reborn;
    }
    if (!known) {  // (gm_host.cpp says it as the match registers)
      std::this_thread::sleep_for(std::chrono::milliseconds(200));
      continue;
    }
    if (!link.Open(target) || !link.Send(Hello(reborn)) || link.Read(line, 8000) != 1 ||
        bf1943::JsonField(line, "ok") != "true") {
      link.Drop();
      std::this_thread::sleep_for(std::chrono::seconds(wait));
      wait = std::min(wait * 2, 60);
      continue;
    }
    REXLOG_INFO("BF careers: linked to {}", target);
    g_ahead = Ahead(line);
    g_linked = true;
    wait = 5;
    asked.clear();
    bf1943::careers::LinkIsNew();
    for (bool alive = true; alive;) {
      std::vector<std::string> ask;
      {
        std::lock_guard lock(g_mutex);
        LoadOnce();
        const auto want = [&](const std::string& voucher) {
          auto& at = asked[voucher];
          if (at == Clock::time_point{} || Clock::now() - at > std::chrono::seconds(20)) ask.push_back(voucher), at = Clock::now();
        };
        for (const auto& [name, v] : g_vouchers)
          if (const auto c = g_careers.find(name); c == g_careers.end()) want(v.voucher);
          else if (c->second.pass.empty()) want(c->second.voucher.empty() ? v.voucher : c->second.voucher);  // (who is here, not who comes next)
        if (!g_out.empty())
          for (const Row& r : g_out.front()->rows)
            if (r.who.starts_with("{")) want(r.who);
      }
      for (const auto& v : ask) alive = alive && link.Send(v);
      if (const std::string m = bf1943::careers::NextMessage(); alive && !m.empty()) alive = link.Send(m);
      const int got = alive ? link.Read(line, 500) : -1;
      if (got > 0) Note(line);
      else if (got < 0) alive = false;
    }
    g_linked = false;
    link.Drop();
    std::this_thread::sleep_for(std::chrono::seconds(2));
  }
}
}  // namespace

namespace bf1943::careers {

void HostLine(const std::string& line) { Note(line); }

void WorldIs(bool original) {
  std::lock_guard lock(g_mutex);
  if (!original) g_reborn = true;
  g_world_known = true;
}

int64_t UnixNow() { return Now(); }
bool OwnLink() { return !REXCVAR_GET(bf_careers_backend).empty(); }
const char* LanCounts() { return !OwnLink() ? "no" : g_linked ? "yes" : "later"; }
std::string LanAnswer() {
  const int64_t ahead = g_ahead.load();
  return fmt::format("{{\"op\": \"career_voucher\", \"ok\": true, {}\"counts\": \"{}\"}}",
                     ahead == INT64_MIN ? std::string() : fmt::format("\"now\": {}, ", Now() + ahead), LanCounts());
}

void ServerStart() {
  static std::once_flag once;
  std::call_once(once, [] {
    std::error_code ec;
    fs::remove(Folder() / "flush", ec);  // (an earlier run's)
    {
      std::lock_guard lock(g_mutex);
      g_older = fs::exists(OutFile().concat(".sending"), ec);
    }
    if (!Folder().empty()) std::thread(Worker).detach();
    if (OwnLink()) std::thread(OwnLinkThread, std::string(REXCVAR_GET(bf_careers_backend))).detach();
  });
}

void Flush() {
  const auto done = std::make_shared<std::promise<void>>();
  std::thread([done] {
    {
      std::lock_guard lock(g_mutex);
      MakeMessages(true);
    }
    WriteWaiting();
    done->set_value();
  }).detach();
  done->get_future().wait_for(std::chrono::milliseconds(1500));  // (never the reason a server does not end)
}

void AskToFlush(const std::vector<fs::path>& user_dirs) {
  std::vector<fs::path> asked;
  std::error_code ec;
  for (const fs::path& d : user_dirs)
    if (const fs::path f = d / "careers" / "flush"; fs::create_directories(f.parent_path(), ec) || !ec)
      if (std::ofstream(f, std::ios::binary) << '1') asked.push_back(f);
  for (int i = 0; i < 24; ++i) {
    std::erase_if(asked, [](const fs::path& f) {
      std::error_code e;
      return !fs::exists(f, e);
    });
    if (asked.empty()) return;
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  for (const fs::path& f : asked) fs::remove(f, ec);
}

void LinkIsNew() {
  std::lock_guard lock(g_mutex);
  g_sent = {};
}

std::string NextMessage() {
  std::lock_guard lock(g_mutex);
  LoadOnce();
  if (g_out.empty() || (g_sent != Clock::time_point{} && Clock::now() - g_sent < kSendAgain)) return {};
  // A row whose player has no pass yet waits for it a while, then goes without: the backend knows nobody by that voucher.
  static int waited = 0;
  std::vector<Row> rows = g_out.front()->rows;
  const bool missing = std::any_of(rows.begin(), rows.end(), [](const Row& r) { return r.who.starts_with("{"); });
  g_sent = Clock::now();
  if (missing && ++waited < 7) return {};
  waited = 0;
  std::erase_if(rows, [](const Row& r) { return r.who.starts_with("{"); });
  return Line(*g_out.front(), rows, Now());
}

#if defined(BF_DEV_TOOLS)
// BF_DEV_KILLS=bot|player (tests, one PC): once a second the player is credited a kill of an enemy bot, as the bot it is or
// as if it were a player. Through the server's own handling of a kill, without the bot's death. "knife" (two test games):
// each player knifes a player of the other side in turn, every 8 s (the original's dog tags); "knifebot": a bot, every 8 s.
void DevKill(PPCContext& ctx, uint8_t* base, uint32_t server, const std::vector<uint32_t>& players) {
  static const std::string kind = [] { const char* v = std::getenv("BF_DEV_KILLS"); return std::string(v ? v : ""); }();
  uint32_t killer = g_dev_player.load();
  if (kind.empty() || !killer || !Readable(server, 76) || !Readable(killer, 0x220)) return;
  static int seconds = 0;
  if (++seconds < 25) return;  // the player is in the match by then
  const bool knife = kind == "knife" || kind == "knifebot";
  if (knife && seconds % 8) return;
  if (kind == "knife") {
    std::vector<uint32_t> men;
    for (const uint32_t p : players)
      if (!bf1943::BotIsPlayer(p) && Readable(p, 0x220)) men.push_back(p);
    static size_t turn = 0;
    if (men.empty()) return;
    killer = men[turn++ % men.size()];
  }
  const auto victim = std::find_if(players.begin(), players.end(), [&](uint32_t p) {
    return bf1943::BotIsPlayer(p) == (kind != "knife") && Readable(p, 0x220) && L32(base, p + 48) != L32(base, killer + 48);
  });
  if (victim == players.end()) return;
  const PPCContext saved = ctx;
  ctx.r1.u64 = ctx.r1.u32 - 512;
  const uint32_t text = ctx.r1.u32 + 256, name = ctx.r1.u32 + 288;
  const std::string weapon = knife ? "Knife" : "Thompson";
  std::memcpy(base + text, weapon.c_str(), weapon.size() + 1);
  S32(base, name, text), S32(base, name + 4, text + uint32_t(weapon.size())), S32(base, name + 8, text + uint32_t(weapon.size()) + 1);
  ctx.r3.u64 = server, ctx.r4.u64 = *victim, ctx.r5.u64 = killer, ctx.r6.u64 = name, ctx.r7.u64 = 0, ctx.f1.f64 = 100.0;
  g_dev_given = kind == "player" || kind == "knife", g_dev_kill = true;
  sub_8240E230(ctx, base);
  g_dev_given = g_dev_kill = false;
  ctx = saved;
}
#endif

void ServerTick(PPCContext& ctx, uint8_t* base, const std::vector<uint32_t>& players) {
  const auto now = Clock::now();
  std::map<std::string, uint32_t> here;
  for (const uint32_t p : players)
    if (std::string n = NameOf(base, p); !n.empty()) here[n] = p;
#if defined(BF_DEV_TOOLS)
  g_dev_player = here.empty() ? 0 : here.begin()->second;
#endif
  const uint32_t server = g_server.load(), scoring = server && Readable(server, 76) ? L32(base, server + 32) : 0;
#if defined(BF_DEV_TOOLS)
  DevKill(ctx, base, server, players);
#endif
  bool left = false;
  std::string give;
  {
    std::lock_guard lock(g_mutex);
    for (const auto& [name, p] : here) {
      Career& c = g_careers[name];
      WhoIsIt(name, c, c.seen == Clock::time_point{});
      if (c.seen == Clock::time_point{} || c.away) {
        REXLOG_INFO("BF careers: a player is {} ({} career)", c.away ? "back" : "on", c.arrived ? "with a" : "no");
        c.first = now;
      }
      c.seen = now, c.away = false;
      FromKept(c);
    }
    // One who left, or everybody while the map changes: what they earned goes now, and their career stays for their return.
    for (auto& [name, c] : g_careers)
      if (c.seen != now && c.seen != Clock::time_point{} && !std::exchange(c.away, true)) left = true;
    MakeMessages(left);
    std::erase_if(g_careers, [&](const auto& e) {
      const Career& c = e.second;
      return c.seen != now && now - std::max(c.seen, c.came) > kRemember;
    });
    for (auto it = g_values.begin(); it != g_values.end();) it = here.count(it->second) ? std::next(it) : g_values.erase(it);
  }
  if (!scoring) return;
  // A player whose record has no values (the engine hands over one player's at a time and loses others who join in the same
  // moment), or whose career came late: one a second.
  for (const auto& [name, p] : here) {
    const uint32_t record = Record(ctx, base, scoring, p);
    if (!record) continue;
    const uint32_t values = L32(base, record + 56);
    Values career;
    bool write = false;
    {
      std::lock_guard lock(g_mutex);
      const auto it = g_careers.find(name);
      if (it == g_careers.end()) continue;
      if (values) g_values[values] = name;
      if (values && it->second.ready() && !it->second.given) {
        career = it->second.now, it->second.given = write = true;
        for (const auto& [k, x] : std::exchange(it->second.clear, {})) career.try_emplace(k, Nothing(k));
      }
    }
    if (write) {
      Write(ctx, base, values, career);
      REXLOG_INFO("BF careers: {} values given to a player already playing", career.size());
    }
    if (!values && give.empty()) {
      std::lock_guard lock(g_mutex);
      const auto it = g_careers.find(name);
      // No answer from the backend within 4 s: an empty record, and the career goes in when it comes.
      if (it != g_careers.end() && (it->second.ready() || now - it->second.first > std::chrono::seconds(4))) give = name;
    }
  }
  if (give.empty()) return;
  // (+124: 1 while another player's values are on their way)
  const uint32_t backend = g_backend.load();
  if (!Readable(backend, 144) || L32(base, backend) != kLocalBackend || L32(base, backend + 124) == 1) return;
  const PPCContext saved = ctx;
  ctx.r3.u64 = backend, ctx.r4.u64 = here[give] + 0x10;
  g_asking = true;
  AskForValues(ctx, base);  // (our hook's own part: the career is written into them)
  g_asking = false;
  ctx = saved, ctx.r3.u64 = backend;
  __imp__sub_823CF6B8(ctx, base);
  ctx = saved;
}

// waiting.jsonl is the running server's; what it left goes into waiting.jsonl.sending, which is the game's. Both threads of the
// game (the menu starting a match, the keeper sending) go through g_left.
namespace {
std::mutex g_left;
fs::path Sending(const fs::path& dir) { return dir / "careers" / "waiting.jsonl.sending"; }
}  // namespace

bool Leftovers(const fs::path& server_user_dir) {
  std::error_code ec;
  return fs::is_regular_file(server_user_dir / "careers" / "waiting.jsonl", ec) || fs::is_regular_file(Sending(server_user_dir), ec);
}

bool TakeLeftovers(const fs::path& server_user_dir) {
  std::lock_guard lock(g_left);
  const fs::path file = server_user_dir / "careers" / "waiting.jsonl";
  std::error_code ec;
  if (!fs::is_regular_file(file, ec)) return true;
  std::deque<MessagePtr> out = Load(Sending(server_user_dir));
  for (MessagePtr& m : Load(file)) out.push_back(std::move(m));
  if (!Save(Sending(server_user_dir), out)) return false;
  fs::remove(file, ec);
  return true;
}

bool SendLeftovers(const fs::path& server_user_dir, const std::string& backend,
                   const std::function<std::string(const std::string&, int64_t)>& note) {
  std::deque<MessagePtr> out;
  std::error_code ec;
  {
    std::lock_guard lock(g_left);
    out = Load(Sending(server_user_dir));
    if (out.empty()) fs::remove(Sending(server_user_dir), ec);
  }
  if (out.empty()) return true;
  // Those done go out of the file (sent twice, the backend counts one once); a match started meanwhile may have added to it.
  std::set<std::pair<std::string, int64_t>> done;
  const auto save = [&] {
    std::lock_guard lock(g_left);
    std::deque<MessagePtr> left = Load(Sending(server_user_dir));
    std::erase_if(left, [&](const MessagePtr& m) { return done.count({m->stream, m->n}) > 0; });
    Save(Sending(server_user_dir), left);
  };
  struct AtTheEnd {
    const decltype(save)& run;
    const decltype(done)& any;
    ~AtTheEnd() { if (!any.empty()) run(); }
  } at_the_end{save, done};
  Link link;
  std::string line;
  if (!link.Open(backend) || !link.Send(Hello(false)) || link.Read(line, 8000) != 1 || JsonField(line, "ok") != "true")
    return false;  // later again
  const int64_t ahead = Ahead(line), today = ahead == INT64_MIN ? 0 : Now() + ahead;
  std::map<std::string, std::string> passes;  // a voucher or pass as it was -> a pass that is good now
  const size_t had = out.size();
  while (!out.empty()) {
    Message& m = *out.front();
    for (Row& r : m.rows) {
      if (!passes.count(r.who)) {
        // This player's own: a new note, however long ago it was. Somebody else's: the one they left.
        const std::string mine = note(KeyOf(r.who), today), ask = mine.empty() ? r.who : mine;
        passes[r.who] = ask;
        if (ask.starts_with("{")) {
          if (!link.Send(ask)) return false;
          for (;;) {
            if (link.Read(line, 8000) != 1) return false;  // (no answer is no "no")
            const std::string op = JsonField(line, "op");
            if (op != "career" && op != "career_voucher") continue;
            // Never thrown away because of a "not now", nor this player's own for any reason: they stay on the disk.
            if (op != "career" && (!mine.empty() || JsonField(line, "why") == "busy")) {
              REXLOG_WARN("BF careers: a match's results wait: the backend did not take a player's note ({})", JsonField(line, "why"));
              return false;
            }
            passes[r.who] = op == "career" ? JsonField(line, "pass") : std::string();
            break;
          }
        }
      }
      r.who = passes[r.who];
    }
    std::erase_if(m.rows, [](const Row& r) { return r.who.empty(); });
    if (!link.Send(Line(m, m.rows, Now()))) return false;
    do {
      if (link.Read(line, 10000) != 1) return false;
    } while (JsonField(line, "op") != "career_ok");
    done.insert({m.stream, m.n});
    out.pop_front();
    if (done.size() % 50 == 0) save();
  }
  REXLOG_INFO("BF careers: a match's results are with the backend now ({} messages)", had);
  return true;
}

void Keep(const fs::path& server_user_dir, const std::string& key, const std::string& kind, const std::string& values) {
  if (key.size() == 64 && values.starts_with("{"))
    WriteFile(server_user_dir / "careers" / KeptName(key, kind), fmt::format("{{\"at\": {}, \"values\": {}}}\n", Now(), values));
}
std::string Kept(const fs::path& server_user_dir, const std::string& key, const std::string& kind) {
  std::ifstream f(server_user_dir / "careers" / KeptName(key, kind), std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

}  // namespace bf1943::careers

// ---- the hooks (the dedicated server only)

REX_HOOK_RAW(sub_823D2710) { AskForValues(ctx, base); }
void AskForValues(PPCContext& ctx, uint8_t* base) {
  const uint32_t backend = ctx.r3.u32;
  const bool ours = REXCVAR_GET(server) && Readable(backend, 144) && L32(base, backend) == kLocalBackend;
  const std::string name = ours ? Eastl(base, ctx.r4.u32 + 8) : std::string();  // (the engine hands a copy of the player's id)
  if (ours) g_backend = backend;
  if (ours && !g_asking) {
    // The engine asks for everybody as they join, bots too (their values would take the place of a player's who joins just
    // then), and a player's career may be a second behind: then ServerTick asks.
#if defined(BF_DEV_TOOLS)
    if (std::getenv("BF_DEV_LATE_CAREER")) return;  // (tests: every career comes late)
#endif
    std::lock_guard lock(g_mutex);
    const auto it = g_careers.find(name);
    if (it != g_careers.end()) WhoIsIt(name, it->second, true);
    if (it == g_careers.end() || !it->second.ready()) return;
  }
  __imp__sub_823D2710(ctx, base);
  if (!ours || name.empty()) return;
  const uint32_t values = L32(base, backend + 120);
  if (!values) return;
  Values career;
  {
    std::lock_guard lock(g_mutex);
    Career& c = g_careers[name];
    career = c.now;
    c.given = true;
    g_values[values] = name;
  }
  Write(ctx, base, values, career);
}

REX_EXTERN(__imp__sub_82410BE0);
REX_HOOK_RAW(sub_82410BE0) {
  const uint32_t scoring = ctx.r3.u32, player = ctx.r4.u32, values = ctx.r5.u32;
  // Never a bot (one asked for before bots.cpp knew it): with values it is on the list of players whose medal progress is sent
  // to their game, and it has no game (run q1: a crash as the bots joined).
  if (REXCVAR_GET(server) && bf1943::BotIsPlayer(player)) return;
  __imp__sub_82410BE0(ctx, base);
  if (!REXCVAR_GET(server) || !values) return;
  const std::string name = NameOf(base, player);
  if (name.empty()) return;
  if (const uint32_t record = Record(ctx, base, scoring, player)) S32(base, record + 44, 0);
  std::lock_guard lock(g_mutex);
  g_values[values] = name;
  REXLOG_INFO("BF careers: a player has their career ({} values)", g_careers[name].now.size());
}

namespace bf1943::careers {
// From the hooks on sub_821DC178 and sub_821DC048 (game_fixes.cpp, with their guards): before the game changes a value.
void NoteValue(PPCContext& ctx, const uint8_t* base, bool set) {
  if (!REXCVAR_GET(server) || g_ours || !std::isfinite(ctx.f1.f64)) return;
  const std::string key = Eastl(base, ctx.r4.u32);
  std::lock_guard lock(g_mutex);
  const auto it = g_values.find(ctx.r3.u32);
  if (it == g_values.end() || key.empty()) return;
  if (!set && ((g_bot_death && key == "deaths") || (g_bot_kill && key == "kills"))) ctx.f1.f64 = 0.0;
  const auto c = g_careers.find(it->second);
  if (c == g_careers.end()) return;
  if (set) return Taken(c->second, key, ctx.f1.f64);
  Changed(c->second, key, ctx.f1.f64);
  double& x = c->second.now[key];
  x = double(float(x + ctx.f1.f64));
}
}  // namespace bf1943::careers

// A player's medal progress sent to their game (r3 its connection): none for a player who has just gone.
REX_EXTERN(__imp__sub_823AAC50);
REX_HOOK_RAW(sub_823AAC50) {
  if (REXCVAR_GET(server) && !ctx.r3.u32) return;
  __imp__sub_823AAC50(ctx, base);
}

REX_EXTERN(__imp__sub_8240E230);
REX_HOOK_RAW(sub_8240E230) {
  const uint32_t server = ctx.r3.u32, victim = ctx.r4.u32;
#if defined(BF_DEV_TOOLS)
  const bool as_player = g_dev_given;
#else
  constexpr bool as_player = false;
#endif
  const uint32_t killer = ctx.r5.u32;
  if (!REXCVAR_GET(server) || !victim || !killer || victim == killer) {
    __imp__sub_8240E230(ctx, base);
    return;
  }
  const bool bot_victim = !as_player && bf1943::BotIsPlayer(victim), bot_killer = bf1943::BotIsPlayer(killer);
  if (bot_victim && !bot_killer) g_bot_kill = killer;
  if (bot_killer && !bot_victim) g_bot_death = victim;
  __imp__sub_8240E230(ctx, base);
  g_bot_kill = g_bot_death = 0;
}

#if defined(BF_DEV_TOOLS)
// The original's rule against camping: a kill from inside one's own base earns nothing (r5, r6 its two answers). The player who
// is given bots' kills in a test stands in their base.
REX_EXTERN(__imp__sub_822EE658);
REX_HOOK_RAW(sub_822EE658) {
  const uint32_t a = ctx.r5.u32, b = ctx.r6.u32;
  __imp__sub_822EE658(ctx, base);
  if (g_dev_kill) base[a] = base[b] = 0;
}
#endif

namespace bf1943::careers {
bool Reborn() {
  std::lock_guard lock(g_mutex);
  return RebornNow();
}
void NoteServer(uint32_t server) { g_server.store(server); }  // server_stats.cpp: the server's object, from its events
}  // namespace bf1943::careers
