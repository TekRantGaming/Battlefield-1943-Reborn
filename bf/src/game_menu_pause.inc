// The pause in the new look, Version A1 (TekRantGaming, 12 Nov 2026: "Build it"), included inside GameMenu
// (game_menu.cpp) after game_menu_settings.inc. In place of the game's pause, as before (TekRantGaming, 10 Nov 2026: a
// replacement whose rows do what they say, by the game's own commands): the match goes on behind, darkened; the rows
// in a column at the left under PAUSED in the game's own lettering; the field report card at the right (the server,
// its map and movement, the time in the field, the squad, the comms with their keys, the last chat lines, a private
// match's reach); Exit Game and Redeploy (the game's suicide) ask first; My Squad finds an open squad or leaves it.
// Settings opens the settings page (game_menu_settings.inc) and comes back here. The mockup (runs\ui-designs, build2.py a1_pause) is
// 1920 x 1080; sizes here are its at 720 lines, on the Stage.

  double match_began_ = -1;  // the match's first frame (UpdateWalk): the field report's time in the field

  // The server joined, from the list (null while it is not listed).
  const ServerInfo* JoinedServer(std::vector<ServerInfo>& keep) {
    keep = list_.servers();
    for (const ServerInfo& sv : keep)
      if (!joined_gid_.empty() && sv.gid == joined_gid_) return &sv;
    return nullptr;
  }

  // A card over the field with a question: the eyebrow, the title in the game's lettering, the text, a green button
  // (`yes`, its button) and a paper one (`no`, its button). Returns 1 for the first, 0 for the second, -1 for neither.
  int PauseCard(ImDrawList* d, ImGuiIO& io, const Stage& st, const Input& in, bool opened_now, const std::string& eyebrow,
                const std::string& title, const std::string& text, const std::string& yes, kit::Button yes_button,
                const std::string& no, kit::Button no_button) {
    const kit::Fonts& f = kit::GetFonts();
    d->AddRectFilled(ImVec2(0, 0), io.DisplaySize, IM_COL32(6, 7, 5, 120));
    const ImVec2 a = st.P(540, 240), b = st.P(1160, 470);
    kit::PaperArt(d, a, b);
    d->AddRectFilled(a, ImVec2(a.x + st(5), b.y), kit::kStamp);
    kit::Spaced(d, f.typed, st(10), ImVec2(a.x + st(28), a.y + st(22)), kit::kInkSection, eyebrow, st(2));
    kit::GameText(d, kit::GameFont::kHeadline, st(28), ImVec2(a.x + st(28), a.y + st(40)), kit::kInk, title);
    kit::Wrapped(d, f.ui, st(13.75f), ImVec2(a.x + st(28), a.y + st(88)), kit::kInk, text, b.x - a.x - st(56));
    const float yw = kit::GameTextWidth(kit::GameFont::kText, st(14), yes, st(1)) + st(70);
    const ImVec2 y0(a.x + st(28), b.y - st(66)), y1(y0.x + yw, b.y - st(26));
    const float nw = kit::GameTextWidth(kit::GameFont::kText, st(14), no, st(1)) + st(70);
    const ImVec2 n0(y1.x + st(14), y0.y), n1(n0.x + nw, y1.y);
    const bool yes_click = GreenButton(d, st, y0, y1, yes_button, yes);
    const bool nh = ImGui::IsMouseHoveringRect(n0, n1);
    d->AddRectFilled(n0, n1, nh ? kit::kPaperLight : kit::kPaperDim);
    d->AddRect(n0, n1, kit::kBorder, 0, 0, 1.0f);
    const float gw = kit::Glyph(d, PromptStyle(), no_button, KeyFor(no_button), ImVec2(n0.x + st(12), (n0.y + n1.y) * 0.5f), st(20));
    kit::GameText(d, kit::GameFont::kText, st(14), ImVec2(n0.x + st(12) + gw + st(10), n0.y + (st(40) - st(14)) * 0.5f), kit::kInk, no,
                  st(1));
    auto pressed = [&in](kit::Button bt) {
      return bt == kit::Button::kA ? in.accept : bt == kit::Button::kB ? in.back : bt == kit::Button::kX ? in.x : bt == kit::Button::kY ? in.y : false;
    };
    // The A that opened the card this frame is not its answer (the old pause: YES on Exit Game).
    if (yes_click || (pressed(yes_button) && !(opened_now && yes_button == kit::Button::kA))) return 1;
    if ((nh && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) || pressed(no_button) || (no_button != kit::Button::kB && in.back)) return 0;
    return -1;
  }

  // Ours: the map that is played. The one the player joined for was named, so the name was wrong after every change of map
  // and when the server list was behind. The level itself says which of the four it is; the list and the join only add the
  // name of a map made from it (Wake Island Frozen) or of a custom map.
  std::string MapPlayed(const ServerInfo* sv) {
    const std::string level = MapOfLevel(), custom = maps::LoadedMapId();
    for (const std::string& name : {sv ? sv->map : std::string(), joining_map_})
      if (!custom.empty() ? !name.empty() && MapIndexOf(name) < 0 : !level.empty() && (name == level || name.rfind(level + " ", 0) == 0)) return name;
    return !custom.empty() ? custom : !level.empty() ? level : joining_map_.empty() ? "Wake Island" : joining_map_;
  }

  // The field report: the server, its map and movement, the time in the field, the squad, the comms and their keys,
  // the last chat lines, a private match hosted here.
  static constexpr const char* kPausePages[3] = {"map", "field report", "medals"};
  void FieldReport(ImDrawList* d, const Stage& st, const Input& in, const ServerInfo* sv, const std::string& map, int minutes,
                   ImVec2 a, ImVec2 b) {
    const kit::Fonts& f = kit::GetFonts();
    kit::PaperArt(d, a, b);
    const float x = a.x + st(20), x1 = b.x - st(20), wrap = x1 - x;
    float y = a.y + st(18);
    const std::string server = sv ? sv->name : joining_.empty() ? TR("This server") : joining_;
    std::string eyebrow = TRF("FIELD REPORT \xC2\xB7 {}", Upper(server.substr(0, 30)));
    eyebrow += fmt::format(" \xC2\xB7 {}HZ", sv ? sv->Tick() : TickRate());  // 0.4.2: the match's tick rate after its name
    if (sv) eyebrow += std::string(" \xC2\xB7 ") + (sv->official ? TR("REBORN") : TR("COMMUNITY"));
    kit::Spaced(d, f.typed, st(10), ImVec2(x, y), kit::kInkSection, eyebrow, st(2));
    y += st(22);
    kit::GameText(d, kit::GameFont::kHeadline, st(24), ImVec2(x, y), kit::kInk, Upper(map));
    y += st(24) + st(8);
    std::string line;
    if (sv) line = TRF("{} / {} PLAYERS", sv->players, sv->max_players) + " \xC2\xB7 ";
    line += TRF("{} MIN IN THE FIELD", minutes);
    kit::Spaced(d, f.typed, st(9.5f), ImVec2(x, y), kit::kInkSection, line, st(1.5f));
    y += st(22);
    auto rule = [&](const char* head) {
      d->AddLine(ImVec2(x, y), ImVec2(x1, y), kit::kRule, 1.0f);
      y += st(10);
      kit::Spaced(d, f.typed, st(10), ImVec2(x, y), kit::kInkSection, head, st(2));
      y += st(18);
    };
    // The squad (comms.h: the game's own squad number, read with the pad).
    rule(TR("YOUR SQUAD"));
    const int squad = comms::Squad();
    kit::AddText(d, f.ui_bold, st(13.75f), ImVec2(x, y), kit::kInk,
               squad > 0 ? TRF("{} squad", squads::Shown(comms::Team(), squad - 1)).c_str() : TR("Not in a squad"));
    kit::AddText(d, f.ui, st(12), ImVec2(x, y + st(17)), kit::kInkFaint,
               squad > 0 ? TR("My Squad leaves it; your squad mates are spawn points.")
                         : TR("My Squad finds an open one: spawn on your squad mates."));
    y += st(36);
    // The comms: the voice mode and its key, the text chat's keys.
    rule(TR("COMMS"));
    {
      const std::string voice = Cvar("bf_voice_mode");
      const std::string ptt = Cvar("keybind_push_to_talk");
      const std::string vt = voice == "push" ? TRF("VOICE: PUSH TO TALK, HOLD {}", Upper(ptt.empty() ? "B" : ptt))
                             : voice == "open" ? TR("VOICE: OPEN MIC") : TR("VOICE OFF");
      float cx = x;
      cx += Chip(d, st, ImVec2(cx, y), st(18), vt, voice == "off" ? kit::kPaperDim : kit::kStrip, voice == "off" ? kit::kInkFaint : kit::kStripText,
                 voice == "off") + st(6);
      if (Truthy(Cvar("bf_text_chat"))) {
        const std::pair<std::string, const char*> keys[] = {{Cvar("keybind_chat_all"), N_("ALL")}, {Cvar("keybind_chat_team"), N_("TEAM")},
                                                            {Cvar("keybind_chat_squad"), N_("SQUAD")}};
        for (const auto& [k, name] : keys) {
          const std::string t = Upper(k.empty() ? "?" : k) + " " + TR(name);
          if (cx + ChipWidth(st, t) > x1) break;
          cx += Chip(d, st, ImVec2(cx, y), st(18), t, kit::kPaper, kit::kInk, true) + st(6);
        }
      } else {
        Chip(d, st, ImVec2(cx, y), st(18), TR("TEXT CHAT OFF"), kit::kPaperDim, kit::kInkFaint, true);
      }
      if (!comms::Connected()) {
        y += st(24);
        kit::Spaced(d, f.typed, st(8.75f), ImVec2(x, y), kit::kStamp, TR("THE SERVER'S CHAT RELAY HAS NOT ANSWERED YET"), st(1.5f));
        y += st(4);
      }
      y += st(28);
    }
    // The last chat lines (the newest last), the channel in its colour.
    {
      const std::vector<comms::ChatLine> lines = comms::RecentChat(4);
      if (lines.empty()) {
        kit::Spaced(d, f.typed, st(9.5f), ImVec2(x, y), kit::kInkSection, TR("NO CHAT YET THIS MATCH"), st(1.5f));
        y += st(18);
      }
      for (const comms::ChatLine& l : lines) {
        const ImU32 col = l.notice ? kit::kInkSection : l.channel == comms::kSquad ? kit::kGreenDark : l.channel == comms::kTeam ? IM_COL32(30, 70, 150, 255) : kit::kInk;
        const std::string tag = l.channel == comms::kSquad ? std::string(TR("[Squad]")) + " "
                                : l.channel == comms::kTeam ? std::string(TR("[Team]")) + " "
                                                            : std::string();
        const std::string head = l.notice ? "" : tag + l.name + ": ";
        const float hw = kit::TextWidth(f.ui_bold, st(12), head);
        kit::AddText(d, f.ui_bold, st(12), ImVec2(x, y), col, head.c_str());
        kit::AddText(d, f.ui, st(12), ImVec2(x + hw, y), kit::kInk, l.text.c_str(), nullptr, wrap - hw);
        y += st(15);
      }
    }
    // A private match hosted on this PC: its players, its reach, the address for friends (Y copies it).
    if (pm_hosting_ && pm_joining_ && !pm_offline_) {  // (ours: nobody can join a match of Offline with Bots)
      const bf1943::PrivateMatchStatus& pm = pm_status_;
      y += st(4);
      rule((pm.players == 1 ? TRF("HOSTED ON THIS PC \xC2\xB7 {} PLAYER", pm.players)
                            : TRF("HOSTED ON THIS PC \xC2\xB7 {} PLAYERS", pm.players)).c_str());
      const std::string reach = pm.reachable == "true"    ? std::string(TR("Friends outside your home can reach it."))
                                : pm.reachable == "false" ? TRF("Friends outside your home cannot reach it yet: open UDP {} on your router.", pm.port)
                                                          : TRF("Friends on the internet need UDP {} open on your router.", pm.port);
      y += kit::Wrapped(d, f.ui, st(12), ImVec2(x, y), kit::kInk, reach + " " + TR("They join with Direct connect in the server browser."),
                        wrap) + st(8);
      const bool copied = ImGui::GetTime() - pm_copied_at_ < 3;
      const float gw = kit::Glyph(d, PromptStyle(), kit::Button::kY, KeyFor(kit::Button::kY), ImVec2(x, y + st(10)), st(20));
      kit::Spaced(d, f.ui_bold, st(10.25f), ImVec2(x + gw + st(8), y + st(4)), copied ? kit::kGreenDark : kit::kInk,
                  copied ? TR("ADDRESS COPIED: SEND IT TO YOUR FRIENDS") : TR("COPY THE ADDRESS FOR FRIENDS"), st(1.2f));
      if (in.y) CopyPrivateAddress();
    }
  }

  // The SMG's sight sliders (0.4.2, with Settings > Gameplay > Sight alignment on and an SMG in the hands): in place
  // of the map and the report, the match undimmed behind them and the aim held, so the gun is seen moving. Each slider
  // follows the mouse while its button is down; the values are the gun's own and saved (fov.cpp).
  int sight_drag_ = -1;
  // Whether the sight alignment is being tuned: an internal build's only (BF_INTERNAL_TOOLS; never a release's).
  bool SightTuning() {
#if defined(BF_INTERNAL_TOOLS)
    return Truthy(Cvar("bf_smg_sight_tune")) && Truthy(Cvar("bf_smg_sights"));
#else
    return false;
#endif
  }
  bool SightSliders(ImDrawList* d, ImGuiIO& io, const Stage& st) {
    double v[6];
    const std::string gun = SightTuning() ? SmgSightTuneGun(v) : std::string();
    g_smg_tune_hold.store(!gun.empty(), std::memory_order_relaxed);
    if (gun.empty()) {
      sight_drag_ = -1;
      return false;
    }
    const kit::Fonts& f = kit::GetFonts();
    const ImVec2 a = st.P(880, 93), b = st.P(1232, 470);
    kit::PaperArt(d, a, b);
    const float x = a.x + st(18), x1 = b.x - st(18);
    float y = a.y + st(16);
    kit::Spaced(d, f.typed, st(8), ImVec2(x, y), kit::kInkSection, "SIGHT ALIGNMENT \xC2\xB7 " + Upper(gun), st(2));
    y += st(20);
    y += kit::Wrapped(d, f.ui, st(10.5f), ImVec2(x, y), kit::kInk,
                      "Drag a slider until the front post's tip sits in the middle of the view. The aim is held "
                      "while this is open. Saved for this gun.", x1 - x) + st(10);
    struct Row {
      const char* name;
      double lo, hi;
      const char* unit;
      int digits;
    };
    static const Row kRows[6] = {{"Left / right", -0.15, 0.15, "m", 4}, {"Down / up", -0.10, 0.10, "m", 4},
                                 {"Zoom (back / forward)", -0.25, 0.35, "m", 3}, {"Yaw (turn)", -15, 15, "deg", 2},
                                 {"Pitch (tilt)", -15, 15, "deg", 2},  {"Roll", -15, 15, "deg", 2}};
    if (!io.MouseDown[0]) sight_drag_ = -1;
    bool changed = false;
    for (int i = 0; i < 6; ++i) {
      const Row& r = kRows[i];
      const std::string value = fmt::format("{:+.{}f} {}", v[i], r.digits, r.unit);
      kit::AddText(d, f.ui_bold, st(11), ImVec2(x, y), kit::kInk, r.name);
      kit::AddText(d, f.ui_bold, st(11), ImVec2(x1 - kit::TextWidth(f.ui_bold, st(11), value), y), kit::kInk, value.c_str());
      const float ty = y + st(26);
      const ImVec2 t0(x, ty - st(9)), t1(x1, ty + st(9));
      if (ImGui::IsMouseHoveringRect(t0, t1) && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) sight_drag_ = i;
      if (sight_drag_ == i) {
        const double at = std::clamp(double((io.MousePos.x - x) / (x1 - x)), 0.0, 1.0);
        const double next = r.lo + (r.hi - r.lo) * at;
        if (std::abs(next - v[i]) > 1e-6) v[i] = next, changed = true;
      }
      const float fx = x + (x1 - x) * float(std::clamp((v[i] - r.lo) / (r.hi - r.lo), 0.0, 1.0));
      const float zx = x + (x1 - x) * float((0.0 - r.lo) / (r.hi - r.lo));
      d->AddRectFilled(ImVec2(x, ty - st(1.5f)), ImVec2(x1, ty + st(1.5f)), kit::kRule);
      d->AddRectFilled(ImVec2(zx - 1, ty - st(5)), ImVec2(zx + 1, ty + st(5)), kit::kInkFaint);  // zero
      d->AddRectFilled(ImVec2(fx - st(3), ty - st(8)), ImVec2(fx + st(3), ty + st(8)), sight_drag_ == i ? kit::kStamp : kit::kInk);
      y += st(46);
    }
    // Reset: the built in values.
    const ImVec2 r0(x, y), r1(x + st(120), y + st(24));
    const bool over = ImGui::IsMouseHoveringRect(r0, r1);
    d->AddRectFilled(r0, r1, over ? kit::kPaperLight : kit::kPaperDim);
    d->AddRect(r0, r1, kit::kBorder, 0, 0, 1.0f);
    kit::AddText(d, f.ui_bold, st(10.5f), ImVec2(r0.x + st(12), r0.y + (st(24) - st(10.5f) * 1.45f) * 0.5f), kit::kInk, "Reset this gun");
    const bool reset = over && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
    if (changed || reset) SmgSightTuneSet(v, reset);
    return true;
  }

  // The flag hold's sliders (an internal build's only): while the player carries the flag in first person, the arms'
  // and pole's pose (ctf_pose.cpp kHoldDefault) changed live, kept in bf_ctf_hold until copied into the defaults.
  int hold_drag_ = -1;
  bool HoldTuning() {
#if defined(BF_INTERNAL_TOOLS)
    return CtfHoldTuneShown();
#else
    return false;
#endif
  }
  bool HoldSliders(ImDrawList* d, ImGuiIO& io, const Stage& st) {
#if defined(BF_INTERNAL_TOOLS)
    if (!HoldTuning()) {
      hold_drag_ = -1;
      return false;
    }
    struct Row {
      const char* name;
      double lo, hi;
      const char* unit;
      int digits;
    };
    static const Row kRows[] = {{"Hand left / right", -0.05, 0.30, "m", 3},     {"Hand down / up", -0.30, 0.10, "m", 3},
                                {"Hand near / far", 0.15, 0.60, "m", 3},        {"Pole lean left / right", -1.0, 1.5, "", 2},
                                {"Pole lean back / forward", -1.0, 1.0, "", 2}, {"Hand roll about the pole", -90, 90, "deg", 1},
                                {"Left hand down the pole", 0.10, 0.60, "m", 2},    {"Held this far up the pole", 0.2, 1.6, "m", 2},
                                {"More knuckle curl", -60, 60, "deg", 0},           {"More middle joint curl", -60, 60, "deg", 0},
                                {"More last joint curl", -60, 60, "deg", 0}};
    constexpr int n = int(std::size(kRows));
    if (CtfHoldTuneCount() != n) return false;
    double v[n];
    CtfHoldTuneGet(v);
    const kit::Fonts& f = kit::GetFonts();
    const ImVec2 a = st.P(880, 60), b = st.P(1232, 668);
    kit::PaperArt(d, a, b);
    const float x = a.x + st(18), x1 = b.x - st(18);
    float y = a.y + st(14);
    kit::Spaced(d, f.typed, st(8), ImVec2(x, y), kit::kInkSection, "FLAG HOLD \xC2\xB7 FIRST PERSON", st(2));
    y += st(18);
    y += kit::Wrapped(d, f.ui, st(10), ImVec2(x, y), kit::kInk,
                      "Drag a slider and watch the hand and pole behind. Kept for this build; when it looks right the "
                      "values become the defaults.", x1 - x) + st(6);
    if (!io.MouseDown[0]) hold_drag_ = -1;
    bool changed = false;
    for (int i = 0; i < n; ++i) {
      const Row& r = kRows[i];
      const std::string value = fmt::format("{:+.{}f} {}", v[i], r.digits, r.unit);
      kit::AddText(d, f.ui_bold, st(10.5f), ImVec2(x, y), kit::kInk, r.name);
      kit::AddText(d, f.ui_bold, st(10.5f), ImVec2(x1 - kit::TextWidth(f.ui_bold, st(10.5f), value), y), kit::kInk, value.c_str());
      const float ty = y + st(22);
      const ImVec2 t0(x, ty - st(8)), t1(x1, ty + st(8));
      if (ImGui::IsMouseHoveringRect(t0, t1) && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) hold_drag_ = i;
      if (hold_drag_ == i) {
        const double at = std::clamp(double((io.MousePos.x - x) / (x1 - x)), 0.0, 1.0);
        const double next = r.lo + (r.hi - r.lo) * at;
        if (std::abs(next - v[i]) > 1e-6) v[i] = next, changed = true;
      }
      const float fx = x + (x1 - x) * float(std::clamp((v[i] - r.lo) / (r.hi - r.lo), 0.0, 1.0));
      d->AddRectFilled(ImVec2(x, ty - st(1.5f)), ImVec2(x1, ty + st(1.5f)), kit::kRule);
      d->AddRectFilled(ImVec2(fx - st(3), ty - st(7)), ImVec2(fx + st(3), ty + st(7)), hold_drag_ == i ? kit::kStamp : kit::kInk);
      y += st(38);
    }
    const ImVec2 r0(x, y + st(4)), r1(x + st(140), y + st(28));
    const bool over = ImGui::IsMouseHoveringRect(r0, r1);
    d->AddRectFilled(r0, r1, over ? kit::kPaperLight : kit::kPaperDim);
    d->AddRect(r0, r1, kit::kBorder, 0, 0, 1.0f);
    kit::AddText(d, f.ui_bold, st(10.5f), ImVec2(r0.x + st(12), r0.y + (st(24) - st(10.5f) * 1.45f) * 0.5f), kit::kInk,
               "Reset to the defaults");
    const bool reset = over && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
    if (changed || reset) CtfHoldTuneSet(v, reset);
    return true;
#else
    (void)d, (void)io, (void)st;
    return false;
#endif
  }

  // The Squads card (docs/SQUADS.md), My Squad's on a server that manages squads: the side's squads, the player's own
  // with the leader's tools, the players to invite, an ask or invitation to answer, and Start a new squad. Up and down
  // choose a row, A (or a click) does its first action, X its second (remove, decline, private), B closes it.
  int squads_row_ = 0;
  void SquadsCard(ImDrawList* d, ImGuiIO& io, const Stage& st, const Input& in, bool opened_now) {
    const kit::Fonts& f = kit::GetFonts();
    d->AddRectFilled(ImVec2(0, 0), io.DisplaySize, IM_COL32(6, 7, 5, 120));
    const squads::View v = squads::Current();
    const std::vector<squads::Entry> rows = squads::Entries(v);
    const ImVec2 a = st.P(440, 84), b = st.P(1180, 650);
    kit::PaperArt(d, a, b);
    d->AddRectFilled(a, ImVec2(a.x + st(5), b.y), kit::kStamp);
    kit::Spaced(d, f.typed, st(10), ImVec2(a.x + st(28), a.y + st(20)), kit::kInkSection,
                squads::ArranSides() ? (v.team == 2 ? TR("GERMAN SQUADS") : TR("BRITISH SQUADS")) : v.team == 2 ? TR("JAPANESE SQUADS") : TR("US SQUADS"), st(2));
    kit::GameText(d, kit::GameFont::kHeadline, st(26), ImVec2(a.x + st(28), a.y + st(36)), kit::kInk,
                  v.squad >= 0 ? TRF("YOUR SQUAD: {}", squads::Shown(v.team, v.squad)) : TR("NOT IN A SQUAD"));
    const int n = int(rows.size());
    if (n > 0) {
      if (in.up) squads_row_ = (squads_row_ + n - 1) % n;
      if (in.down) squads_row_ = (squads_row_ + 1) % n;
    }
    squads_row_ = std::clamp(squads_row_, 0, std::max(0, n - 1));
    const float row_h = st(44), top = a.y + st(80), bottom = b.y - st(56);
    const int visible = std::max(1, int((bottom - top) / row_h));
    const int first = std::clamp(squads_row_ - visible + 1, 0, std::max(0, n - visible));
    int act = -1;
    bool second = false;
    float y = top;
    for (int i = first; i < n && i < first + visible; ++i, y += row_h) {
      const squads::Entry& e = rows[size_t(i)];
      const ImVec2 r0(a.x + st(20), y), r1(b.x - st(20), y + row_h - st(3));
      const bool sel = i == squads_row_, hover = ImGui::IsMouseHoveringRect(r0, r1);
      if (hover && io.MouseDelta.x + io.MouseDelta.y != 0) squads_row_ = i;
      d->AddRectFilled(r0, r1, sel ? kit::kPaperLight : (e.own || e.prompt) ? kit::kPaperCard : kit::kPaperDim);
      if (sel) d->AddRectFilled(r0, ImVec2(r0.x + st(4), r1.y), kit::kStamp);
      const std::string title = e.title + (e.locked ? std::string("  ·  ") + TR("PRIVATE") : std::string());
      kit::AddText(d, f.ui_bold, st(15), ImVec2(r0.x + st(16), r0.y + st(4)), kit::kInk, title.c_str());
      d->PushClipRect(r0, ImVec2(r1.x - st(260), r1.y), true);
      kit::AddText(d, f.ui, st(11.5f), ImVec2(r0.x + st(16), r0.y + st(23)), kit::kInkFaint, e.detail.c_str());
      d->PopClipRect();
      // The actions at the right, with their buttons on the chosen row; each is a click too.
      float x = r1.x - st(14);
      const float my = (r0.y + r1.y) * 0.5f;
      const struct {
        uint8_t op;
        const std::string& label;
        kit::Button button;
        bool is_x;
      } acts[] = {{e.a_op, e.a_label, kit::Button::kA, false}, {e.x_op, e.x_label, kit::Button::kX, true}};
      for (const auto& ac : acts) {
        if (!ac.op) continue;
        const float lw = kit::TextWidth(f.ui_bold, st(12.5f), ac.label);
        const float gw = sel ? kit::Glyph(d, PromptStyle(), ac.button, KeyFor(ac.button), ImVec2(0, 0), st(18), false) + st(6) : 0;
        x -= lw + gw;
        const ImVec2 t0(x, my - st(9)), t1(x + lw + gw, my + st(9));
        const bool over = ImGui::IsMouseHoveringRect(t0, t1);
        if (sel) kit::Glyph(d, PromptStyle(), ac.button, KeyFor(ac.button), ImVec2(x, my), st(18));
        kit::AddText(d, f.ui_bold, st(12.5f), ImVec2(x + gw, my - st(8)), over ? kit::kGreen : sel ? kit::kInk : kit::kInkSection,
                   ac.label.c_str());
        if (over && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) act = i, second = ac.is_x;
        x -= st(22);
      }
      if (act < 0 && hover && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && e.a_op) act = i, second = false;
    }
    if (n == 0)
      kit::AddText(d, f.ui, st(13), ImVec2(a.x + st(28), top), kit::kInkFaint, TR("Your team is not known yet."));
    if (std::string notice; squads::LastNotice(&notice)) {
      const float w = kit::TextWidth(f.ui_bold, st(12.5f), notice) + st(24);
      const ImVec2 n0(a.x + st(20), b.y - st(48)), n1(n0.x + w, n0.y + st(24));
      d->AddRectFilled(n0, n1, kit::kStrip);
      kit::AddText(d, f.ui_bold, st(12.5f), ImVec2(n0.x + st(12), n0.y + st(4)), kit::kStripText, notice.c_str());
    }
    if (n > 0 && in.accept && !opened_now) act = squads_row_, second = false;
    if (n > 0 && in.x) act = squads_row_, second = true;
    if (act >= 0 && act < n) squads::Act(rows[size_t(act)], second);
  }

  // ---- the pause in the new UI (docs/UI-REVAMP.md; the approved mockup ui-themes/out/v2_pause.png): a dark film
  // column at the left with the match at its top and the rows (Resume the yellow first, the lesser rows under a rule,
  // Exit and Redeploy in red last), the map or the field report on a film card at the right under LB and RB.
  void PauseNewUi(ImDrawList* d, ImGuiIO& io, Input& in, const Stage& st, const Stage& lst, const Stage& rst, const ServerInfo* sv,
                  const std::string& map, int minutes) {
    namespace fm = kit::film;
    const kit::Fonts& f = kit::GetFonts();
    const ImVec2 sz = io.DisplaySize;
    const int count = int(std::size(kPauseRows));
    const float cx1 = lst.P(432, 0).x;
    {  // the column: warm film over the match, darker at the left, its edge a faint rule
      d->AddRectFilledMultiColor(ImVec2(0, 0), ImVec2(cx1, sz.y), IM_COL32(24, 21, 17, 238), IM_COL32(30, 26, 21, 222),
                                 IM_COL32(30, 26, 21, 222), IM_COL32(24, 21, 17, 238));
      kit::Fibre(d, ImVec2(0, 0), ImVec2(cx1, sz.y), st.u, 0.05f);
      d->AddRectFilled(ImVec2(cx1 - 1, 0), ImVec2(cx1, sz.y), fm::kEdge);
    }
    // ---- the match: its kind, the server, the map, the time and the players
    {
      float x = lst.P(56, 0).x;
      const float y = lst.P(0, 38).y;
      const bool reborn = pm_hosting_ ? OwnHour() != JoinHour::kOriginal : sv && sv->reborn_ops;  // ours: a match of one's own has no such line
      d->AddRectFilled(ImVec2(x, y + st(3.5f)), ImVec2(x + st(6), y + st(9.5f)), reborn ? fm::kCyan : kit::glass::kYellow, st(1));
      x += st(10);
      std::string kind = reborn ? TR("Reborn Operations") : TR("Classic");
      if (bf::reborn::rush::map_of(bf1943::LastLevelFolder())) kind += " \xC2\xB7 " + std::string(TR("Rush"));  // ours
      else if (bf::reborn::arran::is_large(bf1943::LastLevelFolder())) kind += " \xC2\xB7 " + std::string(TR("Large Conquest"));  // the map's name does not say it
      kit::PixelText(d, f.ui_bold, st(11), ImVec2(x, y), fm::kText, kind.c_str());
      x += kit::TextWidth(f.ui_bold, st(11), kind) + st(10);
      if (sv) {
        d->PushClipRect(ImVec2(x, y - st(2)), ImVec2(cx1 - st(24), y + st(16)), true);
        kit::PixelText(d, f.ui, st(11), ImVec2(x, y), fm::kText2, sv->name.c_str());
        d->PopClipRect();
      }
      float ms = st(45);
      if (const float w = kit::TextWidth(f.ui_bold, ms, map); w > cx1 - lst.P(56, 0).x - st(24)) ms *= (cx1 - lst.P(56, 0).x - st(24)) / w;
      if (kit::kFieldGlass && kit::GameFontReady(kit::GameFont::kHeadline)) {  // version B: the brush
        float cap = st(30);
        const float room = cx1 - lst.P(56, 0).x - st(24);
        if (const float w = kit::GameTextWidth(kit::GameFont::kHeadline, cap, Upper(map)); w > room) cap *= room / w;
        kit::GameText(d, kit::GameFont::kHeadline, cap, ImVec2(lst.P(56, 0).x, lst.P(0, 62).y), fm::kText, Upper(map));
      } else {
        kit::PixelText(d, f.ui_bold, ms, lst.P(54, 52), fm::kText, map.c_str());
      }
      std::string line = minutes == 1 ? TRF("{} min in the field", minutes) : TRF("{} min in the field", minutes);
      if (sv && sv->max_players > 0) line += " \xC2\xB7 " + TRF("{} of {} players", sv->players, sv->max_players);
      kit::PixelText(d, kit::BodyFont(), st(11.5f), lst.P(56, 110), fm::kText2, line.c_str());
    }
    // The prompts first: a click on one is that button's press for the rest of the frame.
    Prompts(d, lst, lst.P(43, 670),
            {{kit::Button::kA, TR("SELECT")}, {kit::Button::kB, pause_confirm_ >= 0 ? TR("BACK") : TR("RESUME")},
             {kit::Button::kY, TR("SCOREBOARD")}},
            in, 14);
    {  // the warning over them
      const ImVec2 w(lst.P(56, 0).x, lst.P(0, 641).y);
      d->AddTriangleFilled(ImVec2(w.x + st(6), w.y), ImVec2(w.x, w.y + st(10.5f)), ImVec2(w.x + st(12), w.y + st(10.5f)), fm::kRedText);
      d->AddRectFilled(ImVec2(w.x + st(5.4f), w.y + st(3.5f)), ImVec2(w.x + st(6.6f), w.y + st(7)), IM_COL32(30, 26, 21, 255));
      kit::PixelText(d, kit::BodyFont(), st(10.5f), ImVec2(w.x + st(19), w.y - st(1)), fm::kRedText,
                     TR("The match keeps going while this menu is open."));
    }
    // ---- the rows
    const bool rows_have_input = pause_confirm_ < 0;
    if (rows_have_input) {
      if (in.up) pause_row_ = (pause_row_ + count - 1) % count;
      if (in.down) pause_row_ = (pause_row_ + 1) % count;
      if (in.y) pause_row_ = kPauseScoreboard, PauseAct(kPauseScoreboard);
    }
    pause_row_ = std::clamp(pause_row_, 0, count - 1);
    int clicked = -1;
    {
      const float x0 = lst.P(40, 0).x, x1 = lst.P(393, 0).x;
      float y = lst.P(0, 156).y;
      for (int i = 0; i < count; ++i) {
        if (i == kPauseSettingsRow || i == kPauseExit) {  // a rule between the groups
          y += st(6);
          d->AddRectFilled(ImVec2(x0 + st(16), y), ImVec2(x1 - st(20), y + 1), fm::kRule);
          y += st(7);
        }
        const bool primary = i == kPauseResume, big = i <= kPauseScoreboard;
        const float h = primary ? st(61) : big ? st(37) : st(30.5f);
        const ImVec2 a(x0, y), b(x1, y + h);
        const bool sel = i == pause_row_;
        const bool hover = rows_have_input && ImGui::IsMouseHoveringRect(a, b);
        if (hover && io.MouseDelta.x + io.MouseDelta.y != 0) pause_row_ = i;
        if (hover && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) clicked = i;
        y += h + (primary ? st(6) : 0);
        if (primary) {
          if (sel) d->AddRect(ImVec2(a.x - st(2.5f), a.y - st(2.5f)), ImVec2(b.x + st(2.5f), b.y + st(2.5f)), kit::glass::kAccent, st(6.5f), 0, st(1.6f));
          d->AddRectFilled(a, b, hover ? kit::glass::kYellowHover : kit::glass::kYellow, st(4.5f));
          const float my = (a.y + b.y) * 0.5f;
          d->AddTriangleFilled(ImVec2(a.x + st(22), my - st(6.5f)), ImVec2(a.x + st(22), my + st(6.5f)), ImVec2(a.x + st(33), my), kit::glass::kOnYellow);
          const std::string label = Sentence(TR(kPauseRows[i]));
          if (kit::kFieldGlass && kit::GameFontReady(kit::GameFont::kHeadline))  // version B: the brush
            kit::GameText(d, kit::GameFont::kHeadline, st(19), ImVec2(a.x + st(47), my - st(9.5f)), kit::glass::kOnYellow, TR(kPauseRows[i]));
          else
            kit::PixelText(d, f.ui_bold, st(26), ImVec2(a.x + st(47), my - st(26) * 0.66f), kit::glass::kOnYellow, label.c_str());
          const float gw = kit::Glyph(nullptr, PromptStyle(), kit::Button::kB, KeyFor(kit::Button::kB), ImVec2(0, 0), st(19), false);
          kit::Glyph(d, PromptStyle(), kit::Button::kB, KeyFor(kit::Button::kB), ImVec2(b.x - st(16) - gw, my), st(19));
          continue;
        }
        if (sel) kit::SelectedRow(d, a, b, st.u, true);
        else if (hover) d->AddRectFilled(a, b, fm::kRowHover, st(3));
        const bool warn = i >= kPauseExit;
        const ImU32 ink = warn ? fm::kRedText : fm::kText;
        const int icon = i == kPauseSquad ? kIconSquad : i == kPauseTeam ? kIconSwap : i == kPauseScoreboard ? kRowStats
                         : i == kPauseSettingsRow ? kRowSettings : i == kPauseControls ? kIconPad
                         : i == kPauseLeaderboards ? kRowLeaderboards : i == kPauseAchievements ? kRowAchievements
                         : i == kPauseReport ? kRowReport : i == kPauseExit ? kIconExit : kRowUpdate;
        RowIcon(d, st, icon, ImVec2(a.x + st(24), (a.y + b.y) * 0.5f), big ? st(10.5f) : st(9), warn ? fm::kRedText : fm::kText2);
        std::string note;
        if (i == kPauseSuicide) note = bf::reborn::rush::on() ? bf::reborn::rush::redeploy_words() : TR("Respawn at a flag");
        else if (i == kPauseExit) note = pm_hosting_ ? TR("Ends your custom match") : bf::reborn::split_screen::second() ? TR("Player 1 plays on") : TR("To the main menu");
        else if (i == kPauseSquad)
          note = comms::Squad() > 0 ? Sentence(TRF("{} SQUAD", squads::Shown(comms::Team(), comms::Squad() - 1))) : TR("No squad");
        else if (i == kPauseTeam) note = TR("To the other side");
        else if (i == kPauseReport) note = TR("F12 first: a screenshot");
        const float size = big ? st(18.5f) : st(13.5f);
        const std::string name = Sentence(TR(kPauseRows[i]));
        kit::PixelText(d, big ? f.ui_bold : f.ui, size, ImVec2(a.x + st(47), (a.y + b.y) * 0.5f - size * 0.64f), ink, name.c_str());
        if (!note.empty()) {
          const float nw = kit::TextWidth(f.ui, st(10.5f), note);
          kit::PixelText(d, f.ui, st(10.5f), ImVec2(b.x - st(20) - nw, (a.y + b.y) * 0.5f - st(7)), warn ? fm::kText2 : fm::kText3, note.c_str());
        }
      }
    }
    // ---- the right: a film card with the map or the field report, LB and RB between them
    if (SightSliders(d, io, rst) || HoldSliders(d, io, rst)) {
    } else {
      const ImVec2 card0(std::max(cx1 + st(43), rst.P(475, 0).x), rst.P(0, 37).y), card1(rst.P(1237, 659));
      // Denser than the film's usual .8: the game's own HUD (the ticket bars) stays behind it, not seen through it.
      kit::FilmGlass(d, card0, card1, st.u, IM_COL32(26, 22, 18, 244));
      if (rows_have_input && (in.prev_tab || in.next_tab)) {
        pause_page_ = (pause_page_ + (in.next_tab ? 1 : 2)) % 3;
        REXLOG_INFO("BF pause: page {}", kPausePages[pause_page_]);
      }
      float tx = card0.x + st(16);
      const float ty = card0.y + st(27);
      tx += kit::Glyph(d, PromptStyle(), kit::Button::kLB, KeyFor(kit::Button::kLB), ImVec2(tx, ty), st(17)) + st(11);
      const std::string names[3] = {TR("Map"), TR("Field report"), TR("Medals")};
      for (int i = 0; i < 3; ++i) {
        const float size = st(17), w = kit::TextWidth(f.ui_bold, size, names[i]);
        const ImVec2 t0(tx, ty - size * 0.68f), t1(tx + w, ty + size * 0.6f);
        const bool on = pause_page_ == i, hover = rows_have_input && ImGui::IsMouseHoveringRect(t0, t1);
        kit::PixelText(d, f.ui_bold, size, t0, on ? fm::kText : hover ? fm::kText2 : fm::kText3, names[i].c_str());
        if (on) d->AddRectFilled(ImVec2(t0.x, t1.y + st(4)), ImVec2(t1.x, t1.y + st(6)), kit::glass::kYellow);
        if (hover && !on && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
          pause_page_ = i;
          REXLOG_INFO("BF pause: page {} (a click)", kPausePages[i]);
        }
        tx = t1.x + st(12);
      }
      kit::Glyph(d, PromptStyle(), kit::Button::kRB, KeyFor(kit::Button::kRB), ImVec2(tx, ty), st(17));
      const ImVec2 in0(card0.x + st(15), card0.y + st(52)), in1(card1.x - st(15), card1.y - st(10));
      if (pause_page_ == 1) {
        FieldReport(d, rst, in, sv, map, minutes, in0, in1);  // the report as a sheet on the card, inset all round
      } else if (pause_page_ == 2) {
        RoundMedals(d, rst, sv, in0, in1);
      } else {
        const float mw = std::max(st(260), std::min(in1.x - in0.x - st(16), (in1.y - in0.y - st(12) - st(78)) * 4.0f / 3.0f));
        ImVec2 box[2];
        box[0] = ImVec2((in0.x + in1.x - mw - st(16)) * 0.5f, in0.y);
        box[1] = ImVec2(box[0].x + mw + st(16), box[0].y + mw * 0.75f + st(78));
        PauseMap(d, io, st, in, rows_have_input, box, false);
      }
    }
    // ---- the actions and the cards (as the old look's: PauseA1Page)
    if (rows_have_input && in.accept) clicked = pause_row_;
    if (rows_have_input && in.back) {  // Start closed it already (OnDraw)
      ClosePause("B or Esc");
      return;
    }
    if (clicked >= 0) pause_row_ = clicked, PauseAct(clicked);
    if (rows_have_input && in.view && pause_confirm_ < 0 && page_ == Page::kPause) return BeginAccount(false);
    PauseCards(d, io, st, in, clicked);
  }

  void PauseA1Page(ImDrawList* d, ImGuiIO& io, const Input& in_raw) {
    NotePage("pause");
    Input in = in_raw;
    const Stage st = StageOf(io);
    const kit::Fonts& f = kit::GetFonts();
    const ImVec2 sz = io.DisplaySize;
    const int count = int(std::size(kPauseRows));
    // The match behind, darkened; the column at the left darker, with a thin rule at its edge.
    double tune_values[6];
    const bool tuning = (SightTuning() && !SmgSightTuneGun(tune_values).empty()) || HoldTuning();
    if (!tuning) d->AddRectFilled(ImVec2(0, 0), sz, kit::kNewUi ? IM_COL32(14, 16, 18, 70) : IM_COL32(6, 7, 5, 120));
    if (!tuning) kit::ChristmasSnow(d, sz, st.u, 160);  // the season's snow over the match (nothing out of season)
    // 0.4.2 (a screen wider than 16:9): the column stands at the screen's left edge and the report at its right edge
    // (lst, rst: the stage moved there), and the map between them takes the room: as large as the height allows.
    Stage lst = st, rst = st;
    lst.ox = 0, rst.ox = sz.x - 1280 * st.u;
    const float cx1 = lst.P(427, 0).x;
    if (!kit::kNewUi) d->AddRectFilled(ImVec2(0, 0), ImVec2(cx1, sz.y), IM_COL32(13, 15, 11, 236));
    kit::ChristmasTop(d, ImVec2(0, 0), ImVec2(cx1, sz.y), st.u, true);  // the season's lights along its top
    if (!kit::kNewUi) d->AddRectFilled(ImVec2(cx1, 0), ImVec2(cx1 + std::max(1.0f, st(1)), sz.y), IM_COL32(241, 234, 211, 40));
    // The logo, ghosted; the player's card and the match's line at the right (the chrome without its logo).
    const float lw = kit::kNewUi ? 0 : kit::ArtAt(d, "logo", lst.P(48, 45), st(56), IM_COL32(255, 255, 255, 70));
    if (lw > 0)
      kit::GameText(d, kit::GameFont::kHeadlineMedium, st(22), ImVec2(lst.P(48, 0).x + lw + st(10), lst.P(0, 52).y), IM_COL32(201, 183, 122, 90),
                    "REBORN");
    std::vector<ServerInfo> keep;
    const ServerInfo* sv = JoinedServer(keep);
    const std::string map = MapShown(MapPlayed(sv));  // ours: in the player's language
    const int minutes = match_began_ > 0 ? int((ImGui::GetTime() - match_began_) / 60) : 0;
    if (kit::kNewUi) return PauseNewUi(d, io, in, st, lst, rst, sv, map, minutes);
    const bool edit = MenuChrome(d, io, rst, TRF("MATCH RUNNING \xC2\xB7 {} MIN IN THE FIELD", minutes), true, false);
    kit::Spaced(d, f.typed, st(10.5f), lst.P(48, 105), kit::kKhakiDim, TRF("IN THE FIELD \xC2\xB7 {} \xC2\xB7 {} MIN", Upper(map), minutes), st(2));
    kit::GameText(d, kit::GameFont::kHeadline, st(44), lst.P(48, 118), kit::kCream, TR("MENU"));
    d->AddRectFilled(lst.P(48, 190), lst.P(90, 194), kit::kStamp);
    // The prompts first: a click on one is that button's press for the rest of the frame.
    Prompts(d, lst, lst.P(48, 662),
            {{kit::Button::kA, TR("SELECT")}, {kit::Button::kB, pause_confirm_ >= 0 ? TR("BACK") : TR("RESUME")},
             {kit::Button::kRB, TR("PAGE")}},
            in, 15);
    MenuFoot(d, rst);
    // ---- the rows
    const bool rows_have_input = pause_confirm_ < 0;
    if (rows_have_input) {
      if (in.up) pause_row_ = (pause_row_ + count - 1) % count;
      if (in.down) pause_row_ = (pause_row_ + 1) % count;
    }
    pause_row_ = std::clamp(pause_row_, 0, count - 1);
    int clicked = -1;
    // (2 Dec 2026, eleven rows with Report an issue: a little tighter, the last three small, clear of the prompts.)
    float y = lst.P(0, 232).y;
    for (int i = 0; i < count; ++i) {
      const bool compact = i >= kPauseReport;
      if (i == kPauseReport) y += st(8);
      const float h = compact ? st(34) : st(40);
      const ImVec2 a(lst.P(48, 0).x, y), b(lst.P(400, 0).x, y + h);
      const bool sel = i == pause_row_;
      const bool hover = rows_have_input && ImGui::IsMouseHoveringRect(a, b);
      if (hover && io.MouseDelta.x + io.MouseDelta.y != 0) pause_row_ = i;
      if (sel) {
        kit::PaperArt(d, a, b);
        d->AddRectFilled(a, ImVec2(a.x + st(5), b.y), kit::kStamp);
      }
      d->AddRectFilled(ImVec2(a.x, b.y - 1), ImVec2(b.x, b.y), IM_COL32(241, 234, 211, 20));
      if (!kit::kNewUi)  // the new UI numbers only a sequence
        kit::Spaced(d, f.typed, st(10), ImVec2(a.x + st(24), a.y + h * 0.5f - st(5)), sel ? kit::kInkSection : kit::kKhakiDim,
                  fmt::format("{:02d}", i + 1), st(1.5f));
      const float cap = compact ? st(14) : st(19);
      const bool danger = i == kPauseSuicide;
      kit::GameText(d, kit::GameFont::kHeadlineMedium, cap, ImVec2(a.x + st(52), a.y + (h - cap) * 0.5f),
                    sel ? (danger ? kit::kRed : kit::kInk) : danger ? kit::kStamp : kit::kKhaki, TR(kPauseRows[i]));
      std::string note;
      if (i == kPauseSuicide) note = bf::reborn::rush::on() ? Upper(bf::reborn::rush::redeploy_words()) : TR("RESPAWN AT A FLAG");
      else if (i == kPauseSquad)
        note = comms::Squad() > 0 ? TRF("{} SQUAD", squads::Shown(comms::Team(), comms::Squad() - 1)) : TR("NO SQUAD");
      else if (i == kPauseTeam) note = TR("TO THE OTHER SIDE");
      else if (i == kPauseReport) note = TR("F12 FIRST: A SCREENSHOT");
      if (sel) {
        kit::Glyph(d, PromptStyle(), kit::Button::kA, "Enter", ImVec2(b.x - st(18) - st(20), a.y + h * 0.5f), st(20));
      } else if (!note.empty()) {
        const float nw = kit::SpacedWidth(f.typed, st(9.5f), note, st(1.5f));
        kit::Spaced(d, f.typed, st(9.5f), ImVec2(b.x - st(18) - nw, a.y + h * 0.5f - st(5)), kit::kKhakiDim, note, st(1.5f));
      }
      y += h;
      if (hover && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) clicked = i;
    }
    // ---- the right side's two pages (TekRantGaming, 18 Nov 2026, his pick of the mockup: "The pause menu map needs to
    // be large ... a left bumper, right bumper, page switcher between the field report and the minimap, but the minimap
    // should be the first one"): MAP and FIELD REPORT under LB and RB (Q and E), each on the whole right side, the map
    // first whenever the pause opens (ShowPause).
    // (Our internal SMG sight sliders, when shown, take the right side instead: SightSliders.)
    if (SightSliders(d, io, rst) || HoldSliders(d, io, rst)) {
    } else {
      const float px0 = lst.P(436, 0).x, px1 = rst.P(1232, 0).x;
      const float tab_y = st.P(0, 70).y, top = st.P(0, 100).y, bottom = st.P(0, 640).y;
      if (rows_have_input && (in.prev_tab || in.next_tab)) {
        pause_page_ = (pause_page_ + (in.next_tab ? 1 : 2)) % 3;
        REXLOG_INFO("BF pause: page {}", kPausePages[pause_page_]);
      }
      // The tabs: LB, MAP, FIELD REPORT, RB; the page shown in cream over a red rule, a click on a name opens it. Over
      // a dark band as the column's, so the game's score bars behind (the HUD's top) do not show through the names.
      d->AddRectFilled(ImVec2(px0 - st(8), tab_y - st(20)), ImVec2(std::min(px1, rst.P(925, 0).x), top - st(2)),
                      IM_COL32(13, 15, 11, 236));  // past the score bars, short of the match line and the player's card
      float tx = px0;
      const float gh = st(18);
      tx += kit::Glyph(d, PromptStyle(), kit::Button::kLB, KeyFor(kit::Button::kLB), ImVec2(tx, tab_y + st(10)), gh) + st(12);
      const char* const names[3] = {TR("MAP"), TR("FIELD REPORT"), TR("MEDALS")};
      for (int i = 0; i < 3; ++i) {
        const float size = st(19), w = kit::GameTextWidth(kit::GameFont::kHeadlineMedium, size, names[i], st(1));
        const ImVec2 t0(tx, tab_y), t1(tx + w, tab_y + st(22));
        const bool on = pause_page_ == i, hover = rows_have_input && ImGui::IsMouseHoveringRect(t0, t1);
        kit::GameText(d, kit::GameFont::kHeadlineMedium, size, t0, on ? kit::kCream : hover ? kit::kKhaki : kit::kKhakiDim, names[i], st(1));
        if (on) d->AddRectFilled(ImVec2(t0.x, t1.y + st(3)), ImVec2(t1.x, t1.y + st(6)), kit::kStamp);
        if (hover && !on && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
          pause_page_ = i;
          REXLOG_INFO("BF pause: page {} (a click)", kPausePages[i]);
        }
        tx = t1.x + st(22);
      }
      kit::Glyph(d, PromptStyle(), kit::Button::kRB, KeyFor(kit::Button::kRB), ImVec2(tx - st(8), tab_y + st(10)), gh);
      const ImVec2 card0(px0, top), card1(px1, bottom);
      kit::PaperArt(d, card0, card1);
      if (pause_page_ == 1) {
        FieldReport(d, rst, in, sv, map, minutes, card0, card1);
      } else if (pause_page_ == 2) {
        RoundMedals(d, rst, sv, card0, card1);
      } else {
        // 4:3 ("a large 4:3 aspect, not a 1:1 square"), as large as the card allows, in its middle.
        const float mw = std::max(st(260), std::min(px1 - px0 - st(48), (bottom - top - st(12) - st(78)) * 4.0f / 3.0f));
        ImVec2 box[2];
        box[0] = ImVec2((px0 + px1 - mw - st(16)) * 0.5f, top + st(6));
        box[1] = ImVec2(box[0].x + mw + st(16), box[0].y + mw * 0.75f + st(78));
        PauseMap(d, io, st, in, rows_have_input, box, false);
      }
    }
    // ---- the actions
    if (rows_have_input && in.accept) clicked = pause_row_;
    if (rows_have_input && in.back) {  // Start closed it already (OnDraw)
      ClosePause("B or Esc");
      return;
    }
    if (clicked >= 0) pause_row_ = clicked, PauseAct(clicked);
    if (rows_have_input && (edit || in.view) && pause_confirm_ < 0 && page_ == Page::kPause) return BeginAccount(false);
    PauseCards(d, io, st, in, clicked);
  }

  // ---- the cards: My Squad, and the questions of Exit Game and Suicide
  void PauseCards(ImDrawList* d, ImGuiIO& io, const Stage& st, Input& in, int clicked) {
    if (pause_confirm_ == kPauseSquad && squads::Managed()) {
      SquadsCard(d, io, st, in, clicked >= 0);
      if (in.back) pause_confirm_ = -1;
    } else if (pause_confirm_ == kPauseSquad) {
      const int r = PauseCard(d, io, st, in, clicked >= 0, TR("MY SQUAD"), TR("SQUAD UP"),
                              TR("Join an open squad to spawn on your squad mates, or leave the one you are in."),
                              TR("FIND AN OPEN SQUAD"), kit::Button::kA, TR("LEAVE SQUAD"), kit::Button::kX);
      if (r >= 0 && !(r == 0 && in.back && !in.x)) {  // B alone closes the card; X (or its click) leaves the squad
        const bool find = r == 1;
        REXLOG_INFO("BF pause: {} (the game's own command)", find ? "find an open squad" : "leave the squad");
        GameCommand(find ? "triggerLookingForSquad" : "leaveSquad", "");
        pause_confirm_ = -1;
        open_ = false;
        return;
      }
      if (in.back) pause_confirm_ = -1;
    } else if (pause_confirm_ == kPauseTeam) {
      const int r = PauseCard(d, io, st, in, clicked >= 0, TR("CHANGE TEAM"), TR("SWITCH SIDES?"),
                              TR("You join the other team. Your soldier dies and you spawn at your new team's base; it "
                                 "counts as a death. A server may refuse it to keep the teams even."),
                              TR("YES"), kit::Button::kA, TR("NO"), kit::Button::kB);
      if (r == 1) {
        pause_confirm_ = -1;
        ChangeTeamNow();
        open_ = false;
        return;
      }
      if (r == 0) pause_confirm_ = -1;
    } else if (pause_confirm_ >= 0) {
      const bool exit = pause_confirm_ == kPauseExit;
      const int r = PauseCard(d, io, st, in, clicked >= 0, exit ? TR("EXIT GAME") : TR("REDEPLOY"),
                              exit ? TR("LEAVE THIS MATCH?") : TR("REDEPLOY NOW?"),
                              exit ? (pm_hosting_ ? TR("You go back to the main menu, and your custom match ends for everyone in it.")
                                      : bf::reborn::split_screen::second()  // ours
                                          ? TR("Player 1 plays on, and you can come back at any time. Your score in this round stays with the server.")
                                          : TR("You go back to the main menu. Your score in this round stays with the server."))
                                   : TR("Your soldier leaves the field and you pick a new spawn point. It counts as a death."),
                              TR("YES"), kit::Button::kA, TR("NO"), kit::Button::kB);
      if (r == 1) {
        REXLOG_INFO("BF pause: {} chosen (the game's own command)", exit ? "Exit Game" : "Suicide");
        pause_confirm_ = -1;
        if (exit) {
          Leave();
          return;
        }
        SuicideNow();
        open_ = false;
        return;
      }
      if (r == 0) pause_confirm_ = -1;
    }
  }
