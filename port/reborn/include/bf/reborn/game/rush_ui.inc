// Rush on the screen (docs/r2d/rush.md, "What the player sees"). A part of Reborn's ctf_ui.cpp, behind Capture the Flag's: the
// camera, the texts, the sizes and the fit of the maps are the same.
//
// The two stations' marks stand under the ticket bars and over the stations; the game's own maps show them too (rush_marks.h).
// The prompt at a station is the one that the game's HUD film has had for it all along: it was made for the charges of Bad
// Company, with a line for arming, one for disarming and a bar.
#include <bf/reborn/arran_layout.h>
#include <bf/reborn/game/sides_words.h>
#include <bf/reborn/game_letters.h>
#include <bf/reborn/rush_sound.h>

namespace bf1943 {
bool SpawnMouseActive();  // flash_mouse.cpp: the deploy screen's pointer is free
double NextLevelLoads();  // auto_join.cpp: the next level loads, for so many seconds; or -1
bool GameMenuOpen();      // game_menu.cpp
bool InMatch();           // auto_join.cpp
float BroadcastBottom();  // comms_ui.cpp: where the box of a message ends, in lines of 720; 0 when there is none
}
namespace bf::reborn::rush {
void offer_now(int station, bool disarm);         // rush_client.inc
std::string shown_name(const std::string& name);  // the same: a base's name as the deploy screen has it
namespace {
namespace ui = bf1943::ctf;
namespace kit = bf1943::kit;
namespace hud = bf1943::xmas_hud;
constexpr const char* kLetter[2] = {"A", "B"};
constexpr ImU32 kAmber = IM_COL32(255, 210, 90, 255), kPlain = IM_COL32(240, 238, 230, 255);

bool Attacks(const View& v) { return bf1943::comms::Team() == v.state.attackers; }

// The mark of a station, its middle at `c`: as in the game's icon sheet, but drawn as sharp as the screen is. One that is armed
// changes between its own colour and amber, so it is never gone, and has an amber edge on both beats.
// A station's mark in the world is solid this near to the middle of the picture, and at its weakest from there on (lines of 720).
constexpr float kLookedAt = 40, kLookedPast = 90;
// What is read on a mark or under it stays a good deal clearer than the mark while that is seen through.
int Readable(int alpha) { return int(255 * (1 - std::pow(1 - std::clamp(float(alpha) / 255, 0.0f, 1.0f), 1.8f))); }
struct Look {
  int alpha = 255;
  bool blown = false, armed = false;
};
void StationMark(ImDrawList* d, ImVec2 c, float r, bool own, const char* letter, Look look) {
  namespace cv = bf1943::cv;
  const int alpha = look.alpha;
  const auto of = [&](MarkColour m) { return IM_COL32(m.r, m.g, m.b, alpha); };
  const bool lit = look.armed && dark_beat();
  ImU32 top = of(kMarkTop[own]), bottom = of(kMarkBottom[own]);
  if (const ImU32 chosen = cv::Im(own ? cv::kFriendly : cv::kEnemy, 0); chosen) top = bottom = (chosen & 0x00FFFFFF) | ImU32(alpha) << 24;
  if (look.blown) top = IM_COL32(74, 72, 70, alpha), bottom = IM_COL32(48, 47, 46, alpha);
  if (lit) top = IM_COL32(255, 214, 104, alpha), bottom = IM_COL32(236, 172, 52, alpha);
  const auto shape = [&](float edge) {
    const float s = r + edge;
    if (own) return d->PathRect(ImVec2(c.x - s, c.y - s), ImVec2(c.x + s, c.y + s), s * 0.22f);
    for (const ImVec2 p : {ImVec2(0, -1), ImVec2(1, 0), ImVec2(0, 1), ImVec2(-1, 0)}) d->PathLineTo(ImVec2(c.x + p.x * s * 1.22f, c.y + p.y * s * 1.22f));
  };
  // Each edge is a ring of its own and lies under nothing, so a mark that is seen through keeps its colours and shows what is behind it.
  const auto ring = [&](float in, float out, ImU32 colour) {
    const float wide = (out - in) * r + 0.6f;  // a hair into the next one: no gap between them
    shape(in * r - 0.6f + wide * 0.5f);
    d->PathStroke(colour, ImDrawFlags_Closed, wide * (own ? 1.0f : 1.22f * 0.7071f));
  };
  const ImU32 rim = IM_COL32(kMarkRim.r, kMarkRim.g, kMarkRim.b, alpha * 230 / 255);
  if (look.armed) ring(0.24f, 0.34f, rim), ring(0.13f, 0.24f, (kAmber & 0x00FFFFFF) | ImU32(alpha) << 24);
  ring(0, 0.13f, rim);
  const int first = d->VtxBuffer.Size;
  shape(0);
  d->PathFillConvex(top);
  ImGui::ShadeVertsLinearColorGradientKeepAlpha(d, first, d->VtxBuffer.Size, ImVec2(c.x, c.y - r), ImVec2(c.x, c.y + r), top, bottom);
  const float size = r * 1.42f;
  ImFont* font = kit::GetFonts().ui_bold;
  const ImVec2 at(c.x - kit::TextWidth(font, size, letter) * 0.5f, c.y - size * 0.62f);
  const int letter_alpha = Readable(alpha), edge = alpha * alpha / 255;  // (the edge is drawn four times over)
  const ImU32 dark = lit ? IM_COL32(255, 236, 190, edge * 90 / 255) : IM_COL32(0, 0, 0, edge * 130 / 255);
  for (const ImVec2 o : {ImVec2(-1, 0), ImVec2(1, 0), ImVec2(0, -1), ImVec2(0, 1)}) d->AddText(font, size, ImVec2(at.x + o.x, at.y + o.y), dark, letter);
  d->AddText(font, size, at, look.blown ? IM_COL32(150, 148, 146, letter_alpha) : lit ? IM_COL32(24, 18, 10, letter_alpha) : IM_COL32(250, 248, 240, letter_alpha), letter);
}
// A word of the HUD in the game's own letters, its middle at `cx`, its capitals `cap` high and their top at `y`.
void Word(ImDrawList* d, float cap, float cx, float y, ImU32 colour, const std::string& text, float most = 0) {
  // Japanese letters come as high as a capital and have many more strokes: a quarter larger, about the same line.
  if (bf1943::lang::NeedsWideFont(text)) y -= cap * 0.125f, cap *= 1.25f;
  hud::Centred(d, hud::Face::kText, cap, cx, y, colour, text, cap * 0.03f, most);
}
ImU32 Faded(ImU32 c, int alpha) { return (c & 0x00FFFFFF) | ImU32(int(c >> 24) * alpha / 255) << 24; }

// What is told to the player. A large one, as the game tells of a flag that was taken: the name of the base in its brush letters and a
// sentence under it (the name is in no sentence: six languages would each need another form of it). And the short lines of what
// happens at the stations.
struct Told {
  double at = -100, born = -100;
  std::string before, name, after;  // the player's name has the colour of their side
  int team = 0;
};
enum class Large : uint8_t { kNone, kBegins, kNextBase, kOpen };
struct LargeLine {
  Large what = Large::kNone;
  bool waits = false;  // until the player is in the world: only then its words are made, for the side that the player is on by then
  double at = -100, stays = 0;
  std::string title, line;
  ImU32 colour = kPlain;
} big;
struct {
  bool on = false;
  ImVec2 a, b;
} line_box;               // where the large line stood in the last picture
bool first_life = true;   // of this round: the game writes the army's name over the picture then
double alive_since = -1;  // the player stands in the world since then
std::vector<Told> lines;
sound::News news;
int seen_round = -1;
int seen_base = -1, seen_attackers = 0, seen_team = 0;
bool seen_open = true, seen_second = false;
double listened = -100;
constexpr double kLineStays = 5, kLineWaits = 15;  // a line waits so long at the most for a player who is not in the world

// `text` is a line with "\x01" where the name goes.
void Say(double now, const std::string& text, const Event& e) {
  Told t;
  t.at = t.born = now, t.name = e.name, t.team = e.team;
  const size_t cut = text.find('\x01');
  t.before = text.substr(0, cut);
  if (cut != std::string::npos) t.after = text.substr(cut + 1);
  lines.push_back(std::move(t));
  if (lines.size() > 3) lines.erase(lines.begin());
}
void Announce(Large what) { big.what = what, big.waits = true; }
void Show(const View& v, double now) {
  const State& s = v.state;
  const bool attacks = Attacks(v), last = s.base + 1 == s.bases;
  if (big.what == Large::kBegins)
    REXLOG_INFO("BF rush: in the world on {}: this player {}, base {} of {} ({}), round {} of 2", bf1943::LastLevelFolder(), attacks ? "attacks" : "defends", s.base + 1, s.bases,
                v.plan->bases[size_t(s.base)].name, s.second ? 2 : 1);
  big.at = now, big.waits = false, big.stays = 8;
  big.title = bf1943::lang::Upper(TR(v.plan->bases[size_t(s.base)].name.c_str()));
  big.colour = ui::SideColour(bf1943::comms::Team());
  switch (big.what) {
    case Large::kNextBase:
      if (!attacks) big.colour = ui::SideColour(s.attackers);
      big.line = attacks ? (last ? TR("Base taken. This is the last one. Your tickets are full again.") : TR("Base taken. This is the next one. Your tickets are full again."))
                         : (last ? TR("Base lost. Fall back. This is the last one.") : TR("Base lost. Fall back to this one."));
      break;
    case Large::kOpen: big.stays = 5, big.line = attacks ? TR("The way is open.") : TR("They are coming."); break;
    default:
      big.line = attacks ? TR("Attack. Arm both M-COM Stations and guard them until they blow up.") : TR("Defend. Keep them from arming the M-COM Stations.");
      break;
  }
}

void Listen(const View& v, double now) {
  const State& s = v.state;
  const bool attacks = Attacks(v), open = s.opens <= 0;
  const int team = bf1943::comms::Team();
  // Whoever has just come into a match is told nothing of what was before: an armed station shows its count. A round's number is
  // another one in each round of a server, also after one that an admin has ended.
  const bool joined = now - listened > 8 || s.round != seen_round;
  if (joined) news.forget(), lines.clear();
  listened = now, seen_round = s.round;
  if (s.base != seen_base || s.attackers != seen_attackers || s.second != seen_second) {
    const bool begins = s.base == 0 || seen_base < 0 || s.base < seen_base || joined;
    if (begins) first_life = true, alive_since = -1;
    Announce(begins ? Large::kBegins : Large::kNextBase);
    seen_base = s.base, seen_attackers = s.attackers, seen_second = s.second, seen_open = open;
  } else if (team != seen_team && seen_team != 0 && !joined) {
    Announce(Large::kBegins);  // the player has changed sides
  }
  seen_team = team;
  if (open != seen_open) {
    if (open && s.base > 0) Announce(Large::kOpen);
    seen_open = open;
  }
  for (const Event& e : news.next(s)) {
    const char* letter = e.station >= 0 && e.station < 2 ? kLetter[e.station] : "";
    switch (e.what) {
      // Without a name when whoever did it has left the match by now.
      case What::kArmed: Say(now, e.name.empty() ? TRF("M-COM Station {} is armed", letter) : TRF("{} armed M-COM Station {}", "\x01", letter), e); break;
      case What::kDisarmed: Say(now, e.name.empty() ? TRF("M-COM Station {} is disarmed", letter) : TRF("{} disarmed M-COM Station {}", "\x01", letter), e); break;
      case What::kBlown: Say(now, TRF("M-COM Station {} is destroyed", letter), {}); break;
      case What::kFewTickets: Say(now, attacks ? TRF("Only {} tickets left", s.tickets) : TRF("They have only {} tickets left", s.tickets), {}); break;
      default: break;
    }
  }
}

// How a round has ended, for the player's own side.
bool Won(const State& s) { return s.winner == bf1943::comms::Team(); }
std::string WhyOver(const State& s) {
  return s.winner == s.attackers ? TR("All bases have fallen.") : s.tickets <= 0 ? TR("The attackers ran out of tickets.") : TR("The time is up.");
}

// ---- the deploy screen's map: where a place of the world is on it, from the marks that the game has just drawn there
struct DeployMap {
  std::mutex mutex;
  ui::MapFit fit;
  std::chrono::steady_clock::time_point at{};
} deploy_map;

// ---- the prompt
enum Prompt : int { kNoPrompt, kArm, kArming, kDisarm, kDisarming };
std::atomic<int> g_prompt{0}, g_prompt_station{0};
std::atomic<bool> g_hud_up{false};  // the HUD film's ticket bars are there: a living player's picture
}  // namespace

void DrawStationMark(ImDrawList* d, ImVec2 c, float r, const MapStation& s) { StationMark(d, c, r, s.own, kLetter[s.station == 1], {s.strength < 0.45f ? 255 : int(255 * s.strength), s.blown, s.armed}); }

void ShadeOutside(ImDrawList* d, ImVec2 a, ImVec2 b, const std::vector<ImVec2>& edge, float line) {
  if (edge.size() < 3) return;
  const float step = std::max(1.0f, std::round((b.y - a.y) / 420.0f));
  std::vector<float> cuts;
  for (float y = a.y; y < b.y; y += step) {
    const float middle = y + step * 0.5f, below = std::min(y + step, b.y);
    cuts.clear();
    for (size_t i = 0, j = edge.size() - 1; i < edge.size(); j = i++)
      if ((edge[i].y > middle) != (edge[j].y > middle)) cuts.push_back(edge[i].x + (edge[j].x - edge[i].x) * (middle - edge[i].y) / (edge[j].y - edge[i].y));
    std::sort(cuts.begin(), cuts.end());
    float from = a.x;
    for (size_t i = 0; i + 1 < cuts.size(); i += 2) {
      if (const float to = std::min(cuts[i], b.x); to > from) d->AddRectFilled(ImVec2(from, y), ImVec2(to, below), kClosedGround);
      from = std::max(from, cuts[i + 1]);
    }
    if (from < b.x) d->AddRectFilled(ImVec2(from, y), ImVec2(b.x, below), kClosedGround);
  }
  d->AddPolyline(edge.data(), int(edge.size()), IM_COL32(0, 0, 0, 120), ImDrawFlags_Closed, line * 2.2f);
  d->AddPolyline(edge.data(), int(edge.size()), IM_COL32(236, 232, 220, 235), ImDrawFlags_Closed, line);
}

void note_map_items(const uint8_t* base, const std::vector<uint32_t>& items) {
  if (!bf1943::SpawnMouseActive()) return;
  std::vector<ui::MapPoint> pts;
  for (const uint32_t tagged : items) {
    const uint32_t it = tagged & ~1u;
    const double x = ui::GuestF(base, it - 0x30), z = ui::GuestF(base, it - 0x28), tx = ui::GuestF(base, it - 0xA0 + 48), ty = ui::GuestF(base, it - 0xA0 + 52);
    if (std::isfinite(x) && std::isfinite(z) && std::isfinite(tx) && std::isfinite(ty) && std::fabs(tx) < 2 && std::fabs(ty) < 2 && is_mark(float(x), float(z)))
      pts.push_back({{x, z}, {tx * 640.0, ty * 360.0}});
  }
  ui::MapFit fit;
  std::vector<bool> in;
  if (pts.size() < 4 || !ui::FitMap(pts, fit, in) || std::count(in.begin(), in.end(), true) < 4) return;
  std::lock_guard lock(deploy_map.mutex);
  const auto now = std::chrono::steady_clock::now();
  if (now - deploy_map.at > std::chrono::seconds(2)) {
    const auto a = fit.At(0, 0), b = fit.At(100, 0);
    REXLOG_INFO("BF rush: the deploy screen's map: {} of {} marks fit; 0, 0 is at {:.1f} {:.1f}, 100 m to the east {:.1f} {:.1f} further", std::count(in.begin(), in.end(), true),
                pts.size(), 640 + a.real(), 360 - a.imag(), b.real() - a.real(), a.imag() - b.imag());
  }
  deploy_map.fit = fit, deploy_map.at = now;
}
// The deploy screen's map comes as near as the running base needs. The game shows the whole island there, on which a base of Rush is as
// wide as a thumb, with all guns and planes that nobody can get to. Its view is the one at hud + 1376: the kind (5: the deploy screen's
// map), the place at + 16, the turn at + 32. Our middle is that of both stations and all places to start, and the frame, 555 of 1280
// wide and 378 high, shows about half as much again as they take. When the base changes the view glides there.
std::atomic<float> g_near{0};  // how much of the island's picture the frame shows, 0: what the game says
float near_map() { return g_near.load(std::memory_order_relaxed); }
void place_deploy_map(uint8_t* base, uint32_t hud) {
  static float at[3] = {};
  static double seen = -1000;
  const auto word = [&](uint32_t a) { return uint32_t(base[a]) << 24 | uint32_t(base[a + 1]) << 16 | uint32_t(base[a + 2]) << 8 | base[a + 3]; };
  const View v = view();
  const float world = ui::GuestF(base, hud + 1128);
  if (!v.fresh() || !v.plan || word(hud + 1376) != 5 || base[hud + 1200] || !(world > 200 && world < 5000)) return g_near.store(0, std::memory_order_relaxed);
  const Base& b = v.plan->bases[size_t(v.state.base)];
  const float turn = ui::GuestF(base, hud + 1376 + 32) * 3.14159265f / 180, c = std::cos(turn), s = std::sin(turn);
  float low[2] = {1e9f, 1e9f}, high[2] = {-1e9f, -1e9f};
  const auto take = [&](const Spot& p) {
    const float on[2] = {-c * p.x + s * p.z, -s * p.x - c * p.z};  // to the right and down on the map
    for (int i = 0; i < 2; ++i) low[i] = std::min(low[i], on[i]), high[i] = std::max(high[i], on[i]);
  };
  for (const Spot& p : b.station) take(p);
  for (const Spot& p : b.attack) take(p);
  for (const Spot& p : b.defend) take(p);
  const float u = (low[0] + high[0]) / 2, w = (low[1] + high[1]) / 2;
  float share = std::max(high[0] - low[0] + 80, (high[1] - low[1] + 80) * 555 / 378) * 1.5f / (2 * world);
#if defined(BF_DEV_TOOLS)
  if (static const char* given = std::getenv("BF_DEV_RUSH_NEAR"); given) share = float(std::atof(given));
#endif
  const float want[3] = {-c * u - s * w, s * u - c * w, std::clamp(share, 0.24f, 0.6f)};
  const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
  const float step = now - seen > 0.5 ? 1.0f : 1 - std::exp(-float(now - seen) * 4);
  for (int i = 0; i < 3; ++i) at[i] += (want[i] - at[i]) * step;
  seen = now;
  bf1943::ctf::GuestStoreF(base, hud + 1376 + 16, at[0]), bf1943::ctf::GuestStoreF(base, hud + 1376 + 24, at[1]);
  g_near.store(at[2], std::memory_order_relaxed);
}
// A gun or a vehicle on that map that stands where nobody can go in this base.
bool out_of_reach(float x, float z) {
  if (near_map() <= 0) return false;
  const View v = view();
  if (!v.fresh() || !v.plan) return false;
  for (const int team : {1, 2})
    if (const Ring* ring = own_ground(v, team); !ring || inside(*ring, x, z)) return false;
  return !is_mark(x, z);
}
void note_map_view(const uint8_t* base, uint32_t hud) {
#if defined(BF_DEV_TOOLS)
  static const bool wanted = std::getenv("BF_DEV_RUSH_MAP") != nullptr;
  static std::string said;
  static auto next = std::chrono::steady_clock::time_point{};
  if (!wanted || std::chrono::steady_clock::now() < next) return;
  next = std::chrono::steady_clock::now() + std::chrono::milliseconds(250);
  const auto word = [&](uint32_t a) { return uint32_t(base[a]) << 24 | uint32_t(base[a + 1]) << 16 | uint32_t(base[a + 2]) << 8 | base[a + 3]; };
  std::string text = std::format("deploy {} moving {}", bf1943::SpawnMouseActive(), base[hud + 1200]);
  for (const uint32_t at : {hud + 1296, hud + 1376})
    text += std::format(" | {} {}{} at {:.0f} {:.0f} turn {:.1f} tilt {:.1f} far {:.0f} {:.0f} rest {:.1f} {:.1f} {:.1f}", word(at), base[at + 4], base[at + 5], ui::GuestF(base, at + 16), ui::GuestF(base, at + 24), ui::GuestF(base, at + 32),
                        ui::GuestF(base, at + 36), ui::GuestF(base, at + 40), ui::GuestF(base, at + 44), ui::GuestF(base, at + 48), ui::GuestF(base, at + 52), ui::GuestF(base, at + 56));
  text += std::format(" | world {:.0f} {:.0f} times {:.3f}", ui::GuestF(base, hud + 1128), ui::GuestF(base, hud + 1132), ui::GuestF(base, hud + 0x24808));
  if (text != said) REXLOG_INFO("BF rush map view: {}", said = text);
#endif
}
bool on_deploy_map(float x, float z, float at[2]) {
  std::lock_guard lock(deploy_map.mutex);
  if (std::chrono::steady_clock::now() - deploy_map.at > std::chrono::seconds(1)) return false;
  const std::complex<double> w = deploy_map.fit.At(x, z);
  at[0] = float(640 + w.real()), at[1] = float(360 - w.imag());
  return true;
}

// The game has words of its own for these points ("OBJECTIVE DAMAGE", "DEFENSIVE KILL BONUS" for either side's), meant for another
// kind of station. Ours say what was done.
std::string award_words(const std::string& label) {
  if (!on()) return {};
  if (label == "PE_STRINGFOROBJECTIVEDAMAGE") return TR("M-COM ARMED");
  if (label == "PE_STRINGFORDISARMOBJECTIVE") return TR("M-COM DISARMED");
  if (label == "PE_STRINGFOROBJECTIVEDESTRUCTION") return TR("M-COM DESTROYED");
  if (label == "PE_STRINGFOROFFENSICEKILLBONUS") return TR("OFFENSIVE KILL BONUS");
  return {};
}

// The strip under the squads' on the deploy screen: how the round stands, and in the first life of a round what is to be done.
void DeployStrip(ImDrawList* d, const ui::Stage& st, const View& v, bool attack) {
  const kit::Fonts& f = kit::GetFonts();
  const State& s = v.state;
  const float x0 = st.P(624, 0).x, x1 = st.P(1180, 0).x, top = st.P(0, 585).y, bottom = st.P(0, first_life ? 638 : 619).y;
  kit::PaperArt(d, ImVec2(x0, top), ImVec2(x1, bottom));
  d->AddRectFilled(ImVec2(x0, top), ImVec2(x0 + st(4), bottom), kit::kStamp);
  float x = x0 + st(14);
  x += kit::Spaced(d, f.typed, st(9.5f), ImVec2(x, top + st(12)), kit::kInkSection, attack ? TR("ATTACK") : TR("DEFEND"), st(2)) + st(18);
  for (const std::string& text : {TRF("Base {} of {}", s.base + 1, s.bases), TRF("{} tickets", s.tickets)}) {
    d->AddText(f.ui_bold, st(13), ImVec2(x, top + st(8)), kit::kInk, text.c_str());
    x += kit::TextWidth(f.ui_bold, st(13), text) + st(18);
  }
  float right = x1 - st(24);
  for (int k = 1; k >= 0; --k) {
    const State::Mark& m = s.station[k];
    const bool armed = m.is == Is::kArmed && !s.winner;
    StationMark(d, ImVec2(right, top + st(17)), st(9.5f), !attack, kLetter[k], {255, m.is == Is::kBlown, armed});
    right -= st(16);
    if (armed) {
      const std::string left = std::format("{}", int(std::ceil(m.left)));
      right -= kit::TextWidth(f.ui_bold, st(15), left);
      d->AddText(f.ui_bold, st(15), ImVec2(right, top + st(7)), kit::kStamp, left.c_str());
      right -= st(4);
    }
    right -= st(18);
  }
  if (first_life)
    d->AddText(f.ui, st(12), ImVec2(x0 + st(14), top + st(32)), kit::kInk,
               attack ? TR("Arm both M-COM Stations and guard them until they blow up.") : TR("Keep them from arming the M-COM Stations. Disarm one that sounds the alarm."));
}

void draw_overlay(ImGuiIO& io, bool deploy, bool menu_open) {
  const View v = view();
  g_prompt.store(kNoPrompt, std::memory_order_relaxed);
  if (!v.fresh() || io.DisplaySize.x < 16 || v.state.base >= int(v.plan->bases.size()) || bf1943::comms::Team() == 0) return;
  const double now = ImGui::GetTime();
  Listen(v, now);
  // Nothing is drawn while a level loads: whoever stood in the last one does not stand in the new one yet.
  static double drawn_at = -1;
  if (deploy || now - drawn_at > 0.5) alive_since = -1;
  drawn_at = now;
  // What happened while the player was not in the world, or had something else before their eyes, is still told a moment later.
  const auto hold = [&] {
    for (Told& t : lines)
      if (now - t.born < kLineWaits) t.at += double(io.DeltaTime);
  };
  if (menu_open || rex::cvar::GetFlagByName("native_x_renderer_hide_hud") == "true") return hold();  // (a player can hide the HUD)
  ImDrawList* d = ImGui::GetForegroundDrawList();
  const ui::Stage st = ui::StageOf(io), bar = ui::BarsOf(io);  // the picture's middle, and what hangs on the ticket bars
  const bool attack = Attacks(v);
  const Base& base = v.plan->bases[size_t(v.state.base)];
  const bool closed = attack && v.state.opens > 0;  // the attackers' next ground is not open yet
  if (deploy) {
    hold();
    DeployStrip(d, st, v, attack);
    // How long until they may go, beside the button that sends them: after a death, or until the ground is open.
    if (const float wait = deploy_wait(); wait > 0) {
      const std::string n = std::format("{}", int(std::ceil(wait)));
      const bool kept = kept_deploy();
      const std::string text = kept ? TRF("You deploy in {}", n) : closed && v.state.opens >= wait - 0.05f ? TRF("{} opens in {}", TR(base.name.c_str()), n) : TRF("You can deploy in {}", n);
      const float cap = st(10.5f), w = hud::Width(hud::Face::kText, cap, text, cap * 0.03f);
      // (Beside the last button, whose word is short in every language. Beside the one that sends them it lay over the German word's end.)
      const ImVec2 a = st.P(272, 612), b(a.x + w + st(36), st.P(0, 641).y);
      hud::Plate(d, a, b);
      hud::Text(d, hud::Face::kText, cap, ImVec2(a.x + st(18), (a.y + b.y - cap) * 0.5f), kept ? kAmber : kPlain, text, cap * 0.03f);
    }
    return;
  }
  // The large line waits for the player, who may be on the deploy screen or dead, and in a round's first life for the game's own word
  // there: "USMC" stands in the same place for its first seconds.
  if (!bf1943::comms::InWorld() || !g_hud_up.load(std::memory_order_relaxed)) {
    alive_since = -1;
    return hold();
  }
  if (alive_since < 0) alive_since = now;
  if (big.waits && now - alive_since > (first_life ? 5.4 : 0.3)) Show(v, now);
  if (now - alive_since > 5.4) first_life = false;
  const bool over = v.state.winner != 0, board = bf1943::mute::OverScoreboard();
  const bool large = !big.waits && now - big.at < big.stays && !over;

  // Under the ticket bars: who attacks and who defends, the attackers' tickets, the two stations and the bases. While the game's
  // scoreboard lies there, only the stations.
  for (int k = 0; k < 2 && !board; ++k) {  // one's own bar is the left one
    const bool attacks = (k == 0) == attack;
    const float x0 = k == 0 ? ui::kBarHomeX0 : ui::kBarAwayX0;
    // In the middle under its bar. A long one, as the German word, goes outward as far as it must: the seconds of an armed station end
    // 74 from the middle of the screen.
    const std::string role = attacks ? TR("ATTACK") : TR("DEFEND");
    const float role_cap = bar(10), half = hud::Width(hud::Face::kText, role_cap, role, role_cap * 0.03f) * 0.5f, home = bar.P(x0 + ui::kBarW * 0.5f, 0).x;
    Word(d, role_cap, k == 0 ? std::min(home, bar.P(640 - 78, 0).x - half) : std::max(home, bar.P(640 + 78, 0).x + half), bar.P(0, ui::kBarY1 + 8).y, kPlain, role);
    if (!attacks) continue;
    const bool few = v.state.tickets <= Numbers{}.few_of(v.state.full);
    const std::string n = std::format("{}", v.state.tickets);
    const float cap = bar(14.5f), w = hud::Width(hud::Face::kText, cap, n), x = k == 0 ? bar.P(448, 0).x - w * 0.5f : bar.P(832, 0).x + w * 0.5f;
    Word(d, cap, x, bar.P(0, 59.5f).y, few && (over || !dark_beat()) ? kAmber : kPlain, n);
  }
  for (int k = 0; k < 2; ++k) {
    const State::Mark& m = v.state.station[k];
    const float side = k == 0 ? -1.0f : 1.0f;
    const ImVec2 c = bar.P(640 + side * 21, kStripMark);
    const bool armed = m.is == Is::kArmed && !over;
    StationMark(d, c, bar(13), !attack, kLetter[k], {closed ? 120 : 255, m.is == Is::kBlown, armed});
    if (armed) Word(d, bar(13.5f), c.x + side * bar(36), c.y - bar(7), kAmber, std::format("{}", int(std::ceil(m.left))));
  }
  // The row of bases comes when the army's name has gone: its letters reach up to there.
  static float row = 0;
  row = first_life ? 0 : std::min(1.0f, row + io.DeltaTime * 4);
  for (int b = 0; b < v.state.bases && !board && row > 0; ++b) {
    const float w = 20, gap = 5, x = 640 - (float(v.state.bases) * (w + gap) - gap) * 0.5f + float(b) * (w + gap);
    const ImVec2 a = bar.P(x, kStripRow), e = bar.P(x + w, kStripEnd);
    d->AddRectFilled(ImVec2(a.x - 1, a.y - 1), ImVec2(e.x + 1, e.y + 1), IM_COL32(0, 0, 0, int(150 * row)));
    d->AddRectFilled(a, e, Faded(b < v.state.base ? ui::SideColour(v.state.attackers) : b == v.state.base ? kPlain : IM_COL32(120, 122, 118, 150), int(255 * row)));
  }
  if (large && !board && bf1943::BroadcastBottom() <= 0) Word(d, bar(7.5f), bar.P(640, 0).x, bar.P(0, kStripEnd + 5).y, kPlain, TRF("Base {} of {}", v.state.base + 1, v.state.bases));

  // Over the stations, and what can be done at one. The game's scoreboard lies over all of it.
  int near_station = -1;
  float nearest = 1e9f;
  ui::Cam cam;
  if (ui::MakeCam(cam, io) && !over) {
    struct Seen {
      bool on = false;
      ImVec2 p;
      float away = 0;
      ImVec2 crate;  // the station itself, under its mark
    } marks[2];
    for (int k = 0; k < 2; ++k) {
      const State::Mark& m = v.state.station[k];
      const Spot& s = base.station[size_t(k)];
      if (m.is == Is::kBlown) continue;
      const bool can = !closed && (attack ? m.is == Is::kResting : m.is == Is::kArmed);
      if (float feet[3]; can && ui::OnFoot() && own_feet(feet)) {  // the server's own rule (Round::near_to), a hand's breadth narrower
        const float dx = s.x - feet[0], dz = s.z - feet[2], far = dx * dx + dz * dz;
        if (far < 1.95f * 1.95f && std::fabs(feet[1] - s.y) < float(Numbers{}.reach_up) - 0.05f && far < nearest) near_station = k, nearest = far;
      }
      const float at[3] = {s.x, s.y + 2.2f, s.z};
      marks[k].on = ui::Project(cam, at, marks[k].p, &marks[k].away);
      // One that is armed and out of the picture: the game's arrow at the edge shows the way to it.
      const bool inside_picture = marks[k].on && marks[k].p.x > 0 && marks[k].p.x < io.DisplaySize.x && marks[k].p.y > 0 && marks[k].p.y < io.DisplaySize.y;
      marks[k].on = inside_picture;
      float ignored = 0;
      if (const float low[3] = {s.x, s.y + 0.5f, s.z}; !inside_picture || !ui::Project(cam, low, marks[k].crate, &ignored)) marks[k].crate = marks[k].p;
      if (m.is == Is::kArmed && !inside_picture && !board) {
        const float to[3] = {at[0] - cam.pos[0], at[1] - cam.pos[1], at[2] - cam.pos[2]};
        const auto along = [&](const float* axis) { return to[0] * axis[0] + to[1] * axis[1] + to[2] * axis[2]; };
        float x = along(cam.right), y = along(cam.up);
        if (std::fabs(x) < 1e-3f && along(cam.fwd) < 0) x = 1;
        const float l = std::max(1e-3f, std::hypot(x, y));
        x /= l, y /= l;
        const float W = io.DisplaySize.x * 0.5f, H = io.DisplaySize.y * 0.5f, far = std::min((W - st(56)) / std::max(std::fabs(x), 1e-3f), (H - st(150)) / std::max(std::fabs(y), 1e-3f));
        hud::MarkerEdge(d, ImVec2(W + x * far, H - y * far), ImVec2(x, -y), st(1.15f), kAmber, std::format("{}  {}", kLetter[k], int(std::ceil(m.left))));
      }
    }
    // Two stations in nearly the same direction: their marks stand side by side, never one on the other. Who is left stays left
    // until they are well past each other, and the way there is a short glide.
    static float apart = 0;
    static int left = 0;
    float want = 0;
    const float room = st(46), dx = marks[1].p.x - marks[0].p.x;
    if (marks[0].on && marks[1].on && std::fabs(marks[1].p.y - marks[0].p.y) < st(48)) {
      if (std::fabs(dx) > room * 0.6f) left = dx > 0 ? 0 : 1;
      want = std::max(0.0f, room - (left == 0 ? dx : -dx)) * 0.5f * (left == 0 ? 1.0f : -1.0f);
    }
    const float glide = 1.0f - std::exp(-io.DeltaTime * 14.0f);
    apart += (want - apart) * glide;
    static float down[2] = {}, looked_at[2] = {};
    for (int k = 0; k < 2; ++k) {
      if (!marks[k].on || board) continue;
      const State::Mark& m = v.state.station[k];
      ImVec2 p(marks[k].p.x + (k == 0 ? -apart : apart), marks[k].p.y);
      // The large line lies over the picture: a mark that it would hide is drawn under it for as long.
      const bool hidden = line_box.on && p.x > line_box.a.x - st(20) && p.x < line_box.b.x + st(20) && p.y > line_box.a.y - st(20) && p.y < line_box.b.y + st(20);
      down[k] += ((hidden ? line_box.b.y + st(22) - p.y : 0) - down[k]) * glide;
      p.y += down[k];
      // Not in the face of who stands at the station, and not over the ticket bars. Weaker while the ground there is not open yet.
      const float near_by = std::clamp((marks[k].away - 3.5f) / 3.0f, 0.0f, 1.0f);
      const float below = std::fabs(p.x - bar.P(640, 0).x) > bar(330) ? 1.0f : std::clamp((p.y - bar.P(0, kStripEnd + 3).y) / st(24), 0.0f, 1.0f);
      const bool armed = m.is == Is::kArmed;
      // The picture is seen through a mark until the eyes turn to it or to its station, then it is solid (TekRantGaming, 1 January 2027:
      // "transparent and only become solid when im looking at them"). One that is armed stays clear enough to be found at once.
      const ImVec2 eye(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f), down_to(marks[k].crate.x - marks[k].p.x, marks[k].crate.y - marks[k].p.y);
      const float length = down_to.x * down_to.x + down_to.y * down_to.y;
      const float part = length < 1 ? 0 : std::clamp(((eye.x - p.x) * down_to.x + (eye.y - p.y) * down_to.y) / length, 0.0f, 1.0f);
      const float from_eye = std::hypot(p.x + down_to.x * part - eye.x, p.y + down_to.y * part - eye.y);
      looked_at[k] += (std::clamp((st(kLookedPast) - from_eye) / st(kLookedPast - kLookedAt), 0.0f, 1.0f) - looked_at[k]) * (1.0f - std::exp(-io.DeltaTime * 10.0f));
      const float rest = armed ? 0.75f : 0.45f, solid = rest + (1.0f - rest) * looked_at[k];
      const float there = std::min(near_by, below);
      const int alpha = int(255 * there * solid * (closed ? 0.55f : 1.0f));
      if (alpha < 4) continue;
      StationMark(d, p, st(14), !attack, kLetter[k], {alpha, false, armed});
      if (there < 0.8f) continue;
      Word(d, st(8.5f), p.x, p.y + st(21), Faded(kit::kStripText, Readable(alpha)), std::format("{} M", int(std::lround(marks[k].away))));
      if (armed) Word(d, st(13), p.x, p.y + st(34), Faded(kAmber, Readable(alpha)), std::format("{}", int(std::ceil(m.left))));
    }
  }
  if (near_station >= 0) {
    offer_now(near_station, !attack);
    const bool held = offer().held;
    g_prompt_station.store(near_station, std::memory_order_relaxed);
    g_prompt.store(attack ? (held ? kArming : kArm) : held ? kDisarming : kDisarm, std::memory_order_relaxed);
    if (const State::Mark& m = v.state.station[near_station]; held && m.done > 0)
      ui::Progress(d, st.P(565, 497), st.P(715, 504), std::clamp(m.done, 0.0f, 1.0f), attack ? ui::SideColour(v.state.attackers) : kPlain);
  }

  if (board) return hold();

  // What is told. The large line, then the short ones under it.
  float y = bar.P(0, kStripEnd + 22).y;
  if (const float below = bf1943::BroadcastBottom(); below > 0) y = std::max(y, (below + 10) * io.DisplaySize.y / 720.0f);  // a message of the server stands there
  if (over) {  // until the game's own page comes
    lines.clear();
    if (!v.state.skipped)
      hud::Banner(d, bar.P(640, 0).x, y, bar(1), Won(v.state) ? TR("ROUND WON") : TR("ROUND LOST"), WhyOver(v.state), ui::SideColour(v.state.winner), 255, bar(620));
    return;
  }
  // Out of bounds the game's own warning and its count stand from 218 on: what does not fit above them waits until they are gone.
  const Ring* ground = own_ground(v, bf1943::comms::Team());
  const bool outside = ground && ui::MakeCam(cam, io) && !inside(*ground, cam.pos[0], cam.pos[2]);
  const float limit = outside ? std::min(bar.P(0, 212).y, st.P(0, 212).y) : io.DisplaySize.y;
  if (outside && y + bar(52) > limit) {
    big.at += double(io.DeltaTime);
    return hold();
  }
  line_box.on = false;
  if (first_life) return hold();  // the army's word stands there
  if (large) {
    const float left = float(big.stays - (now - big.at)), in = float(now - big.at), half = std::min(bar(310), std::max(hud::Width(hud::Face::kHeadline, bar(26), big.title), hud::Width(hud::Face::kText, bar(11.5f), big.line)) * 0.5f);
    line_box = {true, ImVec2(bar.P(640, 0).x - half, y), ImVec2(bar.P(640, 0).x + half, y + bar(50))};
    y += hud::Banner(d, bar.P(640, 0).x, y, bar(1), big.title, big.line, big.colour, int(255 * std::clamp(std::min(left / 0.5f, in / 0.25f), 0.0f, 1.0f)), bar(620)) + bar(8);
  } else if (const float left = attack ? v.state.opens : v.state.retreat; left > 0) {
    const bool out = !attack && outside;  // still on the ground that is lost
    const std::string n = std::format("{}", int(std::ceil(left)));
    if (attack || out) {
      Word(d, bar(13), bar.P(640, 0).x, y, out ? kAmber : kPlain, out ? TRF("Fall back: {}", n) : TRF("{} opens in {}", TR(base.name.c_str()), n), bar(620));
      y += bar(26);
    }
  }
  for (Told& t : lines) {
    if (now - t.at > kLineStays) continue;
    if (y + bar(18) > limit) {
      t.at += double(io.DeltaTime);
      continue;
    }
    const float cap = bar(9.5f), track = cap * 0.03f;
    const auto wide = [&](const std::string& text) { return text.empty() ? 0.0f : hud::Width(hud::Face::kText, cap, text, track); };
    const int alpha = int(255 * std::clamp(float(kLineStays - (now - t.at)) / 0.4f, 0.0f, 1.0f));
    float x = bar.P(640, 0).x - (wide(t.before) + wide(t.name) + wide(t.after)) * 0.5f;
    for (const auto& [text, colour] : {std::pair{&t.before, kPlain}, std::pair{&t.name, ui::SideColour(t.team)}, std::pair{&t.after, kPlain}})
      if (!text->empty()) x += hud::Text(d, hud::Face::kText, cap, ImVec2(x, y), Faded(colour, alpha), *text, track);
    y += bar(20);
  }
}

// What the player does in the second round of a map, from the end of its first one on: the end page says it, and the loading card.
struct {
  const Map* map = nullptr;
  bool attack = false;
  double at = -1000;
} second_round;
std::string second_round_words(const std::string& folder) {
  if (!second_round.map || second_round.map != map_of(folder) || ImGui::GetTime() - second_round.at > 90) return {};
  return second_round.attack ? TR("Round 2 of 2. You attack now.") : TR("Round 2 of 2. You defend now.");
}
std::string redeploy_words() {
  const View v = view();
  return v.fresh() && Attacks(v) ? TR("Costs a ticket") : TR("Back to your start");
}

// The end of a round, over the headline of the game's own screen, as Reborn's plate of a match that was skipped lies there.
bool draw_end(ImGuiIO& io) {
  static View last;
  static double at = -1000;
  if (const View v = view(); v.fresh() && v.state.winner && !v.state.skipped) {
    if (!last.state.winner) {
      const int team = bf1943::comms::Team();
      second_round = {v.state.second || !v.plan || (team != 1 && team != 2) ? nullptr : v.plan->map, team != v.state.attackers, ImGui::GetTime()};
      REXLOG_INFO("BF rush: the round has ended: {}, the next map is {}", v.state.winner == v.state.attackers ? "the attackers win" : "the defenders win",
                  !v.state.second ? "the same one, with the sides changed" : v.state.next.empty() ? "not known" : v.state.next.c_str());
    }
    last = v, at = ImGui::GetTime();
  } else if (v.fresh() && std::strcmp(bf1943::diagnostics::SceneName(), "end of round") != 0) {
    last = {};  // the next round's state comes while the page of this one still stands
  }
  static double ended = -1;  // the game's page for it comes a moment later: the match is still in the picture until then
  static bool page = false;
  if (!last.state.winner || ImGui::GetTime() - at > 40 || bf1943::NextLevelLoads() >= 0 || !bf1943::InMatch() || bf1943::GameMenuOpen() ||
      std::strcmp(bf1943::diagnostics::SceneName(), "end of round") != 0) {
    ended = -1, page = false;
    return false;
  }
  if (ended < 0) ended = ImGui::GetTime();
  page = page || bf1943::mute::OverScoreboard() || ImGui::GetTime() - ended > 6;
  if (!page) return false;
  const State& s = last.state;
  const bool attacked = bf1943::comms::Team() == s.attackers;
  ImDrawList* d = ImGui::GetForegroundDrawList();
  const float W = io.DisplaySize.x, H = io.DisplaySize.y, k = std::min(W / 1280.0f, H / 720.0f), ox = 0.5f * (W - 1280.0f * k), oy = 0.5f * (H - 720.0f * k);
  const auto p = [&](float x, float y) { return ImVec2(ox + x * k, oy + y * k); };
  // Over the game's own plate, which says "YOUR TEAM LOST": the place of the skipped match's (comms_ui.cpp).
  const ImVec2 q[4] = {p(436, 168), p(1290, 74), p(1296, 204), p(442, 231)};
  hud::PlateQuad(d, q, true);
  const ImVec2 mid = p(818, 164);
  const int first = d->VtxBuffer.Size;
  hud::Centred(d, hud::Face::kHeadline, 34 * k, mid.x, mid.y - 32 * k, hud::kGold, Won(s) ? TR("YOUR TEAM WON!") : TR("YOUR TEAM LOST!"), 1.5f * k, 560 * k);
  const std::string next = !s.second ? (attacked ? TR("The sides change now: you defend next.") : TR("The sides change now: you attack next."))
                           : s.next.empty() ? std::string() : TRF("Next map: {}", TR(s.next.c_str()));
  hud::Centred(d, hud::Face::kText, 13 * k, mid.x, mid.y + 14 * k, hud::kWhite, next.empty() ? WhyOver(s) : WhyOver(s) + "  " + next, 0.4f * k, 620 * k);
  const float turn = std::atan2(96.0f - 168.0f, 1092.0f - 436.0f), cs = std::cos(turn), sn = std::sin(turn);
  for (int i = first; i < d->VtxBuffer.Size; ++i) {
    ImVec2& v = d->VtxBuffer[i].pos;
    const float x = v.x - mid.x, y = v.y - mid.y;
    v = ImVec2(mid.x + x * cs - y * sn, mid.y + x * sn + y * cs);
  }
  return true;
}

void hud_tick(PPCContext& ctx, uint8_t* base, uint32_t film, bool level_loaded) {
  const auto now = std::chrono::steady_clock::now();
#if defined(BF_DEV_TOOLS)
  // BF_DEV_HUD_CALLS="30=call:_root.interactives|setInteraction|12;33=...": calls into the HUD film, so many seconds after the
  // player is in the world (what the film's own parts look like).
  {
    static const std::vector<std::pair<double, std::string>> calls = [] {
      std::vector<std::pair<double, std::string>> out;
      const char* e = std::getenv("BF_DEV_HUD_CALLS");
      for (std::string rest = e ? e : ""; !rest.empty();) {
        const size_t end = std::min(rest.find(';'), rest.size());
        const std::string one = rest.substr(0, end);
        if (const size_t eq = one.find('='); eq != std::string::npos) out.push_back({std::atof(one.c_str()), one.substr(eq + 1)});
        rest.erase(0, end + 1);
      }
      return out;
    }();
    static auto first = std::chrono::steady_clock::time_point{};
    static size_t next = 0;
    if (!calls.empty() && level_loaded && bf1943::comms::InWorld()) {
      if (first == std::chrono::steady_clock::time_point{}) first = now;
      while (next < calls.size() && std::chrono::duration<double>(now - first).count() >= calls[next].first) {
        REXLOG_INFO("BF rush: HUD call {}", calls[next].second);
        bf1943::FlashCall(calls[next++].second);
      }
    }
  }
#endif
  static auto looked = std::chrono::steady_clock::time_point{}, again = std::chrono::steady_clock::time_point{};
  static int shown = kNoPrompt, shown_station = -1, fresh = 0;
  static auto back = std::chrono::steady_clock::time_point{};  // when the film's part goes back to its place
  constexpr double kFilmPartsX = -529;                         // where that is
  if (!level_loaded || !on()) {
    g_hud_up.store(false, std::memory_order_relaxed), shown = kNoPrompt;
    return;
  }
  if (now - looked > std::chrono::milliseconds(250)) {
    looked = now;
    static const std::vector<std::string> bars = {"_root.fCap.home.flag"};
    g_hud_up.store(bf1943::SetClipMembers(ctx, base, film, bars, "_alpha", 100) > 0, std::memory_order_relaxed);
  }
  // The deploy screen's label under its map names the place to start. While the attackers' next ground is closed there is none, and it kept
  // the name of the base that has fallen: it is gone until then. (The screen's clips are made anew each time it opens.)
  {
    static bool hidden = false;
    static auto at = std::chrono::steady_clock::time_point{};
    const bool hide = level_loaded && bf1943::SpawnMouseActive() && next_start_closed(view());
    if (hide ? !hidden || now - at > std::chrono::milliseconds(300) : hidden) {
      bf1943::SetClipMembers(ctx, base, film, {"_root.contentMC.loader1.spawnPointName"}, "_alpha", hide ? 0 : 100);
      hidden = hide, at = now;
    }
  }
  const int want = g_hud_up.load(std::memory_order_relaxed) ? g_prompt.load(std::memory_order_relaxed) : kNoPrompt;
  if (want == kNoPrompt && shown == kNoPrompt && back != std::chrono::steady_clock::time_point{} && now > back) {
    static const std::vector<std::string> parts = {"_root.interactives.types"};
    bf1943::SetClipMembers(ctx, base, film, parts, "_x", kFilmPartsX);
    back = {};
  }
  const int station = g_prompt_station.load(std::memory_order_relaxed);
  if (want == shown && (want == kNoPrompt || (now < again && station == shown_station))) return;
  using bf1943::FlashCall;
  // The film's part is made only after the picture in which it is asked for, with words of its own: ours go in again in the next ones.
  fresh = want != shown || station != shown_station ? 3 : fresh - 1;
  // The film has a part for each of the four, made for the charges of Bad Company and never shown in this game: the button and a
  // picture, with a line under them that takes our words. The parts of the two that wait have their line's middle where the button is,
  // the others have its end there: so those of the first kind are used for all four. They lie right of the picture's middle: so the
  // part is moved for as long as ours is up.
  static const std::vector<std::string> parts = {"_root.interactives.types"};
  if (want == kNoPrompt) {
    FlashCall("call:_root.interactives|startHide");
    back = now + std::chrono::milliseconds(700);
  } else {
    if (fresh == 3 || fresh <= 0) {
      FlashCall("call:_root.interactives|gotoAndStop|2");
      FlashCall(std::format("call:_root.interactives|setInteraction|{}", want <= kArming ? 16 : 18));
    }
    const char* letter = kLetter[station == 1];
    FlashCall(std::string("call:_root.interactives.types.armSdk_text|setValue|") +
              (want == kArm ? TRF("HOLD TO ARM {}", letter) : want == kArming ? TRF("ARMING {}", letter) : want == kDisarm ? TRF("HOLD TO DISARM {}", letter) : TRF("DISARMING {}", letter)));
    bf1943::SetClipMembers(ctx, base, film, parts, "_x", kFilmPartsX + 62);
  }
  shown = want, shown_station = station, again = fresh > 0 ? now : now + std::chrono::seconds(1);
}
}  // namespace bf::reborn::rush

// The flags of the Isle of Arran have names of our own (arran_layout.h): the one that the game asks for by its number, if the level
// that is played has it. `at`: its place among the flags of both Conquests.
namespace bf::reborn::arran {
struct Named {
  const Way* way;
  uint32_t number;
  std::string name;
};
const Named* flag_of(uint32_t number, int* at) {
  static const std::vector<Named>& all = *new std::vector<Named>([] {
    std::vector<Named> out;
    for (const Way& way : kWays) try {
        for (const Flag& f : read_plan(way, plan_text(way)).flags) out.push_back({&way, text_number(f.name), f.name});
      } catch (const std::exception& e) { REXLOG_ERROR("BF arran: {}", e.what()); }
    return out;
  }());
  for (const Named& n : all)
    if (n.number == number && &n - all.data() < 2 * kMostFlags && way_of(bf1943::LastLevelFolder()) == n.way) return *at = int(&n - all.data()), &n;
  return nullptr;
}
}  // namespace bf::reborn::arran

// The deploy screen speaks of flags ("SET TO FLAG SPAWN"), and this mode has none: three of its lines say base here. And its places to
// start have the bases' names, which the game looks up as it does its own keys: here they get the player's language. The game finds a
// line by the number of its key. The flags of a map of our own likewise.
REX_EXTERN(__imp__sub_829B26B0);
REX_HOOK_RAW(sub_829B26B0) {
  namespace rush = bf::reborn::rush;
  const uint32_t key = ctx.r3.u32;
  if (REXCVAR_GET(server)) return __imp__sub_829B26B0(ctx, base);
  // The British and the Germans on the Isle of Arran, where the game names its two sides.
  if (const int k = bf::reborn::sides::word_of(key); k >= 0 && bf::reborn::arran::is_folder(bf1943::LastLevelFolder())) {
    constexpr uint32_t kRoom = 128;
    static const uint32_t rooms = REX_KERNEL_MEMORY()->SystemHeapAlloc(bf::reborn::sides::kHowMany * kRoom);
    const uint32_t at = rooms + uint32_t(k) * kRoom;
    const std::string line = bf::reborn::game_letters(base, TR(bf::reborn::sides::kWords[k].text));
    std::memcpy(base + at, line.c_str(), std::min<size_t>(line.size() + 1, kRoom));
    base[at + kRoom - 1] = 0;
    ctx.r3.u64 = at;
    return;
  }
  int flag = -1;
  const bf::reborn::arran::Named* const named = rush::on() ? nullptr : bf::reborn::arran::flag_of(key, &flag);
  if (!named && !rush::on()) return __imp__sub_829B26B0(ctx, base);
  constexpr uint32_t kRoom = 128, kLines = 3 + 8 + 2 * bf::reborn::arran::kMostFlags;
  int which = key == 0x643B70A1 ? 0 : key == 0xCFB86D5C ? 1 : key == 0x5A75AF3A ? 2 : -1;
  std::string name;
  if (named) which = 3 + 8 + flag, name = named->name;
  if (const rush::Plan* plan = which < 0 ? rush::now_played() : nullptr)
    for (size_t b = 0; b < plan->bases.size() && b < 8 && which < 0; ++b)
      if (bf::reborn::text_number(plan->bases[b].name) == key) which = 3 + int(b), name = plan->bases[b].name;
  if (which < 0) return __imp__sub_829B26B0(ctx, base);
  const std::string line = which >= 3 ? rush::shown_name(name)
                                      : bf::reborn::game_letters(base, which == 0 ? TR("BASE SPAWN") : which == 1 ? TR("SET TO BASE SPAWN") : TR("YOU PICK A BASE TO SPAWN"));
  static const uint32_t lines = REX_KERNEL_MEMORY()->SystemHeapAlloc(kLines * kRoom);
  const uint32_t at = lines + uint32_t(which) * kRoom;
  std::memcpy(base + at, line.c_str(), std::min<size_t>(line.size() + 1, kRoom));
  base[at + kRoom - 1] = 0;
  ctx.r3.u64 = at;
}
// The HUD's work of a picture: where its maps look from is worked out in it first, then they are drawn.
REX_EXTERN(__imp__sub_82462048);
REX_HOOK_RAW(sub_82462048) {
  const uint32_t hud = ctx.r3.u32;
  if (!REXCVAR_GET(server) && bf::reborn::rush::on() && hud >= 0x10000 && hud < 0xF0000000)
    bf::reborn::rush::place_deploy_map(base, hud), bf::reborn::rush::note_map_view(base, hud);
  __imp__sub_82462048(ctx, base);
}
