// The first start in the new look, Version A1 (TekRantGaming, 12 Nov 2026, 18:30: "fundamentally change the
// onboarding and setup process ... a page that lets them know that voice chat is used in game ... open mic ... the
// default ... push to talk with the keybind customizable ... both teams can hear each other ... directional audio ...
// an advisory, saying that this is an early playtest"). Eight steps: 1 game files, 2 soldier name (their pages as
// they were, game_menu_launcher.inc), then in this file's frame (the steps in a rail at the left, the page on paper at
// the right): 3 Display, 4 Graphics, 5 Controls (the settings rows, game_menu_settings.inc), 6 button prompts, 7 voice
// chat, 8 ready. The shaders are no step of it since v0.4.7 (TekRantGaming, 16 Nov 2026: "the initial setup screen
// when you give the game files right after it you should be in the full screen shader comp screen ... the actual
// onboaring section when you go through settings should no longer include the shader part"): the full screen shader
// page comes right after the game files (ShadersPage, game_menu_launcher.inc), then step 2. From v0.4.1 to v0.4.6
// they were step 8, before Ready. Until v0.4.0
// the shaders were step 2 in name only (made at the first join) and a Modern and Classic page stood before Ready:
// Modern is gone ("we are dropping support for modern and going full in on classic being the default"). Included
// inside GameMenu (game_menu.cpp) after game_menu_settings.inc.

  static constexpr int kSetupSteps = 9;
  struct SetupStepRow {
    const char* name;
    const char* sub;
  };
  static constexpr SetupStepRow kSetupRows[kSetupSteps] = {
      {N_("GAME FILES"), N_("YOUR COPY OF THE GAME")},
      {N_("SOLDIER NAME"), N_("WHAT PLAYERS SEE")},
      {N_("DISPLAY"), N_("WINDOW, RESOLUTION, FRAME RATE")},
      {N_("GRAPHICS"), N_("PRESET, UPSCALING, IMAGE")},
      {N_("CONTROLS"), N_("MOUSE, KEYBOARD, CONTROLLER")},
      {N_("BUTTON PROMPTS"), N_("XBOX, PLAYSTATION, KEYBOARD")},
      {N_("VOICE CHAT"), N_("OPEN MIC OR PUSH TO TALK")},
      {N_("TWO WAYS TO PLAY"), N_("CLASSIC OR REBORN OPERATIONS")},  // game_menu_briefing.inc
      {N_("READY"), N_("THE PLAYTEST, THEN PLAY")}};
  static constexpr const char* kSetupNext[kSetupSteps] = {N_("SOLDIER NAME"),     N_("DISPLAY"),    N_("GRAPHICS"),
                                                          N_("CONTROLS"),         N_("BUTTON PROMPTS"), N_("VOICE CHAT"),
                                                          N_("TWO WAYS TO PLAY"), N_("READY"),        ""};
  int voice_choice_ = -1;  // 8: 0 open mic (the recommended one), 1 push to talk; -1 not looked at yet

  struct SetupPanel {
    ImVec2 a, b;
  };
  // The new UI's frame (docs/UI-REVAMP.md): the steps on light glass at the left as the home's list (the current one
  // chosen, the done ones ticked green; numbered, as they are a sequence), the page on glass at the right.
  SetupPanel SetupFrameNewUi(ImDrawList* d, const Stage& st, int step) {
    namespace gl = kit::glass;
    const kit::Fonts& f = kit::GetFonts();
    const ImVec2 ra = st.P(43, 91), rb = st.P(395, 659);
    kit::Glass(d, ra, rb, st.u, gl::kTintList);
    kit::Spaced(d, f.typed, st(10.5f), ImVec2(ra.x + st(20), ra.y + st(16)), gl::kInk2, TR("FIRST START \xC2\xB7 ABOUT FOUR MINUTES"), 0);
    if (kit::kFieldGlass && kit::GameFontReady(kit::GameFont::kHeadline))  // version B: the brush
      kit::GameText(d, kit::GameFont::kHeadline, st(22), ImVec2(ra.x + st(20), ra.y + st(36)), gl::kInk, TR("SETUP"));
    else
      kit::PixelText(d, f.ui_bold, st(28), ImVec2(ra.x + st(19), ra.y + st(30)), gl::kInk, kit::Sentence(TR("SETUP")).c_str());
    float y = ra.y + st(80);
    const float h = st(46);
    for (int i = 0; i < kSetupSteps; ++i) {
      const int n = i + 1;
      const bool cur = n == step, done = n < step;
      const ImVec2 a(ra.x + st(6), y), b(rb.x - st(6), y + h);
      if (cur) kit::SelectedRow(d, a, b, st.u);
      const ImVec2 c(a.x + st(24), (a.y + b.y) * 0.5f);
      if (done) {
        d->AddCircleFilled(c, st(10), gl::kGreen, 20);
        d->AddLine(ImVec2(c.x - st(4.5f), c.y + st(0.5f)), ImVec2(c.x - st(1), c.y + st(4)), IM_COL32(255, 255, 255, 255), st(1.8f));
        d->AddLine(ImVec2(c.x - st(1), c.y + st(4)), ImVec2(c.x + st(5), c.y - st(3.5f)), IM_COL32(255, 255, 255, 255), st(1.8f));
      } else {
        d->AddCircle(c, st(10), cur ? gl::kInk : gl::kInk3, 20, st(1.4f));
        const std::string num = std::to_string(n);
        const float nw = kit::TextWidth(f.ui_bold, st(11.5f), num);
        kit::PixelText(d, f.ui_bold, st(11.5f), ImVec2(c.x - nw * 0.5f, c.y - st(8)), cur ? gl::kInk : gl::kInk3, num.c_str());
      }
      const std::string name = kit::Sentence(TR(kSetupRows[i].name)), sub = kit::Sentence(TR(kSetupRows[i].sub));
      kit::PixelText(d, f.ui_bold, st(15), ImVec2(a.x + st(46), a.y + st(5)), cur || done ? gl::kInk : gl::kInk2, name.c_str());
      kit::PixelText(d, f.ui, st(10.5f), ImVec2(a.x + st(46), a.y + st(26)), cur ? gl::kInk2 : gl::kInk3, sub.c_str());
      y += h;
    }
    kit::Spaced(d, f.typed, st(9.5f), ImVec2(ra.x + st(20), rb.y - st(36)), gl::kInk3, TR("NOTHING IS SENT ANYWHERE."), 0);
    kit::Spaced(d, f.typed, st(9.5f), ImVec2(ra.x + st(20), rb.y - st(21)), gl::kInk3, TR("NO GAME FILES ARE INCLUDED."), 0);
    const SetupPanel p{st.P(416, 91), st.P(1237, 659)};
    kit::Sheet(d, p.a, p.b, st.u);  // version B: paper, the pages' own ink (as the released setup)
    MenuFoot(d, st);
    return p;
  }
  // The frame: the backdrop and the logo, the step bar, the steps in a rail at the left (the current one on paper,
  // the done ones with a green number), the paper at the right for the page (returned), the foot.
  SetupPanel SetupFrame(ImDrawList* d, ImGuiIO& io, const Stage& st, int step) {
    const kit::Fonts& f = kit::GetFonts();
    MenuBackdrop(d, io.DisplaySize, st);
    kit::Brand(d, st.P(40, 28), st.u);
    kit::StepBar(d, st.P(1240, 34), st.u, step, kSetupSteps);
    if (kit::kNewUi) return SetupFrameNewUi(d, st, step);
    const ImVec2 ra = st.P(48, 93), rb = st.P(400, 650);
    kit::Rail(d, ra, rb, st.u, IM_COL32(13, 15, 11, 204));  // the new UI: dark film glass
    if (!kit::kNewUi) d->AddRect(ra, rb, IM_COL32(241, 234, 211, 30), 0, 0, 1.0f);
    kit::ChristmasTop(d, ra, rb, st.u, true);  // the season's snow and lights (nothing out of season)
    kit::Spaced(d, f.typed, st(10), ImVec2(ra.x + st(20), ra.y + st(16)), kit::kKhakiDim, TR("FIRST START \xC2\xB7 ABOUT FOUR MINUTES"), st(2));
    kit::GameText(d, kit::GameFont::kHeadline, st(30), ImVec2(ra.x + st(20), ra.y + st(32)), kit::kCream, TR("SETUP"));
    float y = ra.y + st(78);
    const float h = st(40);
    for (int i = 0; i < kSetupSteps; ++i) {
      const int n = i + 1;
      const bool cur = n == step, done = n < step;
      const ImVec2 a(ra.x, y), b(rb.x, y + h);
      if (cur) {
        kit::PaperArt(d, a, b);
        d->AddRectFilled(a, ImVec2(a.x + st(5), b.y), kit::kStamp);
      }
      d->AddRectFilled(ImVec2(a.x, b.y - 1), ImVec2(b.x, b.y), IM_COL32(241, 234, 211, 20));
      const ImVec2 n0(a.x + st(20), a.y + st(10)), n1(n0.x + st(20), n0.y + st(20));
      if (done) d->AddRectFilled(n0, n1, kit::kGreen);
      else d->AddRect(n0, n1, cur ? kit::kInk : kit::kKhakiDim, 0, 0, 1.0f);
      const std::string num = std::to_string(n);
      const float nw = kit::TextWidth(f.ui_bold, st(11.5f), num);
      kit::AddText(d, f.ui_bold, st(11.5f), ImVec2((n0.x + n1.x - nw) * 0.5f, n0.y + st(2.5f)), done ? kit::kCream : cur ? kit::kInk : kit::kKhakiDim,
                 num.c_str());
      kit::GameText(d, kit::GameFont::kHeadlineMedium, st(12), ImVec2(a.x + st(52), a.y + st(8)),
                    cur ? kit::kInk : done ? kit::kKhaki : kit::kKhakiDim, TR(kSetupRows[i].name));
      kit::Spaced(d, f.typed, st(7.5f), ImVec2(a.x + st(52), a.y + st(26)), cur ? kit::kInkSection : kit::kKhakiDim, TR(kSetupRows[i].sub),
                  st(1.2f));
      y += h;
    }
    kit::Spaced(d, f.typed, st(8.75f), ImVec2(ra.x + st(20), rb.y - st(36)), kit::kKhakiDim, TR("NOTHING IS SENT ANYWHERE."), st(1.5f));
    kit::Spaced(d, f.typed, st(8.75f), ImVec2(ra.x + st(20), rb.y - st(22)), kit::kKhakiDim, TR("NO GAME FILES ARE INCLUDED."), st(1.5f));
    const SetupPanel p{st.P(427, 93), st.P(1232, 650)};
    kit::PaperArt(d, p.a, p.b);
    MenuFoot(d, st);
    return p;
  }
  // The page's title block on the paper: the step line, the title in the game's lettering, a line of text. Returns
  // the y under it.
  float SetupTitle(ImDrawList* d, const Stage& st, const SetupPanel& p, int step, const std::string& title, const std::string& text) {
    const kit::Fonts& f = kit::GetFonts();
    const std::string next = TR(kSetupNext[std::clamp(step, 1, kSetupSteps) - 1]);
    const int steps = kSetupSteps;
    kit::Spaced(d, f.typed, st(10), ImVec2(p.a.x + st(24), p.a.y + st(18)), kit::kInkSection,
                next.empty() ? TRF("STEP {} OF {}", step, steps)
                             : TRF("STEP {} OF {} \xC2\xB7 NEXT: {}", step, steps, next),
                st(2));
    kit::GameText(d, kit::GameFont::kHeadline, st(26), ImVec2(p.a.x + st(24), p.a.y + st(34)), kit::kInk, title);
    float y = p.a.y + st(34) + st(26) + st(12);
    if (!text.empty()) y += kit::Wrapped(d, f.ui, st(14.25f), ImVec2(p.a.x + st(24), y), kit::kInk, text, p.b.x - p.a.x - st(48)) + st(10);
    return y;
  }
  // A choice card: paper on the paper, a green border and a filled ring when chosen (none of that when it is not
  // `pickable`: a card that only tells), a chip, a title in the game's lettering, a `strong` line, a line of text and
  // points. Returns true when clicked.
  bool ChoiceCard(ImDrawList* d, const Stage& st, ImVec2 a, ImVec2 b, bool chosen, const char* chip, ImU32 chip_fill,
                  const std::string& title, ImU32 title_col, const std::string& text, const std::vector<const char*>& points,
                  const std::string& strong = "", bool pickable = true) {
    const kit::Fonts& f = kit::GetFonts();
    const bool hover = pickable && ImGui::IsMouseHoveringRect(a, b);
    const ImU32 pick_col = kit::kNewUi ? kit::glass::kYellow : kit::kGreen;  // the new UI: chosen in yellow, rounded
    const float rr = kit::kNewUi ? st(5) : 0;
    d->AddRectFilled(a, b, chosen ? kit::kPaperLight : hover ? kit::kPaper : kit::kPaperCard, rr);
    d->AddRect(a, b, chosen ? pick_col : kit::kBorder, rr, 0, chosen ? st(2.5f) : 1.0f);
    if (pickable) {
      const ImVec2 m(b.x - st(24), a.y + st(24));
      d->AddCircle(m, st(8), chosen ? pick_col : kit::kBorder, 20, st(2));
      if (chosen) d->AddCircleFilled(m, st(4.5f), pick_col, 16);
    }
    float y = a.y + st(18);
    if (chip && *chip) {
      Chip(d, st, ImVec2(a.x + st(20), y), st(18), chip, chip_fill, kit::kStripText, false);
      y += st(28);
    }
    kit::GameText(d, kit::GameFont::kHeadline, st(20), ImVec2(a.x + st(20), y), title_col, title);
    y += st(20) + st(12);
    const float wrap = b.x - a.x - st(40);
    if (!strong.empty()) {
      kit::AddText(d, f.ui_bold, st(13), ImVec2(a.x + st(20), y), kit::kInk, strong.c_str());
      y += st(22);
    }
    y += kit::Wrapped(d, f.ui, st(13.25f), ImVec2(a.x + st(20), y), kit::kInk, text, wrap) + st(8);
    for (const char* pt : points) {
      d->AddRectFilled(ImVec2(a.x + st(20), y + st(5)), ImVec2(a.x + st(25), y + st(10)), kit::kInk);
      y += kit::Wrapped(d, f.ui, st(12.75f), ImVec2(a.x + st(32), y), kit::kInkSoft, pt, wrap - st(12)) + st(4);
    }
    return hover && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
  }

  // ---- 3 to 5: Display, Graphics and Controls (the settings rows in the frame)
#if 0  // ours: of the old first start, which setup_page.inc has replaced
  void SetupSettingsA1Page(ImDrawList* d, ImGuiIO& io, Input in) {
    static const char* kNames[] = {N_("DISPLAY"), N_("GRAPHICS"), N_("CONTROLS")};
    static const char* kAbout[] = {
        N_("How the game fills your screen and how fast it draws. Auto detect picks these for your PC; change any row "
           "with left and right."),
        N_("The picture's quality. A preset sets every row at once: move over them with left and right, and A uses the "
           "one you are on. Medium suits a GTX 1060 or an RX 580 at 1080p, High an RTX 2060 and up. Auto detect "
           "chooses one for your graphics card."),
        N_("Pick what you play with: keyboard and mouse, or a controller. Each opens its own page with only its "
           "settings and bindings, as in Settings, Controls. Both work at once in the game.")};
    NotePage(setup_tab_ == 0 ? "setup display" : setup_tab_ == 1 ? "setup graphics" : "setup controls");
    const Stage st = StageOf(io);
    tab_ = setup_tab_ == 0 ? kTabDisplay : setup_tab_ == 1 ? kTabGraphics : kTabControls;
    CaptureKeyInto(in);
    // Controls as Settings has it since 16 Nov 2026 (TekRantGaming: "our controls page is not the same as our new
    // controls page in the settings, can we make them look the same"): the choice of two cards, then one device's
    // page with the device drawn on the help card (game_menu_controls.inc). B on a device's page goes to the choice.
    const bool controls = tab_ == kTabControls && sub_ == kSubNone;
    if (!controls) ctl_device_ = -1, ctl_fresh_ = true;
    const bool choice = controls && ctl_device_ < 0;
    const int device_page = controls ? ctl_device_ : -1;
    struct ButtonsFlag {
      bool& flag;
      ~ButtonsFlag() { flag = false; }
    } buttons_flag{controls_buttons_};
    controls_buttons_ = controls;
    const int step = 3 + setup_tab_;
    const SetupPanel p = SetupFrame(d, io, st, step);
    const bool custom = tab_ == kTabGraphics && sub_ == kSubNone && CurrentGraphicsPreset() < 0 &&
                        !settings_.Get("graphics_preset", "").empty();
    std::vector<Cue> cues = {{kit::Button::kA, choice                                    ? TR("OPEN")
                                               : device_page >= 0 && ctl_bind_row_         ? TR("BIND")
                                               : tab_ == kTabGraphics && on_preset_strip_ ? TR("USE THIS PRESET")
                                                                                          : TR("CHANGE")},
                             {kit::Button::kRB, TR("NEXT PAGE")},
                             {kit::Button::kStart, TR("AUTO DETECT"), "P"}};
    if (custom) cues.push_back({kit::Button::kX, TRF("BACK TO {}", Upper(TR(settings_.Get("graphics_preset", ""))))});
    cues.push_back({kit::Button::kY, TR("SKIP THE SETTINGS")});
    cues.push_back({kit::Button::kB, device_page >= 0 ? TR("BACK TO THE CHOICE") : TR("BACK")});
    Prompts(d, st, st.P(48, 662), cues, in, 15);
    static const char* kDevice[2] = {N_("KEYBOARD & MOUSE"), N_("CONTROLLER")};  // as Settings titles them (no dot:
                                                                                  // the headline font has none)
    const float y = SetupTitle(d, st, p, step, TR(device_page >= 0 ? kDevice[device_page] : kNames[setup_tab_]),
                               TR(kAbout[setup_tab_]));
    // A device's page has the wider help card Settings has, for the device's picture.
    const float help_w = controls ? st(304) : st(226);
    const ImVec2 pa(p.a.x + st(16), y), pb(p.b.x - st(16) - help_w, p.b.y - st(16));
    const ImVec2 ha(pb.x + st(12), y), hb(p.b.x - st(16), p.b.y - st(16));
    auto body = [&](Input body_in) {
      if (choice) ControlsChoice(d, io, st, body_in, pa, hb);
      else if (device_page >= 0) ControlsDevicePage(d, io, st, body_in, pa, pb, ha, hb, device_page);
      else SettingsBody(d, io, st, body_in, pa, pb, ha, hb);
    };
    if (skip_popup_) {
      Input none;
      body(none);
      SkipQuestion(d, io, st, in);
      return;
    }
    Input list_in = in;
    list_in.back = list_in.next_tab = list_in.prev_tab = list_in.start = list_in.y = list_in.x = false;
    body(list_in);
    if (in.x) PresetBack();
    if (in.back && device_page >= 0 && capture_.empty()) {  // a device's page: back to the choice, its card chosen
      REXLOG_INFO("BF launcher: setup controls / back to the choice");
      row_ = device_page, ctl_device_ = -1, scroll_ = 0;
      return;
    }
    if (in.back && SubPageBack()) return;
    SetupKeys(in);
  }

  // ---- 6: the button prompts (King Kong's page, with PlayStation 3 for the PlayStation 2)
  void PromptsA1Page(ImDrawList* d, ImGuiIO& io, Input in) {
    NotePage("setup prompts");
    const Stage st = StageOf(io);
    const kit::Fonts& f = kit::GetFonts();
    const SetupPanel p = SetupFrame(d, io, st, 6);
    Prompts(d, st, st.P(48, 662),
            {{kit::Button::kA, TR("CHOOSE")}, {kit::Button::kRB, TR("NEXT PAGE")}, {kit::Button::kB, TR("BACK")}}, in,
            15);
    const float y0 = SetupTitle(d, st, p, 6, TR("BUTTON PROMPTS"),
                                TR("The buttons the menus and the game show you. Automatic follows whatever you play "
                                   "with: the controller's own buttons, or the keyboard's keys. Change it any time in "
                                   "Settings, Controls."));
    static const std::pair<const char*, const char*> kOptions[] = {
        {"auto", N_("Automatic")}, {"xbox360", "Xbox 360"}, {"xbox_series", "Xbox Series"},       {"ps3", "PlayStation 3"},
        {"ps5", "PlayStation 5"}, {"steam_deck", "Steam Deck"}, {"keyboard", N_("Keyboard and mouse")}};
    std::string cur = Cvar("bf_button_prompts");
    if (cur == "ps2") cur = "ps3";
    const int n = int(std::size(kOptions));
    if (in.up) prompts_row_ = (prompts_row_ + n - 1) % n;
    if (in.down) prompts_row_ = (prompts_row_ + 1) % n;
    prompts_row_ = std::clamp(prompts_row_, 0, n - 1);
    const float lx0 = p.a.x + st(16), lx1 = p.a.x + st(390), rh = st(40);
    int clicked = -1;
    for (int i = 0; i < n; ++i) {
      const ImVec2 r0(lx0, y0 + st(8) + float(i) * rh), r1(lx1, r0.y + rh);
      const bool hover = ImGui::IsMouseHoveringRect(r0, r1);
      if (hover && io.MouseDelta.x + io.MouseDelta.y != 0) prompts_row_ = i;
      const bool sel = prompts_row_ == i, chosen = cur == kOptions[i].first;
      if (sel) {
        d->AddRectFilled(r0, r1, kit::kGreen);
        d->AddRectFilled(r0, ImVec2(r0.x + st(5), r1.y), kit::kStamp);
      }
      d->AddRectFilled(ImVec2(r0.x, r1.y - 1), ImVec2(r1.x, r1.y), IM_COL32(34, 36, 27, 28));
      const ImU32 ink = sel ? kit::kCream : kit::kInk;
      const ImVec2 m(r0.x + st(26), r0.y + rh * 0.5f);  // the chosen one's ring
      d->AddCircle(m, st(7), ink, 20, st(1.8f));
      if (chosen) d->AddCircleFilled(m, st(3.5f), ink, 16);
      kit::AddText(d, f.ui_bold, st(13), ImVec2(r0.x + st(46), r0.y + (rh - st(13) * 1.45f) * 0.5f), ink, TR(kOptions[i].second));
      if (i == 0) {
        const std::string now = TRF("Now: {}", TR(kit::StyleName(kit::StyleFor("auto", device_ == Device::kKeyboard))));
        const float nw = kit::TextWidth(f.ui, st(11.5f), now);
        kit::AddText(d, f.ui, st(11.5f), ImVec2(r1.x - st(14) - nw, r0.y + (rh - st(10) * 1.45f) * 0.5f), sel ? kit::kCream : kit::kInkFaint, now.c_str());
      }
      if (hover && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) clicked = i;
    }
    {  // the preview: the face buttons, the bumpers and the triggers in the highlighted style
      const ImVec2 a(p.a.x + st(410), y0 + st(8)), b(p.b.x - st(16), p.b.y - st(16));
      d->AddRectFilled(a, b, kit::kPaperCard);
      d->AddRect(a, b, kit::kBorder, 0, 0, 1.0f);
      kit::Spaced(d, f.typed, st(10), ImVec2(a.x + st(18), a.y + st(16)), kit::kInkSection, TR("PREVIEW"), st(2));
      const kit::Style style = kit::StyleFor(kOptions[prompts_row_].first, device_ == Device::kKeyboard);
      const std::pair<kit::Button, const char*> kShown[] = {
          {kit::Button::kA, "Enter"}, {kit::Button::kB, "Esc"},  {kit::Button::kX, "F"},   {kit::Button::kY, "R"},
          {kit::Button::kLB, "Q"},    {kit::Button::kRB, "E"},   {kit::Button::kLT, "RMB"}, {kit::Button::kRT, "LMB"},
          {kit::Button::kStart, "P"}, {kit::Button::kBack, "Tab"}};
      float x = a.x + st(18), y = a.y + st(56);
      for (size_t i = 0; i < std::size(kShown); ++i) {
        if (i == 4 || i == 8) x = a.x + st(18), y += st(62);
        const float gw = kit::Glyph(d, style, kShown[i].first, kShown[i].second, ImVec2(x, y + st(18)), st(36));
        x += std::max(gw, st(36)) + st(22);
      }
      kit::Wrapped(d, f.ui, st(12), ImVec2(a.x + st(18), b.y - st(40)), kit::kInkFaint,
                   TRF("{}: what the prompts look like.", TR(kit::StyleName(style))), b.x - a.x - st(36));
    }
    if (in.accept) clicked = prompts_row_;
    if (clicked >= 0) {
      prompts_row_ = clicked;
      SetCvar("bf_button_prompts", kOptions[clicked].first);
      REXLOG_INFO("BF setup: button prompts {}", kOptions[clicked].first);
    }
    in.accept = in.start = in.y = false;
    SetupKeys(in);
  }

  // ---- 7: voice chat (TekRantGaming: open mic recommended and the default, push to talk with its key, both teams
  // hear each other within a distance, directional)
  void VoicePage(ImDrawList* d, ImGuiIO& io, Input in) {
    NotePage("setup voice");
    const Stage st = StageOf(io);
    const kit::Fonts& f = kit::GetFonts();
    if (voice_choice_ < 0) voice_choice_ = settings_.Get("cvar.bf_voice_mode", "") == "push" ? 1 : 0;  // open mic unless chosen before
    CaptureKeyInto(in);
    const SetupPanel p = SetupFrame(d, io, st, 7);
    std::vector<Cue> cues = {{kit::Button::kA, TR("GOT IT"), "", true}};
    if (voice_choice_ == 1) cues.push_back({kit::Button::kX, TR("CHANGE THE KEY")});
    cues.push_back({kit::Button::kB, TR("BACK")});
    Prompts(d, st, st.P(48, 662), cues, in, 15);
    const int range = int(std::lround(std::atof(Cvar("bf_voice_range").c_str())));
    const float y0 = SetupTitle(d, st, p, 7, TR("VOICE CHAT"),
                                TRF("Voice chat is on in every match, and it is how a squad wins. Players near you "
                                    "hear you: both teams, within about {} metres, from where you stand, fading with "
                                    "distance. Pick how your mic works.",
                                    range > 0 ? range : 50));
    const std::string key = Cvar("keybind_push_to_talk");
    const float cw = (p.b.x - p.a.x - st(48) - st(16)) * 0.5f, ch = st(222);
    const ImVec2 a0(p.a.x + st(24), y0 + st(4)), a1(a0.x + cw, a0.y + ch);
    const ImVec2 b0(a1.x + st(16), a0.y), b1(b0.x + cw, a1.y);
    int clicked = -1;
    if (ChoiceCard(d, st, a0, a1, voice_choice_ == 0, TR("RECOMMENDED"), kit::kGreen, TR("OPEN MIC"), kit::kInk,
                   TR("Your mic is live whenever you speak louder than the room: no key to hold, with a controller or "
                      "a keyboard."),
                   {TR("Your voice goes out as you talk; a short pause closes it."),
                    TR("Too sensitive? Settings, Audio has the sensitivity and the volume."),
                    TR("Mute yourself any time there too.")}))
      clicked = 0;
    if (ChoiceCard(d, st, b0, b1, voice_choice_ == 1, "", 0, TR("PUSH TO TALK"), kit::kInk,
                   TR("Hold a key while you talk, and your mic is off otherwise."),
                   {TR("Needs a keyboard key: with a controller, Open mic is the way to talk."),
                    TR("The key can be changed here and in Settings, Controls.")}))
      clicked = 1;
    {  // the key, on the push to talk card
      const ImVec2 k(b0.x + st(20), b1.y - st(44));
      kit::Spaced(d, f.typed, st(9.5f), k, kit::kInkSection,
                  capture_.empty() ? TR("HOLD") : TR("PRESS A KEY (ESC KEEPS THE OLD ONE)"), st(1.5f));
      if (capture_.empty()) {
        const float gw = kit::Glyph(d, kit::Style::kKeyboard, kit::Button::kKey, key.empty() ? "B" : key, ImVec2(k.x + st(40), k.y + st(5)), st(22));
        kit::Spaced(d, f.typed, st(9.5f), ImVec2(k.x + st(40) + gw + st(12), k.y), kit::kInkSection,
                    device_ == Device::kKeyboard ? TR("F CHANGES IT") : TR("X CHANGES IT"), st(1.5f));
      }
    }
    {  // what everyone should know, in a strip
      const ImVec2 s0(p.a.x + st(24), p.b.y - st(74)), s1(p.b.x - st(24), p.b.y - st(20));
      d->AddRectFilled(s0, s1, kit::kPaperDim);
      d->AddRectFilled(s0, ImVec2(s0.x + st(4), s1.y), kit::kStamp);
      kit::Spaced(d, f.typed, st(9.5f), ImVec2(s0.x + st(16), s0.y + st(10)), kit::kStamp, TR("BOTH TEAMS HEAR YOU"), st(1.5f));
      kit::Wrapped(d, f.ui, st(12), ImVec2(s0.x + st(16), s0.y + st(24)), kit::kInk,
                   TRF("Everyone within about {} metres hears you, friend or enemy, from your direction: careful near "
                       "the enemy. Text chat is there too (T to all, Y to your team, U to your squad), and all of it "
                       "can be changed or turned off in Settings, Audio.",
                       range > 0 ? range : 50),
                   s1.x - s0.x - st(32));
    }
    if (in.left) voice_choice_ = 0;
    if (in.right) voice_choice_ = 1;
    if (clicked >= 0) voice_choice_ = clicked;
    if (in.x && voice_choice_ == 1 && capture_.empty()) capture_ = "keybind_push_to_talk";
    if (in.accept || in.next_tab) {
      SetCvar("bf_voice_mode", voice_choice_ == 1 ? "push" : "open");
      REXLOG_INFO("BF setup: voice chat {} (push to talk key {})", voice_choice_ == 1 ? "push to talk" : "open mic", key);
      SetupNext();
      return;
    }
    if (in.back && capture_.empty()) SetupBack();
  }

  // ---- 9: ready (the playtest's advisory, the communities, then the main menu); 8 is game_menu_briefing.inc
  void ReadyPage(ImDrawList* d, ImGuiIO& io, Input in) {
    NotePage("setup ready");
    const Stage st = StageOf(io);
    const kit::Fonts& f = kit::GetFonts();
    const SetupPanel p = SetupFrame(d, io, st, 9);
    const bool restart = RestartPending();
    Prompts(d, st, st.P(48, 662),
            {{kit::Button::kA, restart ? TR("FINISH AND RESTART") : TR("INTO THE MAIN MENU"), "", true},
             {kit::Button::kX, TR("JOIN OUR DISCORD")},
             {kit::Button::kY, steam_added_ ? TR("ADDED TO STEAM") : TR("ADD TO STEAM")},
             {kit::Button::kB, TR("BACK")}},
            in, 15);
    float y = SetupTitle(d, st, p, 9, TRF("THANK YOU, {}", Upper(settings_.Get("player_name", TR("SOLDIER")))),
                         TR("You are in an early playtest of Battlefield 1943 Reborn. The menus you see are a "
                            "placeholder; the game behind them is what we are testing. What helps us most right now: "
                            "how stable the servers and the game are for you, and every bug you find. New content "
                            "comes once that is solid."));
    const float wrap = p.b.x - p.a.x - st(48);
    {  // what to do when something breaks
      const ImVec2 s0(p.a.x + st(24), y), s1(p.b.x - st(24), y + st(50));
      d->AddRectFilled(s0, s1, kit::kPaperDim);
      d->AddRectFilled(s0, ImVec2(s0.x + st(4), s1.y), kit::kStamp);
      kit::Spaced(d, f.typed, st(9.5f), ImVec2(s0.x + st(16), s0.y + st(10)), kit::kStamp, TR("FOUND A BUG?"),
                  st(1.5f));
      kit::Wrapped(d, f.ui, st(12), ImVec2(s0.x + st(16), s0.y + st(24)), kit::kInk,
                   TR("Report an issue, on the main menu or in the pause menu, sends us your report with the log of "
                      "your game, or opens our Discord: tell us what you did, what you saw and what you expected."),
                   s1.x - s0.x - st(32));
      y = s1.y + st(16);
    }
    if (restart) {
      y += kit::Wrapped(d, f.ui, st(12), ImVec2(p.a.x + st(24), y), kit::kRed,
                        TR("Some of your graphics settings take effect when the game starts, so it starts again when "
                           "you finish (a few seconds)."),
                        wrap) +
           st(12);
    }
    kit::Spaced(d, f.typed, st(10), ImVec2(p.a.x + st(24), y), kit::kInkSection,
                TR("STAY IN THE LOOP \xC2\xB7 THE OFFICIAL COMMUNITIES"), st(2));
    y += st(18);
    const float cw = (wrap - st(16)) * 0.5f, ch = st(164);
    int card = -1;
    if (InfoCard(d, st, ImVec2(p.a.x + st(24), y), ImVec2(p.a.x + st(24) + cw, y + ch), 0, kit::Button::kX,
                 TR("COMMUNITY"), TR("Join our Discord"),
                 TR("Updates, servers, playtest news and bug reports: discord.gg/8eakYSvBZS")))
      card = 0;
    if (InfoCard(d, st, ImVec2(p.a.x + st(24) + cw + st(16), y), ImVec2(p.b.x - st(24), y + ch), 1, kit::Button::kY, TR("SHORTCUT"),
                 steam_added_ ? TR("Added to Steam") : TR("Add to Steam"),
                 steam_added_ ? TR("In your Steam library, with the game's artwork.")
                              : TR("A shortcut with the game's artwork and controller support in Big Picture.")))
      card = 1;
    y += ch + st(14);
    kit::Wrapped(d, f.ui, st(12.75f), ImVec2(p.a.x + st(24), y), kit::kInkFaint,
                 TR("Thank you for playing. Everything you chose is in Settings, any time."), wrap);
    CheckSteamOnce();
    if (SteamDialog(d, io, st, in)) return;
    if (in.x || card == 0) OpenUrl(kDiscordUrl);
    if (in.y || card == 1) AddToSteam();
    if (in.accept) SetupNext();
    else if (in.back) SetupBack();
  }
#endif
