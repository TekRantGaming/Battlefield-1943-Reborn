  // The main menu as one panel (docs/r2d/main-menu.md): a part of Reborn's menu class. Its list has the four main options, the
  // little footer, and Discord and Steam at the foot. PLAY, SOLDIER, SETTINGS and EXTRAS bring a sheet in from the left that covers
  // all of it; B takes the sheet back. It stands wherever the live picture or its still one is behind the menu; without one
  // the page is as it was.

  // Rows of the panel and of its sheets are Reborn's own (MenuRowId); these are only signs.
  static constexpr int kIconScreen = 110, kIconSpeaker = 111;
  // Not a row of Reborn's: films, pictures, music and the story of the game (extras_page.inc).
  static constexpr int kRowExtras = 120;
  struct PanelItem {
    int row;           // what it opens, and its sign for the main ones
    const char* name;  // capitals, as Reborn's own names are kept
    const char* line;
  };
  struct PanelOption {
    int row, icon;
    const char *name, *line, *about;
    int tab = 0;  // of the settings
  };
  static constexpr int kPanelMains = 4, kPanelItems = 10, kPanelGroups = 4, kPanelOptions = 5;
  static constexpr int PanelCount(int group) { return group == 1 || group == 3 ? 4 : 5; }
  static const PanelItem& PanelAt(int i) {
    static constexpr PanelItem kItems[kPanelItems] = {
        {kRowQuick, N_("PLAY"), N_("Online, offline or side by side")}, {kRowStats, N_("SOLDIER"), N_("Career, medals, unlocks")},
        {kRowSettings, N_("SETTINGS"), N_("Picture, sound, controls")}, {kRowExtras, N_("EXTRAS"), N_("Films, pictures, music")},
        {kRowHelp, N_("HELP"), N_("Tutorial, controls, credits")}, {kRowNews, N_("NEWS"), ""}, {kRowUpdate, N_("UPDATE"), ""},
        {kRowReport, N_("REPORT AN ISSUE"), ""}, {kRowProjects, N_("MORE FROM TRG STUDIOS"), ""}, {kRowQuit, N_("QUIT"), ""}};
    return kItems[std::clamp(i, 0, kPanelItems - 1)];
  }
  static const PanelOption& PanelOptionAt(int group, int i) {
    static constexpr PanelOption kOptions[kPanelGroups][kPanelOptions] = {
        {{kRowQuick, kRowQuick, N_("QUICK PLAY"), N_("The busiest server with room"), N_("Joins the busiest server that still has room for you.")},
         {kRowBrowser, kRowBrowser, N_("SERVER BROWSER"), N_("Pick your own server"), N_("Every server with its map, its players and its ping. Pick one and join.")},
         {kRowOffline, kRowOffline, N_("OFFLINE WITH BOTS"), N_("Choose a match and play"), N_("Each kind of match against bots is one press away. No internet needed.")},
         {kRowPrivateMatch, kRowPrivateMatch, N_("CUSTOM MATCH"), N_("Your rules, for everybody"), N_("Host a match online or on your network, by the rules you set.")},
         {kRowSplit, kRowSplit, N_("SPLIT SCREEN"), N_("Two to four players, one PC"), N_("Two to four players on this PC, each with a part of the screen.")}},
        {{kRowStats, kRowStats, N_("STATS & AWARDS"), N_("Your career in numbers"), N_("Your kills, medals, hours and everything else you have done.")},
         {kRowUnlockables, kRowUnlockables, N_("UNLOCKABLES"), "", N_("What you can unlock for your soldier, and how to get it.")},
         {kRowAchievements, kRowAchievements, N_("ACHIEVEMENTS"), N_("What is left to earn"), N_("Every achievement, and how far you are with each.")},
         {kRowLeaderboards, kRowLeaderboards, N_("LEADERBOARDS"), N_("You against everyone"), N_("Where you stand against every other player.")}},
        {{kRowSettings, kIconScreen, N_("GRAPHICS"), N_("Preset, upscaling, effects"), N_("Presets, upscaling, view distance and effects."), kTabGraphics},
         {kRowSettings, kIconSpeaker, N_("SOUND"), N_("Volumes, voice chat"), N_("The volume of everything, and voice chat."), kTabAudio},
         {kRowSettings, kIconPad, N_("CONTROLS"), N_("Controller, mouse, keys"), N_("Sensitivity, aiming and every button and key."), kTabControls},
         {kRowBenchmark, kRowBenchmark, N_("BENCHMARK"), N_("Test this PC's performance"), N_("Measures how fast this PC runs the game, with every result kept.")},
         {kRowSettings, kRowSettings, N_("ALL SETTINGS"), N_("Every page of them"), N_("Every settings page, from the first one on."), kTabDisplay}},
        {{kRowWatch, kRowWatch, N_("WATCH"), N_("Trailers, interviews, reviews"), N_("Old and new films about the game. They come over the internet while you watch.")},
         {kRowGallery, kRowGallery, N_("GALLERY"), N_("Paintings, posters, emblems"), N_("The art of the game, taken from your own copy, as large as your screen.")},
         {kRowMusic, kRowMusic, N_("MUSIC"), N_("The themes and the radio"), N_("The music of the game, taken from your own copy, from the first note to the last.")},
         {kRowRead, kRowRead, N_("READ"), N_("The story of the game"), N_("From a small idea in Stockholm to the last round, and what came after.")}}};
    return kOptions[std::clamp(group, 0, kPanelGroups - 1)][std::clamp(i, 0, PanelCount(std::clamp(group, 0, kPanelGroups - 1)) - 1)];
  }

  int panel_main_ = 0, panel_option_ = 0;
  bool panel_in_ = false;      // the sheet of panel_main_ is over the panel
  int panel_home_ = kRowQuick;  // the row that home_row_ was left on: another one there means that a page chose it
  float panel_cover_ = 0;      // how far the sheet is in, as time
  float panel_lit_[kPanelItems] = {}, panel_glide_ = -1;
  double panel_came_at_ = -100, panel_seen_at_ = -100;
  int panel_seen_ = -1;
  double panel_ach_at_ = -100, panel_bench_at_ = -100, panel_bench_ = 0;
  std::vector<std::pair<uint32_t, bool>> panel_ach_;  // each achievement's picture, and whether one has it

  static float PanelSmooth(float t) { t = std::clamp(t, 0.0f, 1.0f); return t * t * (3 - 2 * t); }
  static float PanelEase(float t) { t = std::clamp(t, 0.0f, 1.0f); return 1 - (1 - t) * (1 - t) * (1 - t); }
  static float PanelLands(float t) {  // quick in, a little too far, and back
    t = std::clamp(t, 0.0f, 1.0f) - 1;
    return 1 + 1.9f * t * t * t + 0.9f * t * t;
  }
  static float PanelStep(const ImGuiIO& io) { return std::min(io.DeltaTime, 0.05f); }  // a slow frame does not skip the way

  // ---- where the player is
  void PanelOpen(int option, bool at_once) {
    panel_in_ = true, panel_option_ = option, panel_glide_ = -1;
    panel_came_at_ = at_once ? -100 : ImGui::GetTime();
    if (at_once) panel_cover_ = 1;
  }
  // A page names the row it goes back to (home_row_). The sheet stays as it was left, so this only matters for a page that was
  // opened from somewhere else.
  void PanelFollow() {
    if (loading_ != Loading::kOver) panel_in_ = false, panel_cover_ = 0;  // a new menu begins with the panel
    if (home_row_ == panel_home_) return;
    const int row = home_row_;
    panel_in_ = false, panel_cover_ = 0;
    for (int i = 0; i < kPanelItems; ++i)
      if (PanelAt(i).row == row) return void(panel_main_ = i);
    for (int g = 0; g < kPanelGroups; ++g)
      for (int i = 0; i < PanelCount(g); ++i)
        if (PanelOptionAt(g, i).row == row) return panel_main_ = g, PanelOpen(i, true);
  }
  void PanelMove(const Input& in) {
    int& at = panel_in_ ? panel_option_ : panel_main_;
    const int n = panel_in_ ? PanelCount(panel_main_) : kPanelItems;
    if (in.up) at = (at + n - 1) % n;
    if (in.down) at = (at + 1) % n;
  }
  // After the page is drawn: A and B, and a click (`clicked` is a main item, or an option of the sheet). Gives Reborn's row to
  // open, or -1; what it used is taken out of `in`.
  int PanelPress(Input& in, int clicked) {
    if (panel_in_) {
      if (in.back) {
        panel_in_ = false, in.back = false;
        return -1;
      }
      in.x = in.y = false;  // their signs are under the sheet
      if (in.accept) clicked = panel_option_;
      if (clicked < 0) return -1;
      panel_option_ = clicked;
      return PanelOptionAt(panel_main_, clicked).row;
    }
    if (in.accept) clicked = panel_main_;
    if (clicked < 0) return -1;
    panel_main_ = clicked;
    if (clicked >= kPanelGroups) return PanelAt(clicked).row;
    REXLOG_INFO("BF menu: {}, its options", PanelAt(clicked).name);
    PanelOpen(0, false);
    return -1;
  }
  int PanelTab() const { return panel_in_ && panel_main_ == 2 ? PanelOptionAt(2, panel_option_).tab : 0; }
  // For the menus' sounds (game_menu.cpp SoundLookNow): where one is, and whether the sheet is there.
  int PanelPlace() const { return panel_main_ * kPanelOptions + panel_option_; }

  // ---- its parts
  void PanelIcon(ImDrawList* d, const Stage& st, int icon, ImVec2 c, float r, ImU32 col) {
    const float t = std::max(1.0f, st(1.4f));
    if (icon == kRowQuick) {
      d->AddTriangle(ImVec2(c.x - r * 0.5f, c.y - r * 0.8f), ImVec2(c.x + r * 0.85f, c.y), ImVec2(c.x - r * 0.5f, c.y + r * 0.8f), col, st(1.6f));
    } else if (icon == kIconScreen) {
      d->AddRect(ImVec2(c.x - r * 0.95f, c.y - r * 0.75f), ImVec2(c.x + r * 0.95f, c.y + r * 0.45f), col, r * 0.12f, 0, t);
      d->AddLine(ImVec2(c.x, c.y + r * 0.45f), ImVec2(c.x, c.y + r * 0.8f), col, t);
      d->AddLine(ImVec2(c.x - r * 0.45f, c.y + r * 0.8f), ImVec2(c.x + r * 0.45f, c.y + r * 0.8f), col, t);
    } else if (icon == kIconSpeaker) {
      const ImVec2 horn[] = {ImVec2(c.x - r * 0.85f, c.y - r * 0.3f), ImVec2(c.x - r * 0.45f, c.y - r * 0.3f), ImVec2(c.x, c.y - r * 0.75f),
                             ImVec2(c.x, c.y + r * 0.75f), ImVec2(c.x - r * 0.45f, c.y + r * 0.3f), ImVec2(c.x - r * 0.85f, c.y + r * 0.3f)};
      d->AddPolyline(horn, 6, col, ImDrawFlags_Closed, t);
      for (const float ring : {0.45f, 0.85f}) d->PathArcTo(ImVec2(c.x, c.y), r * ring, -0.8f, 0.8f, 10), d->PathStroke(col, 0, t);
    } else if (icon == kRowOffline) {  // a bot's head
      d->AddRect(ImVec2(c.x - r * 0.8f, c.y - r * 0.4f), ImVec2(c.x + r * 0.8f, c.y + r * 0.8f), col, r * 0.2f, 0, t);
      d->AddLine(ImVec2(c.x, c.y - r * 0.4f), ImVec2(c.x, c.y - r * 0.72f), col, t), d->AddCircleFilled(ImVec2(c.x, c.y - r * 0.85f), r * 0.16f, col);
      for (const float eye : {-0.34f, 0.34f}) d->AddCircleFilled(ImVec2(c.x + r * eye, c.y + r * 0.1f), r * 0.15f, col);
      d->AddLine(ImVec2(c.x - r * 0.34f, c.y + r * 0.48f), ImVec2(c.x + r * 0.34f, c.y + r * 0.48f), col, t);
    } else if (icon == kRowExtras) {  // a box that things are kept in
      d->AddRect(ImVec2(c.x - r * 0.95f, c.y - r * 0.8f), ImVec2(c.x + r * 0.95f, c.y - r * 0.25f), col, r * 0.1f, 0, t);
      d->AddRect(ImVec2(c.x - r * 0.78f, c.y - r * 0.25f), ImVec2(c.x + r * 0.78f, c.y + r * 0.8f), col, r * 0.1f, 0, t);
      d->AddLine(ImVec2(c.x - r * 0.28f, c.y + r * 0.12f), ImVec2(c.x + r * 0.28f, c.y + r * 0.12f), col, t);
    } else if (icon == kRowWatch) {  // a strip of film
      d->AddRect(ImVec2(c.x - r * 0.95f, c.y - r * 0.75f), ImVec2(c.x + r * 0.95f, c.y + r * 0.75f), col, r * 0.1f, 0, t);
      for (const float side : {-0.52f, 0.52f}) {
        d->AddLine(ImVec2(c.x - r * 0.95f, c.y + r * side * 0.84f), ImVec2(c.x + r * 0.95f, c.y + r * side * 0.84f), col, t * 0.7f);
        for (int i = 0; i < 4; ++i) d->AddRectFilled(ImVec2(c.x + r * (-0.76f + 0.42f * float(i)), c.y + r * (side * 1.14f - 0.07f)), ImVec2(c.x + r * (-0.58f + 0.42f * float(i)), c.y + r * (side * 1.14f + 0.07f)), col);
      }
    } else if (icon == kRowGallery) {  // a picture in its frame
      d->AddRect(ImVec2(c.x - r * 0.95f, c.y - r * 0.75f), ImVec2(c.x + r * 0.95f, c.y + r * 0.75f), col, r * 0.1f, 0, t);
      const ImVec2 hills[] = {ImVec2(c.x - r * 0.72f, c.y + r * 0.45f), ImVec2(c.x - r * 0.2f, c.y - r * 0.18f), ImVec2(c.x + r * 0.12f, c.y + r * 0.2f), ImVec2(c.x + r * 0.36f, c.y - r * 0.02f), ImVec2(c.x + r * 0.72f, c.y + r * 0.45f)};
      d->AddPolyline(hills, 5, col, 0, t), d->AddCircleFilled(ImVec2(c.x + r * 0.46f, c.y - r * 0.38f), r * 0.14f, col);
    } else if (icon == kRowMusic) {  // a record
      d->AddCircle(c, r * 0.95f, col, 32, t), d->AddCircle(c, r * 0.36f, col, 24, t), d->AddCircleFilled(c, r * 0.1f, col);
      for (const float at : {-1.2f, 1.94f}) d->PathArcTo(c, r * 0.66f, at, at + 0.8f, 8), d->PathStroke(col, 0, t * 0.8f);
    } else if (icon == kRowRead) {  // an open book
      d->AddLine(ImVec2(c.x, c.y - r * 0.5f), ImVec2(c.x, c.y + r * 0.72f), col, t);
      for (const float side : {-1.0f, 1.0f}) {
        const ImVec2 leaf[] = {ImVec2(c.x, c.y - r * 0.5f), ImVec2(c.x + side * r * 0.4f, c.y - r * 0.72f), ImVec2(c.x + side * r * 0.95f, c.y - r * 0.62f), ImVec2(c.x + side * r * 0.95f, c.y + r * 0.56f),
                               ImVec2(c.x + side * r * 0.4f, c.y + r * 0.5f), ImVec2(c.x, c.y + r * 0.72f)};
        d->AddPolyline(leaf, 6, col, 0, t);
      }
    } else {
      RowIcon(d, st, icon, c, r, col);
    }
  }
  static float PanelCap(kit::GameFont font, float cap, const std::string& t, float room) {
    const float w = kit::GameTextWidth(font, cap, t);
    return w > room ? cap * std::max(0.5f, room / w) : cap;
  }
  void PanelRule(ImDrawList* d, const Stage& st, float x0, float x1, float y) {
    d->AddRectFilled(ImVec2(x0, y), ImVec2(x1, y + std::max(1.0f, st(0.8f))), kit::glass::kRule);
  }
  void PanelChevron(ImDrawList* d, const Stage& st, ImVec2 c, ImU32 col) {
    const float r = st(5.5f);
    d->AddLine(ImVec2(c.x - 0.45f * r, c.y - r), ImVec2(c.x + 0.55f * r, c.y), col, st(2));
    d->AddLine(ImVec2(c.x + 0.55f * r, c.y), ImVec2(c.x - 0.45f * r, c.y + r), col, st(2));
  }
  // The paper under what is chosen.
  void PanelPaper(ImDrawList* d, const Stage& st, ImVec2 a, ImVec2 b, float e, bool ring) {
    if (e <= 0) return;
    const int first = d->VtxBuffer.Size;
    kit::Card(d, a, b, st.u);
    d->AddRectFilled(a, ImVec2(a.x + st(4.7f), b.y), kit::kStamp, st(2), ImDrawFlags_RoundCornersLeft);
    if (ring) d->AddRect(ImVec2(a.x - st(2), a.y - st(2)), ImVec2(b.x + st(2), b.y + st(2)), kit::kGreenBright, st(3.5f), 0, st(1.8f));
    FadeFrom(d, first, e);
  }
  // The note at a row's right end, smaller where a translation is long, left out where even that does not help.
  void PanelNote(ImDrawList* d, const Stage& st, const std::string& note, float x0, float x1, float my, ImU32 col) {
    if (note.empty()) return;
    ImFont* const f = kit::GetFonts().typed;
    float size = st(10.7f), w = kit::SpacedWidth(f, size, note, 0);
    while (w > x1 - x0 && size > st(7.6f)) size *= 0.95f, w = kit::SpacedWidth(f, size, note, 0);
    if (w <= x1 - x0) kit::Spaced(d, f, size, ImVec2(x1 - w, my - size * 0.65f), col, note, 0);
  }
  // The mouse on a row: chosen when it moves over it, taken when it clicks.
  bool PanelMouse(const ImGuiIO& io, ImVec2 a, ImVec2 b, bool live, int i, int& chosen, int& clicked) {
    if (!live || !ImGui::IsMouseHoveringRect(a, b)) return false;
    if (io.MouseDelta.x != 0 || io.MouseDelta.y != 0) chosen = i;
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) clicked = i;
    return true;
  }

  void PanelMain(ImDrawList* d, const Stage& st, int i, ImVec2 r0, ImVec2 r1, float e) {
    const PanelItem& t = PanelAt(i);
    const bool ink = e > 0.5f, large = i == 0;
    const float my = (r0.y + r1.y) * 0.5f, x = r0.x + st(5) * e, name_x = x + st(48);
    const ImU32 word = ink ? kit::paper::kInk : kit::glass::kInk, soft = ink ? kit::paper::kInk2 : kit::glass::kInk2;
    PanelPaper(d, st, r0, r1, e, i == panel_main_ && !panel_in_);
    PanelIcon(d, st, t.row, ImVec2(x + st(24), my), large ? st(14) : st(13), ink ? IM_COL32(60, 56, 44, 255) : soft);
    float end = r1.x - st(14);
    if (ink) {
      const float gw = kit::Glyph(nullptr, PromptStyle(), kit::Button::kA, KeyFor(kit::Button::kA), ImVec2(0, 0), st(20), false);
      kit::Glyph(d, PromptStyle(), kit::Button::kA, KeyFor(kit::Button::kA), ImVec2(end - gw, my), st(20)), end -= gw + st(9);
    } else if (i < kPanelGroups) {
      PanelChevron(d, st, ImVec2(end - st(4), my), soft), end -= st(18);
    }
    const std::string name = Upper(TR(t.name)), line = TR(t.line);
    const float cap = PanelCap(kit::GameFont::kHeadline, large ? st(25) : st(17), name, end - name_x);
    kit::GameText(d, kit::GameFont::kHeadline, cap, ImVec2(name_x, my - cap * 0.5f - (large ? st(8) : 0)), word, name);
    if (large) kit::PixelText(d, kit::BodyFont(), NpFit(kit::BodyFont(), st(11.5f), line, end - name_x), ImVec2(name_x, my + st(8)), soft, line.c_str());
    else PanelNote(d, st, line, name_x + kit::GameTextWidth(kit::GameFont::kHeadline, cap, name) + st(10), end, my, soft);
  }
  void PanelFooterRow(ImDrawList* d, const Stage& st, int i, ImVec2 a, ImVec2 b, float e) {
    const PanelItem& t = PanelAt(i);
    const float my = (a.y + b.y) * 0.5f, name_x = a.x + st(41);
    if (e > 0) {
      const int first = d->VtxBuffer.Size;
      kit::SelectedRow(d, ImVec2(a.x, a.y + st(1)), ImVec2(b.x, b.y - st(2)), st.u);
      FadeFrom(d, first, e);
    }
    const bool on = e > 0.5f, red = t.row == kRowQuit && !on;
    RowIcon(d, st, t.row, ImVec2(a.x + st(20), my), st(10.5f), red ? kit::glass::kRed : on ? kit::glass::kInk : kit::glass::kInk2);
    float end = b.x - st(12);
    if (on) {
      const float gw = kit::Glyph(nullptr, PromptStyle(), kit::Button::kA, KeyFor(kit::Button::kA), ImVec2(0, 0), st(17), false);
      kit::Glyph(d, PromptStyle(), kit::Button::kA, KeyFor(kit::Button::kA), ImVec2(end - gw, my), st(17)), end -= gw + st(8);
    }
    const std::string name = Sentence(TR(t.name));
    ImFont* const f = kit::GetFonts().ui_bold;
    const float size = NpFit(f, st(13), name, end - name_x);
    kit::PixelText(d, f, size, ImVec2(name_x, my - size * 0.66f), red ? kit::glass::kRed : kit::glass::kInk, name.c_str());
    const float x0 = name_x + kit::TextWidth(f, size, name) + st(10);
    std::string note = TR(t.line);
    ImU32 col = on ? kit::glass::kInk : kit::glass::kInk2;
    if (t.row == kRowUpdate) {
      note = Sentence(UpdateNote());
      if (UpdateNote() == TRF("UP TO DATE \xC2\xB7 {}", BfVersion())) col = kit::glass::kGreen;
    } else if (t.row == kRowReport) {
      note = Sentence(ReportRowNote()), col = kit::glass::kRed;
    } else if (const int unseen = t.row == kRowNews ? NewsUnseen() : 0; unseen > 0) {
      const std::string text = TRF("{} new", unseen);
      const float w = kit::TextWidth(f, st(9.5f), text) + st(12);
      d->AddRectFilled(ImVec2(end - w, my - st(7.5f)), ImVec2(end, my + st(7.5f)), kit::glass::kRed, st(7.5f));
      kit::PixelText(d, f, st(9.5f), ImVec2(end - w + st(6), my - st(6.3f)), IM_COL32(255, 255, 255, 255), text.c_str());
    }
    PanelNote(d, st, note, x0, end, my, col);
  }
  // Discord and Steam, a part of the panel: 0 or 1 when clicked.
  int PanelFoot(ImDrawList* d, const Stage& st, ImVec2 a, ImVec2 b, bool live) {
    d->AddRectFilled(ImVec2(a.x + 1, a.y), ImVec2(b.x - 1, b.y - 1), IM_COL32(6, 7, 4, 105), st(6), ImDrawFlags_RoundCornersBottom);
    PanelRule(d, st, a.x + 1, b.x - 1, a.y);
    const float half = (b.x - a.x) * 0.5f, my = (a.y + b.y) * 0.5f, r = st(15.5f);
    d->AddRectFilled(ImVec2(a.x + half, a.y + st(12)), ImVec2(a.x + half + std::max(1.0f, st(0.8f)), b.y - st(12)), kit::glass::kRule);
    const std::string lines[] = {TR("Join us"), steam_added_ ? TR("In your library") : TR("Add the game")};
    int clicked = -1;
    for (int i = 0; i < 2; ++i) {
      const float x = a.x + float(i) * half;
      const ImVec2 r0(x + st(5), a.y + st(5)), r1(x + half - st(5), b.y - st(5)), c(x + st(30), my);
      if (live && ImGui::IsMouseHoveringRect(r0, r1)) {
        d->AddRectFilled(r0, r1, IM_COL32(245, 241, 230, 26), st(4));
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) clicked = i;
      }
      {
        kit::KeepColours keep(d);  // their own colours, in the season's look as well
        d->AddRectFilled(ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r), i == 0 ? IM_COL32(88, 101, 242, 255) : IM_COL32(27, 62, 92, 255), st(4));
        d->AddRect(ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r), IM_COL32(241, 234, 211, 60), st(4), 0, 1.0f);
        const float m = r * 0.68f;
        const ImVec2 m0(c.x - m, c.y - m), m1(c.x + m, c.y + m);
        if (i == 0) kit::DrawMask(d, "discord", kDiscordIcon, kDiscordIconSize, m0, m1, IM_COL32(255, 255, 255, 255));
        else kit::DrawMask(d, "steam", kSteamIcon, kSteamIconSize, m0, m1, IM_COL32(255, 255, 255, 255));
      }
      const kit::Button key = i == 0 ? kit::Button::kX : kit::Button::kY;
      const float gw = kit::Glyph(nullptr, PromptStyle(), key, KeyFor(key), ImVec2(0, 0), st(20), false), gx = x + half - st(15) - gw;
      kit::Glyph(d, PromptStyle(), key, KeyFor(key), ImVec2(gx, my), st(20));
      kit::GameText(d, kit::GameFont::kHeadlineMedium, st(15), ImVec2(x + st(54), my - st(14)), kit::glass::kInk, i == 0 ? "DISCORD" : "STEAM");
      kit::PixelText(d, kit::BodyFont(), NpFit(kit::BodyFont(), st(11), lines[i], gx - st(6) - x - st(54)), ImVec2(x + st(54), my + st(1.5f)),
                     kit::glass::kInk2, lines[i].c_str());
    }
    return clicked;
  }

  // ---- the sheet
  std::string PanelOptionLine(const PanelOption& o) {
    if (o.row == kRowBrowser && list_.reachable() && !list_.servers().empty())
      return list_.servers().size() == 1 ? TRF("{} server", list_.servers().size()) : TRF("{} servers", list_.servers().size());
    if (o.row == kRowSplit && bf::reborn::split_screen::first()) return TR("On");
    if (o.row == kRowUnlockables)
      return !Truthy(Cvar("bf_skin_electric")) ? TR("0 of 1 unlocked") : Cvar("bf_skin_equipped") == "electric" ? TR("Electric equipped") : TR("1 of 1 unlocked");
    return TR(o.line);
  }
  // The rows, each a little after the one before it; the paper glides to the chosen one.
  void PanelSheetRows(ImDrawList* d, const ImGuiIO& io, const Stage& st, ImVec2 a, ImVec2 b, bool live, int& clicked) {
    const int n = PanelCount(panel_main_);
    const float h = (b.y - a.y) / float(n), age = float(ImGui::GetTime() - panel_came_at_), w = b.x - a.x;
    const auto come = [&](int r) { return PanelEase((age - 0.10f - 0.045f * float(r)) / 0.30f); };
    for (int r = 0; r < n; ++r)
      PanelMouse(io, ImVec2(a.x, a.y + float(r) * h), ImVec2(b.x, a.y + float(r + 1) * h - 1), live, r, panel_option_, clicked);
    const float want = float(panel_option_);
    if (panel_glide_ < 0) panel_glide_ = want;
    panel_glide_ += (want - panel_glide_) * (1 - std::exp(-PanelStep(io) * 20));
    if (std::abs(want - panel_glide_) < 0.002f) panel_glide_ = want;
    {
      const float c = come(panel_option_), x = a.x - st(70) * (1 - c), y = a.y + panel_glide_ * h;
      PanelPaper(d, st, ImVec2(x, y + st(2)), ImVec2(x + w, y + h - st(2)), c, true);
    }
    for (int r = 0; r < n; ++r) {
      const PanelOption& o = PanelOptionAt(panel_main_, r);
      const int first = d->VtxBuffer.Size;
      const float c = come(r), y = a.y + float(r) * h, my = y + h * 0.5f, x = a.x - st(70) * (1 - c);
      const float on = 1 - std::clamp(std::abs(panel_glide_ - float(r)), 0.0f, 1.0f), name_x = x + st(60) + st(6) * on;
      const bool ink = on > 0.5f;
      PanelIcon(d, st, o.icon, ImVec2(x + st(30) + st(6) * on, my), st(15), ink ? IM_COL32(60, 56, 44, 255) : kit::glass::kInk2);
      float end = x + w - st(14);
      if (ink) {
        const float gw = kit::Glyph(nullptr, PromptStyle(), kit::Button::kA, KeyFor(kit::Button::kA), ImVec2(0, 0), st(21), false);
        kit::Glyph(d, PromptStyle(), kit::Button::kA, KeyFor(kit::Button::kA), ImVec2(end - gw, my), st(21)), end -= gw + st(9);
      } else if (r + 1 < n && r + 1 != panel_option_) {
        PanelRule(d, st, x + st(12), x + w - st(12), y + h);
      }
      const std::string name = Upper(TR(o.name)), line = PanelOptionLine(o);
      const float cap = PanelCap(kit::GameFont::kHeadlineMedium, n > 4 ? st(17) : st(19), name, end - name_x);
      kit::GameText(d, kit::GameFont::kHeadlineMedium, cap, ImVec2(name_x, my - cap * 0.5f - (n > 4 ? st(7) : st(8))), ink ? kit::paper::kInk : kit::glass::kInk, name);
      kit::PixelText(d, kit::BodyFont(), NpFit(kit::BodyFont(), st(11.5f), line, end - name_x), ImVec2(name_x, my + (n > 4 ? st(4) : st(5.5f))),
                     ink ? kit::paper::kInk2 : kit::glass::kInk2, line.c_str());
      FadeFrom(d, first, c);
    }
  }

  // ---- what an option is, shown: the maps, the rank, the volumes as they are
  static void PanelPicture(ImDrawList* d, ImVec2 a, ImVec2 b, const char* name) {  // fills a..b, of our loading pictures
    const float w = std::max(b.x - a.x, (b.y - a.y) * 16 / 9), h = w * 9 / 16, x = (a.x + b.x - w) * 0.5f, y = (a.y + b.y - h) * 0.5f;
    d->PushClipRect(a, b, true);
    kit::DrawImageFile(d, ExecutableDir() / "data" / "loading" / (std::string(name) + ".jpg"), ImVec2(x, y), ImVec2(x + w, y + h), false, false, 960);
    d->PopClipRect();
  }
  static std::string PanelMapPicture(const ServerInfo* s) {
    const std::string map = s ? s->map : std::string();
    const auto has = [&](const char* w) { return map.find(w) != std::string::npos; };
    const char* const name = has("Wake") ? "wake" : has("Iwo") ? "iwo" : has("Guadalcanal") ? "guadalcanal" : has("Coral") ? "coral" : has("Large") ? "large" : has("Gilbert") ? "sea-rush" : has("Arran") ? "arran" : nullptr;
    return name ? std::string("maps/") + name + (s->night ? "-night" : s->daybreak ? "-dawn" : "-day") : std::string("squad");
  }
  void PanelPreview(ImDrawList* d, const Stage& st, ImVec2 a, ImVec2 b, bool online_ok) {
    const PanelOption& o = PanelOptionAt(panel_main_, panel_option_);
    const kit::Fonts& f = kit::GetFonts();
    const float gap = st(1.5f), mid = (a.x + b.x) * 0.5f, my = (a.y + b.y) * 0.5f;
    const auto frame = [&] { d->AddRect(a, b, IM_COL32(241, 234, 211, 60), 0, 0, 1.0f); };
    const auto head = [&](float cap, float x, float y, const std::string& t, float room) {
      kit::GameText(d, kit::GameFont::kHeadline, PanelCap(kit::GameFont::kHeadline, cap, t, room), ImVec2(x, y), kit::glass::kInk, t);
    };
    const auto typed = [&](float x, float y, const std::string& t, float room) {
      kit::Spaced(d, f.typed, NpFit(f.typed, st(10.7f), t, room), ImVec2(x, y), kit::glass::kInk2, t, 0);
    };
    const auto bar = [&](float x, float y, float x1, float part) {
      d->AddRectFilled(ImVec2(x, y), ImVec2(x1, y + st(5)), IM_COL32(241, 234, 211, 46), st(2.5f));
      if (part > 0) d->AddRectFilled(ImVec2(x, y), ImVec2(x + std::max(st(5), (x1 - x) * std::min(part, 1.0f)), y + st(5)), kit::kGreenBright, st(2.5f));
    };
    if (panel_main_ == 0) {
      if (o.row == kRowQuick) {  // the map that is played there now
        std::vector<ServerInfo> keep;
        PanelPicture(d, a, b, PanelMapPicture(online_ok ? QuickPlayServer(keep) : nullptr).c_str());
      } else if (o.row == kRowBrowser) {  // the four maps
        static constexpr const char* kMaps[] = {"maps/wake-day", "maps/guadalcanal-day", "maps/iwo-day", "maps/coral-day"};
        for (int i = 0; i < 4; ++i)
          PanelPicture(d, ImVec2(i % 2 ? mid + gap : a.x, i / 2 ? my + gap : a.y), ImVec2(i % 2 ? b.x : mid - gap, i / 2 ? b.y : my - gap), kMaps[i]);
      } else if (o.row == kRowOffline) {  // three of its matches
        const float w = (b.x - a.x + 2 * gap) / 3;
        const int kinds[] = {kKindClassic, kKindAir, kKindChristmas};
        for (int i = 0; i < 3; ++i) KindPicture(d, ImVec2(a.x + float(i) * w, a.y), ImVec2(a.x + float(i + 1) * w - 2 * gap, b.y), Kind(kinds[i]).picture, Kind(kinds[i]).middle);
      } else if (o.row == kRowPrivateMatch) {  // one map at the hours one can set
        static constexpr const char* kHours[] = {"maps/iwo-dawn", "maps/iwo-day", "maps/iwo-night"};
        const float w = (b.x - a.x + 2 * gap) / 3;
        for (int i = 0; i < 3; ++i) PanelPicture(d, ImVec2(a.x + float(i) * w, a.y), ImVec2(a.x + float(i + 1) * w - 2 * gap, b.y), kHours[i]);
      } else {
        PanelPicture(d, a, ImVec2(b.x, my - gap), "squad"), PanelPicture(d, ImVec2(a.x, my + gap), b, "destruction");
      }
      return frame();
    }
    if (panel_main_ == 2 && panel_option_ == 0) return PanelPicture(d, a, b, "dawn"), frame();
    if (panel_main_ == 3) {  // only what is on this PC: nothing is asked of the internet before its page is open
      if (o.row == kRowWatch) {  // a strip of film with four frames of ours
        d->AddRectFilled(a, b, IM_COL32(14, 14, 12, 255));
        static constexpr const char* kFrames[] = {"fight", "maps/wake-day", "tank", "carrier"};
        const float edge = st(17);
        for (int i = 0; i < 4; ++i)
          PanelPicture(d, ImVec2(i % 2 ? mid + 2 * gap : a.x + edge, i / 2 ? my + 2 * gap : a.y + 4 * gap), ImVec2(i % 2 ? b.x - edge : mid - 2 * gap, i / 2 ? b.y - 4 * gap : my - 2 * gap), kFrames[i]);
        for (float y = a.y + st(6); y < b.y - st(8); y += st(13))
          for (const float x : {a.x + st(5), b.x - st(12)}) d->AddRectFilled(ImVec2(x, y), ImVec2(x + st(7), y + st(7)), IM_COL32(241, 234, 211, 120), st(1.5f));
      } else if (o.row == kRowGallery) {  // posters out of the player's own files
        PanelPicture(d, a, b, "maps/iwo-dawn"), d->AddRectFilled(a, b, IM_COL32(10, 11, 7, 150));
        static constexpr const char* kPosters[] = {"award_p1", "award_op1", "award_p5", "award_op4"};
        const float w = (b.x - a.x - st(42)) * 0.5f, h = w * 0.5f, y0 = my - h - st(4);
        for (int i = 0; i < 4; ++i) {
          const ImVec2 p(a.x + st(14) + float(i % 2) * (w + st(14)), y0 + float(i / 2) * (h + st(9)));
          if (p.y + h < b.y) kit::Art(d, kPosters[i], p, ImVec2(p.x + w, p.y + h), true);
        }
      } else if (o.row == kRowMusic) {
        d->AddRectFilled(a, b, IM_COL32(52, 40, 28, 255));
        d->PushClipRect(a, b, true);
        MusicRecord(d, ImGui::GetIO(), st, ImVec2(mid - st(16), my + st(34)), st(98), true, 0.3f);
        d->PopClipRect();
      } else {
        PanelPicture(d, a, b, "dawn"), d->AddRectFilled(a, b, IM_COL32(10, 11, 7, 120));
        const ImVec2 q0(mid - st(104), a.y + st(16)), q1(mid + st(104), b.y + st(30));
        d->PushClipRect(a, b, true);
        GfxSheet(d, st, q0, q1);
        kit::GameText(d, kit::GameFont::kHeadline, st(33), ImVec2(q0.x + st(20), q0.y + st(20)), kit::paper::kInk, "1943");
        d->AddRectFilled(ImVec2(q0.x + st(20), q0.y + st(62)), ImVec2(q0.x + st(62), q0.y + st(65)), kit::kStamp);
        kit::Wrapped(d, f.ui, st(12), ImVec2(q0.x + st(20), q0.y + st(76)), kit::paper::kInk2, TR(kLeaves[0].text), q1.x - q0.x - st(40));
        d->PopClipRect();
      }
      return frame();
    }
    if (o.row == kRowBenchmark) {
      if (ImGui::GetTime() - panel_bench_at_ > 10) {  // what the last run came to
        panel_bench_at_ = ImGui::GetTime(), panel_bench_ = 0;
        if (const auto runs = benchmark::SavedReports(UserDir(), 1); !runs.empty())
          if (const auto report = benchmark::LoadReport(runs.front()))
            if (const auto* total = report->Find("total")) panel_bench_ = total->median.average_fps;
      }
      if (panel_bench_ <= 0) return PanelPicture(d, a, b, "destruction"), frame();
    }
    d->AddRectFilled(a, b, IM_COL32(6, 7, 4, 90), st(3));
    d->AddRect(a, b, IM_COL32(241, 234, 211, 34), st(3), 0, 1.0f);
    const float x = a.x + st(122), x1 = b.x - st(14);
    if (o.row == kRowStats || o.row == kRowLeaderboards) {
      const bool stats = o.row == kRowStats;
      long long left = 0;
      const float progress = career::ToNext(CareerScore(), left);
      if (stats) RankInsignia(d, st, ImVec2(a.x + st(62), my), st(92), Rank());
      else RowIcon(d, st, kRowLeaderboards, ImVec2(a.x + st(62), my), st(36), kit::glass::kInk2);
      const std::string rank = career::RankName(Rank());
      if (stats) {
        head(st(20), x, my - st(34), Upper(rank), x1 - x), bar(x, my, x1, Rank() < career::kTopRank ? progress : 1);
        typed(x, my + st(13), Rank() < career::kTopRank ? TRF("{} points to {}", Thousands(left), career::RankName(Rank() + 1)) : std::string(TR("The top rank")), x1 - x);
      } else {
        head(st(26), x, my - st(24), Thousands((long long)CareerScore()), x1 - x), typed(x, my + st(12), std::string(TR("score")) + " \xC2\xB7 " + rank, x1 - x);
      }
    } else if (o.row == kRowBenchmark) {
      RowIcon(d, st, kRowBenchmark, ImVec2(a.x + st(62), my), st(38), kit::glass::kInk2);
      head(st(30), x, my - st(28), fmt::format("{:.0f}", panel_bench_), x1 - x), typed(x, my + st(12), Sentence(TR("AVERAGE FPS")), x1 - x);
    } else if (o.row == kRowUnlockables) {  // the skin's own colours, as on its page
      const bool have = Truthy(Cvar("bf_skin_electric"));
      const float s = st(92) / 136;
      const ImVec2 c(a.x + st(16), my - st(46));
      kit::KeepColours keep(d);
      d->AddRectFilled(c, ImVec2(c.x + 136 * s, c.y + 136 * s), IM_COL32(22, 26, 36, 255));
      d->AddRectFilled(ImVec2(c.x, c.y + 92 * s), ImVec2(c.x + 136 * s, c.y + 136 * s), IM_COL32(196, 150, 52, 255));
      const ImVec2 bolt[] = {ImVec2(c.x + 84 * s, c.y + 10 * s), ImVec2(c.x + 54 * s, c.y + 52 * s), ImVec2(c.x + 76 * s, c.y + 56 * s), ImVec2(c.x + 46 * s, c.y + 104 * s)};
      d->AddPolyline(bolt, 4, have ? IM_COL32(170, 214, 255, 255) : IM_COL32(110, 118, 132, 255), 0, st(3));
      typed(x, my - st(36), Sentence(TR("WEAPON SKIN")), x1 - x), head(st(22), x, my - st(16), "ELECTRIC", x1 - x);
      typed(x, my + st(18), Sentence(!have ? TR("LOCKED") : Cvar("bf_skin_equipped") == "electric" ? TR("EQUIPPED") : TR("NOT EQUIPPED")), x1 - x);
    } else if (o.row == kRowAchievements) {  // their pictures, those that one has first
      if (ImGui::GetTime() - panel_ach_at_ > 10) {
        panel_ach_at_ = ImGui::GetTime(), panel_ach_.clear();
        for (const AchRow& r : AchievementRows(Career(60))) panel_ach_.emplace_back(r.info.image_id, r.got);
        std::stable_partition(panel_ach_.begin(), panel_ach_.end(), [](const auto& r) { return r.second; });
      }
      const int all = int(panel_ach_.size()), got = int(std::count_if(panel_ach_.begin(), panel_ach_.end(), [](const auto& r) { return r.second; }));
      const float step = (b.x - a.x - st(24)) / 6, size = step - st(8);
      for (int i = 0; i < std::min(all, 12); ++i)
        AchIcon(d, st, ImVec2(a.x + st(16) + float(i % 6) * step, a.y + st(14) + float(i / 6) * step), size, panel_ach_[size_t(i)].first, panel_ach_[size_t(i)].second, 0);
      const std::string count = TRF("{} of {}", got, all);
      const float y = b.y - st(26), w = kit::SpacedWidth(f.typed, st(10.7f), count, 0);
      typed(a.x + st(16), y, count, st(120)), bar(a.x + st(28) + w, y + st(5), x1, all ? float(got) / float(all) : 0);
    } else if (panel_option_ == 1) {  // the volumes as they stand
      const std::pair<const char*, const char*> kVolumes[] = {{N_("Master volume"), "bf_master_volume"}, {N_("Music volume"), "bf_music_volume"},
                                                              {N_("Effects volume"), "bf_effects_volume"}, {N_("Voice volume"), "bf_voice_volume"}};
      for (int i = 0; i < 4; ++i) {
        const float y = a.y + st(24) + float(i) * st(40), part = float(std::atof(Cvar(kVolumes[i].second).c_str()));
        const std::string name = TR(kVolumes[i].first), value = fmt::format("{}%", int(part));
        const float w = kit::SpacedWidth(f.typed, st(10.7f), value, 0);
        kit::PixelText(d, f.ui, NpFit(f.ui, st(12.5f), name, st(128)), ImVec2(a.x + st(16), y - st(8.5f)), kit::glass::kInk, name.c_str());
        bar(a.x + st(154), y - st(2.5f), b.x - st(62), part / 100), typed(x1 - w, y - st(7), value, st(60));
      }
    } else if (panel_option_ == 2) {  // the buttons or the keys in the player's hands
      const auto style = PromptStyle();
      const bool keys = style == kit::Style::kKeyboard;
      const std::pair<kit::Button, const char*> pad[2][4] = {{{kit::Button::kLB, ""}, {kit::Button::kLT, ""}, {kit::Button::kRT, ""}, {kit::Button::kRB, ""}},
                                                             {{kit::Button::kA, ""}, {kit::Button::kB, ""}, {kit::Button::kX, ""}, {kit::Button::kY, ""}}};
      static constexpr const char* kKeys[2][4] = {{"Q", "W", "E", "R"}, {"A", "S", "D", "F"}};
      for (int r = 0; r < 2; ++r)
        for (int i = 0; i < 4; ++i) {
          const kit::Button button = keys ? kit::Button::kKey : pad[r][i].first;
          const char* const key = kKeys[r][i];
          const float size = st(42), w = kit::Glyph(nullptr, style, button, key, ImVec2(0, 0), size, false);
          kit::Glyph(d, style, button, key, ImVec2(mid + (float(i) - 1.5f) * st(70) - w * 0.5f, my + (float(r) - 0.5f) * st(68)), size);
        }
    } else {  // the pages there are
      for (int i = 0; i < kTabCount; ++i) {
        const float tx = i % 2 ? mid + st(8) : a.x + st(18), ty = a.y + st(28) + float(i / 2) * st(41);
        const std::string name = Sentence(TR(kTabNames[i]));
        d->AddRectFilled(ImVec2(tx, ty - st(3)), ImVec2(tx + st(6), ty + st(3)), kit::kStamp);
        kit::PixelText(d, f.ui_bold, NpFit(f.ui_bold, st(13), name, mid - a.x - st(44)), ImVec2(tx + st(16), ty - st(8.6f)), kit::glass::kInk, name.c_str());
      }
    }
  }
  // Ahead of it runs its shade, and thin streaks while it is quick.
  void PanelEdge(ImDrawList* d, const Stage& st, float x, float y0, float y1, float speed) {
    const ImU32 shade = IM_COL32(4, 5, 3, 130), none = IM_COL32(4, 5, 3, 0);
    d->AddRectFilledMultiColor(ImVec2(x, y0), ImVec2(x + st(46), y1), shade, none, none, shade);
    if (speed <= 0) return;
    const ImU32 streak = IM_COL32(245, 238, 214, int(200 * speed)), gone = IM_COL32(245, 238, 214, 0);
    for (int i = 0; i < 9; ++i) {
      const float y = y0 + (y1 - y0) * (0.06f + 0.11f * float(i)), l = st(40 + float((i * 53) % 90)) * speed, t = st(i % 3 == 0 ? 2.4f : 1.3f);
      d->AddRectFilledMultiColor(ImVec2(x, y), ImVec2(x + l, y + t), streak, gone, gone, streak);
    }
  }
  void PanelSheet(ImDrawList* d, const ImGuiIO& io, const Stage& st, ImVec2 home, ImVec2 end, bool live, bool online_ok, int& clicked, bool& back) {
    panel_cover_ = std::clamp(panel_cover_ + PanelStep(io) / (panel_in_ ? 0.42f : -0.30f), 0.0f, 1.0f);
    if (panel_cover_ <= 0) return;
    const float t = panel_cover_, at = panel_in_ ? PanelLands(t) : 1 - (1 - t) * (1 - t), off = -(end.x + st(20)) * (1 - at);
    live = live && panel_in_ && t > 0.7f;  // the second half of a double click is not for what has just come under it
    const float round = st(6.67f);
    d->AddRectFilled(home, end, IM_COL32(8, 9, 6, int(130 * PanelSmooth(t))), round);
    const ImVec2 a(home.x + off, home.y), b(end.x + off, end.y);
    if (off < -1) PanelEdge(d, st, b.x, a.y, b.y, panel_in_ ? std::clamp(1 - t * 1.25f, 0.0f, 1.0f) : 1 - t);
    d->AddRectFilled(a, b, IM_COL32(24, 26, 18, 255), round);
    ScenePanel(d, a, b, st.u, 255);
    d->PushClipRect(a, b, true);
    {  // whose options these are, and the way back
      const ImVec2 h0(a.x + st(6), a.y + st(7)), h1(b.x - st(6), a.y + st(65));
      kit::Card(d, h0, h1, st.u);
      d->AddRectFilled(ImVec2(h0.x, h1.y - st(3)), h1, kit::kStamp);
      const std::string word = TR("Back"), name = Upper(TR(PanelAt(panel_main_).name));
      const float my = (h0.y + h1.y) * 0.5f - st(1.5f), bw = kit::TextWidth(kit::GetFonts().ui_bold, st(12.5f), word);
      const float gw = kit::Glyph(nullptr, PromptStyle(), kit::Button::kB, KeyFor(kit::Button::kB), ImVec2(0, 0), st(20), false);
      const float x = h1.x - st(14) - bw - st(8) - gw;
      const ImVec2 k0(x - st(8), h0.y + st(9)), k1(h1.x - st(6), h1.y - st(12));
      if (live && ImGui::IsMouseHoveringRect(k0, k1)) {
        d->AddRectFilled(k0, k1, IM_COL32(30, 27, 22, 26), st(3));
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) back = true;
      }
      const float cap = PanelCap(kit::GameFont::kHeadline, st(26), name, x - st(14) - h0.x - st(16));
      kit::GameText(d, kit::GameFont::kHeadline, cap, ImVec2(h0.x + st(16), my - cap * 0.5f), kit::paper::kInk, name);
      kit::Glyph(d, PromptStyle(), kit::Button::kB, KeyFor(kit::Button::kB), ImVec2(x, my), st(20));
      kit::PixelText(d, kit::GetFonts().ui_bold, st(12.5f), ImVec2(h1.x - st(14) - bw, my - st(8)), kit::paper::kInk2, word.c_str());
    }
    PanelSheetRows(d, io, st, ImVec2(a.x + st(8), a.y + st(75)), ImVec2(b.x - st(8), a.y + st(327)), live, clicked);
    if (const int now = PanelPlace(); now != panel_seen_) panel_seen_ = now, panel_seen_at_ = ImGui::GetTime();
    const int first = d->VtxBuffer.Size;
    const ImVec2 p0(a.x + st(8), a.y + st(340)), p1(b.x - st(8), a.y + st(521));
    PanelPreview(d, st, p0, p1, online_ok);
    kit::Wrapped(d, kit::BodyFont(), st(13), ImVec2(p0.x + st(4), p1.y + st(9)), kit::glass::kInk, TR(PanelOptionAt(panel_main_, panel_option_).about), p1.x - p0.x - st(8));
    FadeFrom(d, first, PanelEase(float(ImGui::GetTime() - std::max(panel_seen_at_, panel_came_at_ + 0.22)) / 0.28f));
    d->PopClipRect();
    if (t < 1) d->AddRectFilled(ImVec2(b.x - st(3), a.y + st(5)), ImVec2(b.x, b.y - st(5)), Faded(kit::kStamp, 1.0f - PanelSmooth(t * 2 - 1)));
  }

  // The panel with everything in it. Gives what was clicked: a main item, or an option while the sheet is there. `link`: 0
  // Discord, 1 Steam.
  int MenuPanel(ImDrawList* d, const ImGuiIO& io, const Stage& st, Input& in, bool quiet, bool online_ok, int& link) {
    PanelFollow();
    if (!quiet) PanelMove(in);
    const ImVec2 a = st.P(43, 91), b = st.P(395, 659);
    const bool live = !quiet && !panel_in_ && panel_cover_ < 0.3f;
    int clicked = -1;
    ScenePanel(d, a, b, st.u, 190);
    const float foot = b.y - st(58);
    if (const int l = PanelFoot(d, st, ImVec2(a.x, foot), b, live); l >= 0) link = l;
    ImVec2 at[kPanelItems][2];
    float y = a.y + st(7);
    for (int i = 0; i < kPanelMains; ++i) {
      const float h = i == 0 ? st(72) : st(56);
      at[i][0] = ImVec2(a.x + st(6), y), at[i][1] = ImVec2(b.x - st(6), y + h - st(i == 0 ? 3 : 2)), y += h;
    }
    PanelRule(d, st, a.x + st(16), b.x - st(16), y + st(7));
    y += st(14);
    const float row_h = (foot - st(7) - st(13) - y) / float(kPanelItems - kPanelMains);
    for (int i = kPanelMains; i < kPanelItems; ++i) {
      if (i == kPanelItems - 1) PanelRule(d, st, a.x + st(16), b.x - st(16), y + st(6)), y += st(13);
      at[i][0] = ImVec2(a.x + st(6), y), at[i][1] = ImVec2(b.x - st(6), y + row_h), y += row_h;
    }
    for (int i = 0; i < kPanelItems; ++i) PanelMouse(io, at[i][0], at[i][1], live, i, panel_main_, clicked);
    for (int i = 0; i < kPanelItems; ++i) {
      panel_lit_[i] = std::clamp(panel_lit_[i] + PanelStep(io) * (i == panel_main_ ? 7.0f : -7.0f), 0.0f, 1.0f);
      if (i < kPanelMains) PanelMain(d, st, i, at[i][0], at[i][1], PanelSmooth(panel_lit_[i]));
      else PanelFooterRow(d, st, i, at[i][0], at[i][1], PanelSmooth(panel_lit_[i]));
    }
    bool back = false;
    PanelSheet(d, io, st, a, b, !quiet, online_ok, clicked, back);
    if (back) in.back = true;
    home_row_ = panel_home_ = panel_in_ ? PanelOptionAt(panel_main_, panel_option_).row : PanelAt(panel_main_).row;
    return clicked;
  }
