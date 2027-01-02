// Squad management (docs/SQUADS.md, decisions S1 to S7). Our own code; Bad Company 2's PC game was a guide to what its
// squad screen offers, nothing more.
//
// The server: a player's game asks its host (comms kind 14, SQUAD); the host hands the request here by the player's
// name (gm_host.cpp in this process, or server/gmhost.py through the bf_squad_inbox folder). ServerTick, on the
// server's own thread, applies it with the game's own calls: sub_8237B320 (a player's squad; 24 none; the first into
// an empty squad leads it) and sub_82375280 (the leader). What only we keep: the private squads, the asks and
// invitations waiting for an answer, the players removed lately, and each squad's order of arrival (who leads next).
// The answers (notes to one player) and the squads' state go back to the host (TakeNotes, State) or, for gmhost.py,
// to bf_squad_events.
//
// A player's game: the comms thread hands in the host's SQUADS and SQUAD_NOTE and sends what the menus ask (Ask); the
// game's thread reads the match's players at its pad read (ReadPlayers) for the pages.

#include "squads.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <tuple>

#include "bf1943_pch.h"

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xmemory.h>

#include "guest_readable.h"
#include "lang.h"
#include "player_limits.h"
#include "level_variants.h"  // ours: LastLevelFolder
#include <bf/reborn/arran.h>  // ours
#include <bf/reborn/game/sides_words.h>  // ours: the German squads
#include <bf/reborn/tick_files.h>  // ours: the small files, off the server's tick

REXCVAR_DECLARE(bool, server);  // server_mode.cpp
REXCVAR_DEFINE_BOOL(bf_squads, true, "BF1943/Server",
                    "Squad management: players choose, start and lead squads (docs/SQUADS.md)");
REXCVAR_DEFINE_STRING(bf_squad_inbox, "", "BF1943/Server",
                      "Squad management: the folder the server's host (gmhost.py --squad-inbox) writes the players' "
                      "requests to");
REXCVAR_DEFINE_STRING(bf_squad_events, "", "BF1943/Server",
                      "Squad management: the file the answers and the squads' state are written to, for the server's "
                      "host (gmhost.py --squad-events)");

REX_EXTERN(sub_8237B320);  // a player's squad (player, squad; 24: none)
REX_EXTERN(sub_82375280);  // a player made squad leader or not (player, leader, r5 the player's +132 bit 0x10)

namespace bf1943 {
bool IsBotPlayer(uint32_t player);  // bots.cpp
}

namespace bf1943::squads {
namespace {

using Clock = std::chrono::steady_clock;
double NowS() { return std::chrono::duration<double>(Clock::now().time_since_epoch()).count(); }

constexpr int kNone = 24;
constexpr double kAnswerFor = 30;   // seconds an ask or an invitation waits (S5)
constexpr double kRemovedFor = 120; // seconds a removed player cannot come back by themselves (S4)

// S1. The 1943 Joint Army/Navy alphabet; the iroha order, romanised and in kana.
constexpr const char* kUs[kCount] = {"Able",  "Baker", "Charlie", "Dog",   "Easy",  "Fox",    "George", "How",
                                     "Item",  "Jig",   "King",    "Love",  "Mike",  "Nan",    "Oboe",   "Peter",
                                     "Queen", "Roger", "Sugar",   "Tare",  "Uncle", "Victor", "William", "X-ray"};
constexpr const char* kIroha[kCount] = {"I",  "Ro", "Ha", "Ni", "Ho", "He", "To", "Chi", "Ri", "Nu", "Ru", "Wo",
                                        "Wa", "Ka", "Yo", "Ta", "Re", "So", "Tsu", "Ne", "Na", "Ra", "Mu", "U"};
constexpr const char* kKana[kCount] = {"イ", "ロ", "ハ", "ニ", "ホ", "ヘ", "ト", "チ", "リ", "ヌ", "ル", "ヲ",
                                       "ワ", "カ", "ヨ", "タ", "レ", "ソ", "ツ", "ネ", "ナ", "ラ", "ム", "ウ"};

uint32_t Load32(const uint8_t* base, uint32_t a) {
  const uint8_t* p = base + a;
  return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}
bool Plausible(uint32_t a) { return a >= 0x00100000u && a < 0xFFF00000u && !(a & 3); }
bool Readable(uint32_t address, uint32_t size) {
  if (!Plausible(address) || address + size < address) return false;
  auto* state = rex::system::kernel_state();
  rex::memory::Memory* memory = state ? state->memory() : nullptr;
  return memory && bf1943::GuestCommittedReadable(memory, address, size);
}

// A name without its clan tag ("[TAG]Name" is "Name"), as names are compared here.
std::string Plain(const std::string& name) {
  if (name.size() > 2 && name[0] == '[') {
    const size_t close = name.find(']');
    if (close != std::string::npos && close + 1 < name.size()) return name.substr(close + 1);
  }
  return name;
}

// ---- the server

constexpr uint32_t kGameContext = 0x82AF56F0;  // sub_82349D78's object

struct Player {
  uint32_t p = 0;
  std::string name;  // plain
  int team = 0, squad = kNone;
  bool leader = false, bot = false;
};

struct Pending {
  bool invite = false;  // else an ask
  std::string from, to;  // plain names: the asker and the leader, or the leader and the invited
  int team = 0, squad = 0;
  double until = 0;
};

struct Req {
  std::string name, target;
  uint8_t op = 0;
  int squad = 0;
};

struct Server {
  std::mutex mutex;  // the requests, the notes and the state (the host's thread and the server's)
  std::deque<Req> requests;
  std::vector<Note> notes;
  uint32_t masks[2] = {};
  std::vector<std::tuple<int, int, std::string>> leaders;
  uint32_t version = 1;
  // The server's thread only:
  std::map<std::pair<int, int>, std::vector<std::string>> order;  // (team, squad) -> its members by arrival
  std::vector<Pending> pending;
  struct Removed {
    int team = 0, squad = 0;
    double until = 0;
  };
  std::map<std::string, Removed> removed;
  double tick_at = 0, inbox_at = 0, state_written_at = 0;
  uint32_t state_written = 0;
  int seq = 0;
  bool events_started = false;
  // Squads whose player leader handed the lead to a bot (S9): (team, squad) -> that bot, while it leads there.
  std::map<std::pair<int, int>, std::string> chosen;
  // Each player's last requests (the host's thread, under the mutex): at most kRequestsPer in kRequestsOver seconds,
  // as chat's 5 in 5 s, so no one player can flood the server's tick, the events file or the other players.
  std::map<std::string, std::deque<double>> request_times;
  bool inbox_cleared = false;  // the inbox emptied once at the server's start (requests from before are not applied)
} s;
constexpr size_t kRequestsPer = 5;
constexpr double kRequestsOver = 5.0;
constexpr size_t kInboxFilesPerRead = 64;  // the rest wait for the next read
constexpr size_t kInboxFilesMax = 1024;    // past this the oldest are deleted unread (a host writing with no server)
constexpr std::uintmax_t kEventsFileMax = 1u << 20;  // squads.txt begins again past 1 MB (gmhost.py reads it anew)

std::vector<Player> Players(const uint8_t* base) {
  std::vector<Player> out;
  if (!(Load32(base, 0x82AF574C) & 1)) return out;  // the game context not made yet
  const uint32_t manager = Load32(base, kGameContext + 40);
  if (!Readable(manager, 128)) return out;
  const uint32_t begin = Load32(base, manager + 84), end = Load32(base, manager + 88);
  if (begin >= end || end - begin > uint32_t(kPlayerListLimit) * 4 || !Readable(begin, end - begin)) return out;
  for (uint32_t at = begin; at < end; at += 4) {
    const uint32_t p = Load32(base, at);
    if (!Readable(p, 0x140)) continue;
    Player pl;
    pl.p = p;
    const uint32_t nb = Load32(base, p + 0x18), ne = Load32(base, p + 0x1C);
    if (ne > nb && ne - nb <= 64 && Readable(nb, ne - nb))
      pl.name = Plain(std::string(reinterpret_cast<const char*>(base + nb), ne - nb));
    pl.team = int(Load32(base, p + 48));
    const uint32_t sq = Load32(base, p + 52);
    pl.squad = sq < uint32_t(kCount) ? int(sq) : kNone;
    pl.leader = pl.squad != kNone && (base[p + 132] & 0x80);
    pl.bot = IsBotPlayer(p);
    out.push_back(pl);
  }
  return out;
}

Player* Find(std::vector<Player>& players, const std::string& name) {
  const std::string plain = Plain(name);
  for (Player& p : players)
    if (!plain.empty() && p.name == plain) return &p;
  return nullptr;
}
int Count(const std::vector<Player>& players, int team, int squad) {
  int n = 0;
  for (const Player& p : players) n += p.team == team && p.squad == squad;
  return n;
}
Player* Leader(std::vector<Player>& players, int team, int squad) {
  for (Player& p : players)
    if (p.team == team && p.squad == squad && p.leader) return &p;
  return nullptr;
}
bool IsPrivate(int team, int squad) {  // (the server's thread; the masks are written there)
  return (team == 1 || team == 2) && squad >= 0 && squad < kCount && (s.masks[team - 1] >> squad & 1);
}
void SetPrivate(int team, int squad, bool on) {
  if ((team != 1 && team != 2) || squad < 0 || squad >= kCount || IsPrivate(team, squad) == on) return;
  std::lock_guard lock(s.mutex);
  s.masks[team - 1] = on ? s.masks[team - 1] | (1u << squad) : s.masks[team - 1] & ~(1u << squad);
  ++s.version;
}

void WriteEvent(const std::string& json_body) {
  const std::string path = REXCVAR_GET(bf_squad_events);
  if (path.empty()) return;
  // Begun again past kEventsFileMax: gmhost.py takes a smaller file for a new one and reads it from the start; the
  // state is written again within 10 s, so at most a note is lost at that moment.
  static std::uintmax_t size = 0;  // of the file, which nobody else writes
  const bool restart = !s.events_started || size > kEventsFileMax;
  s.events_started = true;
  const std::string line = "{\"seq\": " + std::to_string(++s.seq) + ", " + json_body + "}\n";
  size = (restart ? 0 : size) + line.size();
  bf::reborn::tick_files::append_text(std::filesystem::u8path(path), line, restart);
}
std::string JsonText(const std::string& t) {
  std::string out = "\"";
  for (char c : t) {
    if (c == '"' || c == '\\') out += '\\', out += c;
    else if (uint8_t(c) < 0x20) out += ' ';
    else out += c;
  }
  return out + "\"";
}

// One player told something (a bot is told nothing).
void Tell(const Player& to, uint8_t kind, int squad, const std::string& name) {
  if (to.bot) return;
  REXLOG_INFO("BF squads: {} told {} (squad {}, {})", to.name, int(kind), squad, name);
  if (!REXCVAR_GET(bf_squad_events).empty()) {
    WriteEvent("\"kind\": \"note\", \"to\": " + JsonText(to.name) + ", \"note\": " + std::to_string(kind) +
               ", \"squad\": " + std::to_string(squad) + ", \"name\": " + JsonText(name));
    return;
  }
  std::lock_guard lock(s.mutex);
  if (s.notes.size() < 64) s.notes.push_back({to.name, kind, squad, name});
}

void SetLeader(PPCContext& ctx, uint8_t* base, Player& p, bool on) {
  if (p.leader == on) return;
  PPCContext call = ctx;
  call.r3.u64 = p.p, call.r4.u64 = on ? 1 : 0, call.r5.u64 = (base[p.p + 132] >> 4) & 1;
  sub_82375280(call, base);
  p.leader = on;
}
// A player into a squad (kNone: out of it), as the game's own calls do it; the lead it had is given up first.
void Put(PPCContext& ctx, uint8_t* base, Player& p, int squad) {
  if (p.squad == squad) return;
  if (p.leader) SetLeader(ctx, base, p, false);
  PPCContext call = ctx;
  call.r3.u64 = p.p, call.r4.u64 = uint32_t(squad);
  sub_8237B320(call, base);
  REXLOG_INFO("BF squads: {} from squad {} to {} ({})", p.name, p.squad, squad, p.team == 1 ? "the US" : "Japan");
  p.squad = squad;
  p.leader = squad != kNone && (base[p.p + 132] & 0x80);
}

// The squads kept in order: arrivals noted, a squad with no leader given its longest member (a player before a bot),
// an empty squad made public, bots out of a private squad (S6), a private squad a bot leads made public.
void Keep(PPCContext& ctx, uint8_t* base, std::vector<Player>& players) {
  std::map<std::pair<int, int>, std::vector<Player*>> now;
  for (Player& p : players)
    if ((p.team == 1 || p.team == 2) && p.squad != kNone) now[{p.team, p.squad}].push_back(&p);
  for (auto it = s.order.begin(); it != s.order.end();) {
    auto& names = it->second;
    static const std::vector<Player*> kNobody;
    const auto found = now.find(it->first);
    const auto& members = found == now.end() ? kNobody : found->second;
    names.erase(std::remove_if(names.begin(), names.end(),
                               [&](const std::string& n) {
                                 return std::none_of(members.begin(), members.end(),
                                                     [&](const Player* p) { return p->name == n; });
                               }),
                names.end());
    it = names.empty() ? s.order.erase(it) : std::next(it);
  }
  for (int team = 1; team <= 2; ++team)
    for (int sq = 0; sq < kCount; ++sq)
      if (IsPrivate(team, sq) && !now.count({team, sq})) SetPrivate(team, sq, false);
  std::vector<std::tuple<int, int, std::string>> leaders;
  for (auto& [key, members] : now) {
    auto& names = s.order[key];
    for (const Player* p : members)
      if (std::find(names.begin(), names.end(), p->name) == names.end()) names.push_back(p->name);
    Player* leader = nullptr;
    int leaders_here = 0;
    for (Player* p : members)
      if (p->leader) leader = leader ? leader : p, ++leaders_here;
    if (leaders_here > 1)  // one leader: the first one kept
      for (Player* p : members)
        if (p->leader && p != leader) SetLeader(ctx, base, *p, false);
    if (!leader) {
      for (int pass = 0; pass < 2 && !leader; ++pass)
        for (const std::string& n : names) {
          Player* p = Find(players, n);
          if (p && p->team == key.first && p->squad == key.second && (pass == 1 || !p->bot)) {
            leader = p;
            break;
          }
        }
      if (leader) {
        SetLeader(ctx, base, *leader, true);
        REXLOG_INFO("BF squads: {} leads squad {} now", leader->name, key.second);
        Tell(*leader, kLeadNow, key.second, "");
      }
    }
    if (IsPrivate(key.first, key.second)) {
      if (leader && leader->bot) {
        SetPrivate(key.first, key.second, false);
      } else {
        for (Player* p : members)
          if (p->bot && p != leader) Put(ctx, base, *p, kNone);
      }
    }
    if (leader) leaders.emplace_back(key.first, key.second, leader->name);
  }
  // A lead handed to a bot (S9) holds while that bot leads that squad.
  for (auto it = s.chosen.begin(); it != s.chosen.end();) {
    const auto found = now.find(it->first);
    const bool holds = found != now.end() && std::any_of(found->second.begin(), found->second.end(), [&](const Player* p) {
                         return p->leader && p->name == it->second;
                       });
    it = holds ? std::next(it) : s.chosen.erase(it);
  }
  std::lock_guard lock(s.mutex);
  if (leaders != s.leaders) s.leaders = std::move(leaders), ++s.version;
}

#if defined(BF_DEV_TOOLS)
// Tests (dev builds): a second player stood in for by bots. In a request's name, target or squad: ?human the first
// player who is not a bot; ?mate a bot in the human's squad; ?lead the leader of the human's squad; ?bot a bot of the
// human's side out of the human's squad (for an invitation: one that leads a squad); squad -1 the human's squad.
std::string DevName(std::vector<Player>& players, const std::string& name, uint8_t op) {
  if (name.empty() || name[0] != '?') return name;
  const Player* human = nullptr;
  for (const Player& p : players)
    if (!p.bot && (p.team == 1 || p.team == 2)) {
      human = &p;
      break;
    }
  if (!human) return name;
  for (const Player& p : players) {
    if (p.team != human->team) continue;
    const bool mate = p.squad != kNone && p.squad == human->squad;
    if (name == "?human" && &p == human) return p.name;
    if (name == "?mate" && p.bot && mate) return p.name;
    if (name == "?lead" && mate && p.leader) return p.name;
    if (name == "?bot" && p.bot && !mate && (op != kInvite || (p.leader && Count(players, p.team, p.squad) < kSize)))
      return p.name;
    // ?human2 (9 Dec 2026, asks and invitations between two human players): the next player of the human's side who
    // is not a bot (a second game joined to the same server).
    if (name == "?human2" && !p.bot && &p != human) return p.name;
  }
  return name;
}
#endif

void Apply(PPCContext& ctx, uint8_t* base, std::vector<Player>& players, const Req& asked_for) {
  Req r = asked_for;
#if defined(BF_DEV_TOOLS)
  r.name = DevName(players, r.name, r.op), r.target = DevName(players, r.target, r.op);
  if (r.squad == -1)
    if (Player* h = Find(players, DevName(players, "?human", 0)); h && h->squad != kNone) r.squad = h->squad;
#endif
  Player* me = Find(players, r.name);
  if (!me || (me->team != 1 && me->team != 2)) {
    REXLOG_INFO("BF squads: a request from {} (op {}) dropped: not a player of a side here", r.name, int(r.op));
    return;
  }
  const double now = NowS();
  const int team = me->team;
  const int asked = std::clamp(r.squad, 0, kCount - 1);
  REXLOG_INFO("BF squads: {} asks op {} (squad {}, {})", me->name, int(r.op), r.squad, r.target);
  auto blocked = [&](const Player& p, int sq) {
    auto it = s.removed.find(p.name);
    return it != s.removed.end() && it->second.team == p.team && it->second.squad == sq && it->second.until > now;
  };
  auto join = [&](Player& p, int sq, bool by_answer) {
    if (p.squad == sq) return;
    if (!by_answer && blocked(p, sq)) return Tell(p, kRefusedRemoved, sq, "");
    if (Count(players, p.team, sq) >= kSize) return Tell(p, kRefusedFull, sq, "");
    if (!by_answer && IsPrivate(p.team, sq) && Count(players, p.team, sq) > 0) return Tell(p, kRefusedPrivate, sq, "");
    s.removed.erase(p.name);
    const bool empty = Count(players, p.team, sq) == 0;
    Put(ctx, base, p, sq);
    if (empty && !p.leader) SetLeader(ctx, base, p, true);  // (the game's own first-in rule, made sure of)
    s.pending.erase(std::remove_if(s.pending.begin(), s.pending.end(),
                                   [&](const Pending& q) { return !q.invite && q.from == p.name; }),
                    s.pending.end());
  };
  switch (r.op) {
    case kJoin:
      join(*me, asked, false);
      break;
    case kStart:
      for (int sq = 0; sq < kCount; ++sq)
        if (Count(players, team, sq) == 0) {
          SetPrivate(team, sq, false);
          join(*me, sq, true);
          break;
        }
      break;
    case kLeave:
      Put(ctx, base, *me, kNone);
      break;
    case kPrivate:
      if (me->leader) {
        SetPrivate(team, me->squad, r.squad != 0);
        REXLOG_INFO("BF squads: squad {} of {} made {}", me->squad, team, r.squad ? "private" : "public");
      }
      break;
    case kRemove:
    case kPromote: {
      Player* t = Find(players, r.target);
      if (!me->leader || !t || t == me || t->team != team || t->squad != me->squad) break;
      if (r.op == kRemove) {
        const int sq = me->squad;
        Put(ctx, base, *t, kNone);
        s.removed[t->name] = {team, sq, now + kRemovedFor};
        Tell(*t, kRemovedYou, sq, me->name);
      } else {
        SetLeader(ctx, base, *me, false);
        SetLeader(ctx, base, *t, true);
        if (t->bot) s.chosen[{team, me->squad}] = t->name;  // S9: bots.cpp leaves this lead alone
        Tell(*t, kLeadNow, me->squad, me->name);
      }
      break;
    }
    case kAsk: {
      if (!IsPrivate(team, asked)) {
        join(*me, asked, false);
        break;
      }
      Player* leader = Leader(players, team, asked);
      if (!leader || leader->bot) return Tell(*me, kRefusedPrivate, asked, "");
      if (Count(players, team, asked) >= kSize) return Tell(*me, kRefusedFull, asked, "");
      // The same ask still waiting: no second box on the leader's screen.
      if (std::any_of(s.pending.begin(), s.pending.end(), [&](const Pending& q) {
            return !q.invite && q.from == me->name && q.to == leader->name && q.squad == asked;
          }))
        break;
      s.pending.erase(std::remove_if(s.pending.begin(), s.pending.end(),
                                     [&](const Pending& q) { return q.from == me->name; }),
                      s.pending.end());
      s.pending.push_back({false, me->name, leader->name, team, asked, now + kAnswerFor});
      Tell(*leader, kAsksYou, asked, me->name);
      break;
    }
    case kInvite: {
      Player* t = Find(players, r.target);
      if (!me->leader || !t || t->bot || t->team != team || t->squad == me->squad) break;
      if (Count(players, team, me->squad) >= kSize) return Tell(*me, kRefusedFull, me->squad, "");
      // The same invitation still waiting: no second box on the player's screen.
      if (std::any_of(s.pending.begin(), s.pending.end(), [&](const Pending& q) {
            return q.invite && q.from == me->name && q.to == t->name && q.squad == me->squad;
          }))
        break;
      s.pending.erase(std::remove_if(s.pending.begin(), s.pending.end(),
                                     [&](const Pending& q) { return q.from == me->name && q.to == t->name; }),
                      s.pending.end());
      s.pending.push_back({true, me->name, t->name, team, me->squad, now + kAnswerFor});
      Tell(*t, kInvitesYou, me->squad, me->name);
      break;
    }
    case kAccept:
    case kDecline: {
      const std::string other = Plain(r.target);
      auto it = std::find_if(s.pending.begin(), s.pending.end(),
                             [&](const Pending& q) { return q.to == me->name && q.from == other; });
      if (it == s.pending.end()) break;
      const Pending q = *it;
      s.pending.erase(it);
      Player* from = Find(players, q.from);
      if (r.op == kDecline) {
        if (from) Tell(*from, q.invite ? kInviteDeclined : kAskDeclined, q.squad, me->name);
        break;
      }
      if (q.invite) {
        Player* leader = Leader(players, q.team, q.squad);
        if (me->team == q.team && leader && leader->name == q.from) join(*me, q.squad, true);
      } else if (from && from->team == q.team && me->leader && me->squad == q.squad) {
        join(*from, q.squad, true);
      }
      break;
    }
    default:
      break;
  }
}

// gmhost.py's requests: one file a batch in bf_squad_inbox, a line a request: name, op, squad, target (tabs).
void ReadInbox() {
  const std::string dir = REXCVAR_GET(bf_squad_inbox);
  if (dir.empty()) return;
  std::error_code ec;
  std::vector<std::filesystem::path> files;
  for (const auto& e : std::filesystem::directory_iterator(std::filesystem::u8path(dir), ec))
    if (e.is_regular_file(ec) && e.path().extension() == ".txt") files.push_back(e.path());
  std::sort(files.begin(), files.end());
  // At the server's start what is there is from before (another run, or a host with no server): not applied.
  // Past kInboxFilesMax the oldest go unread; each read takes at most kInboxFilesPerRead.
  const size_t drop = !s.inbox_cleared ? files.size() : files.size() > kInboxFilesMax ? files.size() - kInboxFilesMax : 0;
  s.inbox_cleared = true;
  for (size_t i = 0; i < drop; ++i) std::filesystem::remove(files[i], ec);
  files.erase(files.begin(), files.begin() + drop);
  if (files.size() > kInboxFilesPerRead) files.resize(kInboxFilesPerRead);
  for (const auto& f : files) {
    std::ifstream in(f);
    std::string line;
    while (std::getline(in, line)) {
      std::vector<std::string> parts;
      size_t at = 0;
      for (size_t tab; (tab = line.find('\t', at)) != std::string::npos; at = tab + 1) parts.push_back(line.substr(at, tab - at));
      parts.push_back(line.substr(at));
      if (parts.size() >= 3 && !parts[0].empty())
        Request(parts[0], uint8_t(std::atoi(parts[1].c_str())), std::atoi(parts[2].c_str()),
                parts.size() > 3 ? parts[3] : std::string());
    }
    in.close();
    std::filesystem::remove(f, ec);
  }
}

// ---- a player's game

struct Client {
  std::mutex mutex;
  std::vector<Asked> asks;
  uint32_t masks[2] = {};
  std::vector<std::tuple<int, int, std::string>> leaders;
  double state_at = -100;
  View view;
  std::vector<Prompt> prompts;  // seconds_left holds the time it runs out (NowS)
  std::string notice;
  double notice_at = -100;
} c;

}  // namespace

// Ours: the match is on the Isle of Arran, where the British stand for the US and the Germans for Japan.
bool ArranSides() { return bf::reborn::arran::is_folder(bf1943::LastLevelFolder()); }

std::string Name(int team, int squad, bool kana) {
  if (squad < 0 || squad >= kCount) return {};
  if (team == 2 && ArranSides()) return bf::reborn::sides::kGermanSquads[squad];  // ours
  if (team == 2) return kana ? kKana[squad] : kIroha[squad];
  return kUs[squad];
}

// ---- the server

void Request(const std::string& name, uint8_t op, int squad, const std::string& target) {
  if (!REXCVAR_GET(bf_squads) || op < kJoin || op > kDecline) return;
  const double now = NowS();
  std::lock_guard lock(s.mutex);
  const std::string who = name.substr(0, 64);
  std::deque<double>& times = s.request_times[who];
  while (!times.empty() && now - times.front() > kRequestsOver) times.pop_front();
  if (times.size() >= kRequestsPer) return;  // more than 5 in 5 s from this player: dropped
  times.push_back(now);
  if (s.request_times.size() > 256)  // players gone: forget those with nothing in the last 5 s
    for (auto it = s.request_times.begin(); it != s.request_times.end();)
      it = (it->second.empty() || now - it->second.back() > kRequestsOver) ? s.request_times.erase(it) : std::next(it);
  if (s.requests.size() < 128) s.requests.push_back({who, target.substr(0, 64), op, squad});
}

// Ours: Rush put everybody on the other side while no level is up (rush_sides.inc). Each squad comes along whole and private ones stay
// private: a bot that sits in a number which people bring makes room.
void SidesSwapped(PPCContext& ctx, uint8_t* base) {
  std::vector<Player> players = Players(base);
  for (Player& bot : players)
    if (bot.bot && bot.squad != kNone &&
        std::any_of(players.begin(), players.end(), [&](const Player& p) { return !p.bot && p.squad == bot.squad && (p.team == bot.team || p.team == 3 - bot.team); }))
      Put(ctx, base, bot, kNone);
  const auto swap_keys = [](auto& map) {
    std::remove_reference_t<decltype(map)> other;
    for (auto& [key, value] : map) other[{3 - key.first, key.second}] = std::move(value);
    map = std::move(other);
  };
  swap_keys(s.order), swap_keys(s.chosen);
  for (Pending& p : s.pending) p.team = 3 - p.team;
  for (auto& [name, removed] : s.removed) removed.team = 3 - removed.team;
  std::lock_guard lock(s.mutex);
  std::swap(s.masks[0], s.masks[1]);
  ++s.version;
  REXLOG_INFO("BF squads: the sides changed, the squads with them");
}

void ServerTick(PPCContext& ctx, uint8_t* base) {
  if (!REXCVAR_GET(server) || !REXCVAR_GET(bf_squads)) return;
  const double now = NowS();
  if (!REXCVAR_GET(bf_squad_inbox).empty()) bf::reborn::tick_files::repeat(ReadInbox, std::chrono::milliseconds(250));
  std::deque<Req> requests;
  {
    std::lock_guard lock(s.mutex);
    requests.swap(s.requests);
  }
#if defined(BF_DEV_TOOLS)
  // BF_DEV_SQUAD_AS=<s after the first tick>:<name>:<op>:<squad>[:<target>][;...] (tests): requests made for another
  // player (DevName's ?human, ?mate, ?lead, ?bot), as that player's game would send them. The clock starts when the
  // first player who is not a bot is on a side.
  if (std::getenv("BF_DEV_SQUAD_AS")) {
    static double first = -1;
    if (first < 0)
      for (const Player& p : Players(base))
        if (!p.bot && (p.team == 1 || p.team == 2)) first = now;
    static std::vector<std::tuple<double, std::string, int, int, std::string>> script = [] {
      std::vector<std::tuple<double, std::string, int, int, std::string>> out;
      const char* v = std::getenv("BF_DEV_SQUAD_AS");
      std::string list = v ? v : "";
      for (size_t at = 0; at < list.size();) {
        size_t end = list.find(';', at);
        if (end == std::string::npos) end = list.size();
        std::vector<std::string> f;
        const std::string item = list.substr(at, end - at);
        for (size_t a = 0, colon; a <= item.size(); a = colon + 1) {
          colon = item.find(':', a);
          if (colon == std::string::npos) colon = item.size();
          f.push_back(item.substr(a, colon - a));
        }
        if (f.size() >= 4)
          out.emplace_back(std::atof(f[0].c_str()), f[1], std::atoi(f[2].c_str()), std::atoi(f[3].c_str()),
                           f.size() > 4 ? f[4] : std::string());
        at = end + 1;
      }
      return out;
    }();
    while (first >= 0 && !script.empty() && now - first >= std::get<0>(script.front())) {
      const auto& [t, name, op, squad, target] = script.front();
      REXLOG_INFO("BF dev squad as {}: op {} squad {} {}", name, op, squad, target);
      requests.push_back({name, target, uint8_t(op), squad});
      script.erase(script.begin());
    }
  }
#endif
  if (requests.empty() && now - s.tick_at < 1.0) return;
  s.tick_at = now;
  std::vector<Player> players = Players(base);
  if (players.empty()) return;
  for (const auto& r : requests) Apply(ctx, base, players, r);
  // Asks and invitations that ran out: the one who asked or invited is told.
  for (auto it = s.pending.begin(); it != s.pending.end();) {
    if (it->until > now) {
      ++it;
      continue;
    }
    if (Player* from = Find(players, it->from)) Tell(*from, kRanOut, it->squad, it->to);
    it = s.pending.erase(it);
  }
  for (auto it = s.removed.begin(); it != s.removed.end();) it = it->second.until < now ? s.removed.erase(it) : std::next(it);
  Keep(ctx, base, players);
  // gmhost.py's copy of the state: on a change, and every 10 s.
  if (!REXCVAR_GET(bf_squad_events).empty()) {
    uint32_t version, masks[2];
    std::vector<std::tuple<int, int, std::string>> leaders;
    {
      std::lock_guard lock(s.mutex);
      version = s.version, masks[0] = s.masks[0], masks[1] = s.masks[1], leaders = s.leaders;
    }
    if (version != s.state_written || now - s.state_written_at > 10) {
      s.state_written = version, s.state_written_at = now;
      std::string list;
      for (const auto& [team, sq, name] : leaders)
        list += (list.empty() ? "" : ", ") + std::string("[") + std::to_string(team) + ", " + std::to_string(sq) + ", " +
                JsonText(name) + "]";
      WriteEvent("\"kind\": \"state\", \"us\": " + std::to_string(masks[0]) + ", \"japan\": " +
                 std::to_string(masks[1]) + ", \"leaders\": [" + list + "]");
    }
  }
}

std::vector<Note> TakeNotes() {
  std::lock_guard lock(s.mutex);
  std::vector<Note> out;
  out.swap(s.notes);
  return out;
}

ServerState State() {
  std::lock_guard lock(s.mutex);
  ServerState out;
  out.version = s.version;
  out.masks[0] = s.masks[0], out.masks[1] = s.masks[1];
  out.leaders = s.leaders;
  return out;
}

bool ServerPrivate(int team, int squad) {
  std::lock_guard lock(s.mutex);
  return IsPrivate(team, squad);
}
bool ServerChosenLeader(int team, int squad) { return s.chosen.count({team, squad}) != 0; }  // (the server's thread)

// ---- a player's game

void NoteState(uint32_t us, uint32_t japan, std::vector<std::tuple<int, int, std::string>> leaders) {
  std::lock_guard lock(c.mutex);
  if (us != c.masks[0] || japan != c.masks[1] || leaders != c.leaders || NowS() - c.state_at > 6) {
    std::string list;
    for (const auto& [team, sq, name] : leaders) list += fmt::format(" {}:{}={}", team, sq, name);
    REXLOG_INFO("BF squads: the host's squads: private {:06X} {:06X}, leaders{}", us, japan, list);
  }
  c.masks[0] = us, c.masks[1] = japan;
  c.leaders = std::move(leaders);
  c.state_at = NowS();
}

void NoteFromHost(uint8_t kind, int squad, const std::string& name) {
  const double now = NowS();
  std::lock_guard lock(c.mutex);
  const int team = c.view.team;
  const bool kana = lang::Current() == lang::Lang::kJapanese;
  const std::string sq = Name(team, squad, kana);
  REXLOG_INFO("BF squads: the host says {} (squad {}, {})", int(kind), squad, name);
  if (kind == kAsksYou || kind == kInvitesYou) {
    c.prompts.erase(std::remove_if(c.prompts.begin(), c.prompts.end(),
                                   [&](const Prompt& p) { return p.name == name && p.kind == kind; }),
                    c.prompts.end());
    if (c.prompts.size() < 8) c.prompts.push_back({kind, squad, name, now + kAnswerFor});
    return;
  }
  std::string text;
  switch (kind) {
    case kAskDeclined: text = TRF("{} declined your request to join.", name); break;
    case kInviteDeclined: text = TRF("{} declined your invitation.", name); break;
    case kRemovedYou: text = TRF("{} removed you from {} squad.", name, sq); break;
    case kLeadNow: text = TRF("You lead {} squad now.", sq); break;
    case kRefusedFull: text = TRF("{} squad is full.", sq); break;
    case kRefusedPrivate: text = TRF("{} squad is private: ask its leader to join.", sq); break;
    case kRanOut: text = TRF("No answer from {}.", name); break;
    case kRefusedRemoved: text = TRF("You were removed from {} squad: wait to rejoin, or ask its leader.", sq); break;
    default: return;
  }
  c.notice = text, c.notice_at = now;
}

void Ask(uint8_t op, int squad, const std::string& target) {
  std::lock_guard lock(c.mutex);
  if (c.asks.size() < 8) c.asks.push_back({op, squad, target});
  REXLOG_INFO("BF squads: asking the host op {} (squad {}, {})", int(op), squad, target);
}

std::vector<Asked> TakeAsks() {
  std::lock_guard lock(c.mutex);
  std::vector<Asked> out;
  out.swap(c.asks);
  return out;
}

bool Managed() {
  std::lock_guard lock(c.mutex);
  return NowS() - c.state_at < 6;
}

void ReadPlayers(const uint8_t* base) {
  if (REXCVAR_GET(server)) return;
  const uint32_t manager = Load32(base, 0x82AF3AE4);
  if (!Plausible(manager)) return;
  const uint32_t local = Load32(base, manager + 0xB8);
  const uint32_t begin = Load32(base, manager + 0x98), end = Load32(base, manager + 0x9C);
  if (begin >= end || end - begin > uint32_t(kPlayerListLimit) * 4 || !Readable(begin, end - begin)) return;
  auto is_player = [&](uint32_t p) {
    return Readable(p, 0x90) && Load32(base, p) == 0x8200C960u && Load32(base, p + 4) == 0x8200C94Cu;
  };
  if (!is_player(local)) return;
#if defined(BF_DEV_TOOLS)
  // BF_DEV_EXTERN_LOG=1 (study): the APT runtime's extern getter (AptCallbacks+64), once.
  if (static bool told = false; !told && std::getenv("BF_DEV_EXTERN_LOG")) {
    told = true;
    REXLOG_INFO("BF dev: the extern getter {:08X}, the FSCommand callback {:08X}", Load32(base, 0x82D13C88),
                Load32(base, 0x82D13C78));
  }
#endif
  View v;
  v.team = int(Load32(base, local + 0x30));
  if (v.team != 1 && v.team != 2) v.team = 0;
  std::map<int, Squad> squads;
  for (uint32_t at = begin; at < end; at += 4) {
    const uint32_t p = Load32(base, at);
    if (!is_player(p) || int(Load32(base, p + 0x30)) != v.team || !v.team) continue;
    const uint32_t nb = Load32(base, p + 8), ne = Load32(base, p + 12);
    if (ne <= nb || ne - nb > 48 || !Readable(nb, ne - nb)) continue;
    Member m;
    m.name = std::string(reinterpret_cast<const char*>(base + nb), ne - nb);
    m.me = p == local;
    const uint32_t sq = Load32(base, p + 0x34);
    if (sq >= uint32_t(kCount)) {
      if (!m.me) v.unsquadded.push_back(m.name);
      continue;
    }
    m.leader = base[p + 132] & 0x80;
    Squad& q = squads[int(sq)];
    q.number = int(sq);
    if (m.me) v.squad = int(sq), v.leader = m.leader;
    q.members.push_back(m);
  }
  for (int sq = 0; sq < kCount && v.team; ++sq)
    if (!squads.count(sq)) {
      v.first_free = sq;
      break;
    }
  std::lock_guard lock(c.mutex);
  // The host's word on the leaders and the private squads, when it gives it (its SQUADS).
  const bool managed = NowS() - c.state_at < 6;
  for (auto& [n, q] : squads) {
    if (managed && v.team) {
      q.is_private = c.masks[v.team - 1] >> n & 1;
      for (const auto& [team, sq, leader] : c.leaders)
        if (team == v.team && sq == n)
          for (Member& m : q.members) m.leader = Plain(m.name) == Plain(leader);
    }
    for (const Member& m : q.members)
      if (m.me) v.leader = m.leader;
    v.squads.push_back(std::move(q));
  }
  c.view = std::move(v);
}

View Current() {
  std::lock_guard lock(c.mutex);
  return c.view;
}

bool CurrentPrompt(Prompt* out) {
  const double now = NowS();
  std::lock_guard lock(c.mutex);
  c.prompts.erase(std::remove_if(c.prompts.begin(), c.prompts.end(), [&](const Prompt& p) { return p.seconds_left < now; }),
                  c.prompts.end());
  if (c.prompts.empty()) return false;
  if (out) *out = c.prompts.front(), out->seconds_left = c.prompts.front().seconds_left - now;
  return true;
}

void Answer(bool accept) {
  Prompt p;
  {
    std::lock_guard lock(c.mutex);
    if (c.prompts.empty()) return;
    p = c.prompts.front();
    c.prompts.erase(c.prompts.begin());
  }
  Ask(accept ? kAccept : kDecline, p.squad, p.name);
}

bool LastNotice(std::string* text) {
  std::lock_guard lock(c.mutex);
  if (NowS() - c.notice_at > 8) return false;
  if (text) *text = c.notice;
  return true;
}

}  // namespace bf1943::squads

// The game's HUD line "LOOKING FOR AN OPEN SQUAD" (S8): the HUD shows it while extern.lookingForSquad is true, which
// the game works out each time (sub_8244F7C0, the getter sub_8247A6A0's 274, read 6 Dec 2026): no one else of the
// player's side in the player's squad. That was the game's own search putting a player alone into an empty squad and
// waiting for others. Here a squad of one is the player's choice (Start a new squad), so while the host manages squads
// and the player is in a squad the line is off; with no squad it was already off (the game counts no one then).
REX_EXTERN(__imp__sub_8244F7C0);
REX_HOOK_RAW(sub_8244F7C0) {
  __imp__sub_8244F7C0(ctx, base);
  if (ctx.r3.u32 & 0xFF && !REXCVAR_GET(server) && bf1943::squads::Managed() && bf1943::squads::Current().squad >= 0)
    ctx.r3.u64 = 0;
}
