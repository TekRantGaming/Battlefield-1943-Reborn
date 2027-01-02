// Squad management's pages (docs/SQUADS.md, squads_ui.h): the squads list, the answer box at the top of the screen with
// its two keys (S5), the host's last notice, and the panel beside the game's deploy screen (mouse; the controller has
// the pause's Squads card).

#include "squads_ui.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <map>
#include <utility>

#include <rex/cvar.h>
#include <rex/input/mnk/mnk_input_driver.h>
#include <rex/logging.h>

#include "comms.h"
#include "lang.h"
#include "launcher_kit.h"

REXCVAR_DEFINE_STRING(keybind_squad_accept, "F5", "Input/Keybinds/Squads",
                      "Accept a squad request or invitation (docs/SQUADS.md)");
REXCVAR_DEFINE_STRING(keybind_squad_decline, "F6", "Input/Keybinds/Squads", "Decline a squad request or invitation");

namespace bf1943::squads {
namespace {

namespace kit = bf1943::kit;

bool Japanese() { return lang::Current() == lang::Lang::kJapanese; }

// A binding's keys pressed now: held at the game's last pad read (the SDK's own key state, the one the native
// keys read, rex::input::mnk::KeysHeld: any key the Controls page can write, and tests' keys too) and not at the one
// before.
bool Pressed(const std::string& bind) {
  static std::map<std::string, bool> held;
  const bool now = rex::input::mnk::KeysHeld(bind);
  const bool before = std::exchange(held[bind], now);
  return now && !before;
}
std::string FirstKey(const std::string& bind) {
  const std::string k = bind.substr(0, bind.find(','));
  return k.empty() ? std::string("?") : k;
}

// The stage: 1280 x 720 in the middle of the picture, as the deploy screen's.
struct Stage {
  float s = 1, ox = 0, oy = 0;
  ImVec2 P(float x, float y) const { return ImVec2(ox + x * s, oy + y * s); }
  float operator()(float v) const { return v * s; }
};
Stage StageOf(const ImGuiIO& io) {
  Stage st;
  st.s = std::min(io.DisplaySize.x / 1280.0f, io.DisplaySize.y / 720.0f);
  st.ox = (io.DisplaySize.x - 1280.0f * st.s) * 0.5f, st.oy = (io.DisplaySize.y - 720.0f * st.s) * 0.5f;
  return st;
}

// A small paper button; true when clicked.
bool SmallButton(ImDrawList* d, const Stage& st, ImVec2 a, const std::string& label, bool green, float* width = nullptr) {
  const kit::Fonts& f = kit::GetFonts();
  const float w = kit::TextWidth(f.ui_bold, st(11.5f), label) + st(16);
  const ImVec2 b(a.x + w, a.y + st(20));
  const bool over = ImGui::IsMouseHoveringRect(a, b);
  d->AddRectFilled(a, b, green ? (over ? kit::kGreenBright : kit::kGreen) : (over ? kit::kPaperLight : kit::kPaperDim));
  d->AddRect(a, b, green ? kit::kGreenShadow : kit::kBorder);
  d->AddText(f.ui_bold, st(11.5f), ImVec2(a.x + st(8), a.y + st(3)), green ? kit::kStripText : kit::kInk, label.c_str());
  if (width) *width = w;
  return over && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
}

// The answer box (S5): top middle, under the broadcast box's place; its keys always, its buttons with the pointer.
void AnswerBox(ImDrawList* d, const Stage& st, bool pointer) {
  Prompt p;
  if (!CurrentPrompt(&p)) return;
  const std::string accept_key = REXCVAR_GET(keybind_squad_accept), decline_key = REXCVAR_GET(keybind_squad_decline);
  if (!comms::Typing()) {
    if (Pressed(accept_key)) return Answer(true);
    if (Pressed(decline_key)) return Answer(false);
  }
  const kit::Fonts& f = kit::GetFonts();
  const View v = Current();
  const std::string sq = Shown(v.team, p.squad);
  const std::string text = p.kind == kAsksYou ? TRF("{} asks to join your squad.", p.name)
                                              : TRF("{} invites you to {} squad.", p.name, sq);
  const ImVec2 a = st.P(440, 112), b = st.P(840, 182);
  kit::PaperArt(d, a, b);
  d->AddRectFilled(a, ImVec2(a.x + st(5), b.y), kit::kStamp);
  kit::Spaced(d, f.typed, st(9.5f), ImVec2(a.x + st(18), a.y + st(10)), kit::kInkSection,
              p.kind == kAsksYou ? TR("SQUAD REQUEST") : TR("SQUAD INVITATION"), st(2));
  const std::string left = TRF("{} S", int(std::ceil(p.seconds_left)));
  const float lw = kit::SpacedWidth(f.typed, st(9.5f), left, st(1));
  kit::Spaced(d, f.typed, st(9.5f), ImVec2(b.x - st(14) - lw, a.y + st(10)), kit::kInkSection, left, st(1));
  d->AddText(f.ui_bold, st(14), ImVec2(a.x + st(18), a.y + st(24)), kit::kInk, text.c_str());
  float x = a.x + st(18);
  const float y = a.y + st(48);
  const struct {
    std::string key, label;
    bool accept;
  } keys[] = {{FirstKey(accept_key), TR("ACCEPT"), true}, {FirstKey(decline_key), TR("DECLINE"), false}};
  for (const auto& k : keys) {
    const float gw = kit::Glyph(d, kit::Style::kKeyboard, kit::Button::kKey, k.key, ImVec2(x, y + st(8)), st(16));
    x += gw + st(6);
    const ImVec2 t0(x, y), t1(x + kit::TextWidth(f.ui_bold, st(12), k.label), y + st(16));
    const bool over = pointer && ImGui::IsMouseHoveringRect(ImVec2(t0.x - gw - st(6), t0.y), t1);
    d->AddText(f.ui_bold, st(12), t0, over ? kit::kGreen : kit::kInk, k.label.c_str());
    if (over && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) return Answer(k.accept);
    x = t1.x + st(22);
  }
}

void NoticeLine(ImDrawList* d, const Stage& st, float y) {
  std::string text;
  if (!LastNotice(&text)) return;
  const kit::Fonts& f = kit::GetFonts();
  const float w = kit::TextWidth(f.ui_bold, st(13), text) + st(28);
  const ImVec2 a(st.P(640, 0).x - w * 0.5f, y), b(a.x + w, y + st(26));
  d->AddRectFilled(a, b, kit::kStrip);
  d->AddText(f.ui_bold, st(13), ImVec2(a.x + st(14), a.y + st(5)), kit::kStripText, text.c_str());
}

// The panel on the deploy screen, by the pointer: a strip under the screen's map (the side, the player's squad, SHOW)
// that opens upward over the map into the side's squads with what can be done (HIDE closes it). The screen has no room
// beside it at 16:9 (run mnk_squads_deploy: a panel at the right covered the map's corner and FLAG SPAWN).
bool g_panel_open = false;
void DeployPanel(ImDrawList* d, const Stage& st) {
  const View v = Current();
  if (!v.team) return;
  const kit::Fonts& f = kit::GetFonts();
  const std::vector<Entry> rows = Entries(v);
#if defined(BF_DEV_TOOLS)
  // BF_DEV_SQUAD_PANEL=1 (tests): the panel opens at the first deploy screen, as SHOW opens it.
  static bool dev_opened = false;
  if (!dev_opened && std::getenv("BF_DEV_SQUAD_PANEL")) dev_opened = true, g_panel_open = true;
#endif
  const float x0 = st.P(624, 0).x, x1 = st.P(1180, 0).x, bottom = st.P(0, 580).y;
  const float row_h = st(40);
  const size_t shown = g_panel_open ? std::min<size_t>(rows.size(), 11) : 0;
  const float h = st(34) + row_h * float(shown) + (shown ? st(8) : 0);
  const float top = bottom - h;
  kit::PaperArt(d, ImVec2(x0, top), ImVec2(x1, bottom));
  d->AddRectFilled(ImVec2(x0, top), ImVec2(x0 + st(4), bottom), kit::kStamp);
  const std::string mine = v.squad >= 0 ? TRF("YOUR SQUAD: {}", Shown(v.team, v.squad)) : TR("NOT IN A SQUAD");
  const float sw = kit::Spaced(d, f.typed, st(9.5f), ImVec2(x0 + st(14), bottom - st(22)), kit::kInkSection,
                               ArranSides() ? (v.team == 1 ? TR("BRITISH SQUADS") : TR("GERMAN SQUADS")) : v.team == 1 ? TR("US SQUADS") : TR("JAPANESE SQUADS"), st(2));
  d->AddText(f.ui_bold, st(13), ImVec2(x0 + st(28) + sw, bottom - st(26)), kit::kInk, mine.c_str());
  {
    Prompt p;
    const std::string toggle = g_panel_open ? TR("HIDE") : CurrentPrompt(&p) ? TR("ANSWER") : TR("SHOW");
    const float w = kit::TextWidth(f.ui_bold, st(11.5f), toggle) + st(16);
    if (SmallButton(d, st, ImVec2(x1 - st(12) - w, bottom - st(27)), toggle, !g_panel_open)) g_panel_open = !g_panel_open;
  }
  float y = top + st(4);
  for (size_t i = 0; i < shown; ++i, y += row_h) {
    const Entry& e = rows[i];
    if (e.own || e.prompt) d->AddRectFilled(ImVec2(x0 + st(6), y), ImVec2(x1 - st(6), y + row_h - st(2)), kit::kPaperCard);
    d->AddRectFilled(ImVec2(x0 + st(8), y + row_h - st(1)), ImVec2(x1 - st(8), y + row_h), kit::kRule);
    std::string title = e.title + (e.locked ? std::string(" \xE2\x80\xA2 ") + TR("PRIVATE") : std::string());
    d->AddText(f.ui_bold, st(12.5f), ImVec2(x0 + st(14), y + st(3)), kit::kInk, title.c_str());
    d->PushClipRect(ImVec2(x0, y), ImVec2(x1 - st(8), y + row_h), true);
    d->AddText(f.ui, st(10.5f), ImVec2(x0 + st(14), y + st(20)), kit::kInkFaint, e.detail.c_str());
    d->PopClipRect();
    // The buttons at the right: X's (smaller action) left of A's.
    float bx = x1 - st(12);
    const float by = y + st(3);
    if (e.a_op) {
      const float w = kit::TextWidth(f.ui_bold, st(11.5f), e.a_label) + st(16);
      bx -= w;
      if (SmallButton(d, st, ImVec2(bx, by), e.a_label, true)) Act(e, false);
      bx -= st(6);
    }
    if (e.x_op) {
      const float w = kit::TextWidth(f.ui_bold, st(11.5f), e.x_label) + st(16);
      bx -= w;
      if (SmallButton(d, st, ImVec2(bx, by), e.x_label, false)) Act(e, true);
    }
  }
}

}  // namespace

std::string Shown(int team, int squad) { return lang::Upper(Name(team, squad, team == 2 && Japanese())); }

std::vector<Entry> Entries(const View& v) {
  std::vector<Entry> out;
  if (!v.team) return out;
  auto names = [](const Squad& q) {
    std::string s;
    for (const Member& m : q.members) s += (s.empty() ? "" : ", ") + m.name + (m.leader ? " \xE2\x98\x85" : "");
    return s;
  };
  // An ask or an invitation first.
  if (Prompt p; CurrentPrompt(&p)) {
    Entry e;
    e.prompt = true;
    e.title = lang::Upper(p.kind == kAsksYou ? TRF("{} asks to join", p.name) : TRF("{} invites you", p.name));
    e.detail = p.kind == kAsksYou ? TRF("To your squad, {}", Shown(v.team, p.squad)) : TRF("To {} squad", Shown(v.team, p.squad));
    e.a_op = kAccept, e.a_label = TR("ACCEPT"), e.x_op = kDecline, e.x_label = TR("DECLINE");
    e.squad = p.squad, e.target = p.name;
    out.push_back(e);
  }
  const Squad* own = nullptr;
  for (const Squad& q : v.squads)
    if (q.number == v.squad) own = &q;
  if (own) {
    Entry e;
    e.own = true, e.locked = own->is_private;
    e.title = TRF("{} SQUAD ({}/{})", Shown(v.team, own->number), own->members.size(), kSize);
    e.detail = names(*own);
    e.a_op = kLeave, e.a_label = TR("LEAVE"), e.squad = own->number;
    if (v.leader) e.x_op = kPrivate, e.x_label = own->is_private ? TR("MAKE PUBLIC") : TR("MAKE PRIVATE");
    out.push_back(e);
    if (v.leader) {
      for (const Member& m : own->members) {
        if (m.me) continue;
        Entry r;
        r.own = true;
        r.title = lang::Upper(m.name);
        r.detail = TR("Squad mate");
        r.a_op = kPromote, r.a_label = TR("MAKE LEADER"), r.x_op = kRemove, r.x_label = TR("REMOVE");
        r.squad = own->number, r.target = m.name;
        out.push_back(r);
      }
      if (int(own->members.size()) < kSize)
        for (const std::string& n : v.unsquadded) {
          Entry r;
          r.title = lang::Upper(n);
          r.detail = TR("Not in a squad");
          r.a_op = kInvite, r.a_label = TR("INVITE"), r.squad = own->number, r.target = n;
          out.push_back(r);
        }
    }
  }
  for (const Squad& q : v.squads) {
    if (&q == own) continue;
    Entry e;
    e.locked = q.is_private;
    e.title = TRF("{} SQUAD ({}/{})", Shown(v.team, q.number), q.members.size(), kSize);
    e.detail = names(q);
    e.squad = q.number;
    if (int(q.members.size()) < kSize) {
      if (q.is_private) e.a_op = kAsk, e.a_label = TR("ASK TO JOIN");
      else e.a_op = kJoin, e.a_label = TR("JOIN");
    }
    out.push_back(e);
  }
  if (v.first_free >= 0 && !(own && own->members.size() == 1)) {
    Entry e;
    e.title = TR("START A NEW SQUAD");
    e.detail = TRF("{} squad, led by you", Shown(v.team, v.first_free));
    e.a_op = kStart, e.a_label = TR("START"), e.squad = v.first_free;
    out.push_back(e);
  }
  return out;
}

void Act(const Entry& e, bool second) {
  const uint8_t op = second ? e.x_op : e.a_op;
  if (!op) return;
  REXLOG_INFO("BF squads: {} chosen ({}, squad {}, {})", second ? e.x_label : e.a_label, e.title, e.squad, e.target);
  if (op == kAccept || op == kDecline) return Answer(op == kAccept);
  if (op == kPrivate) return Ask(kPrivate, e.locked ? 0 : 1, "");
  Ask(op, e.squad, e.target);
}

void DrawOverlay(ImGuiIO& io, bool deploy, bool menu_open) {
  if (menu_open || io.DisplaySize.x < 16 || io.DisplaySize.y < 16 || !Managed()) return;
  ImDrawList* d = ImGui::GetForegroundDrawList();
  const Stage st = StageOf(io);
  AnswerBox(d, st, deploy);
  if (deploy) DeployPanel(d, st);
  NoticeLine(d, st, st.P(0, 190).y);
}

}  // namespace bf1943::squads
