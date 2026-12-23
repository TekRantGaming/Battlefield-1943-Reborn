#include "career_book.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>

#include "lang.h"
#include "launcher_kit.h"

namespace bf1943::career {
namespace {

// gamedata pointsystemparams RankLevelData, PointsNeeded of ranks 1 to 50.
constexpr int kPoints[kTopRank] = {50,    125,   250,   450,   700,   1000,  1350,  1600,  2000,   2500,   3000,   3500,  4000,
                                   4500,  5000,  5800,  6500,  7300,  8500,  9500,  10500, 11500,  12500,  13500,  14500, 15500,
                                   16500, 17500, 18500, 20000, 22000, 24000, 26000, 28000, 30000,  35000,  40000,  45000, 50000,
                                   55000, 60000, 65000, 70000, 75000, 80000, 90000, 100000, 120000, 140000, 160000};

// gamedata mp_awards, in the order of its lists; the needs from its progress goals.
constexpr Award kAwards[] = {
    {"p5", "AWARD_POST_THEBEST", "postcards/the best", 0, {}},
    {"p22", "AWARD_POST_BOMBRUN", "postcards/bomb run", 0, {}},
    {"op88", "AWARD_POST_PARACHUTIST", "postcards/parachutist", 0, {{"c_op88_parachute__si_g", 20}}},
    {"op3", "AWARD_POST_DEFENDER", "postcards/defender", 0, {{"c_op3___dk_g", 20}}},
    {"op5", "AWARD_POST_MELEEMAN", "postcards/melee man", 0, {{"c_op5_melee__kw_g", 20}}},
    {"op1", "AWARD_POST_ATTACKER", "postcards/attacker", 0, {{"c_op1___ccp_g", 30}}},
    {"op12", "AWARD_POST_VETERAN", "postcards/veteran", 0, {{"c_op12___ccp_g", 50}}},
    {"op6", "AWARD_POST_MILKRUN", "postcards/milkrun", 0, {{"c_op6_planes__si_g", 1200}}},
    {"op4", "AWARD_POST_MASTERDOMAIN", "postcards/master of your domain", 0,
     {{"c_op4__ass_kw_g", 17}, {"c_op4__spe_kw_g", 17}, {"c_op4__sup_kw_g", 17}}},
    {"p2", "AWARD_POST_INFANTRY", "postcards/infantryman", 0, {{"c_p2_smg__kw_g", 50}}},
    {"p3", "AWARD_POST_RIFLEMAN", "postcards/rifleman", 0, {{"c_p3_rifles__kw_g", 50}}},
    {"p4", "AWARD_POST_SNIPER", "postcards/sniper", 0, {{"c_p4_Sniperrifle__kw_g", 50}}},
    {"p1", "AWARD_POST_DEMOLISHER", "postcards/demolisher", 0, {{"c_p1_ex__kw_g", 50}}},
    {"p12", "AWARD_POST_WHEELMAN", "postcards/wheelman", 0, {{"c_p12__all_ki_g", 50}}},
    {"p11", "AWARD_POST_FIGHTERACE", "postcards/fighter ace", 0, {{"c_p11__planes_ki_g", 50}}},
    {"op7", "AWARD_POST_MOTORMAN", "postcards/motorman", 0,
     {{"c_op7__air_ki_g", 25}, {"c_op7__jeep_ki_g", 25}, {"c_op7__tank_ki_g", 25}}},
    {"pq4", "AWARD_POST_SQUADASSIST", "postcards/squadassister", 0, {{"c_pq4___sqs_g", 100}}},
    {"pq2", "AWARD_POST_SQUADAVENGER", "postcards/squadavenger", 0, {{"c_pq2___sqa_g", 100}}},
    {"op2", "AWARD_POST_BESTSQUAD", "postcards/bestsquad", 0,
     {{"c_op2_gcanal__bc_g", 3}, {"c_op2_iwo__bc_g", 3}, {"c_op2_wake__bc_g", 3}}},
    {"op9", "AWARD_POST_PACIFICCAMPAIGN", "postcards/the pacific campaign", 0,
     {{"c_op9_win_gcanal_out_g", 2}, {"c_op9_win_iwo_out_g", 2}, {"c_op9_win_wake_out_g", 2}}},
    {"op10", "AWARD_POST_TOUROFDUTY1", "postcards/tour of duty i", 0, {{"c_op10___out_g", 50}}},
    {"op11", "AWARD_POST_TOUROFDUTY2", "postcards/tour of duty ii", 0, {{"c_op11___out_g", 130}}},
    {"p7", "AWARD_POST_TRULYELITE", "postcards/truly elite", 0, {{"c_p7___ko_g", 10000}}},
    {"p10", "AWARD_POST_LIFER", "postcards/lifer", 0, {{"c_p10___ru_g", 50}}},
    {"s5", "AWARD_STAMP_RIFLE", "stamps/rifleefficiency", 20, {}},
    {"s7", "AWARD_STAMP_SMG", "stamps/smgefficiency", 20, {}},
    {"s8", "AWARD_STAMP_SNIPER", "stamps/sniperefficiency", 20, {}},
    {"s4", "AWARD_STAMP_PISTOL", "stamps/pistolefficiency", 25, {}},
    {"s3", "AWARD_STAMP_KNIFE", "stamps/knifeefficiency", 20, {}},
    {"s2", "AWARD_STAMP_EXPLOSIVES", "stamps/explosivesefficiency", 20, {}},
    {"s6", "AWARD_STAMP_RIFLEGRENADE", "stamps/riflegrenadeefficiency", 25, {}},
    {"s1", "AWARD_STAMP_ANTITANK", "stamps/atefficiency", 20, {}},
    {"s20", "AWARD_STAMP_CAR", "stamps/jeepefficiency", 20, {}},
    {"s23", "AWARD_STAMP_TANK", "stamps/tankefficiency", 20, {}},
    {"s22", "AWARD_STAMP_PLANE", "stamps/planeefficiency", 20, {}},
    {"s18", "AWARD_STAMP_BOAT", "stamps/boatefficiency", 20, {}},
    {"s21", "AWARD_STAMP_MG", "stamps/hmgefficiency", 20, {}},
    {"s17", "AWARD_STAMP_AIRDEFENSE", "stamps/airdefenseefficiency", 20, {}},
    {"s19", "AWARD_STAMP_BOMBING", "stamps/bombingefficiency", 25, {}},
    {"s9", "AWARD_STAMP_AIRSUPERIORITY", "stamps/airsuperiority", 20, {}},
    {"s24", "AWARD_STAMP_VEHICLE", "stamps/vehicleefficiency", 30, {}},
    {"s16", "AWARD_STAMP_VEHICLEASSIST", "stamps/vehicleassistefficiency", 20, {}},
    {"s10", "AWARD_STAMP_ATTACKER", "stamps/attackerefficiency", 20, {}},
    {"s11", "AWARD_STAMP_DEFENDER", "stamps/defenderefficiency", 20, {}},
    {"s13", "AWARD_STAMP_LEATHERNECK", "stamps/leatherneck", 50, {}},
    {"sq85", "AWARD_STAMP_SQUADMEMBER", "stamps/teamplayer", 10, {}},
    {"sq1", "AWARD_STAMP_BESTSQUAD", "stamps/bestsquad", 20, {}},
    {"sq564", "AWARD_POST_SQUADWILDCARD", "stamps/squadexcellence", 50, {}}};
static_assert(std::size(kAwards) == 48);

// The other words of the game's own screens the menus use.


// The number the game keeps a key by.
uint32_t KeyNumber(const std::string& key) {
  uint32_t h = 0xFFFFFFFFu;
  for (char c : key) h = h * 33 + uint32_t(static_cast<unsigned char>(c >= 'a' && c <= 'z' ? c - 32 : c));
  return h;
}

std::vector<std::string> Keys() {
  std::vector<std::string> keys;
  for (int r = 0; r <= kTopRank; ++r) keys.push_back(std::string("RANK_NAME_") + char('0' + r / 10) + char('0' + r % 10));
  for (const Award& a : kAwards) keys.push_back(std::string(a.text) + "_NAME"), keys.push_back(std::string(a.text) + "_REQ");
  return keys;
}

void Utf8(std::string& out, uint32_t c) {
  if (c < 0x80) out += char(c);
  else if (c < 0x800) out += char(0xC0 | c >> 6), out += char(0x80 | (c & 63));
  else out += char(0xE0 | c >> 12), out += char(0x80 | (c >> 6 & 63)), out += char(0x80 | (c & 63));
}

// "PRIVATE BRONZE" as the menus write a rank: "Private Bronze" (Latin letters only; Japanese has no small ones).
std::string Title(const std::string& s) {
  std::string out;
  bool first = true;
  for (size_t i = 0; i < s.size(); ++i) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    if (c < 0x80) {
      const bool letter = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
      out += letter && !first ? char(c | 32) : char(c);
      first = !letter;
    } else if (c == 0xC3 && i + 1 < s.size()) {
      const unsigned char n = static_cast<unsigned char>(s[++i]);
      out += char(c), out += char(!first && n >= 0x80 && n <= 0x9E && n != 0x97 ? n + 0x20 : n);
      first = false;
    } else {
      out += char(c), first = false;
    }
  }
  return out;
}

// career_text.tsv of the user's cache, read once it is there (again after an update made it anew: another folder).
struct Book {
  std::mutex mutex;
  std::filesystem::path file;
  std::filesystem::file_time_type time{};
  double looked = -10;
  std::map<std::string, std::map<uint32_t, std::string>> words;  // by language code
};
Book& TheBook() {
  static Book b;
  return b;
}

}  // namespace

int RankOf(double score) { return int(std::upper_bound(std::begin(kPoints), std::end(kPoints), score) - std::begin(kPoints)); }
int PointsFor(int rank) { return rank <= 0 ? 0 : kPoints[std::min(rank, kTopRank) - 1]; }
float ToNext(double score, long long& left) {
  const int r = RankOf(score);
  left = 0;
  if (r >= kTopRank) return 1;
  const double from = PointsFor(r), to = PointsFor(r + 1);
  left = (long long)(std::ceil(to - std::max(0.0, score)));
  return float(std::clamp((score - from) / (to - from), 0.0, 1.0));
}

std::span<const Award> Awards() { return kAwards; }

std::string GameWord(const char* key) {
  Book& b = TheBook();
  std::lock_guard lock(b.mutex);
  const double now = ImGui::GetTime();
  if (b.words.empty() ? now - b.looked > 2 : now - b.looked > 30) {
    b.looked = now;
    const std::filesystem::path file = kit::MenuArtDir().empty() ? std::filesystem::path() : kit::MenuArtDir() / "career_text.tsv";
    std::error_code ec;
    const auto time = file.empty() ? std::filesystem::file_time_type{} : std::filesystem::last_write_time(file, ec);
    if (!file.empty() && !ec && (file != b.file || time != b.time)) {
      b.file = file, b.time = time;
      b.words.clear();
      std::ifstream f(file, std::ios::binary);
      for (std::string line; std::getline(f, line);) {
        const size_t one = line.find('\t'), two = one == std::string::npos ? one : line.find('\t', one + 1);
        if (two == std::string::npos) continue;
        b.words[line.substr(0, one)][uint32_t(std::strtoul(line.c_str() + one + 1, nullptr, 16))] = line.substr(two + 1);
      }
    }
  }
  const uint32_t number = KeyNumber(key);
  for (const char* code : {lang::Code(lang::Current()), "en"})
    if (const auto l = b.words.find(code); l != b.words.end())
      if (const auto w = l->second.find(number); w != l->second.end()) return w->second;
  return {};
}

std::string WordsFrom(const std::string& code, std::span<const uint8_t> normal, std::span<const uint8_t> histogram) {
  // Both little endian. normal: magic, size, count, where the pairs (key's number, text's place) and the texts start, both
  // from byte 8. histogram: 3072 characters after 12 bytes. A byte from 0x80 up is the character there; below 32 that is
  // a page, and the next byte one of its 128.
  const auto u32 = [](std::span<const uint8_t> s, size_t at) {
    uint32_t v = 0;
    if (at + 4 <= s.size()) std::memcpy(&v, s.data() + at, 4);
    return v;
  };
  const auto letter = [&](size_t i) { return 14 + i * 2 <= histogram.size() ? uint32_t(histogram[12 + i * 2] | histogram[13 + i * 2] << 8) : 0u; };
  if (normal.size() < 28 || u32(normal, 0) != 0x39000 || u32(histogram, 0) != 0x39001) return {};
  const size_t count = u32(normal, 8), pairs = 8 + size_t(u32(normal, 12)), texts = 8 + size_t(u32(normal, 16));
  std::map<uint32_t, bool> wanted;
  for (const std::string& k : Keys()) wanted[KeyNumber(k)] = true;
  std::string out;
  for (size_t i = 0; i < count && pairs + i * 8 + 8 <= normal.size(); ++i) {
    const uint32_t number = u32(normal, pairs + i * 8);
    if (!wanted.count(number)) continue;
    std::string text;
    for (size_t at = texts + u32(normal, pairs + i * 8 + 4); at < normal.size() && normal[at]; ++at) {
      uint32_t c = normal[at];
      if (c >= 0x80) c = letter(c);
      if (c < 0x20 && normal[at] >= 0x80 && at + 1 < normal.size() && normal[at + 1]) c = letter(c * 128 + (normal[++at] & 127));
      if (c < 0x20 || (c == ' ' && (text.empty() || text.back() == ' '))) c = text.empty() || text.back() == ' ' ? 0 : ' ';
      if (c) Utf8(text, c);
    }
    while (!text.empty() && text.back() == ' ') text.pop_back();
    char head[24];
    std::snprintf(head, sizeof(head), "\t%08x\t", number);
    if (!text.empty()) out += code + head + text + "\n";
  }
  return out;
}

std::string RankName(int rank) {
  rank = std::clamp(rank, 0, kTopRank);
  const std::string w = GameWord((std::string("RANK_NAME_") + char('0' + rank / 10) + char('0' + rank % 10)).c_str());
  return w.empty() ? TRF("Rank {}", rank) : Title(w);
}
std::string AwardName(const Award& a) {
  const std::string w = GameWord((std::string(a.text) + "_NAME").c_str());
  return w.empty() ? std::string(a.text + (a.Stamp() && a.code[1] != 'q' ? 12 : 11)) : w;
}
std::string AwardText(const Award& a) { return GameWord((std::string(a.text) + "_REQ").c_str()); }
std::string AwardArt(const Award& a) { return std::string("award_") + a.code; }

static double Get(const Values& v, const std::string& k) {
  const auto it = v.find(k);
  return it == v.end() ? 0 : it->second;
}
int Times(const Award& a, const Values& v) { return int(std::max(0.0, Get(v, std::string(a.code) + "_00"))); }
const Award* AwardFrom(const std::string& what) {
  for (const Award& a : kAwards)
    if (what == std::string(a.text) + "_NAME" || what == a.text || what == a.code) return &a;
  for (const Award& a : kAwards)
    if (!what.empty() && what == GameWord((std::string(a.text) + "_NAME").c_str())) return &a;
  return nullptr;
}
bool Progress(const Award& a, const Values& v, double& have, double& need) {
  have = need = 0;
  for (const Award::Need& n : a.needs)
    if (n.value) have += std::clamp(Get(v, n.value), 0.0, double(n.count)), need += n.count;
  if (std::strcmp(a.code, "p10") == 0) have = std::clamp(double(RankOf(Get(v, "score"))), 0.0, need);  // the top rank
  return need > 0;
}
long long LastTime(const Award& a, const Values& v) {  // the game's days since 1 January 2008
  const double days = Get(v, std::string(a.code) + "_01");
  return days > 0 ? 1199145600LL + (long long)(days * 86400.0) : 0;
}

}  // namespace bf1943::career
