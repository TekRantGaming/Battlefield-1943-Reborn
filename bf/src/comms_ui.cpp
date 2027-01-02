// The voice and text chat overlay (comms.cpp is the engine; docs/COMMS-PLAN.md). In a match, with our menus closed:
// the chat top left (below the performance metrics when they show), each line for 12 s; the chat box opened by
// keybind_chat_all (T), keybind_chat_team (Y) or keybind_chat_squad (U): Tab changes the channel, Enter sends, Esc
// closes, and while it is open the game gets no input (auto_join.cpp's pad, look.cpp's mouse). Push to talk
// (keybind_push_to_talk, B) is read here. Who is speaking shows under the chat, and MIC while your voice goes out.

#include <algorithm>
#include <chrono>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>  // ours
#include <string>
#include <string_view>  // ours
#include <vector>

#include <imgui.h>
#include <imgui_internal.h>  // ImGuiContext: PlatformImeData, as the launcher's name page
#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/ui/imgui_dialog.h>
#include <bf/reborn/resting_menu.h>  // ours: a notice moves
#include <bf/reborn/rush_menu.h>     // ours
#include <bf/reborn/split_screen.h>  // ours

#include "clan_tags.h"
#include "comms.h"
#include "diagnostics.h"
#include "report.h"
#include <native_x_renderer/native_x_renderer.h>
#include "lang.h"
#include "voice_mute.h"
#include "paste_keys.h"
#include "xmas_hud.h"  // ours: the game's brush plate, over a skipped match's headline

REXCVAR_DEFINE_STRING(keybind_chat_all, "T", "Input/Keybinds/Chat", "Text chat to everyone on the server");
// Settings > Diagnostics: the player marks a problem for the log (diagnostics.h MarkProblem: a line and the black
// box's last 30 s). F10: no game action, menu or panel of ours uses it (F2 metrics, F6/F7 in the F8 panel, F8, F9 the
// admin's camera, F12 screenshots, F5 only on the name page).
REXCVAR_DEFINE_STRING(keybind_mark_problem, "F10", "Input/Keybinds/Diagnostics",
                      "Mark a problem for the log (the last 30 seconds go into it, for a report)");
REXCVAR_DEFINE_STRING(keybind_chat_team, "Y", "Input/Keybinds/Chat", "Text chat to your team");
REXCVAR_DEFINE_STRING(keybind_chat_squad, "U", "Input/Keybinds/Chat", "Text chat to your squad");
REXCVAR_DECLARE(std::string, keybind_push_to_talk);
REXCVAR_DECLARE(std::string, bf_voice_mode);
REXCVAR_DECLARE(bool, bf_text_chat);

namespace bf1943 {
double NextLevelLoads();  // ours, auto_join.cpp: the next level loads, for so many seconds; or -1

bool GameMenuOpen();          // game_menu.cpp
bool InMatch();               // auto_join.cpp
void SeatKeysFrame();         // vehicle_binds.cpp: the seat keys (issue 80), read here with the chat's keys
ImFont* MenuFont(int which);  // game_menu.cpp: 0 bold, 1 semibold
float PerfOverlayBottom();    // perf_overlay.cpp
std::filesystem::path MenuUserDir();  // game_menu.cpp: the user folder (screenshots)
bool SquadColourChosen(uint8_t (&rgb)[3]);  // squad_colors.cpp: the Squad colour chosen (false: Radar green)

// Ours: where the box of a message ends, in lines of 720, for what stands under it (Rush). 0: there is none.
static float g_broadcast_bottom = 0;
static double g_broadcast_at = -10;
float BroadcastBottom() { return ImGui::GetTime() - g_broadcast_at < 0.1 ? g_broadcast_bottom : 0.0f; }

namespace {

// Rendering plan stage 1b item 8 (5 Dec 2026): a mark (F10) also saves a screenshot (the report form offers the
// newest of the last hour) and writes the renderer's counters at that moment, so a mark made when objects vanished
// shows what was on screen and which cause was counting.
void MarkExtras() {
  const std::filesystem::path user = MenuUserDir();
  const bool shot = !user.empty() && report::TakeScreenshot(user);
  const auto r = native_x_renderer::GetDiagnosticsTotals();
  REXLOG_INFO("BF mark: screenshot {}; renderer so far: {} pipelines ({} compiled here, {} failed); draws skipped {} "
              "translating, {} compiling, {} failed; in play {} pipelines built, {} / {} / {} skipped, {} waited; bad "
              "positions {}",
              shot ? "saved" : "not saved", r.pipelines, r.pipelines_slow, r.pipelines_failed, r.skipped_translating,
              r.skipped_compiling, r.skipped_failed, r.play_pipelines, r.play_skipped_translating,
              r.play_skipped_compiling, r.play_skipped_failed, r.play_waited, r.bad_constant_draws);
}

using comms::Channel;

// A key in the SDK's names (keybind_* values, as Settings > Controls writes them) as ImGui's.
ImGuiKey KeyFromName(const std::string& n) {
  if (n.size() == 1 && n[0] >= 'A' && n[0] <= 'Z') return ImGuiKey(ImGuiKey_A + (n[0] - 'A'));
  if (n.size() == 1 && n[0] >= '0' && n[0] <= '9') return ImGuiKey(ImGuiKey_0 + (n[0] - '0'));
  if (n.size() == 7 && n.rfind("Numpad", 0) == 0 && n[6] >= '0' && n[6] <= '9')
    return ImGuiKey(ImGuiKey_Keypad0 + (n[6] - '0'));
  if (n.size() >= 2 && n[0] == 'F' && std::isdigit(static_cast<unsigned char>(n[1]))) {
    const int f = std::atoi(n.c_str() + 1);
    if (f >= 1 && f <= 12) return ImGuiKey(ImGuiKey_F1 + (f - 1));
  }
  static const std::pair<const char*, ImGuiKey> kNamed[] = {
      {"Space", ImGuiKey_Space},          {"Return", ImGuiKey_Enter},       {"Backspace", ImGuiKey_Backspace},
      {"Tab", ImGuiKey_Tab},              {"Up", ImGuiKey_UpArrow},         {"Down", ImGuiKey_DownArrow},
      {"Left", ImGuiKey_LeftArrow},       {"Right", ImGuiKey_RightArrow},   {"Semicolon", ImGuiKey_Semicolon},
      {"Quote", ImGuiKey_Apostrophe},     {"Shift", ImGuiKey_LeftShift},    {"Control", ImGuiKey_LeftCtrl},
      {"Alt", ImGuiKey_LeftAlt},          {"CapsLock", ImGuiKey_CapsLock},  {"Backtick", ImGuiKey_GraveAccent},
      {"Minus", ImGuiKey_Minus},          {"Plus", ImGuiKey_Equal},         {"Comma", ImGuiKey_Comma},
      {"Period", ImGuiKey_Period},        {"Slash", ImGuiKey_Slash},        {"Backslash", ImGuiKey_Backslash},
      {"LBracket", ImGuiKey_LeftBracket}, {"RBracket", ImGuiKey_RightBracket}, {"Delete", ImGuiKey_Delete},
      {"Insert", ImGuiKey_Insert},        {"Home", ImGuiKey_Home},          {"End", ImGuiKey_End},
      {"PageUp", ImGuiKey_PageUp},        {"PageDown", ImGuiKey_PageDown},  {"NumpadEnter", ImGuiKey_KeypadEnter},
      {"NumpadPlus", ImGuiKey_KeypadAdd}, {"NumpadMinus", ImGuiKey_KeypadSubtract},
      {"NumpadStar", ImGuiKey_KeypadMultiply}, {"NumpadSlash", ImGuiKey_KeypadDivide}};
  for (const auto& [name, key] : kNamed)
    if (n == name) return key;
  return ImGuiKey_None;
}

// A bind ("B", or keys separated by commas): held, or pressed this frame. Mouse buttons by their SDK names.
template <typename F>
bool AnyKey(const std::string& bind, F&& test) {
  for (size_t at = 0; at <= bind.size();) {
    size_t comma = bind.find(',', at);
    if (comma == std::string::npos) comma = bind.size();
    std::string k = bind.substr(at, comma - at);
    at = comma + 1;
    while (!k.empty() && k.front() == ' ') k.erase(k.begin());
    while (!k.empty() && k.back() == ' ') k.pop_back();
    if (!k.empty() && test(k)) return true;
  }
  return false;
}
// A mouse button's ImGui number by its bind name (rex/ui keybinds.cpp), -1 for a key: the left, right, middle and the
// two side buttons, Mouse 4 and 5 (issue 14).
int MouseButtonOf(const std::string& k) {
  return k == "LMB" ? ImGuiMouseButton_Left : k == "RMB" ? ImGuiMouseButton_Right : k == "MMB" ? ImGuiMouseButton_Middle
       : k == "MB4" || k == "Mouse4" ? 3 : k == "MB5" || k == "Mouse5" ? 4 : -1;
}
bool BindDown(const std::string& bind) {
  return AnyKey(bind, [](const std::string& k) {
    if (const int b = MouseButtonOf(k); b >= 0) return ImGui::IsMouseDown(b);
    const ImGuiKey key = KeyFromName(k);
    return key != ImGuiKey_None && ImGui::IsKeyDown(key);
  });
}
bool BindPressed(const std::string& bind) {
  return AnyKey(bind, [](const std::string& k) {
    if (const int b = MouseButtonOf(k); b >= 0) return ImGui::IsMouseClicked(b);
    const ImGuiKey key = KeyFromName(k);
    return key != ImGuiKey_None && ImGui::IsKeyPressed(key, false);
  });
}

void AppendUtf8(std::string& s, unsigned c) {
  if (c < 0x80) s += char(c);
  else if (c < 0x800) s += char(0xC0 | (c >> 6)), s += char(0x80 | (c & 0x3F));
  else s += char(0xE0 | (c >> 12)), s += char(0x80 | ((c >> 6) & 0x3F)), s += char(0x80 | (c & 0x3F));
}
void PopUtf8(std::string& s) {
  while (!s.empty() && (static_cast<unsigned char>(s.back()) & 0xC0) == 0x80) s.pop_back();
  if (!s.empty()) s.pop_back();
}
std::string Printable(const std::string& s) {
  std::string out;
  for (char c : s) out += (static_cast<unsigned char>(c) < 0x20) ? ' ' : c;
  return out;
}

const char* ChannelLabel(Channel c) {
  return c == comms::kTeam ? TR("TEAM") : c == comms::kSquad ? TR("SQUAD") : TR("ALL");
}
ImU32 ChannelColor(Channel c, float alpha) {
  const int a = int(std::clamp(alpha, 0.0f, 1.0f) * 255);
  if (c == comms::kTeam) return IM_COL32(120, 180, 255, a);
  if (c == comms::kSquad) {  // the squad's brighter green, or the Squad colour chosen (squad_colors.cpp)
    if (uint8_t rgb[3]; SquadColourChosen(rgb)) return IM_COL32(rgb[0], rgb[1], rgb[2], a);
    return IM_COL32(90, 245, 100, a);
  }
  return IM_COL32(235, 235, 228, a);
}

// A mark's notice at the top of the screen for 3 s, so the player knows it was taken.
void DrawMarkNotice(ImGuiIO& io) {
  const int64_t at = bf1943::diagnostics::LastMarkUs();
  if (!at) return;
  const int64_t now = std::chrono::duration_cast<std::chrono::microseconds>(
                          std::chrono::steady_clock::now().time_since_epoch()).count();
  const double age = (now - at) / 1e6;
  if (age < 0 || age > 3) return;
  const float alpha = age > 2.5 ? float((3 - age) / 0.5) : 1.0f;
  const std::string text =
      TRF("MARKED FOR THE LOG ({}): Report an issue in the pause menu sends it", bf1943::diagnostics::Marks());
  ImDrawList* d = ImGui::GetForegroundDrawList();
  const float size = std::max(16.0f, io.DisplaySize.y / 45.0f);
  ImFont* font = ImGui::GetFont();
  const ImVec2 extent = font->CalcTextSizeA(size, FLT_MAX, 0, text.c_str());
  const ImVec2 at_px(io.DisplaySize.x * 0.5f - extent.x * 0.5f, io.DisplaySize.y * 0.06f);
  d->AddRectFilled(ImVec2(at_px.x - size * 0.6f, at_px.y - size * 0.3f),
                   ImVec2(at_px.x + extent.x + size * 0.6f, at_px.y + extent.y + size * 0.3f),
                   IM_COL32(0, 0, 0, int(170 * alpha)), size * 0.2f);
  d->AddText(font, size, at_px, IM_COL32(235, 235, 228, int(255 * alpha)), text.c_str());
}

class CommsOverlay final : public rex::ui::ImGuiDialog {
 public:
  explicit CommsOverlay(rex::ui::ImGuiDrawer* drawer) : ImGuiDialog(drawer) {}

 protected:
  void OnDraw(ImGuiIO& io) override {
    // The mark key works everywhere (menus, loading, play); not while typing a chat line.
    if (!comms::Typing() && BindPressed(REXCVAR_GET(keybind_mark_problem))) {
      const int before = bf1943::diagnostics::Marks();
      bf1943::diagnostics::MarkProblem();
      if (bf1943::diagnostics::Marks() != before) MarkExtras();
    }
    DrawMarkNotice(io);
    if (!DrawSkipped(io) && !bf::reborn::rush::draw_end(io))  // ours
      DrawBroadcast(io);  // over everything, our menus too: a restart's warning is for a player in the pause as well
    if (!InMatch() || GameMenuOpen()) {
      if (comms::Typing()) Close();
      comms::SetPushToTalk(false);
      return;
    }
    mute::DrawOverGame(io);  // the speakers over the game's own scoreboards (voice_mute.h)
    const bool typing = comms::Typing();
    comms::SetPushToTalk(!typing && REXCVAR_GET(bf_voice_mode) == "push" && BindDown(REXCVAR_GET(keybind_push_to_talk)));
    if (!typing && REXCVAR_GET(bf_text_chat)) {
      if (BindPressed(REXCVAR_GET(keybind_chat_all))) Open(comms::kAll);
      else if (BindPressed(REXCVAR_GET(keybind_chat_team))) Open(comms::kTeam);
      else if (BindPressed(REXCVAR_GET(keybind_chat_squad))) Open(comms::kSquad);
    } else if (typing) {
      Edit(io);
    }
    if (!typing) SeatKeysFrame();
    DrawChat(io);
  }

 private:
  Channel channel_ = comms::kAll;
  std::string text_;
  int opened_frame_ = -10;

  void Open(Channel c) {
    channel_ = c, text_.clear(), opened_frame_ = ImGui::GetFrameCount();
    comms::SetTyping(true);
  }
  void Close() {
    text_.clear();
    comms::SetTyping(false);
  }

  void Edit(ImGuiIO& io) {
    ImGuiContext& g = *ImGui::GetCurrentContext();
    g.PlatformImeData.WantTextInput = true;  // as the launcher's name page: the window takes typed text
    g.PlatformImeData.ViewportId = ImGui::GetMainViewport()->ID;
    if (ImGui::GetFrameCount() > opened_frame_ + 1) {  // not the key that opened it
      for (int i = 0; i < io.InputQueueCharacters.Size; ++i) {
        const unsigned c = io.InputQueueCharacters[i];
        if (c >= 0x20 && c != 0x7F && text_.size() < 120) AppendUtf8(text_, c);
      }
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Backspace)) PopUtf8(text_);
    if (paste::Pressed()) {  // paste_keys.h: io.KeyCtrl alone never saw Ctrl
      for (char c : paste::Text())
        if (text_.size() < 120 && static_cast<unsigned char>(c) >= 0x20) text_ += c;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Tab, false)) channel_ = Channel((channel_ + 1) % 3);
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) return Close();
    if (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false)) {
      std::string t = text_;
      while (!t.empty() && t.back() == ' ') t.pop_back();
      while (!t.empty() && t.front() == ' ') t.erase(t.begin());
      if (!t.empty()) comms::SendChat(channel_, t);
      Close();
    }
  }

  // A server broadcast (TekRantGaming, 13 Nov 2026: "shown in a box at the top center of the screen that's clear and
  // big enough to see it should remain on screen for 10s and play a sound when it appears"): a dark plate with a
  // coloured bar and what it is about (a game update, a restart, the server's own message), the words large, and a
  // line that runs out with its time. It slides in and fades out. The chime is the mixer's (comms.cpp).
  // Ours: a match that an admin skipped (F9). The game's end of round screen always names a winner, also where nobody has
  // lost a ticket yet. Its brush plate over that headline says what happened and what comes next, and the message's own
  // box stays away meanwhile. The plate's place is Santa's Air Raid's for a drawn round (xmas_coral_client.cpp).
  double skipped_at_ = -1000;
  std::string skipped_next_;
  bool DrawSkipped(ImGuiIO& io) {
    static constexpr std::string_view kSaid = "An admin ended this match.", kNext = " Next: ";
    std::string text;
    double age = 0;
    if (comms::CurrentBroadcast(&text, nullptr, &age, nullptr) && text.starts_with(kSaid)) {
      skipped_at_ = ImGui::GetTime() - age;
      skipped_next_ = text.substr(kSaid.size());
      if (skipped_next_.starts_with(kNext)) skipped_next_.erase(0, kNext.size());
      if (skipped_next_.ends_with('.')) skipped_next_.pop_back();
    }
    if (ImGui::GetTime() - skipped_at_ > 40 || NextLevelLoads() >= 0 || !InMatch() || GameMenuOpen() ||
        std::strcmp(diagnostics::SceneName(), "end of round") != 0) return false;
    namespace hud = xmas_hud;
    ImDrawList* d = ImGui::GetForegroundDrawList();
    const float W = io.DisplaySize.x, H = io.DisplaySize.y, k = std::min(W / 1280.0f, H / 720.0f);
    const float ox = 0.5f * (W - 1280.0f * k), oy = 0.5f * (H - 720.0f * k);
    const auto at = [&](float x, float y) { return ImVec2(ox + x * k, oy + y * k); };
    const ImVec2 q[4] = {at(436, 168), at(1290, 74), at(1296, 199), at(442, 230)};
    hud::PlateQuad(d, q, true);
    const ImVec2 mid = at(818, 164);
    const int first = d->VtxBuffer.Size;
    hud::Centred(d, hud::Face::kHeadline, 34 * k, mid.x, mid.y - 32 * k, hud::kGold, TR("MATCH SKIPPED!"), 1.5f * k, 560 * k);
    if (!skipped_next_.empty())
      hud::Centred(d, hud::Face::kText, 13 * k, mid.x, mid.y + 14 * k, hud::kWhite, TRF("Next map: {}", bf::reborn::rush::map_said(skipped_next_)), 0.4f * k, 520 * k);
    const float turn = std::atan2(96.0f - 168.0f, 1092.0f - 436.0f), cs = std::cos(turn), sn = std::sin(turn);
    for (int i = first; i < d->VtxBuffer.Size; ++i) {
      ImVec2& p = d->VtxBuffer[i].pos;
      const float x = p.x - mid.x, y = p.y - mid.y;
      p = ImVec2(mid.x + x * cs - y * sn, mid.y + x * sn + y * cs);
    }
    return true;
  }

  void DrawBroadcast(ImGuiIO& io) {
    std::string text;
    int kind = 0;
    double age = 0, seconds = 10;
    if (!comms::CurrentBroadcast(&text, &kind, &age, &seconds)) return;
    bf::reborn::resting_menu::playing();  // ours
    const float s = io.DisplaySize.y / 1080.0f;
    ImFont* bold = MenuFont(0) ? MenuFont(0) : ImGui::GetFont();
    ImFont* font = MenuFont(1) ? MenuFont(1) : ImGui::GetFont();
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const float size = (kind >= 4 ? 30.0f : 42.0f) * s, head = 20.0f * s, pad = 30.0f * s;
    // Its width from a 16:9 screen of this height: on 21:9 and 32:9 the box no longer runs across most of the screen.
    const float max_w = std::min(io.DisplaySize.x, io.DisplaySize.y * 16.0f / 9.0f) * (kind >= 4 ? 0.45f : 0.66f), wrap = max_w - 2 * pad;
    const ImVec2 ts = bold->CalcTextSizeA(size, FLT_MAX, wrap, text.c_str());
    const char* label = kind == 1   ? TR("GAME UPDATE")
                         : kind == 2 ? TR("SERVER RESTART")
                         : kind == 3 ? TR("MAINTENANCE")
                         : kind == 4 ? TR("YOUR STATS")
                         : kind == 5 ? TR("TEAMS")  // ours
                                     : TR("SERVER MESSAGE");
    const float w = std::max(std::max(ts.x, 520.0f * s) + 2 * pad, font->CalcTextSizeA(head, FLT_MAX, 0, label).x + 2 * pad);
    const float h = pad * 0.7f + head + 10.0f * s + ts.y + pad * 0.8f;
    const float in = float(std::clamp(age / 0.25, 0.0, 1.0)), out = float(std::clamp((seconds - age) / 0.5, 0.0, 1.0));
    const float alpha = std::min(in, out);
    // Its top is just under the game's own ticket bars and its row of capture point flags (they end near 152 of
    // 1080 lines), so neither is hidden while the message is up.
    const float top = bf::reborn::rush::on() ? bf::reborn::rush::kStripEnd * 1.5f + 9 : 172.0f;  // ours: Rush's stations and bases hang there
    const float x0 = (io.DisplaySize.x - w) * 0.5f, y0 = top * s - (1.0f - in) * 30.0f * s;
    g_broadcast_bottom = (top * s + h) * 720.0f / io.DisplaySize.y, g_broadcast_at = ImGui::GetTime();  // ours
    const ImU32 accent = kind == 2 ? IM_COL32(206, 62, 48, int(255 * alpha)) : kind == 1 ? IM_COL32(143, 179, 79, int(255 * alpha))
                         : kind >= 3 ? IM_COL32(217, 160, 58, int(255 * alpha))  // maintenance, stats: amber
                                     : IM_COL32(201, 183, 122, int(255 * alpha));
    dl->AddRectFilled(ImVec2(x0 + 4 * s, y0 + 5 * s), ImVec2(x0 + w + 4 * s, y0 + h + 5 * s), IM_COL32(0, 0, 0, int(110 * alpha)), 4 * s);
    dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x0 + w, y0 + h), IM_COL32(16, 18, 14, int(238 * alpha)), 4 * s);
    dl->AddRect(ImVec2(x0, y0), ImVec2(x0 + w, y0 + h), IM_COL32(241, 234, 211, int(70 * alpha)), 4 * s, 0, 1.5f * s);
    dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x0 + 8 * s, y0 + h), accent, 4 * s, ImDrawFlags_RoundCornersLeft);
    dl->AddText(font, head, ImVec2(x0 + pad, y0 + pad * 0.7f), accent, label);
    dl->AddText(bold, size, ImVec2(x0 + pad, y0 + pad * 0.7f + head + 10.0f * s), IM_COL32(241, 234, 211, int(255 * alpha)), text.c_str(),
                nullptr, wrap);
    // The time it has left, running out along the foot.
    const float left = float(std::clamp(1.0 - age / seconds, 0.0, 1.0));
    dl->AddRectFilled(ImVec2(x0 + 8 * s, y0 + h - 4 * s), ImVec2(x0 + 8 * s + (w - 8 * s) * left, y0 + h), accent);
  }

  void DrawChat(ImGuiIO& io) {  // (v0.11: IDialog::Draw is the UI system's)
    const float s = io.DisplaySize.y / 1080.0f;
    ImFont* bold = MenuFont(0) ? MenuFont(0) : ImGui::GetFont();
    ImFont* font = MenuFont(1) ? MenuFont(1) : ImGui::GetFont();
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const float size = 20.0f * s, line = 26.0f * s, x0 = 18.0f * s;
    float y = std::max(16.0f * s, PerfOverlayBottom() + 10.0f * s);
    // The lines' width as on a 16:9 screen of this height (the user, 22 Nov 2026: every screen to work on 21:9 and
    // 32:9; at 32:9 the chat ran 38% of the whole width across, about 1950 pixels at 5120x1440).
    const float wide = std::min(io.DisplaySize.x, io.DisplaySize.y * 16.0f / 9.0f);
    const float wrap = wide * 0.38f;
    const double now = comms::Now();
    const bool typing = comms::Typing();
    auto shadowed = [&](ImFont* f, ImVec2 at, ImU32 color, const std::string& t, float alpha) {
      const ImU32 shadow = IM_COL32(0, 0, 0, int(180 * alpha));
      dl->AddText(f, size, ImVec2(at.x + 1.5f * s, at.y + 1.5f * s), shadow, t.c_str(), nullptr, wrap);
      dl->AddText(f, size, at, color, t.c_str(), nullptr, wrap);
    };
    if (REXCVAR_GET(bf_text_chat)) {
      // Laid out first, so a faint dark panel can go behind the lines (the text stays readable over a bright sky).
      struct Laid {
        const comms::ChatLine* l;
        float alpha, height, body_x;
        std::string tag, who, body;
      };
      const std::vector<comms::ChatLine> recent = comms::RecentChat(typing ? 10 : 6);
      std::vector<Laid> laid;
      float total = 0, strongest = typing ? 1.0f : 0.0f;
      for (const comms::ChatLine& l : recent) {
        const double age = now - l.time;
        if (!typing && age > 12.0) continue;
        Laid d{&l, typing ? 1.0f : float(std::clamp(12.0 - age, 0.0, 2.0) / 2.0), line, x0, {}, {}, Printable(l.text)};
        if (!l.notice) {
          d.tag = std::string("[") + ChannelLabel(l.channel) + "] ";
          d.who = clan::Tagged(Printable(l.name)) + ": ";  // [TAG]Name: the clan tag the backend says
          d.body_x = x0 + bold->CalcTextSizeA(size, FLT_MAX, 0, d.tag.c_str()).x +
                     bold->CalcTextSizeA(size, FLT_MAX, 0, d.who.c_str()).x;
        }
        const float body_wrap = wrap - (d.body_x - x0);
        d.height = std::max(line, font->CalcTextSizeA(size, FLT_MAX, body_wrap, d.body.c_str()).y + 4 * s);
        total += d.height;
        strongest = std::max(strongest, d.alpha);
        laid.push_back(std::move(d));
      }
      const float typing_h = typing ? line + 26 * s : 0.0f;
      // Ours: in the narrow half of a split screen the kill messages and the ticket bar are where the lines are. In a match the
      // lines stand on the map there, with room for the names of who speaks between; the deploy screen has its buttons in that place.
      if (io.DisplaySize.x < io.DisplaySize.y * 1.25f && comms::InWorld() &&
          (bf::reborn::split_screen::first() || bf::reborn::split_screen::second()))
        y = std::max(172.0f * s, 866.0f * s - total - typing_h);
      if (!laid.empty() || typing)
        dl->AddRectFilled(ImVec2(x0 - 8 * s, y - 5 * s), ImVec2(x0 + wrap + 12 * s, y + total + typing_h + 1 * s),
                          IM_COL32(0, 0, 0, int(80 * strongest)), 5 * s);
      for (const Laid& d : laid) {
        const float alpha = d.alpha;
        if (d.l->notice) {
          shadowed(font, ImVec2(x0, y), IM_COL32(240, 210, 120, int(255 * alpha)), d.body, alpha);
          y += d.height;
          continue;
        }
        float x = x0;
        shadowed(bold, ImVec2(x, y), ChannelColor(d.l->channel, alpha), d.tag, alpha);
        x += bold->CalcTextSizeA(size, FLT_MAX, 0, d.tag.c_str()).x;
        if (clan::IsDevTag(clan::TagOf(Printable(d.l->name)))) {  // a developer's "[Dev]Name" cycles its colours
          const std::string tagged = d.who.substr(0, d.who.size() - 2);
          const float w = clan::DrawDevText(dl, bold, size, ImVec2(x, y), tagged, alpha, true);
          shadowed(bold, ImVec2(x + w, y), ChannelColor(d.l->channel, alpha), ": ", alpha);
        } else {
          shadowed(bold, ImVec2(x, y),
                   d.l->own ? IM_COL32(255, 225, 140, int(255 * alpha)) : ChannelColor(d.l->channel, alpha), d.who,
                   alpha);
        }
        const float body_wrap = wrap - (d.body_x - x0);
        dl->AddText(font, size, ImVec2(d.body_x + 1.5f * s, y + 1.5f * s), IM_COL32(0, 0, 0, int(180 * alpha)),
                    d.body.c_str(), nullptr, body_wrap);
        dl->AddText(font, size, ImVec2(d.body_x, y), IM_COL32(255, 255, 255, int(255 * alpha)), d.body.c_str(),
                    nullptr, body_wrap);
        y += d.height;
      }
      if (typing) {
        const std::string tag = std::string("[") + ChannelLabel(channel_) + "] ";
        const float tw = bold->CalcTextSizeA(size, FLT_MAX, 0, tag.c_str()).x;
        dl->AddRectFilled(ImVec2(x0 - 4 * s, y - 2 * s), ImVec2(x0 + wrap + 8 * s, y + line), IM_COL32(10, 12, 10, 210),
                          4 * s);
        dl->AddText(bold, size, ImVec2(x0, y), ChannelColor(channel_, 1), tag.c_str());
        // A long message shows its end (where the typing is), cut at the front.
        std::string shown = text_ + (std::fmod(ImGui::GetTime(), 1.0) < 0.55 ? "_" : " ");
        const float room = wrap - tw - 4 * s;
        bool cut = false;
        while (!shown.empty() && font->CalcTextSizeA(size, FLT_MAX, 0, ((cut ? "..." : "") + shown).c_str()).x > room) {
          shown.erase(shown.begin());
          while (!shown.empty() && (static_cast<unsigned char>(shown.front()) & 0xC0) == 0x80) shown.erase(shown.begin());
          cut = true;
        }
        dl->AddText(font, size, ImVec2(x0 + tw, y), IM_COL32(255, 255, 255, 255), ((cut ? "..." : "") + shown).c_str());
        y += line + 4 * s;
        dl->AddText(font, 15.0f * s, ImVec2(x0, y), IM_COL32(215, 215, 205, 230),
                    TR("Enter send   Tab channel   Esc close"));
        y += 22 * s;
      }
    }
    // Voice: who is speaking, and MIC while yours goes out.
    const std::vector<std::string> speaking = comms::Speaking();
    if (!speaking.empty() || comms::Transmitting()) {
      y += 4 * s;
      float x = x0;
      if (comms::Transmitting()) {
        dl->AddRectFilled(ImVec2(x, y + 2 * s), ImVec2(x + 44 * s, y + line - 2 * s), IM_COL32(60, 170, 70, 230), 3 * s);
        dl->AddText(bold, 16.0f * s, ImVec2(x + 7 * s, y + 4 * s), IM_COL32(255, 255, 255, 255), TR("MIC"));
        x += 54 * s;
      }
      for (const std::string& name : speaking) {
        dl->AddCircleFilled(ImVec2(x + 6 * s, y + line * 0.5f), 5 * s, IM_COL32(130, 225, 120, 255));
        const std::string shown = clan::Tagged(Printable(name));
        if (clan::IsDevTag(clan::TagOf(Printable(name))))
          clan::DrawDevText(dl, bold, size, ImVec2(x + 16 * s, y), shown, 1.0f, true);
        else
          shadowed(bold, ImVec2(x + 16 * s, y), IM_COL32(235, 235, 228, 255), shown, 1.0f);
        x += 26 * s + bold->CalcTextSizeA(size, FLT_MAX, 0, shown.c_str()).x;
        if (x > wide * 0.45f) break;
      }
    }
  }
};

}  // namespace

void CreateCommsOverlay(rex::ui::ImGuiDrawer* drawer) {
  new CommsOverlay(drawer);  // lives for the rest of the session
}

// A bind ("1", or keys separated by commas) pressed this frame (the UI thread only).
bool KeyBindPressed(const std::string& bind) { return BindPressed(bind); }

}  // namespace bf1943
