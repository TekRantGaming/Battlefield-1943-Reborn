  // ---- Split screen (bf/reborn/split_screen.h, docs/r2d/split-screen.md): the page of the menu that sets it up. A part of
  // the menu's class (game_menu.cpp), as the .inc files of Reborn's menu are.
  enum SplitRow {
    kSplitStart,  // while it is off
    kSplitOffline, kSplitCustom, kSplitBrowser, kSplitQuick,
    kSplitLayout, kSplitTeams,
    kSplitWho,  // with three or four: the player that the next three rows are for
    kSplitSecond, kSplitDevice, kSplitTheirs,
    kSplitAdd, kSplitLess, kSplitOff,
  };
  int split_row_ = kSplitStart;
  double split_heard_at_ = -100;  // the last press that chose a player's device: it is no press on the page
  uint32_t split_asked_ = 0;
  int split_who_ = 2;             // the player that the rows are for
  uint32_t split_was_in_ = 0;     // the players whose games were in their menus the last time, a bit each
  bool split_add_ = false;        // one more player: the question what it takes
  bool split_told_ = false;       // it was answered in this split screen
  bool split_popup_ = false;  // the game runs: it has to start again for another picture size
  std::string split_popup_to_;  // what the restart is for: "top", "side", "quarters", or empty for none
  int split_popup_players_ = 2;
  bool split_from_page_ = false;  // a page was opened from this one, and its way back leads here
  bool split_theirs_ = false;     // the window shows the menu of player split_who_
  uint32_t split_done_ = 0;       // how often that player had left it before
  std::string split_names_[bf::reborn::split_screen::kMost + 1];  // the other players'
  double split_name_at_ = -100;

  // A text that names player 2, for another one. Its translations have the number in digits as well.
  static std::string SplitNo(std::string text, int player) {
    std::replace(text.begin(), text.end(), '2', char('0' + player));
    return text;
  }
  static const char* SplitWhoSetting(int player) { return player == 3 ? "split_third" : player == 4 ? "split_fourth" : "split_second"; }
  bool SplitGuest(int player) const { return settings_.Get(SplitWhoSetting(player), "career") == "guest"; }
  std::string SplitGuestName(int player) const { return player == 2 ? std::string(TR("Guest")) : TR("Guest") + (" " + std::to_string(player)); }
  bf::reborn::split_screen::Player SplitPlayer(int player = 2) {
    bf::reborn::split_screen::Player p;
    p.guest = SplitGuest(player);
    if (p.guest) p.name = SplitGuestName(player);
    return p;
  }
  void OpenSplitScreen() {
    page_ = Page::kSplitScreen, split_from_page_ = false, split_popup_ = false;
    split_row_ = bf::reborn::split_screen::first() ? kSplitCustom : kSplitStart, split_add_ = false;
  }
  void SplitBack() {
    if (!std::exchange(split_from_page_, false) || !bf::reborn::split_screen::first()) return;
    page_ = Page::kSplitScreen;
  }
  // Each game's picture has the size of its part of the window from the start of its renderer on.
  void SplitRestart() {
    REXLOG_INFO("BF split screen: the game starts again ({})", split_popup_to_.empty() ? "one player" : split_popup_to_);
    bf::reborn::split_screen::next_start(split_popup_to_, split_popup_players_, device_ == Device::kPad);
    if (update::RestartSelf() && quit_) quit_();
  }
  void SplitSwitch(bool on) {
    namespace split = bf::reborn::split_screen;
    const std::string layout = settings_.Get("split_layout", "top");
    if (!pre_game_) {
      split_popup_ = true, popup_row_ = 1, split_popup_to_ = on ? layout : "", split_popup_players_ = std::max(split::players(), 2);
      return;
    }
    split_row_ = on ? kSplitCustom : kSplitStart, split_who_ = 2, split_told_ = false;
    if (!on) return split::turn_off();
    std::string why;
    if (!split::turn_on(split::layout_of(layout), &why)) {
      split_row_ = kSplitStart;
      menu_error_ = why, menu_error_at_ = MenuTime();
      return;
    }
    split::ask(split::Asks::kSecond, SplitPlayer(), device_ == Device::kPad);
  }
  // One more player, or one less. Each part of the window gets another size with it, and the games follow it as they run.
  void SplitPlayers(int count) {
    namespace split = bf::reborn::split_screen;
    const bool more = count > split::players();
    std::string why;
    if (!split::set_players(count, &why)) menu_error_ = why, menu_error_at_ = MenuTime();
    split_who_ = more ? count : 2, split_name_at_ = -100;
    split_row_ = more ? kSplitDevice : kSplitCustom;
    if (more) split::ask(split::Asks(count), SplitPlayer(count), device_ == Device::kPad);
  }
  // What a further game takes, measured with Ultra (docs/r2d/split-screen.md), and whether this PC has it. In MB.
  static constexpr uint64_t kSplitNeeds = 3000, kSplitNeedsCard = 1500, kSplitLeast = 1500;
  bool SplitMayAdd(std::string* why) {
    const bf::reborn::split_screen::Room room = bf::reborn::split_screen::room();
    if (!room.memory || (room.memory >= kSplitLeast && room.promised >= kSplitNeeds)) return true;
    *why = TRF("One more game needs about 3 GB of memory, and only {} GB are free. Close other programs, then try again.",
               SplitGB(std::min(room.memory, room.promised)));
    return false;
  }
  static std::string SplitGB(uint64_t mb) { return std::to_string(mb / 1024) + "." + std::to_string(mb % 1024 * 10 / 1024); }
  void SplitAsk() {
    namespace split = bf::reborn::split_screen;
    std::string why;
    if (!SplitMayAdd(&why)) {
      menu_error_ = why, menu_error_at_ = MenuTime();
      return;
    }
    const split::Room room = split::room();
    const bool enough = room.memory >= kSplitNeeds + 1000 && (!room.card || room.card >= kSplitNeedsCard);
    if (split_told_ && enough) return SplitPlayers(split::players() + 1);
    split_add_ = true, popup_row_ = enough ? 1 : 0;
  }

  // The first game, each picture: what the window shows. All players in a match, from the moment its map is loaded here
  // until it is left; the maps after it load in this player's half.
  bool split_halves_ = false, split_home_ = false;
  void SplitView(bool match, bool loaded) {
    namespace split = bf::reborn::split_screen;
    if (match) split_theirs_ = split_from_page_ = false;
    if (split_halves_ && !match) split_home_ = true;  // back from a match: to this page, where the next one is chosen
    split_halves_ = match && (split_halves_ || loaded);
    if (match) split_home_ = false;
    // A match of one's own is ended on the main page first (PrivateMatchTick): else it counts as running, and no beach comes.
    const bool ends = page_ == Page::kMain && pm_hosting_ && pm_joining_;
    if (split_home_ && open_ && !ends && (page_ == Page::kHome || page_ == Page::kMain)) split_home_ = false, OpenSplitScreen();
    if (split_theirs_ && (split::done(split_who_) != split_done_ || split::state(split_who_) != split::Second::kMenu))
      split_theirs_ = false, split_heard_at_ = MenuTime();
    const bool alone = split_halves_ && SplitAlone(), halves = split_halves_ && !alone;
    split::alone(alone);
    split::show(halves ? split::View::kHalves : split_theirs_ ? split::View::kSecond : split::View::kFirst, split_who_);
    if (halves) SplitFreePlace();
  }
  // With all the others' games gone, closed or ended by a fault, the first player has the whole window until one of them comes back.
  // Not without a keyboard player: the whole window would take the key from them that brings them back. And not with a monitor for
  // each: the first player's picture stays on theirs.
  double split_there_at_[bf::reborn::split_screen::kMost + 1] = {};
  bool SplitAlone() {
    namespace split = bf::reborn::split_screen;
    bool alone = split::layout() != split::Layout::kScreens;
    for (int i = 2; i <= split::players(); ++i) {
      if (split::state(i) != split::Second::kNone || split::given(i) == split::kKeyboardAndMouse) split_there_at_[i] = MenuTime();
      alone = alone && MenuTime() - split_there_at_[i] > 2;
    }
    return alone;
  }
  // The second game's menu went out of sight: it waits at its front page, from where it can follow the first player.
  bool split_hidden_ = false;
  void SplitHidden() {
    namespace split = bf::reborn::split_screen;
    const bool now = split::hidden();
    if (now && !std::exchange(split_hidden_, now) && open_ && page_ == Page::kName) page_ = pre_game_ ? Page::kHome : Page::kMain;
    split_hidden_ = now;
  }

  // A line at the edge of this game's picture.
  void SplitSay(const std::string& text) {
    ImGuiIO& io = ImGui::GetIO();
    const Stage st = StageOf(io);
    const kit::Fonts& f = kit::GetFonts();
    if (!f.typed) return;
    const float size = st(15), w = kit::SpacedWidth(f.typed, size, text, st(1.5f));
    const ImVec2 at((io.DisplaySize.x - w) * 0.5f, io.DisplaySize.y - size - st(12));
    ImDrawList* d = ImGui::GetForegroundDrawList();
    d->AddRectFilled(ImVec2(at.x - st(10), at.y - st(6)), ImVec2(at.x + w + st(10), at.y + size + st(6)), IM_COL32(13, 15, 11, 224), st(3));
    kit::Spaced(d, f.typed, size, at, kit::kCream, text, st(1.5f));
  }
  // The first game: another player is asked for, or left. With several of them their lines take turns.
  double split_here_at_[bf::reborn::split_screen::kMost + 1] = {};
  void SplitHint() {
    namespace split = bf::reborn::split_screen;
    if (page_ == Page::kSplitScreen && open_) return;
    const bool halves = split::shown() == split::View::kHalves;
    if (split::asks() >= split::Asks::kSecond) return SplitSay(SplitNo(TR("PLAYER 2: PRESS A BUTTON TO PLAY"), int(split::asks())));
    std::vector<std::string> lines;
    for (int i = 2; i <= split::players(); ++i) {
      const uint32_t theirs = split::given(i);
      const split::Second state = split::state(i);
      if (halves && state == split::Second::kStarts) lines.push_back(SplitNo(TR("PLAYER 2: THE GAME STARTS"), i));
      if (theirs == split::kNothing || state != split::Second::kNone) split_here_at_[i] = MenuTime();
      if (MenuTime() - split_here_at_[i] <= 2) continue;  // (just given: the game starts in a moment)
      if (theirs != split::kKeyboardAndMouse) lines.push_back(SplitNo(TR("PLAYER 2: START COMES BACK"), i));
      else if (halves) lines.push_back(SplitNo(TR("PLAYER 2: ENTER COMES BACK"), i));
    }
    if (!lines.empty()) SplitSay(lines[size_t(MenuTime() / 3) % lines.size()]);
  }
  // The other players' names, out of their settings: looked up again after so many seconds.
  void SplitNames(int players, double every) {
    if (MenuTime() - split_name_at_ <= every) return;
    split_name_at_ = MenuTime();
    for (int i = 2; i <= players; ++i) {
      split_names_[i] = SplitGuest(i) ? SplitGuestName(i) : bf::reborn::split_screen::name_of(i);
      if (split_names_[i].empty()) split_names_[i] = SplitNo(TR("Player 2"), i);
    }
  }
  // Three players in quarters: the last quarter is nobody's. It says so, and who plays where.
  void SplitFreePlace() {
    namespace split = bf::reborn::split_screen;
    float at[4];
    ImGuiIO& io = ImGui::GetIO();
    const kit::Fonts& f = kit::GetFonts();
    if (!f.typed || !split::free_place(at)) return;
    const ImVec2 a(at[0] * io.DisplaySize.x, at[1] * io.DisplaySize.y), b(a.x + at[2] * io.DisplaySize.x, a.y + at[3] * io.DisplaySize.y);
    SplitNames(split::players(), 10);
    ImDrawList* d = ImGui::GetBackgroundDrawList();
    d->PushClipRect(a, b, false);  // it lies outside of this game's own part
    const float u = (b.y - a.y) / 540.0f, mid = (a.x + b.x) * 0.5f;
    d->AddRectFilledMultiColor(a, b, IM_COL32(24, 26, 19, 255), IM_COL32(24, 26, 19, 255), IM_COL32(12, 13, 9, 255), IM_COL32(12, 13, 9, 255));
    const auto centred = [&](float y, float size, ImU32 col, const std::string& text) {
      kit::Spaced(d, f.typed, size * u, ImVec2(mid - kit::SpacedWidth(f.typed, size * u, text, 2 * u) * 0.5f, a.y + y * u), col, text, 2 * u);
    };
    const std::string head = TR("SPLIT SCREEN");
    kit::GameText(d, kit::GameFont::kHeadline, 52 * u, ImVec2(mid - kit::GameTextWidth(kit::GameFont::kHeadline, 52 * u, head) * 0.5f, a.y + 118 * u), kit::kCream, head);
    centred(182, 17, kit::kKhakiDim, TR("THIS PLACE IS FREE FOR A FOURTH PLAYER"));
    float y = 246;
    for (int i = 1; i <= split::players(); ++i, y += 44) {
      const float x0 = mid - 230 * u, x1 = mid + 230 * u, ty = a.y + y * u;
      if (i > 1) d->AddRectFilled(ImVec2(x0, ty - 12 * u), ImVec2(x1, ty - 11 * u), IM_COL32(241, 234, 211, 40));
      kit::Spaced(d, f.typed, 18 * u, ImVec2(x0, ty), kit::kKhaki, SplitNo(TR("PLAYER 2"), i), 2 * u);
      std::string name = i == 1 ? settings_.Get("player_name", "Soldier") : split_names_[i];
      if (i > 1 && split::state(i) == split::Second::kNone) name = split::given(i) == split::kKeyboardAndMouse ? TR("Enter comes back") : TR("Start comes back");
      kit::AddText(d, f.ui_bold, 20 * u, ImVec2(x1 - kit::TextWidth(f.ui_bold, 20 * u, name), ty - 1 * u), kit::kCream, name.c_str());
    }
    d->PopClipRect();
  }
  // The second game: the pictures of the buttons are those of the device it was given, before the first press on it.
  double split_device_at_ = -100;
  int split_keys_ = -1;
  void SplitDevice() {
    if (MenuTime() - split_device_at_ < 1) return;
    split_device_at_ = MenuTime();
    const int keys = bf::reborn::split_screen::keys_mine();
    if (keys != std::exchange(split_keys_, keys)) device_ = keys ? Device::kKeyboard : Device::kPad;
    if (!keys) ClassifyPadPress(false);
  }
  // The second game in its menu, with the first one in a match: whether this player goes there now.
  bool SplitRejoin() {
    own_may_at_ = MenuTime();
    if (page_ == Page::kHome || page_ == Page::kMain) return std::exchange(own_back_, false);  // their page asks (second_player_page.inc)
    SplitSay(device_ == Device::kPad ? TR("START: JOIN PLAYER 1") : TR("P: JOIN PLAYER 1"));
    std::lock_guard<std::mutex> lock(pad_mutex_);
    const bool goes = pad_.start || ImGui::IsKeyPressed(ImGuiKey_P, false);
    pad_.start = false;
    return goes;
  }

  // Both in one team: where the server put the second player into the other one, this game asks for the first one's, once
  // for each join, as the pause's Change Team does. The server decides; it may have no room there. A server says nothing
  // about it to a game, so this one says it.
  uint32_t split_teamed_ = 0;  // the place it was settled for
  double split_team_at_ = -1;  // since when both teams are known
  double split_asked_team_at_ = -1;  // when the server was asked, until its answer is known
  void SplitTeamAnswer() {
    const double since = MenuTime() - split_asked_team_at_;
    if (split_asked_team_at_ < 0 || since < 0.5) return;
    const int wanted = bf::reborn::split_screen::wanted_team();
    if (comms::Team() == wanted && InMatch()) {
      REXLOG_INFO("BF split screen: both are in team {} now{}", wanted, DeployScreenAgain() ? ", the deploy screen is opened anew" : "");
      split_asked_team_at_ = -1;
    }
    if (split_asked_team_at_ < 0 || since < 4) return;
    std::string words;
    int kind = 0;
    double age = 0, seconds = 0;
    const bool said = comms::CurrentBroadcast(&words, &kind, &age, &seconds) && kind == 0 && age < since;  // by the server itself
    if (!InMatch() || !wanted || said || since > 60 ||
        comms::ShowNotice(TR("You are in the other team, because the first player's team is full or the teams would be uneven. To try again, use CHANGE TEAM in the pause menu."), 12, 5))
      split_asked_team_at_ = -1;
    if (split_asked_team_at_ < 0) REXLOG_INFO("BF split screen: the server left this one in team {}, the first player is in {}", comms::Team(), wanted);
  }
  void SplitTeam(uint32_t number) {
    SplitTeamAnswer();
    const int wanted = InMatch() ? bf::reborn::split_screen::wanted_team() : 0, mine = comms::Team();
    if (!wanted || !mine || split_teamed_ == number) {
      split_team_at_ = -1;
      return;
    }
    if (split_team_at_ < 0) split_team_at_ = MenuTime();
    if (MenuTime() - split_team_at_ < 1) return;
    split_teamed_ = number;
    if (mine == wanted) return;
    REXLOG_INFO("BF split screen: the first player is in team {}, this one in {}: the server is asked for the same", wanted, mine);
    ChangeTeamNow();
    split_asked_team_at_ = MenuTime();
    if (!comms::InWorld()) team_suicide_at_ = -1;  // not there yet: nothing to come back from
  }

  // One player's card: where in the window, who, and with what.
  struct SplitCard {
    std::string who, name, line, chip;
    ImU32 chip_col = 0;
    bool waits = false;    // a press is asked for
    bool known = false;    // a device is this player's
    bool chosen = false;   // the rows are for this one
    bool keys = false;     // the keyboard and mouse
    float progress = -1;   // of a game that starts
  };
  // Where a player's part is in a small picture of the window.
  static void SplitPart(ImVec2& a, ImVec2& b, int player, int players, bf::reborn::split_screen::Layout layout) {
    using Layout = bf::reborn::split_screen::Layout;
    const ImVec2 mid((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f);
    if (layout == Layout::kScreens) return;  // all of a monitor
    const auto across = [&](bool last) { (last ? a.x : b.x) = mid.x; };
    const auto down = [&](bool last) { (last ? a.y : b.y) = mid.y; };
    layout = bf::reborn::split_screen::fitting(layout, players);
    if (layout == Layout::kQuarters) return across(player % 2 == 1), down(player >= 2);
    layout == Layout::kLeftRight ? across(player > 0) : down(player > 0);
    if (players == 3 && player) layout == Layout::kLeftRight ? down(player == 2) : across(player == 2);
  }
  // `player` from 0.
  void SplitCardAt(ImDrawList* d, const Stage& st, ImVec2 a, ImVec2 b, const SplitCard& c, int player, int players, bf::reborn::split_screen::Layout layout) {
    const kit::Fonts& f = kit::GetFonts();
    const bool narrow = players > 2;
    kit::PaperArt(d, a, b);
    if (c.waits) {  // it glows slowly: here something is wanted
      const float glow = 0.5f + 0.5f * std::sin(float(MenuTime()) * 4.0f);
      d->AddRect(a, b, IM_COL32(93, 138, 50, int(110 + 145 * glow)), 0, 0, st(3));
    } else if (c.chosen) {
      d->AddRect(a, b, kit::kGreenBright, 0, 0, st(2));
    }
    // The window with this player's part filled.
    const ImVec2 w0(a.x + st(narrow ? 14 : 22), a.y + st(narrow ? 48 : 26)), w1(w0.x + st(narrow ? 64 : 96), w0.y + st(narrow ? 36 : 54));
    for (int i = 0; i < players; ++i) {
      if (layout == bf::reborn::split_screen::Layout::kScreens && i != player) continue;
      ImVec2 h0 = w0, h1 = w1;
      SplitPart(h0, h1, i, players, layout);
      if (i == player) d->AddRectFilled(h0, h1, c.known ? IM_COL32(93, 138, 50, 255) : IM_COL32(34, 36, 27, 60));
      d->AddRect(h0, h1, kit::kInk, 0, 0, st(narrow ? 1.4f : 2));
    }
    d->AddRect(w0, w1, kit::kInk, 0, 0, st(2));
    d->AddRectFilled(ImVec2((w0.x + w1.x) * 0.5f - st(16), w1.y + st(4)), ImVec2((w0.x + w1.x) * 0.5f + st(16), w1.y + st(7)), kit::kInk);
    const float x = w1.x + st(narrow ? 14 : 22), right = b.x - st(narrow ? 12 : 20), room = right - x;
    kit::Spaced(d, f.typed, st(12), ImVec2(narrow ? w0.x : x, a.y + st(18)), kit::kInkSection, c.who, st(2));
    if (!c.chip.empty()) {
      const float w = kit::TextWidth(f.ui_bold, st(13), c.chip), in = st(narrow ? 6 : 10), edge = st(narrow ? 12 : 16);
      const ImVec2 c0(b.x - edge - w - 2 * in, a.y + st(14)), c1(b.x - edge, a.y + st(37));
      d->AddRectFilled(c0, c1, c.chip_col, st(3));
      kit::AddText(d, f.ui_bold, st(13), ImVec2(c0.x + in, c0.y + st(2)), IM_COL32(255, 255, 255, 255), c.chip.c_str());
    }
    const float large = st(narrow ? 21 : 27);
    float size = large;
    while (size > st(12) && kit::GameTextWidth(kit::GameFont::kHeadline, size, c.name) > room) size -= st(1);
    kit::GameText(d, kit::GameFont::kHeadline, size, ImVec2(x, a.y + st(44) + (large - size) * 0.5f), kit::kInk, c.name);
    float tx = x;
    if (c.known && !narrow) {
      const kit::Style style = c.keys ? kit::Style::kKeyboard : PromptStyle() == kit::Style::kKeyboard ? kit::Style::kXboxSeries : PromptStyle();
      if (player == 0 && !c.keys) tx += kit::Glyph(d, style, kit::Button::kA, "Enter", ImVec2(tx, a.y + st(93)), st(18)) + st(8);
    }
    kit::Wrapped(d, f.ui_bold, st(narrow ? 14 : 17), ImVec2(tx, a.y + st(narrow ? 72 : 81)), c.waits ? kit::kInk : kit::kInkFaint, c.line, right - tx);
    if (c.progress >= 0) kit::Track(d, ImVec2(x, b.y - st(20)), ImVec2(right, b.y - st(15)), c.progress);
  }

  void SplitScreenPage(ImDrawList* d, ImGuiIO& io, const Input& in_raw) {
    namespace split = bf::reborn::split_screen;
    NotePage("split screen");
    Input in = in_raw;
    if (split_theirs_) {  // the window is the second player's: this one can only take it back
      if (in.back) split_theirs_ = false, split_heard_at_ = MenuTime();
      return MenuBackdrop(d, io.DisplaySize, StageOf(io));  // the second player's page is laid over it
    }
    if (const uint32_t asks = uint32_t(split::asks()); asks != split_asked_) split_asked_ = asks, split_heard_at_ = MenuTime();
    if (split::asks() == split::Asks::kFirst || MenuTime() - split_heard_at_ < 0.4) {
      const bool back = in.back && device_ == Device::kKeyboard && split::asks() == split::Asks::kFirst;  // a controller's: Pressed
      in = {};
      in.back = back;
    }
    const Stage st = StageOf(io);
    const kit::Fonts& f = kit::GetFonts();
    MenuBackdrop(d, io.DisplaySize, st);
    bool online_ok = false;
    const std::string status = OnlineStatus(online_ok);
    const bool edit = MenuChrome(d, io, st, status, online_ok);
    kit::Spaced(d, f.typed, st(10.5f), st.P(48, 91), kit::kKhakiDim, TR("TWO TO FOUR PLAYERS \xC2\xB7 ONE PC"), st(2));
    kit::GameText(d, kit::GameFont::kHeadline, st(40), st.P(48, 105), kit::kCream, TR("SPLIT SCREEN"));
    if (split_popup_) {
      bool yes = false;
      if (Question(d, io, st, TR("RESTART FOR SPLIT SCREEN"),
                   TR("The game has to restart to split the screen. After that you are back on this page."),
                   TR("Cancel"), TR("Restart"), in, yes)) {
        split_popup_ = false;
        if (yes) SplitRestart();
      }
      return;
    }
    if (split_add_) {
      const split::Room room = split::room();
      std::string text = TR("Each extra player runs the whole game again on this PC. That needs about 3 GB of memory and 1 to 2 GB of video memory each. Slower PCs lose a lot of FPS.");
      text += " " + (room.card ? TRF("Free right now: {} GB of memory and {} GB of video memory.", SplitGB(room.memory), SplitGB(room.card))
                               : TRF("Free right now: {} GB of memory.", SplitGB(room.memory)));
      bool yes = false;
      if (Question(d, io, st, split::players() == 2 ? TR("ADD A THIRD PLAYER") : TR("ADD A FOURTH PLAYER"), text, TR("Cancel"), TR("Add"), in, yes)) {
        if (yes) split_told_ = true, SplitPlayers(split::players() + 1);
        split_add_ = false, split_heard_at_ = MenuTime();
      }
      return;
    }

    const bool on = split::first();
    const int players = on ? split::players() : 2;
    if (split_who_ > players) split_who_ = 2;
    split_told_ = split_told_ || players > 2;
    const split::Asks asks = split::asks();
    const uint32_t own = split::of_first(), theirs = split::given(split_who_);
    const std::string kept = settings_.Get("split_layout", "top");
    split::Layout wanted = split::layout_of(kept);
    if (wanted == split::Layout::kScreens && split::monitors() < 2) wanted = split::Layout::kTopBottom;  // unplugged since
    const split::Layout layout = split::fitting(wanted, players);
    const bool side = layout == split::Layout::kLeftRight, guest = SplitGuest(split_who_);
    const bool together = settings_.Get("split_teams", "together") != "server";
    // Each player's game: whether it stands in its menu.
    uint32_t in_now = 0, all = 0;
    for (int i = 2; i <= players; ++i) {
      const split::Second state = split::state(i);
      all |= 1u << i;
      if (on) split::know(i, SplitPlayer(i));  // for a game that starts by itself, as after a restart
      if (on && split::given(i) != split::kNothing && state != split::Second::kNone && state != split::Second::kStarts) in_now |= 1u << i;
    }
    const bool is_in = in_now & (1u << split_who_), all_in = in_now == all;
    const int asked = int(asks);  // whose press is wanted; the last place may be nobody's yet
    const bool nobody = on && asks >= split::Asks::kSecond && split::given(asked) == split::kNothing && split::state(asked) == split::Second::kNone;
    if (in_now & ~split_was_in_) {  // somebody came: on to the match, unless another row is being used
      split_name_at_ = -100;
      if (split_row_ == kSplitDevice && all_in) split_row_ = kSplitCustom;
    }
    split_was_in_ = in_now;
    Prompts(d, st, st.P(48, 662), {{kit::Button::kA, TR("SELECT")}, {kit::Button::kB, on && asks != split::Asks::kNobody ? TR("CANCEL") : TR("BACK")}},
            in, 15);
    MenuFoot(d, st);

    // ---- the players
    const auto device = [](uint32_t which) {
      const std::string name = split::device_name(which);
      return std::string(which == split::kKeyboardAndMouse ? TR("Keyboard and mouse") : TR(name.c_str()));
    };
    constexpr ImU32 kGo = IM_COL32(93, 138, 50, 255), kWait = IM_COL32(178, 122, 30, 255), kGone = IM_COL32(107, 100, 80, 255);
    SplitCard cards[split::kMost];
    SplitCard& one = cards[0];
    one.who = TR("PLAYER 1"), one.name = settings_.Get("player_name", "Soldier");
    if (asks == split::Asks::kFirst) {
      one.waits = true, one.chip = TR("WAITING"), one.chip_col = kWait;
      one.line = TR("Press a button on your controller, or Enter on the keyboard.");
    } else {
      one.known = true, one.keys = on && own != split::kNothing ? own == split::kKeyboardAndMouse : device_ == Device::kKeyboard;
      one.line = on && own != split::kNothing ? device(own) : one.keys ? TR("Keyboard and mouse") : TR("Controller");
      if (on) one.chip = TR("READY"), one.chip_col = kGo;
    }
    SplitNames(players, 1);
    for (int i = 2; i <= players; ++i) {
      SplitCard& card = cards[i - 1];
      const uint32_t with = split::given(i);
      const split::Second state = split::state(i);
      card.who = SplitNo(TR("PLAYER 2"), i), card.name = split_names_[i];
      card.known = with != split::kNothing, card.keys = with == split::kKeyboardAndMouse;
      card.chosen = players > 2 && i == split_who_ && split_row_ >= kSplitWho && split_row_ <= kSplitTheirs;
      if (!on) {
        card.line = TR("Joins with a second controller, or with the keyboard and mouse.");
      } else if (asked == i) {
        bool keys_free = own != split::kKeyboardAndMouse;
        for (int o = 2; o <= players; ++o) keys_free = keys_free && (o == i || split::given(o) != split::kKeyboardAndMouse);
        card.waits = true, card.known = false, card.chip = TR("WAITING"), card.chip_col = kWait;
        if (nobody) card.name = TR("PRESS A BUTTON TO JOIN");
        card.line = i == 2 ? (keys_free ? TR("Press a button on the second controller, or Enter on the keyboard.") : TR("Press a button on the second player's controller."))
                           : (keys_free ? TR("On another controller, or Enter on the keyboard.") : TR("On another controller."));
      } else if (with != split::kNothing) {
        card.line = device(with);
        if (state == split::Second::kStarts) {
          card.chip = TR("STARTING"), card.chip_col = kWait;
          card.progress = 1.0f - std::exp(-float(split::age(i)) / 5.0f);
        } else if (state == split::Second::kNone) {
          card.chip = TR("LEFT"), card.chip_col = kGone;
          card.line = card.keys ? SplitNo(TR("Choose PLAYER 2'S CONTROLLER to come back."), i) : TR("Press Start to come back.");
        } else {
          card.chip = TR("READY"), card.chip_col = kGo;
        }
      } else if (players > 2) {
        card.line = SplitNo(TR("Choose PLAYER 2'S CONTROLLER to come back."), i);
      }
    }
    {
      const float gap = 16, wide = (1184 - gap * float(players - 1)) / float(players);
      for (int i = 0; i < players; ++i) {
        const float x = 48 + (wide + gap) * float(i);
        const ImVec2 a = st.P(x, 160), b = st.P(x + wide, 296);
        SplitCardAt(d, st, a, b, cards[i], i, players, layout);
        if (players > 2 && i && ImGui::IsMouseHoveringRect(a, b) && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) split_who_ = i + 1, split_row_ = kSplitWho;
      }
    }

    // ---- what can be done
    struct Row {
      SplitRow id;
      std::string name, value;
      bool group;  // the first of its group
    };
    std::vector<Row> rows;
    if (!on) rows.push_back({kSplitStart, TR("START SPLIT SCREEN"), "", false});
    if (on) {
      const size_t servers = list_.reachable() ? list_.servers().size() : 0;
      rows.push_back({kSplitOffline, TR("OFFLINE WITH BOTS"), TR("One press, no internet"), false});
      rows.push_back({kSplitCustom, TR("CUSTOM MATCH"), TR("Bots, your rules"), false});
      rows.push_back({kSplitBrowser, TR("SERVER BROWSER"), !servers ? "" : servers == 1 ? TRF("{} server", servers) : TRF("{} servers", servers), false});
      rows.push_back({kSplitQuick, TR("QUICK PLAY"), "", false});
    }
    const char* const shape = layout == split::Layout::kScreens ? TR("A screen for each player")
                              : players == 2 ? (side ? TR("Side by side") : TR("Top and bottom"))
                              : layout == split::Layout::kQuarters ? TR("Quarters")
                              : side                                ? TR("One large at the left")
                                                                    : TR("One large above");
    rows.push_back({kSplitLayout, TR("LAYOUT"), shape, true});
    if (players == 2) rows.push_back({kSplitSecond, TR("SECOND PLAYER"), guest ? TR("Guest") : TR("Own career"), false});
    rows.push_back({kSplitTeams, TR("TEAMS"), together ? TR("Together") : TR("Chosen by the server"), false});
    if (on) {
      if (players > 2) {
        rows.push_back({kSplitWho, TR("PLAYER"), SplitNo(TR("PLAYER 2"), split_who_), true});
        rows.push_back({kSplitSecond, TR("PLAYS AS"), guest ? TR("Guest") : TR("Own career"), false});
      }
      rows.push_back({kSplitDevice, SplitNo(TR("PLAYER 2'S CONTROLLER"), split_who_), theirs == split::kNothing ? "" : TR("Change"), players == 2});
      if (is_in) rows.push_back({kSplitTheirs, SplitNo(TR("PLAYER 2'S SETTINGS"), split_who_), "", false});
      if (players < split::kMost) rows.push_back({kSplitAdd, players == 2 ? TR("ADD A THIRD PLAYER") : TR("ADD A FOURTH PLAYER"), "", true});
      if (players > 2) rows.push_back({kSplitLess, players == 3 ? TR("TWO PLAYERS AGAIN") : TR("THREE PLAYERS AGAIN"), "", players == split::kMost});
      rows.push_back({kSplitOff, TR("TURN OFF SPLIT SCREEN"), "", false});
    }
    const int count = int(rows.size());
    int at = 0;
    for (int i = 0; i < count; ++i)
      if (rows[size_t(i)].id == split_row_) at = i;
    if (in.up) at = (at + count - 1) % count;
    if (in.down) at = (at + 1) % count;
    const float gap = st(8);
    float tall = 0;
    for (const Row& r : rows) tall += r.group ? gap : 0;
    const float h = on ? std::min(st(30), (st(338) - tall) / float(count)) : st(38);  // the prompts are below
    tall += h * float(count);
    const ImVec2 ra = st.P(48, 312), rb(st.P(520, 0).x, ra.y + tall + st(8));
    kit::Rail(d, ra, rb, st.u, IM_COL32(13, 15, 11, 204));
    int clicked = -1;
    float y = ra.y + st(4);
    for (int i = 0; i < count; ++i) {
      const Row& r = rows[size_t(i)];
      if (r.group) {
        d->AddRectFilled(ImVec2(ra.x + st(16), y + gap * 0.5f), ImVec2(rb.x - st(16), y + gap * 0.5f + std::max(1.0f, st(0.7f))), kit::glass::kRule);
        y += gap;
      }
      const ImVec2 a(ra.x + st(4), y), b(rb.x - st(4), y + h);
      y += h;
      const bool hover = ImGui::IsMouseHoveringRect(a, b);
      if (hover && io.MouseDelta.x + io.MouseDelta.y != 0) at = i;
      if (hover && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) clicked = i;
      if (i == at) kit::SelectedRow(d, a, b, st.u);
      else if (hover) d->AddRectFilled(a, b, IM_COL32(245, 241, 230, 20), st(3));
      const float vw = r.value.empty() ? 0 : kit::TextWidth(f.ui, st(16), r.value) + st(14);
      float size = std::min(st(17), h * 0.6f);
      while (size > st(11) && kit::GameTextWidth(kit::GameFont::kHeadlineMedium, size, r.name) > b.x - a.x - st(34) - vw) size -= st(0.5f);
      kit::GameText(d, kit::GameFont::kHeadlineMedium, size, ImVec2(a.x + st(18), a.y + (h - size) * 0.5f),
                    r.id == kSplitOff && i != at ? kit::glass::kRed : kit::glass::kInk, r.name);
      if (vw > 0)
        kit::AddText(d, f.ui, st(16), ImVec2(b.x - vw, a.y + h * 0.5f - st(11.5f)), i == at ? kit::glass::kInk : kit::glass::kInk2, r.value.c_str());
    }
    split_row_ = rows[size_t(at)].id;

    // ---- what the chosen row does
    {
      const ImVec2 a = st.P(536, 312), b = st.P(1232, 520);
      kit::PaperArt(d, a, b);
      const char* about = "";
      switch (split_row_) {
        case kSplitStart:
          about = N_("Play with two to four players on this PC. Each extra player needs about 3 GB of memory and 1 to 2 GB of video memory. When player 1 joins a match, everyone else joins too.");
          break;
        case kSplitOffline: about = N_("Matches against bots. Player 1 chooses, and everyone else joins automatically."); break;
        case kSplitCustom:
          about = players == 2 ? N_("Your own match, with bots if you like. Player 1 sets it up, and player 2 joins automatically.")
                               : N_("Your own match, with bots if you like. Player 1 sets it up, and everyone else joins automatically.");
          break;
        case kSplitBrowser:
          about = players == 2 ? N_("Pick a server with two free places. Player 2 joins automatically.")
                               : N_("Pick a server with enough free places. Everyone else joins automatically.");
          break;
        case kSplitQuick:
          about = players == 2 ? N_("Joins the busiest server with enough free places. Player 2 joins automatically.")
                               : N_("Joins the busiest server with enough free places. Everyone else joins automatically.");
          break;
        case kSplitLayout:
          about = layout == split::Layout::kScreens ? N_("Each player gets their own monitor. If there are not enough monitors, players share the last one.")
                  : players == 2 ? N_("How the screen is split. Player 1 gets the top or the left half.")
                  : players == 3 ? N_("How the screen is split. Player 1 gets a large part, or everyone gets a quarter.")
                                 : N_("Each player gets a quarter of the screen.");
          break;
        case kSplitWho: about = N_("Choose which player the settings below are for."); break;
        case kSplitSecond:
          about = N_("Own career saves the second player's name, settings and progress on this PC. A guest starts fresh every time, and nothing is saved.");
          break;
        case kSplitTeams:
          about = N_("Together puts everyone in player 1's team, if there is room. Chosen by the server leaves it to the server.");
          break;
        case kSplitDevice: about = N_("Press a button on the controller that player 2 wants to use."); break;
        case kSplitAdd: about = N_("Adds one more player. You see what your PC needs before it starts."); break;
        case kSplitLess: about = N_("Closes the last player's game. Everyone else gets more of the screen."); break;
        case kSplitTheirs: about = N_("Opens player 2's own settings: name, controls, sound and view. Player 2 changes them with their own controller."); break;
        case kSplitOff:
          about = players == 2 ? N_("Closes player 2's game and goes back to one player.")
                               : N_("Closes the other players' games and goes back to one player.");
          break;
      }
      kit::GameText(d, kit::GameFont::kHeadline, st(26), ImVec2(a.x + st(24), a.y + st(20)), kit::kInk, rows[size_t(at)].name);
      kit::Wrapped(d, f.ui, st(19), ImVec2(a.x + st(24), a.y + st(60)), kit::kInk,
                   split_row_ == kSplitDevice || split_row_ == kSplitTheirs ? SplitNo(TR(about), split_who_) : std::string(TR(about)), b.x - a.x - st(48));
      std::string note;
      ImU32 note_col = kit::kRed;
      int hurt = 0;
      for (int i = players; on && i >= 2; --i)
        if (!split::trouble(i).empty()) hurt = i;
      if (hurt) {
        note = SplitNo(TR("Player 2's game closed ({}). Choose PLAYER 2'S CONTROLLER to start it again."), hurt);
        if (const size_t at_why = note.find("{}"); at_why != std::string::npos) note.replace(at_why, 2, split::trouble(hurt));
      } else if (MenuTime() - menu_error_at_ < 8 && !menu_error_.empty()) note = menu_error_;
      else if (on && !all_in && (split_row_ == kSplitOffline || split_row_ == kSplitCustom || split_row_ == kSplitBrowser || split_row_ == kSplitQuick))
        note = players == 2 ? TR("Player 2 is not ready yet. You can already start, and they join when they are ready.")
                            : TR("Not everyone is ready yet. You can already start, and they join when they are ready."), note_col = kit::kInkFaint;
      if (!note.empty()) kit::Wrapped(d, f.ui_bold, st(16), ImVec2(a.x + st(24), b.y - st(54)), note_col, note, b.x - a.x - st(48));
    }

    // ---- the presses
    if (in.accept) clicked = at;
    const bool turn = in.left || in.right;  // changes a value, and never starts or ends anything
    if (clicked >= 0 || (turn && split_row_ >= kSplitLayout && split_row_ <= kSplitSecond)) {
      split_row_ = rows[size_t(clicked >= 0 ? clicked : at)].id;
      switch (split_row_) {
        case kSplitStart: return SplitSwitch(true);
        case kSplitOff: return SplitSwitch(false);
        case kSplitOffline: split_from_page_ = true; return OpenOffline();
        case kSplitCustom: split_from_page_ = true; return OpenCustomMatch();
        case kSplitBrowser: split_from_page_ = true; return OpenModes(false);
        case kSplitQuick: return OpenModes(true);  // (no page between: with no room its word stands here)
        case kSplitLayout: {
          std::vector<std::string> shapes = {"top", "side"};
          if (players == 3) shapes.push_back("quarters");
          if (players == split::kMost) shapes = {"quarters"};
          if (split::monitors() > 1) shapes.push_back("screens");
          if (shapes.size() < 2) return;
          size_t is = 0;
          for (size_t i = 0; i < shapes.size(); ++i)
            if (split::layout_of(shapes[i]) == layout) is = i;
          const std::string to = shapes[(is + (in.left ? shapes.size() - 1 : 1)) % shapes.size()];
          settings_.values["split_layout"] = to, settings_.Save();
          if (on) split::set_layout(split::layout_of(to));
          return;
        }
        case kSplitWho: split_who_ = 2 + (split_who_ - 2 + (in.left ? players - 2 : 1)) % (players - 1); return;
        case kSplitSecond:
          settings_.values[SplitWhoSetting(split_who_)] = guest ? "career" : "guest", settings_.Save();
          split_name_at_ = -100;
          if (on) split::is_now(split_who_, SplitPlayer(split_who_));
          return;
        case kSplitTeams: settings_.values["split_teams"] = together ? "server" : "together", settings_.Save(); return;
        case kSplitDevice: return split::ask(split::Asks(split_who_), SplitPlayer(split_who_), device_ == Device::kPad);
        case kSplitTheirs: split_theirs_ = true, split_done_ = split::done(split_who_); return;
        case kSplitAdd: return SplitAsk();
        case kSplitLess: return SplitPlayers(players - 1);
      }
    }
    if (edit || in.view) return BeginAccount(false);
    if (!in.back) return;
    if (on && asks != split::Asks::kNobody) {  // nobody else is wanted; without a second player it is off again
      if (nobody && pre_game_ && asked == players) return players == 2 ? SplitSwitch(false) : SplitPlayers(players - 1);
      if (asks == split::Asks::kFirst && pre_game_ && split::given(2) == split::kNothing) return SplitSwitch(false);
      return split::ask(split::Asks::kNobody);
    }
    split_from_page_ = false;
    BackToMenu(kRowSplit, MainRowOf("CUSTOM MATCH"));
  }

#include <bf/reborn/menu/second_player_page.inc>
