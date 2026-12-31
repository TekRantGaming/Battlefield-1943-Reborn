  // Offline with Bots (docs/r2d/match-pages.md): six matches against bots, each one press away. A part of Reborn's menu class,
  // after custom_match_page.inc, which has the kinds of match. The match is one of Custom Match's own on LAN that only this PC
  // sees (pm_offline_, PrivateMatchOptions::offline); what the player chose on that page is not touched.
  static constexpr int kKinds = 6;
  static constexpr int kRowOffline = 121;  // of the main menu's panel, beside Reborn's rows
  int off_kind_ = 0, off_bots_ = 32, off_skill_ = 1, off_map_ = 0;  // off_map_: 0 all in turn, else the map and one
  bool off_chat_ = false;  // whether the bots write in the text chat: not unless the player wants it (TekRantGaming, 29 December 2026)
  bool off_reborn_ = false;  // Capture the Flag and Air Superiority: the world of Reborn Operations, else the original's
  float off_open_[kKinds] = {};
  std::string off_error_;

  void OpenOffline() {
    page_ = Page::kOffline, off_error_.clear();
    off_kind_ = std::clamp(std::atoi(settings_.Get("offline_kind", "0").c_str()), 0, kKinds - 1);
    off_bots_ = std::atoi(settings_.Get("offline_bots", "32").c_str());
    if (off_bots_ != 24 && off_bots_ != 64) off_bots_ = 32;
    off_skill_ = std::clamp(std::atoi(settings_.Get("offline_skill", "1").c_str()), 0, 3);
    off_map_ = 0, off_chat_ = settings_.Get("offline_chat", "0") == "1";
    for (int i = 0; i < kKinds; ++i) off_open_[i] = i == off_kind_ ? 1.0f : 0.0f;
  }
  static std::vector<int> OffMaps(int kind) { return kind == kKindAir ? AirMaps() : kind == kKindLarge ? std::vector<int>{kPmLargeMap} : kind == kKindChristmas ? std::vector<int>{0, 3, 1, 2} : std::vector<int>{0, 1, 2}; }
  // The kinds that are played in either world, each with a button of its own (TekRantGaming, 28 December 2026: "A=classic
  // X=Reborn").
  static bool OffTwoWorlds(int kind) { return kNightOps && (kind == kKindFlag || kind == kKindAir || kind == kKindLarge); }
  int OffBots() const { return off_kind_ == kKindLarge ? bf::reborn::large_conquest::kPlayers : off_bots_; }  // that one is for 64 alone
  void OffStart() {
    settings_.values["offline_kind"] = std::to_string(off_kind_);
    settings_.values["offline_bots"] = std::to_string(off_bots_);
    settings_.values["offline_skill"] = std::to_string(off_skill_);
    settings_.values["offline_chat"] = off_chat_ ? "1" : "0";
    settings_.Save();
    if (pm_hosting_) EndPrivateMatch();
    LoadPrivateMatchChoices();
    pm_offline_ = true;  // from here on nothing of this is saved as the player's Custom Match
    TakeKind(off_kind_);
    if (OffTwoWorlds(off_kind_)) pm_event_ = off_reborn_ ? 3 : 0;  // its times and their order are TakeKind's
    const std::vector<int> maps = OffMaps(off_kind_);
    if (off_map_ > 0) {
      pm_order_ = {off_map_ - 1};
    } else {  // all of them in turn, each time from another one
      pm_order_ = maps;
      std::rotate(pm_order_.begin(), pm_order_.begin() + std::ptrdiff_t(std::random_device{}() % maps.size()), pm_order_.end());
    }
    if (off_kind_ == kKindChristmas) pm_mode_ = 2, pm_event_ = 0;
    pm_christmas_ = off_kind_ == kKindChristmas;
    pm_order_time_.assign(pm_order_.size(), 0);
    pm_size_ = pm_bots_ = OffBots(), cm_skill_ = off_skill_;
    pm_name_.clear(), pm_pass_.clear(), pm_lan_ = true, pm_upnp_ = false;
    pm_tick_ = SetTickRate(60) ? 60 : TickRate();  // a run that has played at another rate stays at that one
    REXLOG_INFO("BF offline: {}{} with {} bots, skill {}, {}", Kind(off_kind_).name,
                !OffTwoWorlds(off_kind_) ? "" : off_reborn_ ? " (Reborn)" : " (Classic)", OffBots(), off_skill_, PmHeadline());
    HostPrivateMatch();
    off_error_ = pm_error_;
  }

  // Words over several lines, each as wide as the room, in the game's lettering; the height they take.
  static float OffTitle(ImDrawList* d, const std::string& text, float cap, ImVec2 at, float room, ImU32 col) {
    std::vector<std::string> lines(1);
    std::istringstream words(text);
    for (std::string w; words >> w;) {
      const std::string more = lines.back().empty() ? w : lines.back() + " " + w;
      if (lines.back().empty() || kit::GameTextWidth(kit::GameFont::kHeadline, cap, more) <= room) lines.back() = more;
      else lines.push_back(w);
    }
    for (const std::string& l : lines) cap = std::min(cap, PanelCap(kit::GameFont::kHeadline, cap, l, room));
    for (size_t i = 0; i < lines.size() && d; ++i) kit::GameText(d, kit::GameFont::kHeadline, cap, ImVec2(at.x, at.y + float(i) * cap * 1.28f), col, lines[i]);
    return cap * (1.28f * float(lines.size()) - 0.28f);
  }

  void OfflinePage(ImDrawList* d, ImGuiIO& io, Input in) {
    NotePage("offline");
    const Stage st = StageOf(io);
    const kit::Fonts& f = kit::GetFonts();
    MenuBackdrop(d, io.DisplaySize, st);
    bool online_ok = false;
    const std::string status = OnlineStatus(online_ok);
    if (pm_hosting_) {
      if (!JoinScreenOn()) MenuChrome(d, io, st, status, online_ok), ScenePanel(d, st.P(43, 141), st.P(600, 648), st.u, 214);
      return PrivateMatchStarting(d, st, in, st.P(43, 175), st.P(600, 648), st.P(612, 141), st.P(1237, 648));
    }
    const bool edit = MenuChrome(d, io, st, status, online_ok);
    if (in.start) in.accept = false;  // Menu is A as well on most pages (OnDraw): here it switches the chat and never starts a match
    std::vector<Cue> cues = {{kit::Button::kA, OffTwoWorlds(off_kind_) ? TR("CLASSIC") : TR("PLAY")}};
    if (OffTwoWorlds(off_kind_)) cues.push_back({kit::Button::kX, TR("REBORN")});
    for (const Cue& c : {Cue{kit::Button::kDpad, TR("CHOOSE"), "Left"}, Cue{kit::Button::kLB, ""}, Cue{kit::Button::kRB, TR("BOTS")},
                         Cue{kit::Button::kLT, ""}, Cue{kit::Button::kRT, TR("SKILL")}})
      cues.push_back(c);
    if (OffMaps(off_kind_).size() > 1) cues.push_back({kit::Button::kY, TR("MAP")});
    cues.push_back({kit::Button::kStart, TR("CHAT")});
    cues.push_back({kit::Button::kB, TR("BACK")});
    Prompts(d, st, st.P(43, 662), cues, in, 15);
    MenuFoot(d, st);
    const std::string title = TR("OFFLINE WITH BOTS");
    const float tcap = PanelCap(kit::GameFont::kHeadline, st(27), title, st(560)), ty = st.P(0, 108).y;
    kit::GameText(d, kit::GameFont::kHeadline, tcap, ImVec2(st.P(43, 0).x, ty - tcap * 0.5f), kit::kCream, title);
    const float tx = st.P(43, 0).x + kit::GameTextWidth(kit::GameFont::kHeadline, tcap, title) + st(20);
    GfxText(d, f.ui, st(23), tx, ty, off_error_.empty() ? kit::glass::kInk2 : kit::glass::kRed, off_error_.empty() ? TR("Your PC runs the match. No internet needed.") : off_error_,
            st.P(1237, 0).x - tx);

    // ---- the cards: the chosen one is wide open, the others show a slice of their picture
    const int before = off_kind_;
    if (in.left || in.right) off_kind_ = (off_kind_ + (in.left ? kKinds - 1 : 1)) % kKinds;
    const float gap = st(8), thin = st(134), x0 = st.P(43, 0).x, x1 = st.P(1237, 0).x, y0 = st.P(0, 141).y, y1 = st.P(0, 566).y;
    const float more = x1 - x0 - gap * float(kKinds - 1) - thin * float(kKinds);
    float sum = 0;
    for (int i = 0; i < kKinds; ++i) {
      off_open_[i] += ((i == off_kind_ ? 1.0f : 0.0f) - off_open_[i]) * (1 - std::exp(-PanelStep(io) * 14));
      if (std::fabs(off_open_[i] - (i == off_kind_ ? 1.0f : 0.0f)) < 0.003f) off_open_[i] = i == off_kind_ ? 1.0f : 0.0f;
      sum += off_open_[i];
    }
    bool play = in.accept || (in.x && OffTwoWorlds(off_kind_));
    off_reborn_ = !in.accept && in.x;
    float x = x0;
    for (int i = 0; i < kKinds; ++i) {
      const float open = off_open_[i] / std::max(sum, 0.01f), w = thin + more * open;
      const ImVec2 a(x, y0), b(i + 1 == kKinds ? x1 : x + w, y1);
      x += w + gap;
      const bool sel = i == off_kind_, over = ImGui::IsMouseHoveringRect(a, b);
      if (over && (io.MouseDelta.x != 0 || io.MouseDelta.y != 0)) off_kind_ = i;
      if (over && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) off_kind_ = i, play = play || !OffTwoWorlds(i);  // else its two halves below
      const KindOf& k = Kind(i);
      KindPicture(d, a, b, k.picture, k.middle);
      KindShade(d, a, b, sel ? 0.35f : 0.5f, 220);
      if (!sel) d->AddRectFilled(a, b, IM_COL32(10, 11, 7, int(70 * (1 - open))));
      d->PushClipRect(a, b, true);
      const float in_x = a.x + st(14);
      if (open < 0.5f) {  // the name alone
        const int from = d->VtxBuffer.Size;
        const float room = thin - st(28), h = OffTitle(nullptr, TR(k.name), st(19), ImVec2(), room, 0);
        OffTitle(d, TR(k.name), st(19), ImVec2(in_x, b.y - st(20) - h), room, kit::kCream);
        FadeFrom(d, from, std::clamp(1 - open * 2.4f, 0.0f, 1.0f));
      } else {
        const int from = d->VtxBuffer.Size;
        const float full = thin + more, room = full - st(44), left = a.x + st(22);
        const bool two = OffTwoWorlds(i);
        const float tall = st(two ? 60 : 46), bar = b.y - tall - st(12);
        const std::string about = TR(k.about);
        const float text_h = kit::WrappedHeight(f.ui, st(16.5f), about, room);
        kit::Wrapped(d, f.ui, st(16.5f), ImVec2(left, bar - st(14) - text_h), kit::kCream, about, room);
        const float line_y = bar - st(14) - text_h - st(14);
        GfxTyped(d, st(13.5f), left, line_y, kit::kGold, TR(k.line), room);
        const float cap = PanelCap(kit::GameFont::kHeadline, st(33), TR(k.name), room);
        kit::GameText(d, kit::GameFont::kHeadline, cap, ImVec2(left, line_y - st(18) - cap), kit::kCream, TR(k.name));
        // Play, or one half for each world
        const auto half = [&](float xa, float xb, kit::Button key, const std::string& go, const std::string& under, bool green) {
          const ImVec2 p(xa, b.y - tall);
          const bool on = two ? ImGui::IsMouseHoveringRect(p, ImVec2(xb, b.y)) : over;
          d->AddRectFilled(p, ImVec2(xb, b.y), on ? kit::glass::kYellowHover : green ? kit::kGreen : kit::kStamp);
          d->AddRectFilled(ImVec2(xa, b.y - st(3)), ImVec2(xb, b.y), green ? kit::kGreenShadow : IM_COL32(0, 0, 0, 70));
          const float my = b.y - (two ? st(39) : st(24)), gw = kit::Glyph(nullptr, PromptStyle(), key, KeyFor(key), ImVec2(0, 0), st(22), false);
          const float cap = PanelCap(kit::GameFont::kHeadline, st(20), go, xb - xa - gw - st(34));
          const float px = (xa + xb - kit::GameTextWidth(kit::GameFont::kHeadline, cap, go) - gw - st(10)) * 0.5f;
          kit::Glyph(d, PromptStyle(), key, KeyFor(key), ImVec2(px, my), st(22));
          kit::GameText(d, kit::GameFont::kHeadline, cap, ImVec2(px + gw + st(10), my - cap * 0.5f), kit::kCream, go);
          if (!under.empty()) {
            const float size = NpFit(f.ui, st(15), under, xb - xa - st(16));
            GfxText(d, f.ui, size, (xa + xb - kit::TextWidth(f.ui, size, under)) * 0.5f, b.y - st(14), kit::kCream, under);
          }
          return on && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
        };
        if (two) {
          const float mid = (a.x + b.x) * 0.5f;
          if (half(a.x, mid - st(1), kit::Button::kA, TR("CLASSIC"), i == kKindLarge ? TR("By day") : TR("By day, as in 2009"), true)) play = true, off_reborn_ = false;
          if (half(mid + st(1), b.x, kit::Button::kX, TR("REBORN"), TR("By night and at dawn"), false)) play = true, off_reborn_ = true;
        } else {
          half(a.x, b.x, kit::Button::kA, TR("PLAY"), "", true);
        }
        FadeFrom(d, from, std::clamp((open - 0.5f) * 2.5f, 0.0f, 1.0f));
      }
      d->PopClipRect();
      d->AddRect(a, b, sel ? kit::kStamp : IM_COL32(241, 234, 211, 60), 0, 0, sel ? st(3) : 1.0f);
    }
    if (off_kind_ != before) off_map_ = 0;

    // ---- under them: how many bots, how good they are, which map, whether they chat. Each has its button, and the mouse takes one directly.
    const float r0 = st.P(0, 578).y, r1 = st.P(0, 648).y;
    const auto part = [&](float xa, float xb, const std::string& name, kit::Button key, kit::Button key2) {
      ScenePanel(d, ImVec2(xa, r0), ImVec2(xb, r1), st.u, 214);
      const float my = r0 + st(17);
      float at = xa + st(14);
      at += kit::Glyph(d, PromptStyle(), key, KeyFor(key), ImVec2(at, my), st(18)) + st(5);
      if (key2 != key) at += kit::Glyph(d, PromptStyle(), key2, KeyFor(key2), ImVec2(at, my), st(18)) + st(5);
      GfxTyped(d, st(13), at + st(3), my, kit::kGold, name, xb - at - st(12));
    };
    const auto pick = [&](float xa, float xb, int n, int now, const auto& name) {  // the one that was clicked, or -1
      const float g = st(6), w = (xb - xa - g * float(n - 1)) / float(n);
      int got = -1;
      for (int i = 0; i < n; ++i) {
        const ImVec2 a(xa + float(i) * (w + g), r0 + st(32)), b(a.x + w, r1 - st(8));
        const bool on = i == now, over = ImGui::IsMouseHoveringRect(a, b);
        d->AddRectFilled(a, b, on ? kit::kGreen : IM_COL32(241, 234, 211, over ? 40 : 14), st(3));
        d->AddRect(a, b, on ? kit::kGreen : IM_COL32(241, 234, 211, 60), st(3), 0, 1.0f);
        const std::string t = name(i);
        const float size = NpFit(f.ui_bold, st(22.5f), t, w - st(8)), tw = kit::TextWidth(f.ui_bold, size, t);
        GfxText(d, f.ui_bold, size, (a.x + b.x - tw) * 0.5f, (a.y + b.y) * 0.5f, on ? kit::kCream : kit::glass::kInk, t);
        if (over && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) got = i;
      }
      return got;
    };
    static constexpr int kCounts[] = {24, 32, 64};
    const int count_now = off_bots_ == 24 ? 0 : off_bots_ == 64 ? 2 : 1;
    const float a0 = x0, a1 = st.P(277, 0).x, b0 = st.P(285, 0).x, b1 = st.P(663, 0).x, c0 = st.P(671, 0).x, c1 = st.P(1061, 0).x, e0 = st.P(1069, 0).x;
    part(a0, a1, TR("Bots"), kit::Button::kLB, kit::Button::kRB);
    const bool all = off_kind_ == kKindLarge;
    int next = pick(a0 + st(12), a1 - st(12), all ? 1 : 3, all ? 0 : count_now, [&](int i) { return std::to_string(all ? OffBots() : kCounts[i]); });
    if (in.prev_tab) next = std::max(0, count_now - 1);
    if (in.next_tab) next = std::min(2, count_now + 1);
    if (all) next = -1;
    if (next >= 0) off_bots_ = kCounts[next];
    part(b0, b1, TR("Skill"), kit::Button::kLT, kit::Button::kRT);
    next = pick(b0 + st(12), b1 - st(12), 4, off_skill_, [&](int i) { return std::string(TR(kSkills[i])); });
    if (in.page_up) next = std::max(0, off_skill_ - 1);
    if (in.page_down) next = std::min(3, off_skill_ + 1);
    if (next >= 0) off_skill_ = next;
    const std::vector<int> maps = OffMaps(off_kind_);
    part(c0, c1, TR("Map"), kit::Button::kY, kit::Button::kY);
    const int places = maps.size() > 1 ? int(maps.size()) + 1 : 1;
    int map_now = 0;
    for (int i = 0; i < int(maps.size()); ++i)
      if (maps[size_t(i)] == off_map_ - 1) map_now = i + 1;
    next = pick(c0 + st(12), c1 - st(12), places, map_now, [&](int i) {
      return places == 1 ? std::string(kPmMapTitles[maps[0]]) : i == 0 ? std::string(TR("All in turn")) : std::string(kPmMapTitles[maps[size_t(i - 1)]]);
    });
    if (in.y) next = (map_now + 1) % places;
    if (next >= 0) off_map_ = next && places > 1 ? maps[size_t(next - 1)] + 1 : 0;

    part(e0, x1, TR("Bot chat"), kit::Button::kStart, kit::Button::kStart);
    next = pick(e0 + st(12), x1 - st(12), 2, off_chat_ ? 1 : 0, [&](int i) { return std::string(i ? TR("On") : TR("Off")); });
    if (in.start) next = off_chat_ ? 0 : 1;
    if (next >= 0) off_chat_ = next == 1;

    if (edit || in.view) return BeginAccount(false);  // View is the soldier card's "Edit", as on the other pages
    if (in.back) return BackToMenu(kRowOffline, MainRowOf("CUSTOM MATCH"));
    if (play) OffStart();
  }
