  // ---- Split screen: all that the second player ever sees of a menu (docs/r2d/split-screen.md). Their game has a main menu of
  // its own, which nobody is to meet: two players share one PC and one game as far as they know. In the place of that menu
  // there is a page for their name, controls, sound and view, over the first player's picture, and in a match that they left
  // alone a page that leads back into it. A part of the menu's class (game_menu.cpp), as split_screen_page.inc is.
  enum OwnTab { kOwnControls, kOwnButtons, kOwnSound, kOwnView, kOwnTabs };
  int own_tab_ = kOwnControls;
  bool own_whole_ = false;     // the page has the whole window: asked for from the first player's page
  bool own_settings_ = false;  // in a half: the settings are open
  bool own_rows_ = false;      // RowsOf gives this page's rows, only while it draws
  int own_row_ = 0;            // of the page that leads back
  double own_at_ = -100;       // since when the page is up
  bool own_back_ = false;      // back into the match was chosen
  double own_may_at_ = -100;   // the last time that there was a match to go back to

  bool OwnKeys() const { return bf::reborn::split_screen::keys_mine(); }
  // Rows of the settings' own pages, by their names, under a heading of this page's.
  static void OwnTake(std::vector<SettingRow>& to, std::vector<SettingRow>&& from, const char* section, std::initializer_list<const char*> names) {
    for (const char* name : names)
      for (SettingRow& r : from)
        if (r.name == name) {
          to.push_back(std::move(r));
          to.back().section = section;
          break;
        }
  }
  std::vector<SettingRow> OwnRows() {
    std::vector<SettingRow> rows;
    if (own_tab_ == kOwnButtons) {
      if (OwnKeys()) KeyboardBindRows(rows);
      else PadButtonRows(rows);
    } else if (own_tab_ == kOwnSound) {
      OwnTake(rows, AudioRows(), bf::reborn::split_screen::number() == 2 ? N_("Player 2's sound") : N_("SOUND"), {"Master volume", "Effects volume", "Music volume", "Voices volume"});
      for (SettingRow& r : rows)
        if (r.name == "Music volume" || r.name == "Voices volume")
          r.help = TR("Off by default, because player 1's game already plays it. Turn it up if you use your own headphones.");
    } else if (own_tab_ == kOwnView) {
      OwnTake(rows, GameplayRows(), N_("Field of view"), {"Field of view", "Custom FOV", "Weapon FOV", "ADS FOV", "Vehicle FOV (1st person)", "Vehicle FOV (3rd person)"});
      OwnTake(rows, GameplayRows(), N_("HUD"), {"HUD layout", "Minimap size", "Iron Sight crosshair", "Lettered flags"});
      OwnTake(rows, AccessibilityRows(), N_("HUD"), {"HUD scale"});
      OwnTake(rows, AccessibilityRows(), N_("Motion"), {"Motion blur", "Motion blur strength", "Camera shake", "Camera shake strength", "Head bob"});
      OwnTake(rows, AccessibilityRows(), N_("Colour vision"), {"Reduce flashing lights", "Colour vision", "Colour filter strength"});
    } else {
      const bool guest = bf::reborn::split_screen::guest();
      SettingRow name{N_("Player"), N_("Name"),
                      guest ? TR("You are playing as a guest, so nothing is saved. To keep your own name and career, change SECOND PLAYER on player 1's page.")
                            : TR("The name other players see. It is saved on this PC.")};
      name.value = settings_.Get("player_name", "Player 2");
      if (guest) name.disabled = true;
      else name.activate = [this] { BeginAccount(false); };
      rows.push_back(std::move(name));
      for (SettingRow& r : DeviceControlsRows(OwnKeys() ? 0 : 1))
        if (r.slots.empty() && r.section != "Buttons" && r.section != "Bindings" && r.section != "Reset" && r.section != "Menu keys" &&
            r.section != "Keys while playing" && r.name != "Keyboard & mouse")
          rows.push_back(std::move(r));
    }
    return rows;
  }

  // What was drawn since `first` comes in: from a little to the right, out of nothing.
  static void ComeIn(ImDrawList* d, int first, float t, float from) {
    if (t >= 1) return;
    const float e = 1 - (1 - t) * (1 - t) * (1 - t);
    for (int i = first; i < d->VtxBuffer.Size; ++i) d->VtxBuffer[i].pos.x += from * (1 - e);
    FadeFrom(d, first, e);
  }

  // The page's rows, all of them (list_pages.inc).
  std::vector<SettingRow> OwnAllRows() {
    const int tab = own_tab_;
    std::vector<SettingRow> rows;
    for (own_tab_ = 0; own_tab_ < kOwnTabs; ++own_tab_)
      for (SettingRow& r : OwnRows()) rows.push_back(std::move(r));
    own_tab_ = tab;
    return rows;
  }
  // The page as one list, as player 1's settings are: marks, rows, and a paper that says what the chosen one does.
  void OwnList(ImDrawList* d, ImGuiIO& io, const Stage& st, Input in, bool edit) {
    namespace split = bf::reborn::split_screen;
    const kit::Fonts& f = kit::GetFonts();
    const int tab_was = std::exchange(tab_, int(kTabControls)), device = OwnKeys() ? 0 : 1;
    const bool buttons_was = std::exchange(controls_buttons_, true), waited = !capture_.empty();
    if (!io.MouseDown[0]) slider_drag_ = -1;
    ListWaits(in);
    Input ask_in;
    const bool asks = restart_ask_ || gfx_defaults_ask_ || GfxKeepAsks(), live = !asks && !waited;
    if (asks) std::swap(ask_in, in);
    gfx_look_ = &ListOf(kTabOwn, device).look;
    const std::vector<GfxRow> rows = ListReady(kTabOwn, device);
    GfxMove(in, rows);
    const GfxRow& now = rows[size_t(row_)];

    std::vector<Cue> cues;
    if (!capture_.empty()) {
      cues = ListWaitCues();
    } else if (!gfx_open_.empty()) {
      cues = {{kit::Button::kA, TR("CHOOSE")}, {kit::Button::kB, TR("CLOSE")}};
    } else {
      if (now.Can() && !now.tabs) cues.push_back({kit::Button::kA, ListVerb(now)});
      if (ListBound(now)) cues.push_back({kit::Button::kX, TR("UNBIND"), "Del"});
      else if (now.Can() && now.Changed()) cues.push_back({kit::Button::kX, GfxBackTo(now.as_shown)});
      cues.push_back({kit::Button::kB, TR("DONE")});
    }
    Input none;
    float ps = 15;
    while (ps > 9 && PromptsWidth(st, cues, ps) > st(880)) ps -= 0.5f;
    ListPrompts(d, st, cues, live ? in : none, ps);
    if (!live) in = {};

    const std::string title = SplitNo(TR("PLAYER 2"), split::number());
    const float cap = PanelCap(kit::GameFont::kHeadline, st(27), title, st(226));
    ListBadge(d, st, ListChanged(rows));
    kit::GameText(d, kit::GameFont::kHeadline, cap, ImVec2(st.P(43, 0).x, st.P(0, 108).y - cap * 0.5f), kit::kCream, title);
    GfxTyped(d, st(14), st.P(292, 0).x, st.P(0, 108).y, kit::kKhaki, Sentence(SplitNo(TR("SPLIT SCREEN \xC2\xB7 ONLY FOR PLAYER 2"), split::number())), st(589));

    int here = now.section;
    const ImVec2 ma = st.P(43, 141), mb = st.P(277, 648);
    GfxList(d, io, st, in, rows, st.P(288, 141), st.P(881, 648), live, std::string(), std::string(), here);
    if (const int mark = GfxMarkList(d, st, ma, mb, here, rows, st(82)); mark >= 0 && live) GfxJump(rows, mark);
    ListPaper(d, st, rows[size_t(row_)], st.P(892, 141), st.P(1237, 648));
    {  // which part is theirs
      const auto layout = split::layout();
      const float x = ma.x + st(18), top = mb.y - st(82);
      PanelRule(d, st, ma.x + 1, mb.x - 1, top);
      const ImVec2 w0(x, top + st(20)), w1(x + st(72), top + st(60.5f));
      ImVec2 h0 = w0, h1 = w1;
      SplitPart(h0, h1, split::number() - 1, split::players(), layout);
      d->AddRectFilled(h0, h1, kit::kGreen);
      d->AddRect(w0, w1, kit::kKhaki, 0, 0, st(1.6f));
      const std::string part = layout == split::Layout::kScreens ? TR("In a match you play on your own monitor.") : split::players() > 2 ? TR("In a match you play on the green part.") : layout == split::Layout::kLeftRight ? TR("In a match you play on the right half.") : TR("In a match you play on the lower half.");
      const float room = mb.x - w1.x - st(26);
      float size = st(18);
      while (size > st(9) && kit::WrappedHeight(f.ui, size, part, room) > st(62)) size *= 0.95f;
      kit::Wrapped(d, f.ui, size, ImVec2(w1.x + st(13), (w0.y + w1.y - kit::WrappedHeight(f.ui, size, part, room)) * 0.5f), kit::glass::kInk2, part, room);
    }
    controls_buttons_ = buttons_was, tab_ = tab_was;
    if (asks) return GfxQuestions(d, io, st, ask_in);
    if (!live || (page_ != Page::kHome && page_ != Page::kMain)) return;  // a row opened the name's page
    if (edit || in.view) {
      if (!split::guest()) BeginAccount(false);
      return;
    }
    if (ListBound(now) && (in.x || ListDeletes())) return ListUnbind(now.row, ListBoxAt(now, slot_cursor_));
    if (in.x) ListBack(now);
    if (!in.back && !in.start) return;
    capture_.clear();
    if (own_whole_) split::tell_done();
    else own_settings_ = false, own_at_ = MenuTime();
  }

  void OwnSettings(ImDrawList* d, ImGuiIO& io, const Stage& st, Input in, bool edit) {
    if (ListPagesOn()) return OwnList(d, io, st, in, edit);
    const kit::Fonts& f = kit::GetFonts();
    CaptureKeyInto(in);
    const auto go = [this](int to) { own_tab_ = (to + kOwnTabs) % kOwnTabs, row_ = 0, scroll_ = 0; };
    if (in.prev_tab) go(own_tab_ - 1);
    if (in.next_tab) go(own_tab_ + 1);
    kit::Spaced(d, f.typed, st(10.5f), st.P(48, 91), kit::kKhakiDim, SplitNo(TR("SPLIT SCREEN \xC2\xB7 ONLY FOR PLAYER 2"), bf::reborn::split_screen::number()), st(2));
    kit::GameText(d, kit::GameFont::kHeadline, st(40), st.P(48, 105), kit::kCream, SplitNo(TR("PLAYER 2"), bf::reborn::split_screen::number()));
    Prompts(d, st, st.P(48, 662), {{kit::Button::kA, TR("CHANGE")}, {kit::Button::kLB, TR("SECTION")}, {kit::Button::kRB, TR("SECTION")}, {kit::Button::kB, TR("DONE")}}, in, 15);
    // ---- the sections
    const bool keys = OwnKeys();
    const std::pair<const char*, const char*> tabs[kOwnTabs] = {
        {N_("CONTROLS"), N_("Name, sensitivity, aiming")},
        {keys ? N_("KEYS") : N_("BUTTONS"), N_("What each one does")},
        {N_("SOUND"), N_("How loud your game is")},
        {N_("VIEW"), N_("Field of view, HUD, motion")}};
    const ImVec2 ra = st.P(48, 167), rb = st.P(267, 640);
    kit::Rail(d, ra, rb, st.u, IM_COL32(13, 15, 11, 204));
    float y = ra.y;
    for (int t = 0; t < kOwnTabs; ++t, y += st(58)) {
      const ImVec2 a(ra.x, y), b(rb.x, y + st(58));
      const bool sel = t == own_tab_, over = !sel && ImGui::IsMouseHoveringRect(a, b);
      if (sel) {
        kit::PaperArt(d, a, b);
        d->AddRectFilled(a, ImVec2(a.x + st(5), b.y), kit::kStamp);
      } else if (over) {
        d->AddRectFilled(a, b, IM_COL32(241, 234, 211, 30));
      }
      d->AddRectFilled(ImVec2(a.x, b.y - 1), b, IM_COL32(241, 234, 211, 20));
      kit::GameText(d, kit::GameFont::kHeadlineMedium, st(16), ImVec2(a.x + st(20), a.y + st(12)), sel ? kit::kInk : over ? kit::kCream : kit::kKhaki, TR(tabs[t].first));
      const std::string sub = TR(tabs[t].second);
      kit::Spaced(d, f.typed, NpFit(f.typed, st(10), sub, rb.x - a.x - st(30)), ImVec2(a.x + st(20), a.y + st(36)), sel ? kit::kInkSection : kit::kKhakiDim, sub, 0);
      if (over && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) go(t);
    }
    {  // which part is theirs
      const int players = bf::reborn::split_screen::players();
      const auto layout = bf::reborn::split_screen::layout();
      const bool side = layout == bf::reborn::split_screen::Layout::kLeftRight;
      const ImVec2 w0(ra.x + st(20), rb.y - st(108)), w1(w0.x + st(80), w0.y + st(45));
      ImVec2 h0 = w0, h1 = w1;
      SplitPart(h0, h1, bf::reborn::split_screen::number() - 1, players, layout);
      d->AddRectFilled(h0, h1, IM_COL32(93, 138, 50, 255));
      d->AddRect(w0, w1, kit::kKhaki, 0, 0, st(1.6f));
      kit::Wrapped(d, f.ui, st(12), ImVec2(ra.x + st(20), w1.y + st(12)), kit::kKhakiText,
                   layout == bf::reborn::split_screen::Layout::kScreens ? TR("In a match you play on your own monitor.") : players > 2 ? TR("In a match you play on the green part.") : side ? TR("In a match you play on the right half.") : TR("In a match you play on the lower half."), rb.x - ra.x - st(40));
    }
    // ---- the rows
    {
      const int tab_was = std::exchange(tab_, int(kTabControls));
      const bool buttons_was = std::exchange(controls_buttons_, true);
      sub_ = kSubNone, gfx_focus_ = -1;
      own_rows_ = true;
      Input body = in;
      const ImVec2 pa = st.P(288, 167), pb = st.P(907, 640), ha = st.P(928, 167), hb = st.P(1232, 640);
      if (own_tab_ == kOwnControls || own_tab_ == kOwnButtons) ControlsDevicePage(d, io, st, body, pa, pb, ha, hb, keys ? 0 : 1);
      else SettingsBody(d, io, st, body, pa, pb, ha, hb);
      own_rows_ = false;
      controls_buttons_ = buttons_was, tab_ = tab_was;
    }
    if (page_ != Page::kHome && page_ != Page::kMain) return;  // a row opened the name's page
    if (edit || in.view) {
      if (!bf::reborn::split_screen::guest()) BeginAccount(false);
      return;
    }
    if (!in.back && !in.start) return;
    capture_.clear();
    if (own_whole_) bf::reborn::split_screen::tell_done();
    else own_settings_ = false, own_at_ = MenuTime();
  }

  // The match goes on beside this half: the way back into it.
  void OwnWayBack(ImDrawList* d, ImGuiIO& io, const Stage& whole, Input in, bool edit) {
    // A half is small and this page has little on it: everything half as large again, from the same corner on.
    Stage st = whole;
    st.u = whole.u * 1.5f;
    st.ox = whole.P(48, 0).x - 48 * st.u, st.oy = whole.P(0, 104).y - 118 * st.u;
    const kit::Fonts& f = kit::GetFonts();
    const bool can = MenuTime() - own_may_at_ < 0.5;
    kit::Spaced(d, f.typed, st(10.5f), st.P(48, 118), kit::kKhakiDim, SplitNo(TR("SPLIT SCREEN \xC2\xB7 PLAYER 2"), bf::reborn::split_screen::number()), st(2));
    kit::GameText(d, kit::GameFont::kHeadline, st(40), st.P(48, 134), kit::kCream, can ? TR("PLAYER 1 IS STILL PLAYING") : TR("ONE MOMENT"));
    kit::Wrapped(d, f.ui, st(18), st.P(50, 190), kit::kKhakiText,
                 can ? TR("You left the match. You can go back to player 1 at any time.")
                     : TR("Player 1 is joining a match. You will join automatically."), st(560));
    if (in.up || in.down) own_row_ = 1 - own_row_;
    int clicked = -1;
    const ImVec2 ra = st.P(43, 250), rb = st.P(560, 384);
    ScenePanel(d, ra, rb, st.u, 184);
    const auto over = [&](ImVec2 a, ImVec2 b, int i) {
      const bool hover = ImGui::IsMouseHoveringRect(a, b);
      if (hover && io.MouseDelta.x + io.MouseDelta.y != 0) own_row_ = i;
      if (hover && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) clicked = i;
    };
    {
      const ImVec2 a(ra.x + st(6), ra.y + st(8)), b(rb.x - st(6), ra.y + st(74));
      over(a, b, 0);
      if (own_row_ == 0) d->AddRect(ImVec2(a.x - st(2.5f), a.y - st(2.5f)), ImVec2(b.x + st(2.5f), b.y + st(2.5f)), kit::kGreenBright, st(3.5f), 0, st(2));
      kit::Card(d, a, b, st.u);
      d->AddRectFilled(a, ImVec2(a.x + st(4.7f), b.y), can ? kit::kStamp : kit::kInkFaint, st(2), ImDrawFlags_RoundCornersLeft);
      const std::string label = TR("BACK INTO THE MATCH"), line = TR("Play with player 1 again");
      float cap = st(23);
      if (const float w = kit::GameTextWidth(kit::GameFont::kHeadline, cap, label), room = b.x - a.x - st(76); w > room) cap *= room / w;
      kit::GameText(d, kit::GameFont::kHeadline, cap, ImVec2(a.x + st(18), a.y + st(11)), can ? kit::paper::kInk : kit::kInkFaint, label);
      kit::PixelText(d, kit::BodyFont(), st(12.5f), ImVec2(a.x + st(18), a.y + st(41)), kit::paper::kInk2, line.c_str());
      if (can) kit::Glyph(d, PromptStyle(), kit::Button::kStart, KeyFor(kit::Button::kStart), ImVec2(b.x - st(44), (a.y + b.y) * 0.5f), st(24));
    }
    {
      const ImVec2 a(ra.x + st(6), ra.y + st(84)), b(rb.x - st(6), ra.y + st(126));
      over(a, b, 1);
      if (own_row_ == 1) kit::SelectedRow(d, a, b, st.u);
      RowIcon(d, st, kRowSettings, ImVec2(a.x + st(24), (a.y + b.y) * 0.5f), st(13), kit::glass::kInk2);
      kit::GameText(d, kit::GameFont::kHeadlineMedium, st(16), ImVec2(a.x + st(50), (a.y + b.y) * 0.5f - st(8)), kit::glass::kInk, TR("NAME, CONTROLS AND SOUND"));
    }
    std::vector<Cue> cues = {{kit::Button::kA, TR("SELECT")}};
    if (can) cues.push_back({kit::Button::kStart, TR("BACK INTO THE MATCH")});
    Prompts(d, st, st.P(48, 404), cues, in, 15);
    if (in.start) clicked = 0;
    else if (in.accept) clicked = own_row_;
    if (edit || in.view) clicked = 1;
    if (clicked == 0 && can) {
      own_back_ = true;
      REXLOG_INFO("BF split screen: the second player goes back into the match");
    }
    if (clicked == 1) own_settings_ = true, own_at_ = MenuTime(), own_tab_ = kOwnControls, row_ = 0, scroll_ = 0;
  }

  // In the place of the second game's main menu.
  void SecondPage(ImDrawList* d, ImGuiIO& io, Input in) {
    namespace split = bf::reborn::split_screen;
    const bool whole = split::shown() != split::View::kHalves;
    if (split::hidden() || whole != own_whole_) {
      own_whole_ = whole, own_settings_ = false, own_at_ = MenuTime(), own_back_ = false;
      own_tab_ = kOwnControls, own_row_ = 0, row_ = 0, scroll_ = 0;
    }
    const char* const name = whole || own_settings_ ? "player 2's page" : "player 2, out of the match";
    if (logged_page_ != name) ListFresh();
    NotePage(name);
    const Stage st = StageOf(io);
    MenuBackdrop(d, io.DisplaySize, st);
    const int first = d->VtxBuffer.Size;
    bool online_ok = false;
    const std::string status = OnlineStatus(online_ok);
    const bool edit = MenuChrome(d, io, st, status, online_ok);
    const float t = std::clamp(float((MenuTime() - own_at_) / 0.22), 0.0f, 1.0f);
    if (whole || own_settings_) OwnSettings(d, io, st, in, edit);
    else OwnWayBack(d, io, st, in, edit);
    ComeIn(d, first, t, st(26));
  }
  // Behind the second player's pages. With the whole window there is nothing: the first player's picture is under it.
  void SecondBackdrop(ImDrawList* d, ImVec2 sz, const Stage& st) {
    if (bf::reborn::split_screen::shown() == bf::reborn::split_screen::View::kSecond) return;
    if (!kit::DrawImageFile(d, ExecutableDir() / "data" / "loading" / "menu.jpg", ImVec2(0, 0), sz, false, false, 1920)) OldBackdrop(d, sz, st);
    d->AddRectFilled(ImVec2(0, 0), sz, IM_COL32(12, 13, 9, 120));
    d->AddRectFilledMultiColor(ImVec2(0, 0), ImVec2(sz.x * 0.6f, sz.y), IM_COL32(12, 13, 9, 130), IM_COL32(12, 13, 9, 0), IM_COL32(12, 13, 9, 0), IM_COL32(12, 13, 9, 130));
  }
