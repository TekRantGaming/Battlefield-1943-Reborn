// Leaderboards and Achievements (TekRantGaming, 16 Nov 2026: "update stats and rewards ui, update leaderboard ui and expand upon
// what stats we collect like kills and K/D ... achievements ... in a list just like kong"). His picks of the six mockups
// (runs/ui-designs/build_progress.py, out/*.png):
//   L1 "Roll of Honour": the server browser's table, a folder tab per stat, every column, your own row pinned under
//      it, the chosen soldier's card at the right. Since 0.4.8.13 one board for Classic and one for Reborn.
//   M1 "Medal Case": the game's 12 achievements in two columns, locked ones grey with a padlock and how far along you
//      are, unlocked ones with when; the popup in game is achievement_toast.cpp.
// S1 "Service Record", the numbers and where they come from: game_menu_career.inc.
// Included inside GameMenu (game_menu.cpp), after game_menu_career.inc. Sizes are the mockups' pixels / 1.5 on the
// 1280 x 720 stage.

  // The game's achievements, and how far this player is along the ones our numbers can tell (our own count, which
  // the game's may differ from: the game decides the unlock).
  struct AchRow {
    rex::system::AchievementInfo info;
    bool got = false;
    uint64_t when = 0;  // FILETIME
    long long have = 0, need = 0;  // need 0: no count of ours
  };
  // The game's 12 and Reborn's own, also before the game runs (AchievementList: the copy of the game's catalog
  // from an earlier run and the unlock file; until the game has run once on this user folder, Reborn's own only).
  bool ach_has_games_ = true;
  std::vector<AchRow> AchievementRows(const MyCareer& m) {
    std::vector<AchRow> rows;
    SetAchievementUserDir(UserDir());  // the unlock file and the copy, before the game's launch set it
    // What was earned here, Classic and Reborn together; old records that joined Classic do not count for these.
    const auto both = [&](const std::string& k) { return m.set[0].Own(k) + m.set[1].Own(k); };
    for (const AchievementEntry& e : AchievementList(nullptr, &ach_has_games_)) {
      const auto& a = e.info;
      AchRow r;
      r.info = a;
      while (!r.info.label.empty() && r.info.label.back() == ' ') r.info.label.pop_back();
      r.got = e.unlocked;
      r.when = r.got ? e.when : 0;
      auto maps_won = [&] {
        long long n = 0;
        for (const char* m : {"wake", "iwo", "guadalcanal"}) n += both(std::string("r_") + m + "_wins") > 0;
        return n;
      };
      switch (a.id) {  // the 12 of the game's title data (runs/ui-designs notes)
        case 1: r.have = both("captures"), r.need = 5; break;                       // Attacker
        case 3: r.have = both("rounds"), r.need = 100; break;                       // Tour of Duty II
        case 4: r.have = both("defends"), r.need = 5; break;                        // Defender
        case 6: r.have = both("plane_time") / 60, r.need = 10; break;                // Milkrun, minutes
        case 7:                                                                      // Motorman
          r.have = (both("jeep_kills") > 0) + (both("tank_kills") > 0) + (both("plane_kills") > 0), r.need = 3;
          break;
        case 9: r.have = maps_won(), r.need = 3; break;                              // The Pacific Campaign
        case 10: r.have = both("rounds"), r.need = 30; break;                       // Tour of Duty I
        case 11: r.have = both("captures"), r.need = 25; break;                     // Veteran
        case 12: r.have = both("melee"), r.need = 1; break;                         // Melee Man
        default: break;
      }
      r.have = std::min(r.have, r.need);
      rows.push_back(r);
    }
    return rows;
  }
  // An achievement whose counted progress is complete, unlocked (issue 37, 17 Nov 2026: Attacker at 5 of 5 on this
  // page and still locked). The page counts from the servers' careers, but only the
  // game's own code unlocked anything, and it never sees progress from another PC. The game's
  // words for the nine counted ones are lifetime totals ("Capture five flags", "Play 30 matches"), as ours are. Every
  // 10 s while a menu is open (a match ends in one), once the game's list is in; with its popup, as the game's own.
  double counted_checked_at_ = -100;
  // Ours: in a match as well. Its host gives the game's own by one career alone, Classic's or Reborn's, and only this count has
  // both, so such a one came up back in the menu. The match's results are with the servers every 10 s.
  bool counted_left_ = true;  // one of them is still locked
  void CountedAchievementsTick(bool in_match = false) {
    if (ImGui::GetTime() - counted_checked_at_ < (in_match ? 4 : 10) || (in_match && !counted_left_)) return;
    counted_checked_at_ = ImGui::GetTime();
    const MyCareer& c = Career(in_match ? 15 : 60);  // (the rank on Home and in the menus' corner follows it too)
    auto* k = REX_KERNEL_STATE();
#if defined(BF_DEV_TOOLS)
    if (std::getenv("BF_DEV_CAREER_FILE"))
      REXLOG_INFO("BF achievements: counted now ({}): answered {}, ok {}, this PC's copy {}, captures {} and {}", in_match ? "in a match" : "in a menu",
                  c.answered, c.ok, c.local, c.set[0].Own("captures"), c.set[1].Own("captures"));
#endif
    if (!(in_match ? c.known() : c.ok) || !k || k->achievements().ListAchievements().empty()) return;
    counted_left_ = false;
    for (const AchRow& r : AchievementRows(c)) {
      if (!r.got && r.need > 0) counted_left_ = true;
      if (r.got || r.need <= 0 || r.have < r.need) continue;
      const auto result = k->achievements().UnlockAchievement(r.info.id, rex::system::AchievementNotification::kShow);
      REXLOG_INFO("BF achievements: {} unlocked from its counted progress ({} of {}): {}", r.info.label, r.have,
                  r.need,
                  result == rex::system::AchievementUnlockResult::kUnlocked ? "done" : "not taken");
    }
  }
  static std::string WhenText(uint64_t filetime) {
    if (filetime < 116444736000000000ULL) return {};
    const std::time_t t = std::time_t((filetime - 116444736000000000ULL) / 10000000ULL);
    const std::tm at = LocalTime(t), now = LocalTime(std::time(nullptr));
    const bool today = at.tm_year == now.tm_year && at.tm_yday == now.tm_yday;
    return today ? TRF("TODAY \xC2\xB7 {:02d}:{:02d}", at.tm_hour, at.tm_min)
                 : fmt::format("{} {} \xC2\xB7 {:02d}:{:02d}", at.tm_mday, TR(kMonthNames[at.tm_mon % 12]), at.tm_hour, at.tm_min);
  }

  // The achievement's picture (the game's own), with a green tick or a dark padlock in its corner.
  void AchIcon(ImDrawList* d, const Stage& st, ImVec2 a, float size, uint32_t image_id, bool got, float badge = 1) {
    const ImVec2 b(a.x + size, a.y + size);
    d->AddRectFilled(ImVec2(a.x + st(1), a.y + st(2)), ImVec2(b.x + st(1), b.y + st(2)), IM_COL32(0, 0, 0, 60));
    const fs::path icon = AchievementIconFile(image_id);
    const ImU32 tint = got ? IM_COL32(255, 255, 255, 255) : IM_COL32(120, 118, 108, 255);
    if (icon.empty() || !kit::DrawImageFile(d, icon, a, b, true, false, 0, tint)) d->AddRectFilled(a, b, kit::kPaperDim);
    if (badge <= 0) return;
    const ImVec2 c(b.x - st(2), b.y - st(2));
    const float r = st(9.5f) * badge;
    d->AddCircleFilled(c, r, got ? kit::kGreen : kit::kInkSoft, 20);
    if (got) {
      d->AddLine(ImVec2(c.x - r * 0.42f, c.y + r * 0.05f), ImVec2(c.x - r * 0.1f, c.y + r * 0.36f), IM_COL32(255, 255, 255, 255), st(2) * badge);
      d->AddLine(ImVec2(c.x - r * 0.1f, c.y + r * 0.36f), ImVec2(c.x + r * 0.45f, c.y - r * 0.33f), IM_COL32(255, 255, 255, 255), st(2) * badge);
    } else {
      const float w = r * 0.9f;
      d->AddRectFilled(ImVec2(c.x - w * 0.5f, c.y - r * 0.12f), ImVec2(c.x + w * 0.5f, c.y + r * 0.5f), kit::kCream, st(1));
      d->PathArcTo(ImVec2(c.x, c.y - r * 0.12f), w * 0.32f, 3.14159265f, 6.2831853f, 10);
      d->PathStroke(kit::kCream, 0, st(1.6f) * badge);
    }
  }

  // ======================================================== L1: Roll of Honour

  struct BoardRow {
    std::string name, tag;
    long long score = 0, kills = 0, deaths = 0, captures = 0, seconds = 0, headshots = 0, wins = 0, rounds = 0;
    long long botkills = 0, full = 0;  // full: the score their rank comes from (Classic: with old records)
    int place = 0;
  };
  static BoardRow ParseBoardRow(const std::string& obj) {
    BoardRow r;
    r.name = JsonField(obj, "name"), r.tag = JsonField(obj, "tag");
    r.score = JsonNumber(obj, "score"), r.kills = JsonNumber(obj, "kills"), r.deaths = JsonNumber(obj, "deaths");
    r.captures = JsonNumber(obj, "captures"), r.seconds = JsonNumber(obj, "seconds"), r.headshots = JsonNumber(obj, "headshots");
    r.wins = JsonNumber(obj, "wins"), r.rounds = JsonNumber(obj, "rounds"), r.place = int(JsonNumber(obj, "place"));
    r.botkills = JsonNumber(obj, "botkills"), r.full = std::max(r.score, JsonNumber(obj, "full"));
    return r;
  }
  int lb_tab_ = 0, lb_period_ = 0, lb_row_ = 0;
  bool lb_original_ = false;  // Classic, all time: with the old records that joined
  float lb_scroll_ = 0;

  void LeaderboardsPage(ImDrawList* d, ImGuiIO& io, const Input& in_raw) {
    NotePage("leaderboards");
    Input in = in_raw;
    const Stage st = StageOf(io);
    const kit::Fonts& f = kit::GetFonts();
    Career();  // the player's rank, for the plate at the top
    static const std::pair<const char*, const char*> kTabs[] = {{N_("Score"), "score"}, {N_("Kills"), "kills"}, {N_("Bots"), "botkills"}, {N_("K / D"), "kd"},
                                                                 {N_("Flags"), "captures"}, {N_("Time"), "seconds"}};
    static const std::pair<const char*, const char*> kPeriods[] = {{N_("ALL TIME"), "all"}, {N_("THIS MONTH"), "month"},
                                                                    {N_("THIS WEEK"), "week"}};
    constexpr int kTabCount = int(std::size(kTabs));
    MenuBackdrop(d, io.DisplaySize, st);
    bool online_ok = false;
    MenuChrome(d, io, st, OnlineStatus(online_ok), online_ok);
    const bool can_original = career_set_ == 0 && lb_period_ == 0;
    std::vector<Cue> cues = {{kit::Button::kLB, TR("STAT")}, {kit::Button::kX, "CLASSIC / REBORN"}, {kit::Button::kY, TR("ALL TIME / MONTH / WEEK")}};
    if (can_original) cues.push_back({kit::Button::kA, lb_original_ ? TR("WITHOUT ORIGINAL STATS") : TR("INCLUDE ORIGINAL STATS")});
    cues.push_back({kit::Button::kB, TR("BACK")});
    FitPrompts(d, st, cues, in);
    MenuFoot(d, st);
    bool changed = SetSwitch(d, st, in) || in.prev_tab || in.next_tab || in.y;
    if (in.prev_tab) lb_tab_ = (lb_tab_ + kTabCount - 1) % kTabCount;
    if (in.next_tab) lb_tab_ = (lb_tab_ + 1) % kTabCount;
    if (in.y) lb_period_ = (lb_period_ + 1) % 3;
    if (in.accept && can_original) lb_original_ = !lb_original_, changed = true;
    if (changed) lb_row_ = 0, lb_scroll_ = 0;
    const char* set = career_set_ ? "reborn" : "classic";
    const bool original = lb_original_ && career_set_ == 0 && lb_period_ == 0;
    // The board, asked again every 15 s while the page is open (and at once when the stat or the period changes).
    const std::string me = settings_.Get("player_name", "");
    const std::string board_key = fmt::format("{}|{}|{}|{}", set, kTabs[lb_tab_].second, kPeriods[lb_period_].second, original);
    if (lb_asked_at_ < 0) prog_board_.asked_at = -100, lb_asked_at_ = ImGui::GetTime();
    ProgAsk(prog_board_, board_key,
            fmt::format("{{\"op\": \"career_board\", \"set\": \"{}\", \"sort\": \"{}\", \"period\": \"{}\", \"original\": {}, \"me\": {}}}", set,
                        kTabs[lb_tab_].second, kPeriods[lb_period_].second, original, JsonQ(NameProtected() ? me : std::string())),
            15);
    std::vector<BoardRow> rows;
    BoardRow mine;
    bool have_mine = false, ok = false, answered = false;
    int total = 0;
    {
      std::lock_guard lock(prog_board_.mutex);
      ok = prog_board_.ok && prog_board_.key == board_key, answered = prog_board_.answered && prog_board_.key == board_key;
      if (ok) {
        const std::string& reply = prog_board_.reply;
        total = int(JsonNumber(reply, "total"));
        const size_t rows_at = reply.find("\"rows\"");
        const size_t rows_end = reply.find(']', rows_at == std::string::npos ? 0 : rows_at);
        size_t at = rows_at;
        while (at != std::string::npos && rows.size() < 50) {
          const size_t a = reply.find('{', at), b = a == std::string::npos ? a : reply.find('}', a);
          if (a == std::string::npos || b == std::string::npos || (rows_end != std::string::npos && a > rows_end)) break;
          BoardRow r = ParseBoardRow(reply.substr(a, b - a + 1));
          if (!r.name.empty()) {
            if (!r.place) r.place = int(rows.size()) + 1;
            rows.push_back(r);
          }
          at = b + 1;
        }
        if (const size_t m = reply.find("\"me\": {"); m != std::string::npos) {
          mine = ParseBoardRow(reply.substr(m + 6, reply.find('}', m) - m - 5));
          have_mine = !mine.name.empty();
        }
      }
    }
    // ---- the title block
    kit::Spaced(d, f.typed, st(10.5f), st.P(48, 91), kit::kKhakiDim,
                !answered ? TR("ASKING THE SERVERS...")
                : !ok     ? TR("THE SERVERS ARE NOT REACHABLE RIGHT NOW")
                : original   ? TRF("PROTECTED NAMES \xC2\xB7 {} \xC2\xB7 WITH THE ORIGINAL GAME'S STATS", Thousands(total))
                             : TRF("PROTECTED NAMES \xC2\xB7 {}", Thousands(total)),
                st(2));
    kit::GameText(d, kit::GameFont::kHeadline, st(40), st.P(48, 105), kit::kCream, TR("LEADERBOARDS"));
    SetNote(d, st, true);
    // ---- the folder tabs, one a stat
    {
      std::string names[kTabCount];
      for (int t = 0; t < kTabCount; ++t) names[t] = TR(kTabs[t].first);
      if (const int t = FolderTabs(d, st, st.P(48, 170), names, kTabCount, lb_tab_); t >= 0) lb_tab_ = t, lb_row_ = 0, lb_scroll_ = 0;
      // The periods, as chips from the right.
      float cx = st.P(1232, 0).x;
      for (int p = 2; p >= 0; --p) {
        cx -= ChipWidth(st, TR(kPeriods[p].first));
        bool clicked = false;
        const bool on = p == lb_period_;
        Chip(d, st, ImVec2(cx, st.P(0, 176).y), st(20), TR(kPeriods[p].first), on ? kit::kStrip : kit::kPaper, on ? kit::kStripText : kit::kInk, !on, &clicked);
        if (clicked) lb_period_ = p, lb_row_ = 0, lb_scroll_ = 0;
        cx -= st(8);
      }
    }
    // ---- the table: every column, the board's stat marked; your own row pinned under it
    const ImVec2 ta = st.P(48, 204), tb = st.P(872, 640);
    kit::PaperArt(d, ta, tb);
    const float head = st(30), rh = st(36);
    // #, soldier, score, kills (of players), bots killed, deaths, K/D, flags, time: their right edges (numbers right aligned),
    // the soldier's left.
    constexpr int kCols = 9;
    const float colr[kCols] = {st(40), st(56), st(370), st(440), st(512), st(584), st(644), st(712), st(784)};
    static const char* kHeads[kCols] = {"#", N_("SOLDIER"), N_("SCORE"), N_("KILLS"), N_("BOTS"), N_("DEATHS"), N_("K/D"), N_("FLAGS"), N_("TIME")};
    static const int kColOfTab[] = {2, 3, 4, 6, 7, 8};
    const int sorted = kColOfTab[lb_tab_];
    {  // the sorted column: a faint band down it and the stamp's line under its head
      const float x1 = ta.x + colr[sorted] + st(10), x0 = ta.x + colr[sorted - 1] + st(14);
      d->AddRectFilled(ImVec2(x0, ta.y), ImVec2(x1, tb.y), IM_COL32(34, 36, 27, 14));
      d->AddRectFilled(ImVec2(x0, ta.y + head - st(3)), ImVec2(x1, ta.y + head), kit::kStamp);
    }
    for (int c = 0; c < kCols; ++c) {
      const std::string head_text = TR(kHeads[c]);
      float size = st(10), w = kit::GameTextWidth(kit::GameFont::kListHeader, size, head_text, st(0.6f));
      if (const float most = c < 3 ? st(200) : colr[c] - colr[c - 1] - st(8); w > most) {  // a long word in another language
        size *= most / w;
        w = kit::GameTextWidth(kit::GameFont::kListHeader, size, head_text, st(0.6f));
      }
      const float x = c == 1 ? ta.x + colr[1] : ta.x + colr[c] - w;
      kit::GameText(d, kit::GameFont::kListHeader, size, ImVec2(x, ta.y + (head - size) * 0.5f), c == sorted ? kit::kInk : kit::kInkFaint,
                    head_text, st(0.6f));
    }
    d->AddRectFilled(ImVec2(ta.x, ta.y + head - st(2)), ImVec2(tb.x, ta.y + head), kit::kInk);
    const int n = int(rows.size());
    if (n) {
      if (in.up) lb_row_ = (lb_row_ + n - 1) % n;
      if (in.down) lb_row_ = (lb_row_ + 1) % n;
    }
    lb_row_ = std::clamp(lb_row_, 0, std::max(0, n - 1));
    const bool pin = have_mine;
    const float top = ta.y + head, bottom = tb.y - (pin ? rh + st(12) : 0), area = bottom - top;
    if (ImGui::IsMouseHoveringRect(ta, tb) && io.MouseWheel != 0) lb_scroll_ -= io.MouseWheel * rh * 2;
    if (in.up || in.down) {
      const float ry = float(lb_row_) * rh;
      if (ry < lb_scroll_) lb_scroll_ = ry;
      if (ry + rh > lb_scroll_ + area) lb_scroll_ = ry + rh - area;
    }
    lb_scroll_ = std::clamp(lb_scroll_, 0.0f, std::max(0.0f, float(n) * rh - area));
    auto draw_row = [&](const BoardRow& r, float y, bool sel, bool is_me) {
      const ImVec2 r0(ta.x, y), r1(tb.x, y + rh);
      if (sel) d->AddRectFilled(r0, r1, kit::kGreen), d->AddRectFilled(r0, ImVec2(r0.x + st(5), r1.y), kit::kStamp);
      else if (is_me) d->AddRectFilled(r0, r1, kit::kInkSoft), d->AddRectFilled(r0, ImVec2(r0.x + st(5), r1.y), kit::kStamp);
      if (sel || is_me) {
        const float x1 = ta.x + colr[sorted] + st(10), x0 = ta.x + colr[sorted - 1] + st(14);
        d->AddRectFilled(ImVec2(x0, y), ImVec2(x1, y + rh), sel ? IM_COL32(0, 0, 0, 30) : IM_COL32(255, 255, 255, 12));
      }
      d->AddLine(ImVec2(ta.x, r1.y - 0.5f), ImVec2(tb.x, r1.y - 0.5f), IM_COL32(34, 36, 27, 30), 1.0f);
      const ImU32 ink = sel || is_me ? kit::kCream : kit::kInk;
      const float cap = st(12), ty = y + (rh - cap) * 0.5f;
      auto right = [&](int c, const std::string& t) {
        kit::GameText(d, kit::GameFont::kText, cap, ImVec2(ta.x + colr[c] - kit::GameTextWidth(kit::GameFont::kText, cap, t), ty), ink, t);
      };
      right(0, std::to_string(r.place));
      RankInsignia(d, st, ImVec2(ta.x + colr[1] + st(10), y + rh * 0.5f), st(20), career::RankOf(double(r.full)));
      float nx = ta.x + colr[1] + st(26);
      if (!r.tag.empty()) {
        const std::string t = "[" + r.tag + "]";
        kit::Spaced(d, f.typed, st(8.5f), ImVec2(nx, y + (rh - st(8.5f) * 1.45f) * 0.5f), sel || is_me ? kit::kKhaki : kit::kInkSection, t, st(0.6f));
        nx += kit::SpacedWidth(f.typed, st(8.5f), t, st(0.6f)) + st(6);
      }
      kit::GameText(d, kit::GameFont::kText, cap, ImVec2(nx, ty), ink, is_me ? TRF("{}  (you)", r.name) : r.name);
      right(2, Thousands(r.score));
      right(3, Thousands(r.kills));
      right(4, Thousands(r.botkills));
      right(5, Thousands(r.deaths));
      right(6, KdText(r.kills, r.deaths));
      right(7, Thousands(r.captures));
      right(8, TRF("{} h", r.seconds / 3600));
    };
    d->PushClipRect(ImVec2(ta.x, top), ImVec2(tb.x, bottom), true);
    int clicked = -1;
    for (int i = 0; i < n; ++i) {
      const float y = top + float(i) * rh - lb_scroll_;
      if (y + rh < top || y > bottom) continue;
      const bool is_me = !me.empty() && Lower(rows[size_t(i)].name) == Lower(me);
      draw_row(rows[size_t(i)], y, i == lb_row_, is_me && i != lb_row_);
      if (ImGui::IsMouseHoveringRect(ImVec2(ta.x, y), ImVec2(tb.x, y + rh)) && ImGui::IsMouseHoveringRect(ImVec2(ta.x, top), ImVec2(tb.x, bottom)) &&
          ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        clicked = i;
    }
    d->PopClipRect();
    if (clicked >= 0) lb_row_ = clicked;
    if (pin) {
      const float y = tb.y - rh - st(4);
      kit::Spaced(d, f.typed, st(9), ImVec2(ta.x + (tb.x - ta.x) * 0.5f - st(14), y - st(10)), kit::kInkSection, "\xC2\xB7 \xC2\xB7 \xC2\xB7", st(3));
      draw_row(mine, y, false, true);
    }
    if (!n) {
      const std::string why = !answered ? TR("Asking the servers...")
                              : !ok     ? TR("The leaderboard is not reachable right now. It is asked again every 15 seconds.")
                              : lb_period_ ? TR("Nobody has played on the Reborn servers in this period yet.")
                                           : TR("Nobody on this board yet. Protect your name and play a match to be the first.");
      kit::Wrapped(d, f.ui, st(13.75f), ImVec2(ta.x + st(20), top + st(20)), kit::kInkFaint, why, tb.x - ta.x - st(40));
    }
    // ---- the chosen soldier's card
    const ImVec2 pa = st.P(887, 204), pb = st.P(1232, 640);
    kit::PaperArt(d, pa, pb);
    const BoardRow* sel = n ? &rows[size_t(lb_row_)] : have_mine ? &mine : nullptr;
    ProgCard card;
    if (sel) {
      const std::string key = sel->name + "|" + set;
      ProgAsk(prog_other_, key, fmt::format("{{\"op\": \"career_card\", \"set\": \"{}\", \"name\": {}}}", set, JsonQ(sel->name)), 30);
      std::lock_guard lock(prog_other_.mutex);
      if (prog_other_.ok && prog_other_.key == key) card = ParseCard(prog_other_.reply);
    }
    const ImVec2 p1(pb.x, pa.y + st(158));
    d->AddRectFilled(pa, p1, kit::kStrip);
    d->PushClipRect(pa, p1, true);
    kit::Art(d, "backdrop", pa, p1);
    d->AddRectFilledMultiColor(ImVec2(pa.x, p1.y - st(100)), p1, IM_COL32(20, 20, 16, 0), IM_COL32(20, 20, 16, 0), IM_COL32(20, 20, 16, 230),
                               IM_COL32(20, 20, 16, 230));
    const char* kit_art = "portrait_us_infantry";
    if (sel) {
      const long long ki = card.Get("as_infantry"), kr = card.Get("as_rifleman"), ks = card.Get("as_scout");
      kit_art = kr > ki && kr >= ks ? "portrait_us_rifleman" : ks > ki && ks > kr ? "portrait_us_scout" : "portrait_us_infantry";
      kit::ArtAt(d, kit_art, ImVec2(pa.x + st(10), p1.y - st(76) + st(6)), st(156));
    }
    d->PopClipRect();
    if (sel) {
      const int r = career::RankOf(double(std::max(sel->full, card.Get("score"))));
      RankInsignia(d, st, ImVec2(pb.x - st(42), pa.y + st(40)), st(66), r);
      const float tx = pa.x + st(124);
      kit::Spaced(d, f.typed, st(8.5f), ImVec2(tx, p1.y - st(62)), kit::kKhaki,
                  fmt::format("#{} \xC2\xB7 {}", sel->place, Upper(TR(kTabs[lb_tab_].first))), st(2.4f));
      kit::AddText(d, f.ui_bold, st(21), ImVec2(tx, p1.y - st(50)), kit::kCream, sel->name.c_str());
      kit::Spaced(d, f.typed, st(8), ImVec2(tx, p1.y - st(20)), kit::kKhakiDim, TRF("Rank {} \xC2\xB7 {}", r, career::RankName(r)), st(2));
      const float x0 = pa.x + st(17), w = pb.x - pa.x - st(34);
      float y = p1.y + st(12);
      const long long kills = sel->kills, deaths = sel->deaths;  // the board's own: this period, with or without old records
      const std::pair<const char*, std::string> big[] = {{TR("KILLS"), Thousands(kills)}, {TR("K / D"), KdText(kills, deaths)},
                                                         {TR("SCORE"), Thousands(sel->score)}};
      for (int i = 0; i < 3; ++i) {
        const float x = x0 + w / 3 * float(i);
        kit::Spaced(d, f.typed, st(8), ImVec2(x, y), kit::kInkSection, big[i].first, st(2.2f));
        kit::AddText(d, f.ui_bold, st(23), ImVec2(x, y + st(10)), kit::kInk, big[i].second.c_str());
      }
      y += st(44);
      d->AddRectFilled(ImVec2(x0, y), ImVec2(x0 + w, y + st(1.5f)), kit::kInk);
      y += st(4);
      auto kv = [&](const std::string& k, const std::string& v) {
        kit::AddText(d, f.ui, st(12), ImVec2(x0, y + st(4)), kit::kInkFaint, k.c_str());
        kit::AddText(d, f.ui_bold, st(12), ImVec2(x0 + w - kit::TextWidth(f.ui_bold, st(12), v), y + st(4)), kit::kInk, v.c_str());
        d->AddRectFilled(ImVec2(x0, y + st(25.5f)), ImVec2(x0 + w, y + st(26.5f)), kit::kRule);
        y += st(26.5f);
      };
      const char* dash = "\xE2\x80\x94";
      {
        const long long ki = card.Get("as_infantry"), kr = card.Get("as_rifleman"), ks = card.Get("as_scout");
        kv(TR("Favourite kit"),
           !(ki || kr || ks) ? dash : kr > ki && kr >= ks ? TR("Rifleman") : ks > ki && ks > kr ? TR("Scout") : TR("Infantry"));
      }
      {
        const std::pair<const char*, const char*> v[] = {{"plane_kills", N_("Fighter")}, {"tank_kills", N_("Tank")}, {"jeep_kills", N_("Jeep")},
                                                         {"boat_kills", N_("Boat")}};
        const char* best = nullptr;
        long long most = 0;
        for (const auto& [k, name] : v)
          if (card.Get(k) > most) most = card.Get(k), best = name;
        kv(TR("Favourite vehicle"), best ? TRF("{} \xC2\xB7 {} kills", TR(best), Thousands(most)) : std::string(dash));
      }
      kv(TR("Headshots"), card.found ? Thousands(card.Get("headshots")) : dash);
      kv(TR("Rounds won"), card.found && card.Get("rounds") ? TRF("{} of {}", Thousands(card.Get("wins")), Thousands(card.Get("rounds"))) : std::string(dash));
      {
        const char* best = nullptr;
        long long most = 0;
        for (const auto& [m, name] : kCareerMaps)
          if (const long long n = card.Get(std::string("r_") + m + "_wins"); n > most) most = n, best = name;
        kv(TR("Best map"), best ? MapShown(best) : std::string(dash));
      }
      {
        long long cards = 0, stamps = 0;
        for (const career::Award& aw : career::Awards())
          if (const int n = career::Times(aw, card.v)) aw.Stamp() ? stamps += n : ++cards;
        kv(TR("Medals"), card.found ? TRF("{} postcards \xC2\xB7 {} stamps", cards, Thousands(stamps)) : std::string(dash));
      }
      kv(TR("Time in the field"), HoursMinutes(card.found ? card.Get("seconds") : sel->seconds));
      kv(TR("Bots killed"), card.found ? Thousands(card.Get("botkills")) : dash);
    } else {
      kit::Wrapped(d, f.ui, st(13), ImVec2(pa.x + st(17), p1.y + st(16)), kit::kInkFaint, TR("Choose a soldier in the list."), pb.x - pa.x - st(34));
    }
    if (in.back) {
      if (lb_from_pause_) page_ = Page::kPause, pause_row_ = kPauseLeaderboards, lb_from_pause_ = false;
      else BackToMenu(kRowLeaderboards, 7);
    }
  }

  // ======================================================== M1: Medal Case

  int ach_filter_ = 0, ach_row_ = 0;  // all, unlocked, locked; the chosen one

  void AchievementsPage(ImDrawList* d, ImGuiIO& io, const Input& in_raw) {
    NotePage("achievements");
    Input in = in_raw;
    const Stage st = StageOf(io);
    const kit::Fonts& f = kit::GetFonts();
    MenuBackdrop(d, io.DisplaySize, st);
    bool online_ok = false;
    MenuChrome(d, io, st, OnlineStatus(online_ok), online_ok);
    std::vector<Cue> cues = {{kit::Button::kX, TR("ALL / UNLOCKED / LOCKED")}, {kit::Button::kY, TR("TEST THE POPUP")},
                             {kit::Button::kB, TR("BACK")}};
    Prompts(d, st, st.P(48, 662), cues, in, 15);
    MenuFoot(d, st);
    const MyCareer& c = Career();
    std::vector<AchRow> all = AchievementRows(c);
    int got = 0, score = 0, total = 0;
    for (const AchRow& r : all) total += int(r.info.gamerscore), got += r.got, score += r.got ? int(r.info.gamerscore) : 0;
    // The players with each (the backend's accounts), asked once a minute.
    ProgAsk(prog_share_, "share", "{\"op\": \"achievement_share\"}", 60);
    std::map<uint32_t, int> share;  // id -> percent
    {
      std::lock_guard lock(prog_share_.mutex);
      if (prog_share_.ok) {
        const long long players = JsonNumber(prog_share_.reply, "players");
        const size_t have = prog_share_.reply.find("\"have\"");
        if (players > 0 && have != std::string::npos) {
          const std::string obj = prog_share_.reply.substr(have);
          for (const AchRow& r : all) {
            const std::string k = std::to_string(r.info.id);
            if (const std::string v = JsonField(obj, k.c_str()); !v.empty())
              share[r.info.id] = int(std::llround(100.0 * double(std::atoll(v.c_str())) / double(players)));
          }
        }
      }
    }
    if (in.x) ach_filter_ = (ach_filter_ + 1) % 3, ach_row_ = 0;
    // Unlocked first (the newest first), then the locked ones by how far along.
    std::vector<const AchRow*> list;
    for (const AchRow& r : all)
      if (ach_filter_ == 0 || (ach_filter_ == 1) == r.got) list.push_back(&r);
    std::stable_sort(list.begin(), list.end(), [](const AchRow* p, const AchRow* q) {
      if (p->got != q->got) return p->got;
      if (p->got) return p->info.id < q->info.id;
      const double fp = p->need ? double(p->have) / double(p->need) : -1, fq = q->need ? double(q->have) / double(q->need) : -1;
      return fp > fq;
    });
    // Two columns of six rows on screen; with more than 12 (the game's 12 and Reborn's own) each column is longer and
    // scrolls: the chosen row is kept in sight, the mouse wheel scrolls too.
    constexpr int kShown = 6;
    const int n = int(list.size()), per_col = std::max(kShown, (n + 1) / 2);
    const bool moved = in.up || in.down || in.left || in.right;
    if (n) {  // up and down within a column, left and right across
      if (in.up) ach_row_ = (ach_row_ + n - 1) % n;
      if (in.down) ach_row_ = (ach_row_ + 1) % n;
      if (in.left && ach_row_ >= per_col) ach_row_ -= per_col;
      if (in.right && ach_row_ + per_col < n) ach_row_ += per_col;
    }
    ach_row_ = std::clamp(ach_row_, 0, std::max(0, n - 1));
    if (moved) {
      const int k = ach_row_ % per_col;
      if (k < ach_scroll_) ach_scroll_ = k;
      if (k >= ach_scroll_ + kShown) ach_scroll_ = k - kShown + 1;
    }
    if (io.MouseWheel != 0 && ImGui::IsMouseHoveringRect(st.P(48, 237), st.P(1232, 640)))
      ach_scroll_ -= io.MouseWheel > 0 ? 1 : -1;
    ach_scroll_ = std::clamp(ach_scroll_, 0, per_col - kShown);
    if (in.y && n) TestAchievementPopup(list[size_t(ach_row_)]->info.id);
    kit::Spaced(d, f.typed, st(10.5f), st.P(48, 91), kit::kKhakiDim,
                TRF("BATTLEFIELD 1943 \xC2\xB7 THE GAME'S OWN 12 AND REBORN'S {} \xC2\xB7 {}",
                      reborn_achievements::Count(), NameProtected() ? TR("SAVED TO YOUR NAME") : TR("SAVED ON THIS PC")),
                st(2));
    kit::GameText(d, kit::GameFont::kHeadline, st(40), st.P(48, 105), kit::kCream, TR("ACHIEVEMENTS"));
    // ---- the summary strip
    {
      const ImVec2 a = st.P(48, 159), b = st.P(1232, 228);
      kit::PaperArt(d, a, b);
      float x = a.x + st(19);
      const float y = a.y + st(15);
      auto block = [&](const char* label, const std::string& big, const std::string& unit) {
        kit::Spaced(d, f.typed, st(8), ImVec2(x, y), kit::kInkSection, label, st(2.2f));
        kit::AddText(d, f.ui_bold, st(25), ImVec2(x, y + st(10)), kit::kInk, big.c_str());
        const float bw = kit::TextWidth(f.ui_bold, st(25), big);
        kit::AddText(d, f.ui_bold, st(14), ImVec2(x + bw + st(5), y + st(20)), kit::kInkSection, unit.c_str());
        x += std::max(bw + st(5) + kit::TextWidth(f.ui_bold, st(14), unit), kit::SpacedWidth(f.typed, st(8), label, st(2.2f))) + st(30);
      };
      block(TR("UNLOCKED"), std::to_string(got), TRF("of {}", all.size()));
      block(TR("GAMERSCORE"), std::to_string(score), fmt::format("/ {} G", total));
      const float bx1 = x + st(330);
      ProgBar(d, ImVec2(x, y + st(8)), ImVec2(bx1, y + st(17)), total ? float(score) / float(total) : 0);
      std::string next;
      for (const AchRow* r : list)
        if (!r->got && r->need && r->have < r->need) {
          next = TRF("Next: {} \xC2\xB7 {} of {}", TR(r->info.label), r->have, r->need);
          break;
        }
      if (next.empty()) next = !ach_has_games_ ? TR("THE GAME'S OWN 12 SHOW ONCE IT HAS STARTED")
                             : got == int(all.size()) && got ? TR("EVERY ONE OF THEM IS YOURS") : "";
      kit::Spaced(d, f.typed, st(8), ImVec2(x, y + st(27)), kit::kInkSection, next, st(2.2f));
      float cx = b.x - st(19);
      const std::string chips[3] = {TRF("ALL {}", all.size()), TRF("UNLOCKED {}", got), TRF("LOCKED {}", int(all.size()) - got)};
      for (int i = 2; i >= 0; --i) {
        cx -= ChipWidth(st, chips[i]);
        bool clicked = false;
        const bool on = i == ach_filter_;
        Chip(d, st, ImVec2(cx, (a.y + b.y) * 0.5f - st(10)), st(20), chips[i], on ? kit::kStrip : kit::kPaper, on ? kit::kStripText : kit::kInk, !on, &clicked);
        if (clicked) ach_filter_ = i, ach_row_ = 0;
        cx -= st(6);
      }
    }
    // ---- the two columns
    const float rh = st(64);
    for (int col = 0; col < 2; ++col) {
      const ImVec2 a = st.P(col ? 648 : 48, 237), b = st.P(col ? 1232 : 632, 640);
      kit::PaperArt(d, a, b);
      for (int k = 0; k < kShown; ++k) {
        const int i = col * per_col + ach_scroll_ + k;
        if (ach_scroll_ + k >= per_col || i >= n) break;
        const AchRow& r = *list[size_t(i)];
        const float y = a.y + float(k) * rh;
        const ImVec2 r0(a.x, y), r1(b.x, y + rh);
        const bool sel = i == ach_row_;
        const bool hover = ImGui::IsMouseHoveringRect(r0, r1);
        if (hover && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) ach_row_ = i;
        if (sel) d->AddRectFilled(r0, r1, kit::kGreen), d->AddRectFilled(r0, ImVec2(r0.x + st(5), r1.y), kit::kStamp);
        else if (hover) d->AddRectFilled(r0, r1, IM_COL32(34, 36, 27, 14));
        d->AddRectFilled(ImVec2(a.x, r1.y - 1), ImVec2(b.x, r1.y), kit::kRule);
        AchIcon(d, st, ImVec2(a.x + st(10), y + st(8)), st(48), r.info.image_id, r.got);
        const float tx = a.x + st(73), gw = st(70);
        const ImU32 ink = sel ? kit::kCream : r.got ? kit::kInk : kit::kInkSection;
        d->PushClipRect(ImVec2(tx, y), ImVec2(b.x - gw - st(8), y + rh), true);
        const std::string label = TR(r.info.label);
        kit::AddText(d, f.ui_bold, st(14), ImVec2(tx, y + st(7)), ink, label.c_str());
        if (reborn_achievements::IsOurs(r.info.id))  // ours, beside the game's (reborn_achievements.h)
          kit::Spaced(d, f.typed, st(7), ImVec2(tx + kit::TextWidth(f.ui_bold, st(14), label) + st(8), y + st(11)),
                      sel ? kit::kCream : kit::kStamp, "REBORN", st(1.4f));
        const std::string desc = TR(r.got || r.info.unachieved_description.empty() ? r.info.description : r.info.unachieved_description);
        kit::AddText(d, f.ui, st(10.5f), ImVec2(tx, y + st(26)), sel ? kit::kCream : kit::kInkFaint, desc.c_str());
        const ImU32 faint = sel ? kit::kCream : kit::kInkSection;
        if (r.got) {
          kit::Spaced(d, f.typed, st(7.5f), ImVec2(tx, y + st(46)), faint, TRF("UNLOCKED {}", WhenText(r.when)), st(1.6f));
        } else if (r.need) {
          ProgBar(d, ImVec2(tx, y + st(49)), ImVec2(tx + st(100), y + st(53)), float(r.have) / float(r.need), sel ? kit::kCream : kit::kGreen,
                  sel ? IM_COL32(255, 255, 255, 60) : IM_COL32(34, 36, 27, 34));
          kit::Spaced(d, f.typed, st(7.5f), ImVec2(tx + st(108), y + st(46)), faint, fmt::format("{} / {}", r.have, r.need), st(1.6f));
        } else {
          kit::Spaced(d, f.typed, st(7.5f), ImVec2(tx, y + st(46)), faint, TR("LOCKED"), st(1.6f));
        }
        d->PopClipRect();
        const std::string g = fmt::format("{} G", r.info.gamerscore);
        kit::AddText(d, f.ui_bold, st(16), ImVec2(b.x - st(15) - kit::TextWidth(f.ui_bold, st(16), g), y + st(15)), sel ? kit::kCream : r.got ? kit::kInk : kit::kInkSection,
                   g.c_str());
        if (auto it = share.find(r.info.id); it != share.end()) {
          const std::string h = TRF("{} % HAVE IT", it->second);
          kit::Spaced(d, f.typed, st(7), ImVec2(b.x - st(15) - kit::SpacedWidth(f.typed, st(7), h, st(1.4f)), y + st(38)), faint, h, st(1.4f));
        }
      }
    }
    if (per_col > kShown) {  // the scroll's place, at the right column's foot, with an arrow each way
      const std::string where = TRF("ROWS {} TO {} OF {}", ach_scroll_ + 1, ach_scroll_ + kShown, per_col);
      const float y = st.P(0, 640).y - st(14), x1 = st.P(1232, 0).x - st(15);
      const float x0 = x1 - kit::SpacedWidth(f.typed, st(7), where, st(1.4f));
      kit::Spaced(d, f.typed, st(7), ImVec2(x0, y), kit::kInkSection, where, st(1.4f));
      const bool up = ach_scroll_ > 0, down = ach_scroll_ < per_col - kShown;
      const float ax = x0 - st(30), ay = y + st(4.5f), s = st(4);
      d->AddTriangleFilled(ImVec2(ax, ay + s * 0.6f), ImVec2(ax + s * 2, ay + s * 0.6f), ImVec2(ax + s, ay - s * 0.8f), up ? kit::kInk : kit::kRule);
      d->AddTriangleFilled(ImVec2(ax + st(13), ay - s * 0.6f), ImVec2(ax + st(13) + s * 2, ay - s * 0.6f), ImVec2(ax + st(13) + s, ay + s * 0.8f), down ? kit::kInk : kit::kRule);
    }
    // Before the game has ever run on this user folder there is no copy of its catalog yet: Reborn's own only.
    if (!all.empty() && !ach_has_games_ && ach_filter_ != 1)
      kit::Wrapped(d, f.ui, st(13.75f), st.P(668, 257), kit::kInkFaint,
                   TR("The game's own 12 are listed here once the game has started: join a match once, and they stay "
                      "here from then on."),
                   st(540));
    if (all.empty())
      kit::Wrapped(d, f.ui, st(13.75f), st.P(68, 257), kit::kInkFaint,
                   TR("The game's achievements load with the game: open this page again in a moment."),
                   st(540));
    else if (!n)
      kit::Wrapped(d, f.ui, st(13.75f), st.P(68, 257), kit::kInkFaint, ach_filter_ == 1 ? TR("None unlocked yet.") : TR("Every achievement is yours."), st(540));
    if (in.back) {  // back where it was opened: the pause, or the main menu's Achievements row (issue 19)
      if (ach_from_pause_) page_ = Page::kPause, pause_row_ = kPauseAchievements, ach_from_pause_ = false;
      else BackToMenu(kRowAchievements, 6);
    }
  }
