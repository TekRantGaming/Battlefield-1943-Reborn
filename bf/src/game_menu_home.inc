// The main menu in the new look, Version A1 "Field Dispatch, issued" (TekRantGaming, 12 Nov 2026: "version A1 is the
// best option. I would like you to go ahead and build this now ... the play button should probably just be changed to
// the quick play option. And anything that was in the play menu is going to need to be brought into the main menu").
// Included inside GameMenu (game_menu.cpp), after game_menu_launcher.inc. One page before the game runs (Home) and
// after it (its main menu): the game's own logo, the Artbrush rows (bf_font.cpp), the card paper, the busiest server
// with its map's picture as the Quick Play card, the player's portrait and insignia, the game's button glyphs: all
// from the player's game files (shader_prep.cpp ExtractMenuArt), never shipped. The mockups (runs\ui-designs,
// build2.py a1_home) are 1920 x 1080; sizes here are theirs at 720 lines (two thirds), on the Stage.

  struct MenuRow {
    const char* name;
    bool compact;  // the lesser rows (Windows headers define `small`)
  };
  // (TekRantGaming, 12 Nov 2026 18:10: "drop join friends and replace it with the unlockables button".)
  // Create Private Match is back (TekRantGaming, 13 Nov 2026, on pull request 11: "merge all of it"; it had left
  // the menu on 11 Nov): our own server on this PC, joined at once, friends by Direct connect (PrivateMatchPage).
  static constexpr MenuRow kMenuRows[] = {{N_("QUICK PLAY"), false},     {N_("SERVER BROWSER"), false},
                                          {N_("CUSTOM MATCH"), false},   {N_("SPLIT SCREEN"), false},  // ours
                                          {N_("UNLOCKABLES"), false},
                                          {N_("STATS & AWARDS"), false}, {N_("LEADERBOARDS"), false},
                                          {N_("ACHIEVEMENTS"), false},   {N_("BENCHMARK"), false},
                                          {N_("SETTINGS"), false},
                                          {N_("HELP"), false},           {N_("NEWS"), true},
                                          {N_("UPDATE"), true},          {N_("REPORT AN ISSUE"), true},
                                          {N_("MORE FROM TRG STUDIOS"), true}, {N_("QUIT"), true}};
  enum MenuRowId {
    kRowQuick, kRowBrowser, kRowPrivateMatch, kRowSplit, kRowUnlockables, kRowStats, kRowLeaderboards, kRowAchievements,
    kRowBenchmark,  // docs/BENCHMARK.md (game_menu_benchmark.inc)
    kRowSettings, kRowHelp, kRowNews, kRowUpdate, kRowReport, kRowProjects, kRowQuit, kMenuRowCount
  };
  std::string menu_error_;      // Quick Play found no server: said on the card until the next press
  double menu_error_at_ = -100;

  // The backdrop of the new look: the game's own menu picture (the islands from the air, its clouds) with the olive
  // wash and the map grid of the mockups; the maps from the air (MainBackdrop) until the art is there.
  void MenuBackdrop(ImDrawList* d, ImVec2 sz, const Stage& st) {
    if (bf::reborn::split_screen::second()) SecondBackdrop(d, sz, st);  // ours
    else if (first_on_) FirstBackdrop(d, sz);  // ours: a page that was opened while the first start goes on
    else if (SceneryHere()) SceneBackdrop(d, sz, st);  // ours: the scene stands behind every page of the menu
    else OldBackdrop(d, sz, st);
  }
  void OldBackdrop(ImDrawList* d, ImVec2 sz, const Stage& st) {
    if (kit::kNewUi) return kit::SoftBackdrop(d, sz, st.u);  // the new UI: the softened backdrop, no grid
    if (kit::ChristmasLook()) {  // the season's night over the snow (launcher_season.cpp), in place of the islands
      kit::ChristmasBackdrop(d, sz, st.u);
    } else if (kit::Art(d, "backdrop", ImVec2(0, 0), sz)) {
      d->AddRectFilledMultiColor(ImVec2(0, 0), sz, IM_COL32(18, 22, 14, 232), IM_COL32(18, 22, 14, 90),
                                 IM_COL32(18, 22, 14, 90), IM_COL32(18, 22, 14, 232));
    } else {
      MainBackdrop(d, sz);
      d->AddRectFilled(ImVec2(0, 0), sz, IM_COL32(12, 14, 11, 150));
    }
    const float step = st(53.3f);  // the mockups' 80 px grid
    const ImU32 line = IM_COL32(241, 234, 211, 10);
    for (float x = std::fmod(st.ox, step); x < sz.x; x += step) d->AddLine(ImVec2(x, 0), ImVec2(x, sz.y), line, 1.0f);
    for (float y = std::fmod(st.oy, step); y < sz.y; y += step) d->AddLine(ImVec2(0, y), ImVec2(sz.x, y), line, 1.0f);
  }

  // The rank insignia: the game's own (Awards/images/ranks, 50 of them; a Recruit's dog tags), our drawn badge until the
  // art is there. `h` tall, and no wider than `max_w`.
  bool RankArt(ImDrawList* d, ImVec2 centre, float h, float max_w, int rank, ImU32 tint = IM_COL32(255, 255, 255, 255)) {
    char name[16];
    std::snprintf(name, sizeof(name), rank <= 0 ? "dogtag_1" : "rank_%02d", std::min(rank, career::kTopRank));
    float w = kit::ArtAt(nullptr, name, centre, h, IM_COL32(255, 255, 255, 255), false);
    if (w <= 0) return false;
    if (w > max_w) h *= max_w / w, w = max_w;
    kit::ArtAt(d, name, ImVec2(centre.x - w * 0.5f, centre.y), h, tint);
    return true;
  }
  void RankInsignia(ImDrawList* d, const Stage& st, ImVec2 centre, float h, int rank) {
    if (!RankArt(d, centre, h, h * 1.15f, rank)) RankBadge(d, st, centre, std::max(1, rank));
  }

  // The frame every new look page shares: the game's logo with REBORN beside it, the player's card at the right
  // (the insignia, the name, the rank, Edit), the players and servers online under it. Returns true when Edit was
  // pressed with the mouse.
  bool MenuChrome(ImDrawList* d, ImGuiIO& io, const Stage& st, const std::string& status, bool status_ok, bool logo = true) {
    Career(30);  // the rank on the player's card: the servers' word, also after a match
    const kit::Fonts& f = kit::GetFonts();
    (void)io;
    if (kit::kNewUi) {  // the new UI: the logo with REBORN, the player's glass card, the players online on a plate beside it
      if (logo) kit::Brand(d, st.P(35, 29), st.u);
      const std::string name = settings_.Get("player_name", "Soldier");
      const std::string rank = TRF("Rank {} \xC2\xB7 {}", Rank(), career::RankName(Rank()));
      const std::string tag = clan::OwnTag();
      const float nw = std::max(clan::TaggedWidth(f.ui_bold, st(14), name, tag), kit::SpacedWidth(f.typed, st(10), rank, 0));
      const std::string edit = TR("Edit");
      const float gh = st(14);
      const float gw = kit::Glyph(nullptr, PromptStyle(), kit::Button::kBack, KeyFor(kit::Button::kBack), ImVec2(0, 0), gh, false);
      const float ew = gw + st(5) + kit::TextWidth(f.ui, st(11), edit);
      const float w = st(10) + st(30) + st(12) + nw + st(16) + ew + st(14);
      const ImVec2 a(st.P(1237, 0).x - w, st.P(0, 20).y), b(st.P(1237, 0).x, st.P(0, 72).y);
      const bool hover = ImGui::IsMouseHoveringRect(a, b);
      const kit::Inks& k = kit::kSheetInks;
      kit::Sheet(d, a, b, st.u);
      if (hover) d->AddRect(a, b, k.hover, st(kit::kFieldGlass ? 2 : 6.67f), 0, st(1.4f));
      RankInsignia(d, st, ImVec2(a.x + st(10) + st(15), (a.y + b.y) * 0.5f), st(30), Rank());
      clan::DrawTagged(d, f.ui_bold, st(14), ImVec2(a.x + st(52), a.y + st(9)), k.ink, name, tag, k.red);
      kit::Spaced(d, f.typed, st(10), ImVec2(a.x + st(52), a.y + st(30)), k.ink2, rank, 0);
      d->AddRectFilled(ImVec2(b.x - ew - st(24), a.y + st(13)), ImVec2(b.x - ew - st(24) + 1, b.y - st(13)), k.rule);
      kit::Glyph(d, PromptStyle(), kit::Button::kBack, KeyFor(kit::Button::kBack), ImVec2(b.x - ew - st(14), (a.y + b.y) * 0.5f), gh);
      kit::PixelText(d, f.ui, st(11), ImVec2(b.x - st(14) - kit::TextWidth(f.ui, st(11), edit), (a.y + b.y) * 0.5f - st(7)),
                     hover ? k.ink : k.ink2, edit.c_str());
      const std::string line = Sentence(status);
      const float sw = kit::SpacedWidth(f.typed, st(10), line, 0);
      const float my = (a.y + b.y) * 0.5f;
      const ImVec2 p0(a.x - st(10) - sw - st(30), my - st(11)), p1(a.x - st(10), my + st(11));
      kit::Plate(d, p0, p1, st.u);
      d->AddCircleFilled(ImVec2(p0.x + st(11), my), st(3), status_ok ? kit::film::kGreen : kit::film::kRedText);
      kit::Spaced(d, f.typed, st(10), ImVec2(p0.x + st(20), my - st(6.2f)), kit::glass::kOnPlate, line, 0);
      return hover && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
    }
    // The logo (the menu's own, white with the stars and 1943) or our brand until it is there.
    const float lw = logo ? kit::ArtAt(d, "logo", st.P(48, 17 + 28), st(56)) : 1.0f;
    if (!logo) {
    } else if (lw > 0) {
      kit::GameText(d, kit::GameFont::kHeadlineMedium, st(22), ImVec2(st.P(48, 0).x + lw + st(10), st.P(0, 52).y), kit::kGold,
                    "REBORN");
    } else {
      kit::Brand(d, st.P(48, 28), st.u);
    }
    // The player's card.
    const std::string name = settings_.Get("player_name", "Soldier");
    const std::string rank = TRF("RANK {} \xC2\xB7 {}", Rank(), Upper(career::RankName(Rank())));
    const std::string tag = clan::OwnTag();  // [TAG]Name (clan_tags.h)
    const float nw = std::max(clan::TaggedWidth(f.ui_bold, st(14), name, tag), kit::SpacedWidth(f.typed, st(10), rank, st(1.5f)));
    const std::string edit = TR("EDIT");
    const float ew = kit::SpacedWidth(f.ui_bold, st(10.25f), edit, st(1.5f));
    const float w = st(10) + st(30) + st(12) + nw + st(14) + ew + st(14);
    const ImVec2 a(st.P(1232, 0).x - w, st.P(0, 22).y), b(st.P(1232, 0).x, st.P(0, 70).y);
    const bool hover = ImGui::IsMouseHoveringRect(a, b);
    kit::PaperArt(d, a, b);
    d->AddRect(a, b, kit::kBorder, 0, 0, 1.0f);
    RankInsignia(d, st, ImVec2(a.x + st(10) + st(15), (a.y + b.y) * 0.5f), st(30), Rank());
    clan::DrawTagged(d, f.ui_bold, st(14), ImVec2(a.x + st(52), a.y + st(7)), kit::kInk, name, tag, kit::kStamp);
    kit::Spaced(d, f.typed, st(10), ImVec2(a.x + st(52), a.y + st(29)), kit::kInkSection, rank, st(1.5f));
    d->AddRectFilled(ImVec2(b.x - ew - st(24), a.y + st(10)), ImVec2(b.x - ew - st(23), b.y - st(10)), kit::kRule);
    kit::Spaced(d, f.ui_bold, st(10.25f), ImVec2(b.x - ew - st(12), a.y + st(18)), hover ? kit::kStamp : kit::kInkSection, edit,
                st(1.5f));
    // The line under it: players and servers online, or a match running.
    const float sw = kit::SpacedWidth(f.typed, st(11.25f), status, st(2));
    {
      kit::KeepColours keep(d);  // online stays green in the season's look
      d->AddCircleFilled(ImVec2(b.x - sw - st(11), st.P(0, 84).y), st(3), status_ok ? kit::kGreenBright : kit::kStamp);
    }
    kit::Spaced(d, f.typed, st(11.25f), ImVec2(b.x - sw, st.P(0, 79).y), kit::kKhakiText, status, st(2));
    return hover && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
  }

  // The playtest stamp and the version, at the foot of the new look pages.
  void MenuFoot(ImDrawList* d, const Stage& st) {
    const kit::Fonts& f = kit::GetFonts();
    if (kit::kNewUi) {  // the version on a small dark plate, the stamp at the corner
      const std::string v = Sentence(UpdateNote());
      const float vw = kit::SpacedWidth(f.typed, st(9.5f), v, 0);
      const float right = kit::WatermarkOn() ? st.P(1237 - 148, 0).x : st.P(1237, 0).x;
      const ImVec2 p0(right - vw - st(20), st.P(0, 672).y), p1(right, st.P(0, 694).y);
      kit::Plate(d, p0, p1, st.u);
      kit::Spaced(d, f.typed, st(9.5f), ImVec2(p0.x + st(10), p0.y + st(5)), kit::glass::kOnPlate, v, 0);
      if (kit::WatermarkOn()) kit::Stamp(d, st.P(1237 - 56, 683), st.u, -3, 0.84f, true);
      return;
    }
    const std::string v = Upper(UpdateNote());  // "UP TO DATE · 0.3.0", "DOWNLOADING 40%"...
    const float vw = kit::SpacedWidth(f.typed, st(10), v, st(2));
    kit::Spaced(d, f.typed, st(10), ImVec2(st.P(1232 - 300, 0).x - vw, st.P(0, 720 - 24 - 34 + 14).y), kit::kKhakiDim, v, st(2));
    if (kit::WatermarkOn()) kit::Stamp(d, st.P(1240 - 118, 720 - 26 - 30), st.u, -4, 0.92f);
  }

  // The players' and servers' line for the chrome.
  std::string OnlineStatus(bool& ok) {
    const auto servers = list_.servers();
    ok = list_.reachable();
    // On a server's own backend (Direct connect to a LAN only server): said, since its list is not the main one.
    const std::string where = own_backend_.empty() ? std::string() : TRF("BACKEND {}", Upper(own_backend_)) + " \xC2\xB7 ";
    if (!list_.asked()) {  // nothing has been asked of the servers yet (server_list.h Want)
      ok = true;
      return where + TR("CONNECTING TO THE SERVERS");
    }
    if (const ServerNotice n = list_.notice(); n.active() && own_backend_.empty()) {
      ok = false;
      return TRF("SERVERS CLOSED \xC2\xB7 {}", Upper(n.title.empty() ? std::string(TR("MAINTENANCE")) : n.title));
    }
    if (!ok) return where + TR("SERVERS NOT REACHABLE");
    const auto players = list_.players_online();
    return where + (players == 1 ? TRF("{} PLAYER ONLINE", players) : TRF("{} PLAYERS ONLINE", players)) + " \xC2\xB7 " +
           (servers.size() == 1 ? TRF("{} SERVER", servers.size()) : TRF("{} SERVERS", servers.size()));
  }

  // The busiest server with room (the Quick Play card); null with none listed.
  const ServerInfo* QuickPlayServer(std::vector<ServerInfo>& keep) {
    keep = list_.servers();
    const ServerInfo* best = nullptr;
    for (const auto& sv : keep)
      // As Quick Play chooses (QuickJoin, QuickBetter).
      if (QuickBetter(sv, best)) best = &sv;
    return best;
  }

  // Back to the menu from its pages: Home before the game runs (its row `home_row`), the main menu after.
  void BackToMenu(int home_row, int main_row) {
    page_ = pre_game_ ? Page::kHome : Page::kMain;
    home_row_ = home_row, row_ = main_row;
    SplitBack();  // ours: opened from the split screen's page, so back to it
  }

  void QuickPlay() {
    REXLOG_INFO("BF menu: Quick Play");
    if (!list_.asked() || list_.servers().empty()) {  // the list first: the join follows its answer (OnDraw)
      quick_asked_at_ = list_.answers(), quick_waiting_ = ImGui::GetTime() + 8.0;
      list_.RefreshNow();
      menu_error_ = TR("Looking for a server..."), menu_error_at_ = ImGui::GetTime();
      return;
    }
    if (const ServerNotice n = list_.notice(); n.active() && own_backend_.empty()) return ShowNotice(n, "Quick Play");
    if (QuickJoin()) return;
    menu_error_ = QuickNoRoom();
    menu_error_at_ = ImGui::GetTime();
  }
  // Quick Play's word when no server of the kind chosen (quick_event_, the server type page) has room.
  // When the only servers of that kind are community ones not updated to this game's version yet (server_list.h
  // needs_update; Quick Play never picks them), that is said instead.
  std::string QuickNoRoom() {
    int waiting = 0, others = 0;
    for (const ServerInfo& sv : list_.servers())
      if (EventPasses(quick_event_, sv)) ++(sv.needs_update ? waiting : others);
    if (waiting && !others)
      return TR("The community servers have not updated to the new version yet. Play on the official Reborn servers instead.");
    if (quick_event_ == kEventChristmas && !others)  // (the server type page's Christmas Event card, 15 Dec 2026)
      return TR("The Christmas Event is not running right now. Try again later, or choose another kind.");
    return quick_event_ == kEventAll
               ? std::string(TR("No server has room right now. Try again in a moment, or open the server browser."))
               : TRF("No {} server has room right now. Try again in a moment, or choose another kind.",
                     quick_event_ == kEventNight      ? TR("Night Ops")
                     : quick_event_ == kEventDaybreak ? TR("Daybreak")
                     : quick_event_ == kEventReborn   ? TR("Reborn Operations")
                     : quick_event_ == kEventChristmas ? TR("Christmas Event")
                                                      : TR("Classic"));
  }
  // The server browser, at once (until v0.4.0 a playstyle question came first: Modern is gone, TekRantGaming, 13 Nov
  // 2026).
  void OpenBrowser() {
    page_ = Page::kServers, row_ = 0, scroll_ = 0, servers_from_home_ = pre_game_;
    list_.RefreshNow();
    REXLOG_INFO("BF menu: server browser");
  }

  // A green button with a glyph and a label in the game's own lettering; true when clicked. `key`: the keyboard's
  // key shown, when not KeyFor(button).
  bool GreenButton(ImDrawList* d, const Stage& st, ImVec2 a, ImVec2 b, kit::Button button, const std::string& label,
                   const char* key = nullptr) {
    if (kit::kNewUi)  // the new UI's primary button: yellow, ink text
      return kit::PrimaryButton(d, a, b, st.u, PromptStyle(), button, key ? key : KeyFor(button), label,
                                std::min(18.0f, (b.y - a.y) / st.u * 0.46f));
    const bool hover = ImGui::IsMouseHoveringRect(a, b);
    d->AddRectFilled(ImVec2(a.x, b.y), ImVec2(b.x, b.y + st(3)), kit::kGreenShadow);
    d->AddRectFilled(a, b, hover ? IM_COL32(106, 154, 60, 255) : kit::kGreen);
    const float h = b.y - a.y;
    const float gw = kit::Glyph(d, PromptStyle(), button, key ? key : KeyFor(button), ImVec2(a.x + st(12), (a.y + b.y) * 0.5f), st(20));
    // The label shrinks to the button (a longer translation, lang.h).
    float cap = st(14), track = st(1);
    const float x0 = a.x + st(12) + gw + st(10), room = b.x - st(10) - x0;
    if (const float w = kit::GameTextWidth(kit::GameFont::kText, cap, label, track); w > room && w > 0)
      cap *= room / w, track *= room / w;
    kit::GameText(d, kit::GameFont::kText, cap, ImVec2(x0, a.y + (h - cap) * 0.5f), kit::kCream, label, track);
    return hover && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
  }

  // A paper card with a typed eyebrow, a heading and a line or two of text; `glyph` (if any) at its top right.
  // Returns true when clicked.
  bool InfoCard(ImDrawList* d, const Stage& st, ImVec2 a, ImVec2 b, int icon, kit::Button glyph, const std::string& eyebrow,
                const std::string& heading, const std::string& text) {
    const kit::Fonts& f = kit::GetFonts();
    const bool hover = ImGui::IsMouseHoveringRect(a, b);
    kit::PaperArt(d, a, b);
    if (hover) d->AddRect(a, b, kit::kGreen, 0, 0, st(2));
    if (icon >= 0) DrawCardIcon(d, st, icon, ImVec2(a.x + st(14), a.y + st(14)));
    if (glyph != kit::Button::kKey)
      kit::Glyph(d, PromptStyle(), glyph, KeyFor(glyph), ImVec2(b.x - st(16) - st(20), a.y + st(14) + st(10)), st(20));
    // (Under the icon, which ends 59 units down: at 56 the eyebrow sat behind it, TekRantGaming, 12 Nov 2026.)
    kit::Spaced(d, f.typed, st(10), ImVec2(a.x + st(18), a.y + st(70)), kit::kInkSection, eyebrow, st(2));
    kit::AddText(d, f.ui_bold, st(15), ImVec2(a.x + st(18), a.y + st(84)), kit::kInk, heading.c_str());
    kit::Wrapped(d, f.ui, st(12.75f), ImVec2(a.x + st(18), a.y + st(108)), kit::kInkFaint, text, b.x - a.x - st(36));
    return hover && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
  }

  // ---- the new UI's pieces for the menu pages (launcher_kit.h kNewUi, docs/UI-REVAMP.md)

  // A label in sentence case ("SERVER BROWSER" -> "Server browser", "UP TO DATE · 0.4.8.12" -> "Up to date · 0.4.8.12"):
  // our translated labels are kept in capitals; the new UI shows them as sentences. Letters past the first are made
  // small (ASCII only: a translation's accented capitals stay as they are, Japanese has none).
  static std::string Sentence(const std::string& t) { return kit::Sentence(t); }

  // A map's place (the recon print's typed coordinates); empty for a map we have none for.
  static std::string MapCoordinates(const std::string& map) {
    auto has = [&](const char* w) { return map.find(w) != std::string::npos; };
    if (has("Wake")) return "Wake Island \xC2\xB7 19\xC2\xB0" "17\xE2\x80\xB2N 166\xC2\xB0" "37\xE2\x80\xB2" "E";
    if (has("Iwo")) return "Iwo Jima \xC2\xB7 24\xC2\xB0" "47\xE2\x80\xB2N 141\xC2\xB0" "19\xE2\x80\xB2" "E";
    if (has("Arran")) return "Isle of Arran \xC2\xB7 55\xC2\xB0" "35\xE2\x80\xB2N 5\xC2\xB0" "12\xE2\x80\xB2" "W";  // ours
    if (has("Guadalcanal")) return "Guadalcanal \xC2\xB7 9\xC2\xB0" "26\xE2\x80\xB2S 160\xC2\xB0" "02\xE2\x80\xB2" "E";
    if (has("Coral")) return "Coral Sea \xC2\xB7 15\xC2\xB0" "00\xE2\x80\xB2S 155\xC2\xB0" "00\xE2\x80\xB2" "E";
    return {};
  }

  // The service record's number: the year and the player's id (or their name's), typed as an army serial.
  std::string RecordNumber() {
    uint32_t id = uint32_t(std::strtoul(settings_.Get("player_id", "0").c_str(), nullptr, 10));
    if (id == 0)
      for (char c : settings_.Get("player_name", "Soldier")) id = id * 131u + uint8_t(c);
    return fmt::format("1943-{:04d}", id % 10000);
  }

  // The icons rows other than the home's use (the pause's), numbered past the home's rows.
  static constexpr int kIconSquad = 100, kIconSwap = 101, kIconPad = 102, kIconExit = 103;
  // A row's line icon (the mockups' 24 px icons), centred at `c`, `s` its half size, drawn in `col`.
  void RowIcon(ImDrawList* d, const Stage& st, int row, ImVec2 c, float s, ImU32 col) {
    const float t = std::max(1.0f, st(1.25f));
    auto L = [&](float x0, float y0, float x1, float y1) {
      d->AddLine(ImVec2(c.x + x0 * s, c.y + y0 * s), ImVec2(c.x + x1 * s, c.y + y1 * s), col, t);
    };
    auto R = [&](float x0, float y0, float x1, float y1, float r = 0) {
      d->AddRect(ImVec2(c.x + x0 * s, c.y + y0 * s), ImVec2(c.x + x1 * s, c.y + y1 * s), col, r * s, 0, t);
    };
    switch (row) {
      case kRowBrowser:  // a list
        for (float y : {-0.6f, 0.0f, 0.6f}) L(-0.35f, y, 0.85f, y), d->AddCircleFilled(ImVec2(c.x - 0.75f * s, c.y + y * s), t, col);
        break;
      case kRowPrivateMatch:  // sliders
        L(-0.85f, -0.45f, 0.85f, -0.45f), L(-0.85f, 0.45f, 0.85f, 0.45f);
        d->AddCircleFilled(ImVec2(c.x + 0.3f * s, c.y - 0.45f * s), 0.22f * s, col);
        d->AddCircleFilled(ImVec2(c.x - 0.35f * s, c.y + 0.45f * s), 0.22f * s, col);
        break;
      case kRowSplit:  // ours: a picture in two halves
        R(-0.9f, -0.7f, 0.9f, 0.7f, 0.1f), L(0.0f, -0.7f, 0.0f, 0.7f);
        break;
      case kRowUnlockables:
      case kRowProjects:  // a grid of four
        R(-0.85f, -0.85f, -0.1f, -0.1f, 0.12f), R(0.1f, -0.85f, 0.85f, -0.1f, 0.12f);
        R(-0.85f, 0.1f, -0.1f, 0.85f, 0.12f), R(0.1f, 0.1f, 0.85f, 0.85f, 0.12f);
        break;
      case kRowStats:  // a table
        R(-0.85f, -0.75f, 0.85f, 0.75f, 0.1f), L(-0.85f, -0.25f, 0.85f, -0.25f), L(-0.25f, -0.25f, -0.25f, 0.75f);
        break;
      case kRowLeaderboards:  // a podium
        R(-0.9f, 0.0f, -0.3f, 0.75f), R(-0.3f, -0.6f, 0.3f, 0.75f), R(0.3f, -0.25f, 0.9f, 0.75f);
        break;
      case kRowAchievements:  // a medal
        L(-0.35f, -0.9f, 0.0f, -0.25f), L(0.35f, -0.9f, 0.0f, -0.25f);
        d->AddCircle(ImVec2(c.x, c.y + 0.3f * s), 0.5f * s, col, 16, t);
        break;
      case kRowBenchmark: {  // a gauge: its arc and needle
        d->PathArcTo(ImVec2(c.x, c.y + 0.3f * s), 0.85f * s, 3.14159265f, 6.28318531f, 16);
        d->PathStroke(col, 0, t);
        L(-0.85f, 0.3f, 0.85f, 0.3f), L(0.0f, 0.3f, 0.5f, -0.25f);
        break;
      }
      case kRowSettings: {  // a gear
        d->AddCircle(c, 0.32f * s, col, 12, t);
        for (int k = 0; k < 8; ++k) {
          const float an = k * 3.14159265f / 4;
          L(std::cos(an) * 0.55f, std::sin(an) * 0.55f, std::cos(an) * 0.88f, std::sin(an) * 0.88f);
        }
        break;
      }
      case kRowHelp: {  // a question in a circle
        d->AddCircle(c, 0.85f * s, col, 20, t);
        d->PathArcTo(ImVec2(c.x, c.y - 0.2f * s), 0.28f * s, 3.4f, 6.9f, 8);
        d->PathLineTo(ImVec2(c.x, c.y + 0.25f * s));
        d->PathStroke(col, 0, t);
        d->AddCircleFilled(ImVec2(c.x, c.y + 0.52f * s), t * 0.9f, col);
        break;
      }
      case kRowNews:  // a speech box
        R(-0.85f, -0.75f, 0.85f, 0.4f, 0.15f), L(-0.45f, 0.4f, -0.55f, 0.85f), L(-0.55f, 0.85f, -0.05f, 0.4f);
        break;
      case kRowUpdate:  // a turning arrow
        d->PathArcTo(c, 0.72f * s, 0.6f, 5.6f, 16);
        d->PathStroke(col, 0, t);
        L(0.6f, -0.85f, 0.62f, -0.38f), L(0.62f, -0.38f, 0.18f, -0.42f);
        break;
      case kRowReport:  // a flag
        L(-0.6f, -0.85f, -0.6f, 0.9f), R(-0.6f, -0.8f, 0.75f, 0.1f);
        break;
      case kIconSquad:  // two heads
        d->AddCircle(ImVec2(c.x - 0.3f * s, c.y - 0.3f * s), 0.3f * s, col, 12, t);
        d->AddCircle(ImVec2(c.x + 0.45f * s, c.y - 0.4f * s), 0.24f * s, col, 12, t);
        d->PathArcTo(ImVec2(c.x - 0.3f * s, c.y + 0.75f * s), 0.55f * s, 3.4f, 6.0f, 10), d->PathStroke(col, 0, t);
        d->PathArcTo(ImVec2(c.x + 0.45f * s, c.y + 0.45f * s), 0.42f * s, 3.6f, 6.1f, 10), d->PathStroke(col, 0, t);
        break;
      case kIconSwap:  // two arrows, either way
        L(-0.85f, -0.35f, 0.85f, -0.35f), L(0.85f, -0.35f, 0.45f, -0.75f);
        L(-0.85f, 0.35f, 0.85f, 0.35f), L(-0.85f, 0.35f, -0.45f, 0.75f);
        break;
      case kIconPad:  // a controller
        R(-0.9f, -0.5f, 0.9f, 0.55f, 0.4f), L(-0.55f, 0.0f, -0.2f, 0.0f), L(-0.375f, -0.17f, -0.375f, 0.17f);
        d->AddCircleFilled(ImVec2(c.x + 0.4f * s, c.y - 0.05f * s), t, col), d->AddCircleFilled(ImVec2(c.x + 0.6f * s, c.y + 0.12f * s), t, col);
        break;
      case kIconExit:  // out of a door
        L(-0.2f, -0.85f, -0.85f, -0.85f), L(-0.85f, -0.85f, -0.85f, 0.85f), L(-0.85f, 0.85f, -0.2f, 0.85f);
        L(-0.35f, 0.0f, 0.85f, 0.0f), L(0.85f, 0.0f, 0.5f, -0.35f), L(0.85f, 0.0f, 0.5f, 0.35f);
        break;
      case kRowQuit:  // the power sign
        d->PathArcTo(c, 0.72f * s, -1.05f, 4.19f, 16);
        d->PathStroke(col, 0, t);
        L(0, -0.95f, 0, -0.1f);
        break;
      default: break;
    }
  }

  // Quick Play as the list's first row: yellow, its line under it, A at its right; a dark ring when chosen.
  void QuickPlayRow(ImDrawList* d, const Stage& st, ImVec2 a, ImVec2 b, bool sel, bool hover) {
    if (kit::kFieldGlass) {  // version B (ui-themes/out/v12b_home_field.png): paper, the red tab, the brush in ink
      if (sel) d->AddRect(ImVec2(a.x - st(2.5f), a.y - st(2.5f)), ImVec2(b.x + st(2.5f), b.y + st(2.5f)), kit::kGreenBright, st(3.5f), 0, st(2));
      kit::Card(d, a, b, st.u);
      if (hover) d->AddRectFilled(a, b, IM_COL32(255, 255, 255, 30), st(2));
      d->AddRectFilled(a, ImVec2(a.x + st(4.7f), b.y), kit::kStamp, st(2), ImDrawFlags_RoundCornersLeft);
      const float my = (a.y + b.y) * 0.5f;
      const std::string label = TR("QUICK PLAY"), line = TR("The busiest server with room");
      const float gw = kit::Glyph(nullptr, PromptStyle(), kit::Button::kA, KeyFor(kit::Button::kA), ImVec2(0, 0), st(22), false);
      float cap = st(21);
      const float room = b.x - st(14) - gw - st(10) - (a.x + st(18));
      if (const float w = kit::GameTextWidth(kit::GameFont::kHeadline, cap, label); w > room) cap *= room / w;
      kit::GameText(d, kit::GameFont::kHeadline, cap, ImVec2(a.x + st(18), a.y + st(9)), kit::paper::kInk, label);
      kit::PixelText(d, kit::BodyFont(), st(11), ImVec2(a.x + st(18), a.y + st(36)), kit::paper::kInk2, line.c_str());
      kit::Glyph(d, PromptStyle(), kit::Button::kA, KeyFor(kit::Button::kA), ImVec2(b.x - st(14) - gw, my), st(22));
      return;
    }
    if (sel) d->AddRect(ImVec2(a.x - st(2.5f), a.y - st(2.5f)), ImVec2(b.x + st(2.5f), b.y + st(2.5f)), kit::glass::kInk, st(6.5f), 0, st(2));
    d->AddRectFilled(a, b, hover ? kit::glass::kYellowHover : kit::glass::kYellow, st(4.5f));
    const float my = (a.y + b.y) * 0.5f;
    const ImVec2 t0(a.x + st(16), my - st(6.5f)), t1(a.x + st(16), my + st(6.5f)), t2(a.x + st(27), my);
    d->AddTriangleFilled(t0, t1, t2, kit::glass::kOnYellow);
    const std::string label = TR("QUICK PLAY"), line = TR("The busiest server with room");
    const float gw = kit::Glyph(nullptr, PromptStyle(), kit::Button::kA, KeyFor(kit::Button::kA), ImVec2(0, 0), st(19), false);
    float ls = st(23);
    const float room = b.x - st(14) - gw - st(10) - (a.x + st(42));
    if (const float w = kit::SpacedWidth(kit::GetFonts().ui_bold, ls, label, st(0.5f)); w > room) ls *= room / w;
    kit::Spaced(d, kit::GetFonts().ui_bold, ls, ImVec2(a.x + st(42), a.y + st(7)), kit::glass::kOnYellow, label, st(0.5f));
    kit::PixelText(d, kit::BodyFont(), st(11), ImVec2(a.x + st(42), a.y + st(37)), IM_COL32(30, 27, 22, 190), line.c_str());
    kit::Glyph(d, PromptStyle(), kit::Button::kA, KeyFor(kit::Button::kA), ImVec2(b.x - st(14) - gw, my), st(19));
  }

  // The home's community cards: the app's tile, the button at its top right, a typed eyebrow, the heading, a line,
  // and a footer under a rule (a link at its left, a word at its right). True when clicked.
  bool CommunityCard(ImDrawList* d, const Stage& st, ImVec2 a, ImVec2 b, int icon, kit::Button glyph, const std::string& eyebrow,
                     const std::string& heading, const std::string& text, const std::string& foot_l, const std::string& foot_r) {
    const kit::Fonts& f = kit::GetFonts();
    const bool hover = ImGui::IsMouseHoveringRect(a, b);
    const kit::Inks& k = kit::kSheetInks;
    kit::Sheet(d, a, b, st.u);
    if (hover) d->AddRect(a, b, k.hover, st(kit::kFieldGlass ? 2 : 6.67f), 0, st(1.4f));
    DrawCardIcon(d, st, icon, ImVec2(a.x + st(14), a.y + st(14)));
    const float gw = kit::Glyph(nullptr, PromptStyle(), glyph, KeyFor(glyph), ImVec2(0, 0), st(18), false);
    kit::Glyph(d, PromptStyle(), glyph, KeyFor(glyph), ImVec2(b.x - st(16) - gw, a.y + st(23)), st(18));
    kit::Spaced(d, f.typed, st(10), ImVec2(a.x + st(16), a.y + st(69)), k.ink2, eyebrow, 0);
    kit::PixelText(d, f.ui_bold, st(15), ImVec2(a.x + st(16), a.y + st(83)), k.ink, heading.c_str());
    kit::Wrapped(d, kit::BodyFont(), st(11), ImVec2(a.x + st(16), a.y + st(108)), k.ink2, text, b.x - a.x - st(32));
    d->AddRectFilled(ImVec2(a.x + st(16), b.y - st(34)), ImVec2(b.x - st(16), b.y - st(34) + 1), k.rule);
    // Both ends of the foot only where both have room: the left one says more ("Noch nicht hinzugefügt").
    const float foot_w = b.x - a.x - st(32), left_w = kit::SpacedWidth(f.typed, st(10), foot_l, 0);
    if (!foot_l.empty())
      kit::Spaced(d, f.typed, left_w > foot_w ? NpFit(f.typed, st(10), foot_l, foot_w) : st(10), ImVec2(a.x + st(16), b.y - st(25)),
                  icon == 0 ? k.link : k.ink2, foot_l, 0);
    if (const float w = foot_r.empty() ? 0 : kit::SpacedWidth(f.typed, st(10), foot_r, 0); w > 0 && left_w + w + st(8) <= foot_w) {
      kit::Spaced(d, f.typed, st(10), ImVec2(b.x - st(16) - w, b.y - st(25)), k.ink2, foot_r, 0);
    }
    return hover && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
  }

#include <bf/reborn/menu/main_menu_page.inc>  // ours: the main menu as one panel
  void MenuPage(ImDrawList* d, ImGuiIO& io, Input in) {
    // Home while the game is not at its own menu yet: before it runs, and while it starts behind this page (started
    // for the shader page, PrepareShadersAtStart): a launcher page covers the game's films, title and sign in and
    // reads the controller itself; a server picked meanwhile is joined once the game's menu is up (Join's pending_).
    const bool home = pre_game_ || MenuDriverStage() < 2;
    page_ = home ? Page::kHome : Page::kMain;
    if (!bf::reborn::split_screen::second()) NotePage(home ? "home" : "main menu");  // ours: that player has a page of their own
    UpdateOnMenu();
    UpdateTick();
    OverlaysTick();
    if (!bf::reborn::split_screen::second()) WhatsNewTick();  // ours: nobody would see it there
    // ours: results that nobody saw, before the news and never over a pop-up (game_menu_benchmark.inc)
    if (!(whats_new_open_ || whats_new_pending_ || update_popup_ || new_version_popup_ || notice_popup_ || quit_popup_ ||
          steam_ask_ || steam_job_ || own_popup_ || exp_popup_ || tick_popup_ || pw_popup_ || news_open_))
      ShowUnseenResults();
    NewsTick();  // the news window once a run (game_menu_news.inc)
    OwnBackendTick();
    if (bf::reborn::split_screen::second()) return SecondPage(d, io, in);  // ours: that player has no main menu
    StartProjectArt();
    const Stage st = StageOf(io);
    const kit::Fonts& f = kit::GetFonts();
    const ImVec2 sz = io.DisplaySize;
    // Ours: the live picture behind the page, and the page as it was where the player turned it off (menu_scene_page.inc).
    const bool with_scene = SceneryHere();
    float words = 1;
    if (with_scene) words = SceneWords(io, SceneBackdrop(d, sz, st), in);
    else MenuBackdrop(d, sz, st);
    const int first_word = d->VtxBuffer.Size;
    bool online_ok = false;
    const std::string status = OnlineStatus(online_ok);
    const bool edit = MenuChrome(d, io, st, status, online_ok);
    (void)f;
    int clicked = -1, link = -1;
    if (with_scene) {  // ours: one panel with a sheet for the options (main_menu_page.inc)
      clicked = MenuPanel(d, io, st, in, quit_popup_ || steam_ask_ || steam_job_, online_ok, link);
    } else {
    // ---- the list (the new UI, docs/UI-REVAMP.md; the mockup ui-themes/menus_v10.py): one glass panel, Quick Play
    // first as the yellow primary, then the rows with their icons and notes in fixed columns, the lesser rows under a
    // rule, Quit last in red.
    const int n = kMenuRowCount;
    if (!quit_popup_) {
      if (in.up) home_row_ = (home_row_ + n - 1) % n;
      if (in.down) home_row_ = (home_row_ + 1) % n;
    }
    home_row_ = std::clamp(home_row_, 0, n - 1);
    {
      const ImVec2 ra = st.P(43, 91), rb = st.P(395, 659);
      kit::Glass(d, ra, rb, st.u, kit::glass::kTintList);
      float y = ra.y + st(8);
      for (int i = 0; i < n; ++i) {
        if (i == kRowNews || i == kRowQuit) {  // a rule between the groups
          d->AddRectFilled(ImVec2(ra.x + st(16), y + st(5)), ImVec2(rb.x - st(16), y + st(5) + std::max(1.0f, st(0.7f))),
                           kit::glass::kRule);
          y += st(11);
        }
        const MenuRow& row = kMenuRows[i];
        const bool primary = i == kRowQuick;
        const float h = primary ? st(59) : row.compact ? st(28) : st(33);  // ours: 28 and 33, one row more
        const ImVec2 a(ra.x + st(6), y), b(rb.x - st(6), y + h);
        const bool sel = home_row_ == i;
        const bool hover = ImGui::IsMouseHoveringRect(a, b);
        if (hover && io.MouseDelta.x + io.MouseDelta.y != 0 && !quit_popup_) home_row_ = i;
        if (hover && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !quit_popup_) clicked = i;
        if (primary) {
          QuickPlayRow(d, st, a, b, sel, hover);
          y += h + st(4);
          continue;
        }
        if (sel) kit::SelectedRow(d, a, b, st.u);
        else if (hover) d->AddRectFilled(a, b, IM_COL32(245, 241, 230, kit::kFieldGlass ? 20 : 14), st(3));
        const bool warn = i == kRowQuit;
        const ImU32 ink = warn ? kit::glass::kRed : kit::glass::kInk;
        RowIcon(d, st, i, ImVec2(a.x + st(19), (a.y + b.y) * 0.5f), row.compact ? st(11) : st(12.5f),
                warn ? kit::glass::kRed : kit::glass::kInk2);
        // The note (typewriter, right aligned): what the row holds now.
        std::string note;
        ImU32 note_col = kit::glass::kInk2;
        int badge = 0;
        if (i == kRowBrowser && list_.reachable() && !list_.servers().empty())
          note = list_.servers().size() == 1 ? TRF("{} server", list_.servers().size()) : TRF("{} servers", list_.servers().size());
        else if (i == kRowPrivateMatch) note = TR("Bots, your rules");
        else if (i == kRowSplit) note = bf::reborn::split_screen::first() ? TR("On") : TR("Two players, one PC");
        else if (i == kRowUnlockables) {
          const bool have = Truthy(Cvar("bf_skin_electric"));
          note = !have ? TR("0 of 1 unlocked") : Cvar("bf_skin_equipped") == "electric" ? TR("Electric equipped") : TR("1 of 1 unlocked");
        } else if (i == kRowHelp) note = TR("Tutorial, controls, credits");
        else if (i == kRowBenchmark) note = TR("Test this PC's performance");
        else if (i == kRowUpdate) {
          note = Sentence(UpdateNote());
          if (UpdateNote() == TRF("UP TO DATE \xC2\xB7 {}", BfVersion())) note_col = kit::glass::kGreen;
        } else if (i == kRowNews) badge = NewsUnseen();
        else if (i == kRowReport) note = Sentence(ReportRowNote()), note_col = kit::glass::kRed;
        const float note_size = row.compact ? st(10) : st(10.7f);
        const float right = b.x - st(12);
        float nw = note.empty() ? 0 : kit::SpacedWidth(kit::GetFonts().typed, note_size, note, 0);
        const std::string badge_text = badge > 0 ? TRF("{} new", badge) : std::string();
        if (badge > 0) nw = kit::TextWidth(kit::GetFonts().ui_bold, st(9.5f), badge_text) + st(12);
        // The name, shrunk to fit beside the note (a longer translation); the note gives way if it still does not.
        const float name_x = a.x + st(40);
        float size = row.compact ? st(13) : st(16.5f);
        ImFont* nf = row.compact ? kit::GetFonts().ui : kit::GetFonts().ui_bold;
        const std::string name = Sentence(TR(row.name));
        float room = right - (nw > 0 ? nw + st(12) : 0) - name_x;
        float tw = kit::TextWidth(nf, size, name);
        if (tw > room && nw > 0 && tw * 0.75f > room) note.clear(), badge = 0, nw = 0, room = right - name_x;
        if (tw > room) size *= std::max(0.6f, room / tw);
        if (kit::kFieldGlass && !row.compact && kit::GameFontReady(kit::GameFont::kHeadlineMedium)) {
          // version B: the released menus' brush capitals (cap 14 of the 16.5 the Oswald name had)
          const std::string caps = Upper(TR(row.name));
          float cap = st(14);
          if (const float w = kit::GameTextWidth(kit::GameFont::kHeadlineMedium, cap, caps); w > room) cap *= std::max(0.6f, room / w);
          kit::GameText(d, kit::GameFont::kHeadlineMedium, cap, ImVec2(name_x, (a.y + b.y) * 0.5f - cap * 0.5f), ink, caps);
        } else {
          kit::PixelText(d, nf, size, ImVec2(name_x, (a.y + b.y) * 0.5f - size * 0.62f), ink, name.c_str());
        }
        if (badge > 0) {
          const ImVec2 p0(right - nw, (a.y + b.y) * 0.5f - st(7.5f)), p1(right, (a.y + b.y) * 0.5f + st(7.5f));
          d->AddRectFilled(p0, p1, kit::glass::kRed, st(7.5f));
          kit::PixelText(d, kit::GetFonts().ui_bold, st(9.5f), ImVec2(p0.x + st(6), p0.y + st(1.2f)), IM_COL32(255, 255, 255, 255),
                         badge_text.c_str());
        } else if (!note.empty()) {
          kit::Spaced(d, kit::GetFonts().typed, note_size, ImVec2(right - nw, (a.y + b.y) * 0.5f - note_size * 0.6f), note_col, note, 0);
        }
        y += h;
      }
    }
    }
    int card = -1;
    bool quick = false;  // ours: the band's server was clicked
    if (with_scene) {  // ours: the picture has the room of the cards
      quick = SceneBand(d, st, online_ok, quit_popup_ || steam_ask_ || steam_job_), card = link;
    } else {
    // ---- the Quick Play card: the busiest server with room, its map as a recon print
    {
      std::vector<ServerInfo> keep;
      const ServerInfo* best = QuickPlayServer(keep);
      const ImVec2 ha = st.P(416, 91), hb = st.P(1237, 360);
      const kit::Inks& k = kit::kSheetInks;
      kit::Sheet(d, ha, hb, st.u);
      const std::string map = best ? (best->map.empty() ? std::string("Wake Island") : best->map) + (best->rush ? std::string(" \xC2\xB7 ") + TR("Rush") : std::string()) : std::string("Wake Island");  // ours: the mode
      const bool garland = kit::ChristmasLight();  // the light Christmas dress: its one string of lights, over the map
      const ImVec2 pa(ha.x + 1, ha.y + 1), pb(hb.x - 1, ha.y + st(157));
      d->PushClipRect(pa, pb, true);
      MapPicture(d, st.u * 1.5f, pa, pb, map);
      d->PopClipRect();
      // the print's border, and the corners the glass rounds
      d->AddRect(ImVec2(pa.x + st(2.3f), pa.y + st(2.3f)), ImVec2(pb.x - st(2.3f), pb.y - st(2.3f)), IM_COL32(240, 234, 220, 230), 0, 0,
                 st(4.7f));
      d->AddRect(ImVec2(pa.x + st(4.7f), pa.y + st(4.7f)), ImVec2(pb.x - st(4.7f), pb.y - st(4.7f)), IM_COL32(30, 27, 22, 38), 0, 0, 1.0f);
      d->AddLine(ImVec2(pa.x, pb.y), ImVec2(pb.x, pb.y), IM_COL32(255, 255, 255, 128), 1.0f);
      if (garland) kit::ChristmasGarland(d, ha, hb, st.u);
      {  // the typed slip pasted on (under the lights while they hang)
        const std::string slip = TR("Quick Play \xC2\xB7 the busiest server with room");
        const float ts = st(10.7f), sw = kit::SpacedWidth(kit::GetFonts().typed, ts, slip, 0);
        const ImVec2 s0(pa.x + st(20), pa.y + st(garland ? 30 : 17)), s1(s0.x + sw + st(19), s0.y + st(22));
        kit::Turn t(d, ImVec2((s0.x + s1.x) * 0.5f, (s0.y + s1.y) * 0.5f), -1.2f);
        d->AddRectFilled(ImVec2(s0.x + st(1), s0.y + st(2)), ImVec2(s1.x + st(1), s1.y + st(2)), IM_COL32(0, 0, 0, 60));
        d->AddRectFilled(s0, s1, IM_COL32(239, 232, 214, 255));
        kit::Fibre(d, s0, s1, st.u, 0.35f);
        kit::Spaced(d, kit::GetFonts().typed, ts, ImVec2(s0.x + st(9.5f), s0.y + st(4.5f)), kit::paper::kInk,  // dark ink: the slip is paper on the photo
                    slip, 0);
      }
      if (const std::string at = MapCoordinates(map); !at.empty()) {  // the typed coordinates
        const float ts = st(10), cw = kit::SpacedWidth(kit::GetFonts().typed, ts, at, st(0.3f));
        const ImVec2 c(pb.x - st(18) - cw, pb.y - st(13) - ts);
        kit::Spaced(d, kit::GetFonts().typed, ts, ImVec2(c.x + 1, c.y + 1.5f), IM_COL32(0, 0, 0, 170), at, st(0.3f));
        kit::Spaced(d, kit::GetFonts().typed, ts, c, IM_COL32(255, 255, 255, 235), at, st(0.3f));
      }
      // the band under the print: the kind, the map, the server; QUICK PLAY at the right
      const float x0 = ha.x + st(20), y0 = pb.y + st(14);
      const bool reborn = best && best->reborn_ops;
      d->AddRectFilled(ImVec2(x0, y0 + st(3.5f)), ImVec2(x0 + st(6), y0 + st(9.5f)), reborn ? kit::film::kCyan : kit::glass::kYellow, st(1));
      const std::string kind = reborn ? TR("Reborn Operations") : TR("Classic");
      kit::PixelText(d, kit::GetFonts().ui_bold, st(11), ImVec2(x0 + st(10), y0), k.ink, kind.c_str());
      float ms = st(42);
      const float mroom = hb.x - st(20) - st(185) - x0;
      if (const float mw = kit::TextWidth(kit::GetFonts().ui_bold, ms, map); mw > mroom) ms *= mroom / mw;
      if (kit::kFieldGlass && kit::GameFontReady(kit::GameFont::kHeadline)) {  // version B: the brush, the released map titles
        float cap = st(30);
        if (const float mw = kit::GameTextWidth(kit::GameFont::kHeadline, cap, Upper(map)); mw > mroom) cap *= mroom / mw;
        kit::GameText(d, kit::GameFont::kHeadline, cap, ImVec2(x0, y0 + st(20)), k.ink, Upper(map));
      } else {
        kit::PixelText(d, kit::GetFonts().ui_bold, ms, ImVec2(x0 - st(1), y0 + st(14)), k.ink, map.c_str());
      }
      const float ly = y0 + st(14) + st(42) * 1.22f;
      if (!online_ok || !best) {
        const std::string why = !online_ok ? std::string(TR("The server list is not reachable right now"))
                                           : std::string(TR("No server has room right now"));
        kit::PixelText(d, kit::GetFonts().ui_bold, st(12.5f), ImVec2(x0, ly), k.ink2, why.c_str());
      } else {
        const std::string who = best->name;
        const float nw = std::min(kit::TextWidth(kit::GetFonts().ui_bold, st(12.5f), who), mroom * 0.62f);
        d->PushClipRect(ImVec2(x0, ly - st(2)), ImVec2(x0 + nw, ly + st(18)), true);
        kit::PixelText(d, kit::GetFonts().ui_bold, st(12.5f), ImVec2(x0, ly), k.ink, who.c_str());
        d->PopClipRect();
        const std::string more = TRF("{}/{} players", best->players, best->max_players) +
                                 (best->ping_ms >= 0 ? " \xC2\xB7 " + TRF("{} ms", best->ping_ms) : std::string());
        kit::Spaced(d, kit::GetFonts().typed, st(11.5f), ImVec2(x0 + nw + st(10), ly + st(1)), k.ink2, more, 0);
      }
      if (!menu_error_.empty() && ImGui::GetTime() - menu_error_at_ < 8.0)
        kit::PixelText(d, kit::BodyFont(), st(11), ImVec2(x0, ly + st(19)), k.red, menu_error_.c_str());
      const ImVec2 q0(hb.x - st(20) - st(171), pb.y + st(25)), q1(hb.x - st(20), pb.y + st(25) + st(51));
      if (kit::PrimaryButton(d, q0, q1, st.u, PromptStyle(), kit::Button::kA, KeyFor(kit::Button::kA), TR("QUICK PLAY"), 21))
        clicked = kRowQuick;
    }
    // ---- the playtest notice, a strip
    {
      const ImVec2 a = st.P(416, 371), b = st.P(1237, 410);
      const kit::Inks& k = kit::kSheetInks;
      kit::Sheet(d, a, b, st.u);
      d->AddRectFilled(a, ImVec2(a.x + st(kit::kFieldGlass ? 4 : 2.7f), b.y), kit::kFieldGlass ? kit::kStamp : k.red,
                       st(kit::kFieldGlass ? 2 : 6.67f), ImDrawFlags_RoundCornersLeft);
      float x = a.x + st(16);
      const float pw = kit::ArtAt(d, "corsair", ImVec2(x, (a.y + b.y) * 0.5f), st(22), IM_COL32(40, 36, 30, 230));
      x += (pw > 0 ? pw : 0) + st(14);
      const std::string notice = TR("Playtest notice");
      kit::Spaced(d, kit::GetFonts().typed, st(10.7f), ImVec2(x, (a.y + b.y) * 0.5f - st(6.4f)), k.red, notice, 0);
      x += kit::SpacedWidth(kit::GetFonts().typed, st(10.7f), notice, 0) + st(12);
      // (Until 13 Nov 2026 it told players to avoid flying with mouse and keyboard; pull request 11's mouse flying
      // is in, on TekRantGaming's word.)
      const std::string t = TR("New: planes fly with the mouse. Left and right roll, back and forward pitch, A and D the rudder. "
                               "Tell us how it feels.");
      d->PushClipRect(ImVec2(x, a.y), ImVec2(b.x - st(14), b.y), true);
      kit::PixelText(d, kit::BodyFont(), st(11.3f), ImVec2(x, (a.y + b.y) * 0.5f - st(7.5f)), k.ink, t.c_str());
      d->PopClipRect();
    }
    // ---- the service record, Discord and Steam
    {
      const ImVec2 a = st.P(416, 420), b = st.P(816, 659);
      const kit::Inks& k = kit::kSheetInks;
      kit::Sheet(d, a, b, st.u);
      d->PushClipRect(a, b, true);
      kit::ArtAt(d, "portrait_us_rifleman", ImVec2(a.x - st(6), b.y - st(98)), st(200));
      d->PopClipRect();
      RankInsignia(d, st, ImVec2(b.x - st(48), a.y + st(124)), st(64), Rank());
      const float tx = a.x + st(128), tr = b.x - st(92);
      kit::Spaced(d, kit::GetFonts().typed, st(10), ImVec2(tx, a.y + st(17)), k.ink2, TR("Service record"), 0);
      {
        const std::string no = TRF("No. {}", RecordNumber());
        const float w = kit::SpacedWidth(kit::GetFonts().typed, st(10), no, 0);
        // At the card's corner (the insignia is lower down): clear of the label at the larger caption size.
        kit::Spaced(d, kit::GetFonts().typed, st(10), ImVec2(b.x - st(18) - w, a.y + st(17)), k.ink3, no, 0);
      }
      const std::string name = settings_.Get("player_name", "Soldier");
      clan::DrawTagged(d, kit::GetFonts().ui_bold, st(15.5f), ImVec2(tx, a.y + st(31)), k.ink, name, clan::OwnTag(), k.red);
      const std::string l1 = TRF("Rank {} \xC2\xB7 {}", Rank(), career::RankName(Rank()));
      kit::PixelText(d, kit::BodyFont(), st(11), ImVec2(tx, a.y + st(55)), k.ink2, l1.c_str());
      const std::string score = Thousands((long long)CareerScore());
      const std::string hours = TRF("{} h", int(CareerSeconds() / 3600));
      const float ww = (tr - tx - st(7)) * 0.5f;
      const std::pair<std::string, std::string> wells[] = {{score, TR("score")}, {hours, TR("in the field")}};
      for (int w = 0; w < 2; ++w) {
        const ImVec2 w0(tx + w * (ww + st(7)), a.y + st(78)), w1(w0.x + ww, w0.y + st(41));
        d->AddRectFilled(w0, w1, k.well, st(4));
        if (!kit::kFieldGlass) d->AddRect(w0, w1, IM_COL32(30, 27, 22, 15), st(4), 0, 1.0f);
        kit::PixelText(d, kit::GetFonts().ui_bold, st(15), ImVec2(w0.x + st(8), w0.y + st(4)), k.ink, wells[w].first.c_str());
        kit::Spaced(d, kit::GetFonts().typed, st(9.3f), ImVec2(w0.x + st(8), w0.y + st(25)), k.ink2, wells[w].second, 0);
      }
      long long left = 0;
      const float progress = career::ToNext(CareerScore(), left);
      kit::Track(d, ImVec2(tx, a.y + st(130)), ImVec2(tr, a.y + st(133.5f)), progress);
      const std::string next =
          Rank() < career::kTopRank ? TRF("{} points to {}", Thousands(left), career::RankName(Rank() + 1)) : std::string(TR("The top rank"));
      kit::Spaced(d, kit::GetFonts().typed, NpFit(kit::GetFonts().typed, st(9.5f), next, tr - tx), ImVec2(tx, a.y + st(140)), k.ink2, next, 0);
    }
    if (CommunityCard(d, st, st.P(827, 420), st.P(1027, 659), 0, kit::Button::kX, TR("Community"), TR("Join our Discord"),
                      TR("Playtest news, servers and bug reports."), "discord.gg/8eakYSvBZS", ""))
      card = 0;
    if (CommunityCard(d, st, st.P(1037, 420), st.P(1237, 659), 1, kit::Button::kY, TR("Shortcut"),
                      steam_added_ ? TR("Added to Steam") : TR("Add to Steam"),
                      steam_added_ ? TR("In your Steam library, with the game's artwork.")
                                   : TR("The game's artwork and controller support in Big Picture."),
                      steam_added_ ? TR("In your library") : TR("Not added yet"), TR("One press")))
      card = 1;
    }
    // ---- the foot
    Prompts(d, st, st.P(48, 720 - 24 - 34), {{kit::Button::kA, TR("SELECT")}, {kit::Button::kB, with_scene && panel_in_ ? TR("BACK") : TR("QUIT")}}, in, 15);
    MenuFoot(d, st);
    FadeFrom(d, first_word, words);  // ours
    CheckSteamOnce();
    if (SteamDialog(d, io, st, in)) return;
    if (quit_popup_) {
      bool yes = false;
      if (Question(d, io, st, TR("QUIT THE GAME?"), TR("Battlefield 1943 Reborn closes. Your settings are saved."), TR("Cancel"),
                   TR("Quit"), in, yes)) {
        quit_popup_ = false;
        REXLOG_INFO("BF menu: quit {}", yes ? "chosen" : "cancelled");
        if (yes && quit_) quit_();
      }
      return;
    }
    if (edit || in.view) return BeginAccount(false);
    if (with_scene) {  // ours
      clicked = PanelPress(in, clicked), in.accept = false;
      if (quick) clicked = kRowQuick;
    }
    if (in.x || card == 0) OpenUrl(kDiscordUrl);
    if (in.y || card == 1) AddToSteam();
    if (in.back) {
      quit_popup_ = true, popup_row_ = 0;
      return;
    }
    if (in.accept) clicked = home_row_;
    if (clicked < 0) return;
    if (!with_scene) home_row_ = clicked;
    if (clicked == kRowOffline) return OpenOffline();  // ours: not one of Reborn's rows
    if (clicked >= kRowWatch && clicked <= kRowRead) return OpenExtras(clicked);  // ours
    REXLOG_INFO("BF menu: {}", kMenuRows[clicked].name);
    switch (clicked) {
      case kRowQuick: return OpenModes(true);
      case kRowBrowser: return OpenModes(false);
      case kRowPrivateMatch:
        OpenCustomMatch();  // ours: its page as one list
        return;
      case kRowSplit: return OpenSplitScreen();
      case kRowStats: page_ = Page::kStats; return;
      case kRowLeaderboards: page_ = Page::kLeaderboards, lb_from_pause_ = false, lb_asked_at_ = -100; return;
      case kRowAchievements: page_ = Page::kAchievements, ach_scroll_ = 0, ach_from_pause_ = false; return;
      case kRowBenchmark: return OpenBenchmark();
      case kRowSettings:
        // (from Home also while the game starts behind it: a launcher page reads the controller itself)
        page_ = Page::kSettings, from_home_ = home, from_pause_ = false, tab_ = with_scene ? PanelTab() : 0, row_ = 0, scroll_ = 0, sub_ = kSubNone;
        return;
      case kRowHelp: page_ = Page::kHelp, help_row_ = 0; return;
      case kRowUnlockables: page_ = Page::kUnlockables; return;
      case kRowNews: OpenNews("the News row"); return;
      case kRowUpdate: return UpdateNow();
      case kRowReport: page_ = Page::kReport; return;
      case kRowProjects: page_ = Page::kProjects, project_ = 0; return;
      case kRowQuit: quit_popup_ = true, popup_row_ = 0; return;
      default: return;
    }
  }
