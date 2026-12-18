// The server type page (hotfix 0.4.8.1; TekRantGaming, 27 Nov 2026, his pick of three mockups: version 1 "Dossier
// cards", runs/ui-designs/mode-select), included inside GameMenu (game_menu.cpp). Server Browser and Quick Play open it
// first (since 1 Dec 2026 two cards, CLASSIC and REBORN OPERATIONS; until then four: ALL, CLASSIC, NIGHT OPS and
// DAYBREAK), each with a picture from the 0.4.8 trailer's
// own footage (bf/data/modes, his recordings), a short line and the players on servers of that kind. ALL is the
// browser as before; the other three the browser with only that kind of server (browser_event_), or Quick Play into
// the busiest server of that kind with room. Back from the browser comes back here. A controller, the keyboard and
// the mouse all work: left and right (or LB and RB) choose, A or Enter or a click opens, B or Esc goes back.
// Since 15 Dec 2026 a third card, the CHRISTMAS EVENT (TekRantGaming: "can we add a third option? ... specifically for the
// Christmas event. That way we're taking the Christmas event outside of Reborn operations and hosting it within its own
// category here ... I want our Christmas event to live solely in there. And any community servers that are running the
// event to also show there"): the servers whose host says it runs the event (ServerInfo::christmas), which the other
// two cards leave out. It shows through the Christmas update (launcher_kit.h kChristmasMenus) and whenever a server
// runs the event; with no event server it says NOT RUNNING RIGHT NOW. Last, so the other two keep their places.

  // The kinds, in the cards' order; `event` is the browser's type filter (browser_event_) for each.
  // Since 1 Dec 2026 two (TekRantGaming: "I want it just to say classic and reborn operations. Classic, the description
  // should be the original game as it was in 2009. Then reborn operations ... the reborn experience featuring advanced
  // new graphics, weather systems, time of day changes, and much more"): Night Ops and Daybreak are rounds of Reborn
  // Operations now, its card's picture half the night's (the lighthouse, his pick) and half the sunrise's.
  struct ModeCard {
    const char* title;  // in the game's headline lettering
    const char* tag;    // the typed line under the picture
    const char* text;   // the short description, wrapped to the card (three lines in English)
    const char* picture;   // bf/data/modes/<picture>.jpg
    const char* picture2;  // a second picture for the card's right half ("": none)
    int event;
  };
  static constexpr ModeCard kModeCards[] = {
      // (TekRantGaming's wording, 1 Dec 2026.)
      // (Classic's two sentences on their own lines, as they were: the line break is in its text.)
      {N_("CLASSIC"), N_("THE ORIGINAL \xC2\xB7 2009"),
       N_("The original game, as it was in 2009.\nJoin the battlefield just as you remember it."), "classic", "",
       kEventClassic},
      {N_("REBORN OPERATIONS"), N_("NIGHT OPS \xC2\xB7 DAYBREAK"),
       N_("The Reborn experience: advanced new graphics, weather systems and storms, time of day changes and much "
          "more, in Night Ops and Daybreak rounds."),
       "reborn_night", "daybreak", kEventReborn},
      // (15 Dec 2026; its picture TekRantGaming's, christmas_event.jpg: "use this image as the christmas event image on
      // the listing". Without the file, our own drawing, kit::ChristmasCardArt.)
      {N_("CHRISTMAS EVENT"), N_("LIMITED TIME \xC2\xB7 FOUR CHRISTMAS MODES"),
       // (Its words TekRantGaming's, 15 Dec 2026.)
       N_("Experience the 1943 Reborn Christmas Event until December 31st. Unique game modes and experiences inside."),
       "christmas_event", "", kEventChristmas},
  };
  // The cards shown now: the first two always, the Christmas Event's while ChristmasCardShown().
  int ModeCount() { return ChristmasCardShown() ? int(std::size(kModeCards)) : int(std::size(kModeCards)) - 1; }
  // Through the Christmas update (kit::Christmas(), launcher_kit.h kChristmasMenus; false again after the event), or
  // while a listed server runs the event (a community one, once they may).
  bool ChristmasCardShown() {
    if (kit::Christmas()) return true;
    for (const ServerInfo& sv : list_.servers())
      if (sv.christmas) return true;
    return false;
  }
  int modes_row_ = 0;           // the chosen card (kept: the page opens on the kind chosen last)
  bool modes_quick_ = false;    // opened by Quick Play (a card joins) or by Server Browser (a card opens the list)
  bool browser_from_modes_ = false;  // the browser was opened from this page: Back comes back here
  std::string modes_error_;     // Quick Play's word (no server of that kind with room...): under the cards for a while
  double modes_error_at_ = -100;  // when it was shown (ImGui's clock)
  double modes_error_seen_ = 0;   // the menu_error_at_ last taken from Quick Play (it sets menu_error_ for Home)

  // Opens the page: from Home's or the main menu's Quick Play (Server Browser goes straight to the list, below). Builds
  // without Night Ops have only one kind of server: straight on, as before.
  void OpenModes(bool quick) {
    if (!kNightOps) return quick ? QuickPlay() : OpenBrowser();
    // "Two ways to play" first, once, for a player whose first start came before it (game_menu_briefing.inc).
    if (!BriefingHeard() && BriefingOnEntry()) return OpenBriefing(false, quick);
    // Server Browser: straight to the one list, its kinds a filter at its left (TekRantGaming, 18 Dec 2026: "we no
    // longer need this pop-up selection screen to come up when clicking into the server browser, as we have unified the
    // server browser ... Although I do find it still has use potentially for the quick play"). The kind chosen last
    // in the list stays chosen; Back goes to the menu.
    if (!quick) return OpenBrowser();
    page_ = Page::kModes, modes_quick_ = quick, modes_error_.clear(), modes_error_seen_ = menu_error_at_;
    modes_row_ = std::clamp(modes_row_, 0, ModeCount() - 1);
    if (!list_.asked() || list_.servers().empty()) list_.RefreshNow();  // the counts on the cards
    REXLOG_INFO("BF menu: server type page ({})", quick ? "Quick Play" : "Server Browser");
  }

  // Back to the menu row that opened the page.
  void BackFromModes() {
    BackToMenu(modes_quick_ ? kRowQuick : kRowBrowser, MainRowOf(modes_quick_ ? "QUICK MATCH" : "SERVER BROWSER"));
  }

  void ChooseMode(int i) {
    const ModeCard& m = kModeCards[i];
    modes_row_ = i;
    REXLOG_INFO("BF menu: server type {} ({})", m.title, modes_quick_ ? "Quick Play" : "Server Browser");
    if (modes_quick_) {
      quick_event_ = m.event;
      return QuickPlay();
    }
    browser_event_ = m.event;
    OpenBrowser();
    browser_from_modes_ = true;
    // On the tab that has that kind: Reborn's or Community's, whichever lists it when the open one has none.
    if (browser_tab_ == kTabOfficial || browser_tab_ == kTabCommunity) {
      int official = 0, community = 0;
      for (const ServerInfo& sv : list_.servers())
        if (EventPasses(m.event, sv)) ++(sv.official ? official : community);
      if (browser_tab_ == kTabOfficial && !official && community) browser_tab_ = kTabCommunity;
      if (browser_tab_ == kTabCommunity && !community && official) browser_tab_ = kTabOfficial;
    }
  }

  void ModesPage(ImDrawList* d, ImGuiIO& io, Input in) {
    NotePage(modes_quick_ ? "server type (quick play)" : "server type (server browser)");
    list_.Want();
    const Stage st = StageOf(io);
    const kit::Fonts& f = kit::GetFonts();
    MenuBackdrop(d, io.DisplaySize, st);
    bool online_ok = false;
    const std::string status = OnlineStatus(online_ok);
    const bool edit = MenuChrome(d, io, st, status, online_ok);
    const int n = ModeCount();
    // ---- the players and servers of each kind, from the live list
    int players[std::size(kModeCards)] = {}, servers[std::size(kModeCards)] = {};
    for (const ServerInfo& sv : list_.servers())
      for (int i = 0; i < n; ++i)
        if (EventPasses(kModeCards[i].event, sv)) players[i] += std::max(0, sv.players), ++servers[i];
    // ---- the title block
    {
      const std::string eyebrow =
          !online_ok ? TR("PACIFIC THEATRE \xC2\xB7 THE SERVER LIST IS NOT REACHABLE RIGHT NOW")
          : modes_quick_ ? TR("PACIFIC THEATRE \xC2\xB7 CHOOSE A KIND OF SERVER \xC2\xB7 QUICK PLAY JOINS THE BUSIEST WITH ROOM")
                         : TR("PACIFIC THEATRE \xC2\xB7 CHOOSE A KIND OF SERVER");
      kit::Spaced(d, f.typed, st(10.5f), st.P(48, 91), kit::kKhakiDim, eyebrow, st(2));
      kit::GameText(d, kit::GameFont::kHeadline, st(40), st.P(48, 105), kit::kCream, modes_quick_ ? TR("QUICK PLAY") : TR("SERVER BROWSER"));
    }
    // ---- the prompts (drawn first: a click on one is that button's press for the rest of the frame)
    Prompts(d, st, st.P(48, 662), {{kit::Button::kA, modes_quick_ ? TR("PLAY") : TR("OPEN")}, {kit::Button::kDpad, TR("CHOOSE"), "Left"},
                                   {kit::Button::kB, TR("BACK")}},
            in, 15);
    MenuFoot(d, st);
    // ---- the cards (the mockup's 1920 x 1080 pixels over 1.5): 282 wide, 18 apart, the chosen one lifted 8
    if (in.left || in.prev_tab) modes_row_ = (modes_row_ + n - 1) % n;
    if (in.right || in.next_tab) modes_row_ = (modes_row_ + 1) % n;
    modes_row_ = std::clamp(modes_row_, 0, n - 1);
    int clicked = -1;
    // Two cards, 450 wide and 36 apart, in the middle of the page's 1184 (four were 282 wide across it); three (the
    // Christmas Event's) 372 wide and 34 apart across it, their pictures 20 shorter for the narrower lines.
    const bool three = n == 3;
    const float gap = st(three ? 34 : 36), cw = st(three ? 372 : 450);
    const float left = st.P(48, 0).x + (st(1184) - cw * float(n) - gap * float(n - 1)) * 0.5f;
    for (int i = 0; i < n; ++i) {
      const ModeCard& m = kModeCards[i];
      const bool sel = modes_row_ == i;
      const float x0 = left + float(i) * (cw + gap);
      const ImVec2 a(x0, st.P(0, sel ? 197 : 208).y), b(x0 + cw, st.P(0, sel ? 629 : 621).y);
      const bool hover = ImGui::IsMouseHoveringRect(a, b);
      if (hover && (io.MouseDelta.x != 0 || io.MouseDelta.y != 0)) modes_row_ = i;
      if (hover && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) clicked = i;
      // The card: a shadow, the paper, the chosen one's green frame.
      d->AddRectFilled(ImVec2(a.x + st(2), a.y + st(6)), ImVec2(b.x + st(2), b.y + st(9)), IM_COL32(0, 0, 0, sel ? 110 : 80), st(2));
      if (sel) d->AddRectFilled(ImVec2(a.x - st(4), a.y - st(4)), ImVec2(b.x + st(4), b.y + st(4)), kit::kGreen);
      kit::PaperArt(d, a, b);
      d->AddRect(a, b, kit::kBorder, 0, 0, 1.0f);
      // The picture (the title under it on the paper since 1 Dec 2026, TekRantGaming: "move the classic and reborn
      // operations text out of the image ... just below it"; the picture 44 shorter for it).
      const ImVec2 p0(a.x + st(8), a.y + st(8)), p1(b.x - st(8), p0.y + st((sel ? 233 : 225) - (three ? 20 : 0)));
      const ImU32 tint = sel ? IM_COL32(255, 255, 255, 255) : IM_COL32(228, 228, 228, 255);
      const auto picture = [&](const char* name, ImVec2 q0, ImVec2 q1) {
        if (!kit::DrawImageFile(d, ExecutableDir() / "data" / "modes" / (std::string(name) + ".jpg"), q0, q1, false, false, 800, tint))
          d->AddRectFilled(q0, q1, IM_COL32(40, 46, 42, 255));  // (a missing file: a dark plate, the title still on it)
      };
      if (m.event == kEventChristmas) {  // the Christmas Event: its picture, or our own drawing without the file
        if (!kit::DrawImageFile(d, ExecutableDir() / "data" / "modes" / (std::string(m.picture) + ".jpg"), p0, p1, false, false, 800, tint))
          kit::ChristmasCardArt(d, p0, p1, st(1), sel);
      } else if (*m.picture2) {  // Reborn Operations: the night on the left, the sunrise on the right, a cream seam between
        const float mid = std::round((p0.x + p1.x) * 0.5f);
        picture(m.picture, p0, ImVec2(mid, p1.y));
        picture(m.picture2, ImVec2(mid, p0.y), p1);
        d->AddRectFilled(ImVec2(mid - st(1.5f), p0.y), ImVec2(mid + st(1.5f), p1.y), kit::kCream);
      } else {
        picture(m.picture, p0, p1);
      }
      d->AddRect(p0, p1, IM_COL32(0, 0, 0, 90), 0, 0, 1.0f);
      // The title in the game's headline lettering on the paper, then the typed tag and the lines.
      const float tcap = st(28);  // (GameText sizes by the capitals)
      {  // narrower on a narrow card when the title is wider (REBORN OPERATIONS across three, a longer translation)
        float cap = tcap;
        if (const float w = kit::GameTextWidth(kit::GameFont::kHeadline, cap, TR(m.title)), room = b.x - a.x - st(28); w > room && w > 0)
          cap *= room / w;
        kit::GameText(d, kit::GameFont::kHeadline, cap, ImVec2(a.x + st(15), p1.y + st(12) + (tcap - cap)), kit::kInk, TR(m.title));
      }
      const float ty = p1.y + st(12) + tcap;
      kit::Spaced(d, f.typed, st(8.5f), ImVec2(a.x + st(16), ty + st(10)), kit::kInkSection, TR(m.tag), st(2.3f));
      const float lcap = st(12.5f);
      {  // the description in the player's language, wrapped to the card in the game's lettering, 17 apart as the three
         // lines were: at the spaces and its own line breaks, and between the characters of a word wider than the card
         // (Japanese has no spaces)
        const std::string text = TR(m.text);
        const float wrap_w = b.x - a.x - st(30);
        auto fits = [&](const std::string& t) { return kit::GameTextWidth(kit::GameFont::kText, lcap, t) <= wrap_w; };
        std::vector<std::string> lines(1);
        for (size_t at = 0; at <= text.size();) {
          const size_t end = std::min(text.find_first_of(" \n", at), text.size());
          std::string word = text.substr(at, end - at);
          while (!word.empty()) {
            const std::string tried = lines.back().empty() ? word : lines.back() + " " + word;
            if (fits(tried)) {
              lines.back() = tried;
              break;
            }
            if (!lines.back().empty()) {
              lines.emplace_back();
              continue;
            }
            size_t cut = 0;  // as many of the word's characters (whole UTF-8) as fit, at least one
            for (size_t i = 1; i <= word.size(); ++i)
              if (i == word.size() || (static_cast<unsigned char>(word[i]) & 0xC0) != 0x80) {
                if (cut && !fits(word.substr(0, i))) break;
                cut = i;
              }
            lines.back() = word.substr(0, cut);
            word.erase(0, cut);
            if (!word.empty()) lines.emplace_back();
          }
          if (end < text.size() && text[end] == '\n') lines.emplace_back();
          at = end + 1;
        }
        for (size_t l = 0; l < lines.size(); ++l)
          kit::GameText(d, kit::GameFont::kText, lcap, ImVec2(a.x + st(15), ty + st(27) + st(17) * float(l)), kit::kInk,
                        lines[l]);
      }
      // The foot: the players on that kind of server; on the chosen card the green bar with A OPEN (or PLAY).
      const ImVec2 f0(a.x, b.y - st(47)), f1 = b;
      if (sel) {
        d->AddRectFilled(f0, f1, kit::kGreen);
        d->AddRectFilled(ImVec2(f0.x, f1.y - st(3.3f)), f1, kit::kGreenShadow);
      } else {
        d->AddLine(ImVec2(f0.x, f0.y), ImVec2(f1.x, f0.y), kit::kRule, 1.0f);
      }
      const float fy = (f0.y + f1.y - (sel ? st(3.3f) : 0)) * 0.5f;
      const ImU32 ink = sel ? kit::kCream : kit::kInk, faint = sel ? kit::kCream : kit::kInkFaint;
      float fx = f0.x + st(15);
      d->AddCircleFilled(ImVec2(fx + st(3.3f), fy), st(5.3f), sel ? IM_COL32(241, 234, 211, 64) : IM_COL32(93, 138, 50, 64), 16);
      d->AddCircleFilled(ImVec2(fx + st(3.3f), fy), st(3.3f), sel ? kit::kCream : kit::kGreen, 16);
      fx += st(16);
      // The Christmas Event with no server running it (the list answered): said in place of the counts.
      if (m.event == kEventChristmas && !servers[i] && (online_ok || list_.asked())) {
        // (smaller when a translation would run under the chosen card's PLAY or OPEN)
        const char* go = modes_quick_ ? TR("PLAY") : TR("OPEN");
        const float room = f1.x - st(15) - fx - (sel ? kit::SpacedWidth(f.typed, st(9.33f), go, st(1.7f)) + st(40) : 0);
        float sz = st(9.33f), track = st(2);
        if (const float w = kit::SpacedWidth(f.typed, sz, TR("NOT RUNNING RIGHT NOW"), track); w > room && w > 0)
          sz *= room / w, track *= room / w;
        kit::Spaced(d, f.typed, sz, ImVec2(fx, fy - sz * 0.55f), faint, TR("NOT RUNNING RIGHT NOW"), track);
      } else {
        const std::string count = online_ok || list_.asked() ? std::to_string(players[i]) : "-";
        const float csz = st(26);
        kit::AddText(d, f.ui_bold, csz, ImVec2(fx, fy - csz * 0.72f), ink, count.c_str());
        fx += kit::TextWidth(f.ui_bold, csz, count) + st(8);
        kit::Spaced(d, f.typed, st(8.33f), ImVec2(fx, fy - st(9.5f)), faint, players[i] == 1 ? TR("PLAYER") : TR("PLAYERS"), st(2));
        kit::Spaced(d, f.typed, st(8.33f), ImVec2(fx, fy + st(1)), faint,
                    servers[i] == 1 ? TRF("{} SERVER", servers[i]) : TRF("{} SERVERS", servers[i]), st(2));
      }
      if (sel) {
        const char* go = modes_quick_ ? TR("PLAY") : TR("OPEN");
        const float gw = kit::SpacedWidth(f.typed, st(9.33f), go, st(1.7f));
        const float gx = f1.x - st(15) - gw;
        kit::Spaced(d, f.typed, st(9.33f), ImVec2(gx, fy - st(6)), kit::kCream, go, st(1.7f));
        const float glw = kit::Glyph(d, PromptStyle(), kit::Button::kA, KeyFor(kit::Button::kA), ImVec2(0, fy), st(18), false);
        kit::Glyph(d, PromptStyle(), kit::Button::kA, KeyFor(kit::Button::kA), ImVec2(gx - st(7) - glw, fy), st(18));
      }
    }
    // Quick Play's word when no server of that kind has room (or the list does not answer): what it told Home.
    if (menu_error_at_ != modes_error_seen_) {
      modes_error_seen_ = menu_error_at_;
      if (!menu_error_.empty()) modes_error_ = menu_error_, modes_error_at_ = ImGui::GetTime();
    }
    if (!modes_error_.empty() && ImGui::GetTime() - modes_error_at_ < 8.0) {
      const float tw = kit::TextWidth(f.ui_bold, st(13.5f), modes_error_);
      const ImVec2 e0(st.P(640, 0).x - tw * 0.5f - st(14), st.P(0, 636).y), e1(st.P(640, 0).x + tw * 0.5f + st(14), st.P(0, 656).y);
      d->AddRectFilled(e0, e1, kit::kStrip);
      d->AddRectFilled(e0, ImVec2(e0.x + st(4), e1.y), kit::kStamp);
      kit::AddText(d, f.ui_bold, st(13.5f), ImVec2(e0.x + st(14), e0.y + (st(20) - st(13.5f) * 1.45f) * 0.5f), kit::kStripText, modes_error_.c_str());
    }
    if (edit || in.view) return BeginAccount(false);
    if (in.back) return BackFromModes();
    if (in.accept) clicked = modes_row_;
    if (clicked >= 0) ChooseMode(clicked);
  }
