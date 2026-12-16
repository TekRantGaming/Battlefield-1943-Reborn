// The server browser in the new UI (docs/UI-REVAMP.md; the approved mockup ui-themes/out/unified_browser.png,
// TekRantGaming, 15 Dec 2026): one list instead of the Reborn, Community and Favourites tabs, the Reborn Official
// servers pinned at its top in their own group and the community servers under them; the filters in a column at the
// left (the style, what to show, the region, and LAN and Direct connect, elsewhere); the chosen server on a card at the
// right with Join and Save. Dark film glass, as the pause. Included into GameMenu (game_menu.cpp), after
// game_menu_browser.inc, whose state, favourites, LAN scan, Direct connect panel and joining it uses.

  bool browser_fav_only_ = false;      // Show: favourites only
  bool browser_events_only_ = false;   // Show: events only (the Christmas Event's servers)
  bool browser_on_filters_ = false;    // a controller's focus in the filter column (left and right move it)
  int browser_filter_row_ = 0;

  // The unified list: through the filters and the search; Reborn Official first (ours: official and not a promoted
  // community one), then the rest; each group the busiest first (or the nearest), one not updated yet last.
  std::vector<ServerInfo> UnifiedServers(const std::vector<ServerInfo>& all, int& official_n) {
    const std::vector<std::string> favs = Favourites();
    const std::string search = Lower(browser_search_);
    std::vector<ServerInfo> out;
    for (const ServerInfo& sv : all) {
      if (browser_event_ == kEventClassic && sv.RebornOperations()) continue;
      if (browser_event_ == kEventReborn && !sv.RebornOperations()) continue;
      if (browser_events_only_ && !sv.christmas) continue;
      if (browser_fav_only_ && std::find(favs.begin(), favs.end(), ServerKey(sv)) == favs.end()) continue;
      if (browser_has_players_ && sv.players <= 0) continue;
      if (browser_not_full_ && sv.max_players > 0 && sv.players >= sv.max_players) continue;
      if (!browser_region_.empty() && sv.region != browser_region_) continue;
      if (browser_size_ && SizeOf(sv) != browser_size_) continue;
      if (!search.empty() && Lower(sv.name + " " + sv.map).find(search) == std::string::npos) continue;
      out.push_back(sv);
    }
    std::stable_sort(out.begin(), out.end(), [this](const ServerInfo& p, const ServerInfo& q) {
      if (p.Reborn() != q.Reborn()) return p.Reborn();
      if (p.needs_update != q.needs_update) return !p.needs_update;
      if (sort_by_ping_) {
        const int a = p.ping_ms < 0 ? 1 << 20 : p.ping_ms, b = q.ping_ms < 0 ? 1 << 20 : q.ping_ms;
        if (a != b) return a < b;
      }
      if (p.players != q.players) return p.players > q.players;
      return p.bots > q.bots;
    });
    official_n = int(std::count_if(out.begin(), out.end(), [](const ServerInfo& s) { return s.Reborn(); }));
    return out;
  }

  // Signal bars for a ping (green to red), `at` their left and middle; their width.
  float NewPingBars(ImDrawList* d, const Stage& st, ImVec2 at, int ping_ms) {
    const int bars = ping_ms < 0 ? 0 : ping_ms < 60 ? 4 : ping_ms < 100 ? 3 : ping_ms < 160 ? 2 : 1;
    const ImU32 on = bars >= 3 ? kit::film::kGreen : bars == 2 ? kit::glass::kYellow : kit::film::kRedText;
    for (int k = 0; k < 4; ++k) {
      const float h = st(3.5f) + st(2.4f) * k, x = at.x + k * st(4.3f);
      d->AddRectFilled(ImVec2(x, at.y + st(6) - h), ImVec2(x + st(2.8f), at.y + st(6)), k < bars ? on : IM_COL32(255, 255, 255, 40),
                       st(0.6f));
    }
    return st(4.3f) * 4;
  }

  // One entry of the filter column.
  struct BrowserFilter {
    int kind;  // 0 a style button, 1 a check, 2 a region, 3 elsewhere
    int value;
    std::string label, right;
    bool on;
  };

  void BrowserNewUi(ImDrawList* d, ImGuiIO& io, Input in) {
    namespace fm = kit::film;
    NotePage("server browser");
    UpdateTick();
    const Stage st = StageOf(io);
    const kit::Fonts& f = kit::GetFonts();
    const ImVec2 sz = io.DisplaySize;
    MenuBackdrop(d, sz, st);
    d->AddRectFilled(ImVec2(0, 0), sz, IM_COL32(18, 15, 12, 120));  // the film's scene: the backdrop dimmed under dark glass
    list_.WantPings();
    bool online_ok = false;
    const std::string status = OnlineStatus(online_ok);
    const bool edit = MenuChrome(d, io, st, status, online_ok);
    // The server type page (game_menu_modes.inc) opens this with a kind; its Christmas Event is the Events only filter here.
    if (browser_event_ == kEventChristmas) browser_event_ = kEventAll, browser_events_only_ = true;
    if (browser_event_ != kEventClassic && browser_event_ != kEventReborn) browser_event_ = kEventAll;
    if (browser_tab_ == kTabCommunity || browser_tab_ == kTabFavourites) browser_tab_ = kTabOfficial;
    const bool direct = browser_tab_ == kTabDirect, lan = browser_tab_ == kTabLan;
    // ---- the search box's keyboard: letters into it; Enter or Esc out of it
    if (browser_typing_ && !direct) {
      ImGuiContext& g = *ImGui::GetCurrentContext();
      g.PlatformImeData.WantTextInput = true;
      g.PlatformImeData.ViewportId = ImGui::GetMainViewport()->ID;
      for (int i = 0; i < io.InputQueueCharacters.Size; ++i) {
        const ImWchar c = io.InputQueueCharacters[i];
        if (c >= 32 && c < 127 && browser_search_.size() < 40) browser_search_ += char(c), row_ = 0, scroll_ = 0;
      }
      if (ImGui::IsKeyPressed(ImGuiKey_Backspace) && !browser_search_.empty()) browser_search_.pop_back(), row_ = 0;
      if (in.accept || in.back) browser_typing_ = false;
      in.accept = in.back = in.left = in.right = in.x = in.y = in.prev_tab = in.next_tab = false;
    }
    // LB and RB: the style (All, Classic, Reborn Operations)
    if (!direct && (in.prev_tab || in.next_tab)) {
      static const int kStyles[3] = {kEventAll, kEventClassic, kEventReborn};
      int at = browser_event_ == kEventClassic ? 1 : browser_event_ == kEventReborn ? 2 : 0;
      at = (at + (in.next_tab ? 1 : 2)) % 3;
      browser_event_ = kStyles[at], row_ = 0, scroll_ = 0;
      if (lan) browser_tab_ = kTabOfficial;
    }
    const std::vector<ServerInfo> all = list_.servers();
    if (lan) LanScanTick(in.x && !browser_on_filters_);
    const std::vector<ServerInfo> lan_found = LanServers();
    int official_n = 0;
    const std::vector<ServerInfo> unified = UnifiedServers(all, official_n);
    const std::vector<ServerInfo>& servers = lan ? lan_found : unified;
    if (lan) official_n = 0;
    const int christmas_n = int(std::count_if(all.begin(), all.end(), [](const ServerInfo& s) { return s.christmas; }));

    // ---- the prompts (first: a click on one is that button's press for the rest of the frame)
    std::vector<Cue> cues;
    if (direct && direct_keys_)
      cues = {{kit::Button::kA, TR("TYPE")}, {kit::Button::kX, TR("DELETE")}, {kit::Button::kStart, TR("CONNECT"), "Enter"},
              {kit::Button::kB, TR("DONE TYPING")}};
    else if (direct)
      cues = {{kit::Button::kA, TR("TYPE")}, {kit::Button::kStart, TR("CONNECT"), "Enter"}, {kit::Button::kB, TR("BACK")}};
    else if (browser_on_filters_)
      cues = {{kit::Button::kA, TR("CHOOSE")}, {kit::Button::kB, TR("THE LIST")}};
    else
      cues = {{kit::Button::kA, TR("JOIN")}, {kit::Button::kX, TR("REFRESH")}, {kit::Button::kY, TR("SAVE")},
              {kit::Button::kLB, TR("STYLE")}, {kit::Button::kDpad, TR("FILTERS"), "Left"}, {kit::Button::kB, TR("BACK")}};
    Prompts(d, st, st.P(43, 670), cues, in, 14);

    // ---- the filter column
    const ImVec2 fa = st.P(43, 91), fb = st.P(243, 659);
    kit::FilmGlass(d, fa, fb, st.u);
    std::vector<BrowserFilter> items;
    std::vector<std::string> regions;
    for (const ServerInfo& sv : all)
      if (!sv.region.empty() && std::find(regions.begin(), regions.end(), sv.region) == regions.end()) regions.push_back(sv.region);
    std::sort(regions.begin(), regions.end());
    if (!browser_region_.empty() && std::find(regions.begin(), regions.end(), browser_region_) == regions.end()) browser_region_.clear();
    std::vector<int> sizes;
    for (const ServerInfo& sv : all)
      if (std::find(sizes.begin(), sizes.end(), SizeOf(sv)) == sizes.end()) sizes.push_back(SizeOf(sv));
    std::sort(sizes.begin(), sizes.end());
    if (browser_size_ && std::find(sizes.begin(), sizes.end(), browser_size_) == sizes.end()) browser_size_ = 0;
    const bool listing = !lan && !direct;
    items.push_back({0, kEventAll, TR("All"), "", browser_event_ == kEventAll && listing});
    items.push_back({0, kEventClassic, TR("Classic"), "", browser_event_ == kEventClassic && listing});
    items.push_back({0, kEventReborn, TR("Reborn Ops"), "", browser_event_ == kEventReborn && listing});
    items.push_back({1, 0, TR("Has room"), "", browser_not_full_});
    items.push_back({1, 1, TR("Has players"), "", browser_has_players_});
    items.push_back({1, 2, TR("Events only"), christmas_n ? std::to_string(christmas_n) : "", browser_events_only_});
    items.push_back({1, 3, TR("Favourites only"), "", browser_fav_only_});
    if (!sizes.empty() && sizes.back() > 24)
      items.push_back({1, 4,
                       browser_size_ ? TRF("Size: {}", browser_size_ == 24 ? std::string(TR("24 or less")) : std::to_string(browser_size_))
                                     : std::string(TR("Size: all")),
                       "", browser_size_ != 0});
    if (!regions.empty()) {
      items.push_back({2, -1, TR("All regions"), "", browser_region_.empty()});
      for (int r = 0; r < int(regions.size()) && r < 6; ++r) {
        const Region* reg = FindRegion(regions[size_t(r)]);
        items.push_back({2, r, reg ? reg->name : regions[size_t(r)], "", browser_region_ == regions[size_t(r)]});
      }
    }
    items.push_back({3, kTabLan, TR("LAN"), lan ? std::to_string(lan_found.size()) : "", lan});
    items.push_back({3, kTabDirect, TR("Direct connect"), TR("IP"), direct});
    const int nf = int(items.size());
    browser_filter_row_ = std::clamp(browser_filter_row_, 0, nf - 1);
    int filter_pick = -1;
    {
      float y = fa.y + st(12);
      const float x0 = fa.x + st(12), x1 = fb.x - st(12);
      auto section = [&](const char* name) {
        kit::PixelText(d, f.ui, st(10.5f), ImVec2(x0 + st(2), y), fm::kText3, TR(name));
        y += st(17);
      };
      int i = 0;
      section(N_("Style"));
      {  // the three style buttons, side by side
        const float w = (x1 - x0 - st(4)) / 3;
        for (int k = 0; k < 3; ++k, ++i) {
          const BrowserFilter& it = items[size_t(i)];
          const ImVec2 a(x0 + k * (w + st(2)), y), b(a.x + w, y + st(26));
          const bool hover = ImGui::IsMouseHoveringRect(a, b), focus = browser_on_filters_ && browser_filter_row_ == i;
          d->AddRectFilled(a, b, it.on ? IM_COL32(245, 241, 230, 240) : hover ? fm::kRowHover : fm::kRow, st(3));
          if (focus) d->AddRect(a, b, kit::glass::kYellow, st(3), 0, st(1.5f));
          float s = st(12);
          if (const float tw = kit::TextWidth(f.ui_bold, s, it.label); tw > w - st(8)) s *= (w - st(8)) / tw;
          const float tw = kit::TextWidth(f.ui_bold, s, it.label);
          kit::PixelText(d, f.ui_bold, s, ImVec2((a.x + b.x - tw) * 0.5f, (a.y + b.y) * 0.5f - s * 0.64f),
                         it.on ? kit::glass::kInk : fm::kText, it.label.c_str());
          if (hover && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) filter_pick = i;
        }
        y += st(26) + st(12);
      }
      auto row = [&](bool radio) {
        const BrowserFilter& it = items[size_t(i)];
        const ImVec2 a(x0, y), b(x1, y + st(27));
        const bool hover = ImGui::IsMouseHoveringRect(a, b), focus = browser_on_filters_ && browser_filter_row_ == i;
        if (focus) kit::SelectedRow(d, a, b, st.u, true);
        else if (hover || it.on) d->AddRectFilled(a, b, it.on ? fm::kRow : fm::kRowHover, st(3));
        kit::PixelText(d, f.ui_bold, st(13), ImVec2(a.x + st(10), (a.y + b.y) * 0.5f - st(8.5f)), fm::kText, it.label.c_str());
        const ImVec2 c(b.x - st(16), (a.y + b.y) * 0.5f);
        if (it.kind == 3) {  // elsewhere: its count or IP, no box
          if (!it.right.empty()) {
            const float w = kit::TextWidth(f.ui, st(10.5f), it.right);
            kit::PixelText(d, f.ui, st(10.5f), ImVec2(b.x - st(10) - w, c.y - st(7)), fm::kText3, it.right.c_str());
          }
          if (it.on) d->AddRectFilled(ImVec2(a.x, a.y + st(5)), ImVec2(a.x + st(2.5f), b.y - st(5)), kit::glass::kYellow);
        } else if (radio) {
          d->AddCircle(c, st(6), it.on ? kit::glass::kYellow : fm::kText3, 16, st(1.3f));
          if (it.on) d->AddCircleFilled(c, st(3.3f), kit::glass::kYellow, 16);
        } else {
          const ImVec2 q0(c.x - st(6.5f), c.y - st(6.5f)), q1(c.x + st(6.5f), c.y + st(6.5f));
          if (it.on) {
            d->AddRectFilled(q0, q1, kit::glass::kYellow, st(2));
            d->AddLine(ImVec2(q0.x + st(3), c.y), ImVec2(c.x - st(1), q1.y - st(3.5f)), kit::glass::kInk, st(1.6f));
            d->AddLine(ImVec2(c.x - st(1), q1.y - st(3.5f)), ImVec2(q1.x - st(3), q0.y + st(3.5f)), kit::glass::kInk, st(1.6f));
          } else {
            d->AddRect(q0, q1, fm::kText3, st(2), 0, st(1.3f));
          }
          if (!it.right.empty()) {
            const float w = kit::TextWidth(f.ui, st(10.5f), it.right);
            kit::PixelText(d, f.ui, st(10.5f), ImVec2(q0.x - st(8) - w, c.y - st(7)), fm::kText3, it.right.c_str());
          }
        }
        if (hover && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) filter_pick = i;
        y += st(28);
        ++i;
      };
      section(N_("Show"));
      while (i < nf && items[size_t(i)].kind == 1) row(false);
      if (i < nf && items[size_t(i)].kind == 2) {
        y += st(8);
        section(N_("Region"));
        while (i < nf && items[size_t(i)].kind == 2) row(true);
      }
      y = std::max(y + st(8), fb.y - st(12) - st(17) - st(28) * 2);
      section(N_("Elsewhere"));
      while (i < nf) row(false);
    }
    if (browser_on_filters_ && !browser_typing_) {
      if (in.up) browser_filter_row_ = (browser_filter_row_ + nf - 1) % nf;
      if (in.down) browser_filter_row_ = (browser_filter_row_ + 1) % nf;
      if (browser_filter_row_ < 3 && (in.left || in.right))  // along the style buttons
        browser_filter_row_ = (browser_filter_row_ + (in.right ? 1 : 2)) % 3;
      else if (in.right && !direct)
        browser_on_filters_ = false;
      if (in.accept) filter_pick = browser_filter_row_;
      if (in.back) browser_on_filters_ = false, in.back = false;
      in.up = in.down = in.accept = in.x = in.y = in.left = in.right = false;
    } else if (in.left && !direct && !browser_typing_) {
      browser_on_filters_ = true;
      in.left = false;
    }
    if (filter_pick >= 0) {
      const BrowserFilter& it = items[size_t(filter_pick)];
      browser_filter_row_ = filter_pick;
      if (it.kind == 0) {
        browser_event_ = it.value, browser_tab_ = kTabOfficial;
      } else if (it.kind == 1) {
        if (it.value == 0) browser_not_full_ = !browser_not_full_;
        else if (it.value == 1) browser_has_players_ = !browser_has_players_;
        else if (it.value == 2) browser_events_only_ = !browser_events_only_;
        else if (it.value == 3) browser_fav_only_ = !browser_fav_only_;
        else if (it.value == 4) {
          const auto at = std::find(sizes.begin(), sizes.end(), browser_size_);
          browser_size_ = !browser_size_ ? sizes.front() : at == sizes.end() || at + 1 == sizes.end() ? 0 : *(at + 1);
        }
        if (!listing) browser_tab_ = kTabOfficial;
      } else if (it.kind == 2) {
        browser_region_ = it.value < 0 ? std::string() : regions[size_t(it.value)];
        if (!listing) browser_tab_ = kTabOfficial;
      } else {
        browser_tab_ = browser_tab_ == it.value ? kTabOfficial : it.value;
        direct_keys_ = false;
        if (browser_tab_ == kTabDirect) browser_on_filters_ = false;
      }
      row_ = 0, scroll_ = 0, browser_typing_ = false;
      if ((browser_tab_ == kTabDirect) != direct || (browser_tab_ == kTabLan) != lan) return;  // the next frame draws the other panel
    }

    MenuFoot(d, st);
    const ImVec2 ma = st.P(262, 91), mb = st.P(893, 659), pa = st.P(912, 91), pb = st.P(1237, 659);
    if (direct) {
      DirectPanel(d, io, st, in, ma, mb, pa, pb);
      if (edit || in.view) BeginAccount(false);
      return;
    }

    // ---- the list
    kit::FilmGlass(d, ma, mb, st.u);
    {  // the search box, the event pill and the sort, along its top
      const ImVec2 s0(ma.x + st(12), ma.y + st(12)), s1(ma.x + st(262), ma.y + st(40));
      const bool typing = browser_typing_;
      d->AddRectFilled(s0, s1, typing ? IM_COL32(255, 255, 255, 30) : IM_COL32(255, 255, 255, 14), st(14));
      d->AddRect(s0, s1, typing ? kit::glass::kYellow : fm::kEdge, st(14), 0, typing ? st(1.5f) : 1.0f);
      const ImVec2 mc(s0.x + st(15), (s0.y + s1.y) * 0.5f - st(1));
      d->AddCircle(mc, st(4), fm::kText3, 16, st(1.4f));
      d->AddLine(ImVec2(mc.x + st(3), mc.y + st(3)), ImVec2(mc.x + st(6.5f), mc.y + st(6.5f)), fm::kText3, st(1.6f));
      const std::string shown = browser_search_.empty() ? (typing ? "" : TR("Search servers or maps")) : browser_search_;
      const ImVec2 tp(s0.x + st(27), (s0.y + s1.y) * 0.5f - st(8.3f));
      kit::PixelText(d, f.ui, st(12.5f), tp, browser_search_.empty() ? fm::kText3 : fm::kText, shown.c_str());
      if (typing && std::fmod(ImGui::GetTime(), 1.0) < 0.6) {
        const float x = tp.x + kit::TextWidth(f.ui, st(12.5f), browser_search_) + st(1);
        d->AddRectFilled(ImVec2(x, s0.y + st(7)), ImVec2(x + st(1.3f), s1.y - st(7)), fm::kText);
      }
      bool cleared = false;
      if (!browser_search_.empty()) {
        const ImVec2 x0(s1.x - st(26), s0.y), x1 = s1;
        const ImVec2 c((x0.x + x1.x) * 0.5f, (x0.y + x1.y) * 0.5f);
        d->AddLine(ImVec2(c.x - st(3.5f), c.y - st(3.5f)), ImVec2(c.x + st(3.5f), c.y + st(3.5f)), fm::kText2, st(1.5f));
        d->AddLine(ImVec2(c.x - st(3.5f), c.y + st(3.5f)), ImVec2(c.x + st(3.5f), c.y - st(3.5f)), fm::kText2, st(1.5f));
        cleared = ImGui::IsMouseHoveringRect(x0, x1) && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
      }
      if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) browser_typing_ = ImGui::IsMouseHoveringRect(s0, s1) && !cleared;
      if (cleared) browser_search_.clear(), row_ = 0, scroll_ = 0;
      const float x = s1.x + st(10);
      if (christmas_n > 0 && !lan) {  // the event on now: a click shows only its servers
        const std::string t = TR("Christmas Event");
        const std::string more = christmas_n == 1 ? TRF("on now \xC2\xB7 {} server", christmas_n) : TRF("on now \xC2\xB7 {} servers", christmas_n);
        const float w = st(20) + kit::TextWidth(f.ui_bold, st(12), t) + st(6) + kit::TextWidth(f.ui, st(11.5f), more) + st(14);
        const ImVec2 e0(x, s0.y), e1(x + w, s1.y);
        const bool hover = ImGui::IsMouseHoveringRect(e0, e1);
        d->AddRectFilled(e0, e1, browser_events_only_ ? IM_COL32(46, 125, 79, 200) : IM_COL32(46, 125, 79, hover ? 120 : 80), st(14));
        d->AddRect(e0, e1, IM_COL32(111, 207, 138, 160), st(14), 0, 1.0f);
        d->AddCircleFilled(ImVec2(e0.x + st(12), (e0.y + e1.y) * 0.5f), st(3), fm::kGreen);
        kit::PixelText(d, f.ui_bold, st(12), ImVec2(e0.x + st(20), (e0.y + e1.y) * 0.5f - st(8)), fm::kText, t.c_str());
        kit::PixelText(d, f.ui, st(11.5f), ImVec2(e0.x + st(26) + kit::TextWidth(f.ui_bold, st(12), t), (e0.y + e1.y) * 0.5f - st(7.6f)),
                       fm::kText, more.c_str());
        if (hover && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) browser_events_only_ = !browser_events_only_, row_ = 0, scroll_ = 0;
      }
      {  // the sort, at the right
        const std::string t = sort_by_ping_ ? TR("Sort: ping") : TR("Sort: players");
        const float w = kit::TextWidth(f.ui_bold, st(12), t) + st(24);
        const ImVec2 o0(mb.x - st(12) - w, s0.y), o1(mb.x - st(12), s1.y);
        const bool hover = ImGui::IsMouseHoveringRect(o0, o1);
        d->AddRectFilled(o0, o1, hover ? fm::kRowHover : fm::kRow, st(14));
        kit::PixelText(d, f.ui_bold, st(12), ImVec2(o0.x + st(12), (o0.y + o1.y) * 0.5f - st(8)), fm::kText, t.c_str());
        if (hover && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) sort_by_ping_ = !sort_by_ping_, row_ = 0, scroll_ = 0;
      }
    }
    // the column heads
    const float c_thumb = st(10), c_name = st(96), c_players = st(486), c_flag = st(508), c_ping = st(568);
    {
      const float hy = ma.y + st(50);
      auto head = [&](const char* t, float x, bool right) {
        const float w = right ? kit::TextWidth(f.ui, st(10.5f), TR(t)) : 0;
        kit::PixelText(d, f.ui, st(10.5f), ImVec2(ma.x + x - w, hy), fm::kText3, TR(t));
      };
      head(N_("Server"), c_name, false);
      head(N_("Players"), c_players, true);
      head(N_("Region"), c_flag, false);
      head(N_("Ping"), mb.x - ma.x - st(14), true);
    }
    const float top = ma.y + st(68), bottom = mb.y - st(10);
    const float rh = st(45), gh = st(26);
    const int n = int(servers.size());
    if (n && !browser_on_filters_) {
      if (in.up) row_ = (row_ + n - 1) % n;
      if (in.down) row_ = (row_ + 1) % n;
    }
    row_ = std::clamp(row_, 0, std::max(0, n - 1));
    // The rows' places: each group's head (Reborn Official, Community) before its first row.
    const bool groups = !lan && n > 0;
    auto row_top = [&](int i) {
      float y = groups ? gh : 0;
      y += float(i) * rh;
      if (groups && official_n > 0 && official_n < n && i >= official_n) y += gh + st(6);
      return y;
    };
    const float rows_h = n ? row_top(n - 1) + rh : 0;
    const float area = bottom - top;
    if (ImGui::IsMouseHoveringRect(ImVec2(ma.x, top), mb) && io.MouseWheel != 0) scroll_ -= io.MouseWheel * rh * 2;
    if ((in.up || in.down) && n) {
      const float ry = row_top(row_) - (row_ == 0 || row_ == official_n ? gh : 0), rb = row_top(row_) + rh;
      if (ry < scroll_) scroll_ = ry;
      if (rb > scroll_ + area) scroll_ = rb - area;
    }
    scroll_ = std::clamp(scroll_, 0.0f, std::max(0.0f, rows_h - area));
    d->PushClipRect(ImVec2(ma.x, top), ImVec2(mb.x, bottom), true);
    const float lx0 = ma.x + st(8), lx1 = mb.x - st(8);
    if (groups && official_n > 0) {  // the official group: warm red glass with a red edge, under its rows
      const float y0 = top - scroll_, y1 = top + row_top(official_n - 1) + rh - scroll_ + st(4);
      d->AddRectFilled(ImVec2(lx0, y0), ImVec2(lx1, y1), IM_COL32(120, 36, 30, 60), st(5));
      d->AddRectFilled(ImVec2(lx0, y0), ImVec2(lx0 + st(2.5f), y1), kit::glass::kRed, st(5), ImDrawFlags_RoundCornersLeft);
    }
    auto group_head = [&](float y, const std::string& name, int count, bool ours) {
      float x = lx0 + st(12);
      if (ours) d->AddRectFilled(ImVec2(x, y + st(8)), ImVec2(x + st(7), y + st(18)), kit::glass::kYellow), x += st(13);
      const float s = ours ? st(13.5f) : st(12);
      kit::PixelText(d, f.ui_bold, s, ImVec2(x, y + (ours ? st(4) : st(6))), ours ? fm::kText : fm::kText2, name.c_str());
      x += kit::TextWidth(f.ui_bold, s, name) + st(8);
      const std::string c = count == 1 ? TRF("{} server", count) : TRF("{} servers", count);
      kit::PixelText(d, f.ui, st(10.5f), ImVec2(x, y + st(7)), fm::kText3, c.c_str());
      if (!ours)
        d->AddRectFilled(ImVec2(x + kit::TextWidth(f.ui, st(10.5f), c) + st(10), y + st(14)), ImVec2(lx1 - st(10), y + st(15)), fm::kRule);
    };
    if (groups) {
      if (official_n > 0) group_head(top - scroll_, TR("1943 Reborn Official"), official_n, true);
      if (official_n < n) group_head(top + row_top(official_n) - gh - scroll_, TR("Community"), n - official_n, false);
    }
    int clicked = -1;
    bool join = false;
    for (int i = 0; i < n; ++i) {
      const ServerInfo& sv = servers[size_t(i)];
      const float y = top + row_top(i) - scroll_;
      if (y + rh < top || y > bottom) continue;
      const ImVec2 r0(lx0 + st(2), y + st(1)), r1(lx1 - st(2), y + rh - st(1));
      const bool sel = i == row_;
      const bool hover = ImGui::IsMouseHoveringRect(r0, r1) && ImGui::IsMouseHoveringRect(ImVec2(ma.x, top), ImVec2(mb.x, bottom));
      const bool full = sv.Full();
      if (sel) {
        d->AddRectFilled(r0, r1, IM_COL32(242, 194, 48, 26), st(4));
        d->AddRect(r0, r1, kit::glass::kYellow, st(4), 0, browser_on_filters_ ? 1.0f : st(1.4f));
      } else if (hover) {
        d->AddRectFilled(r0, r1, IM_COL32(255, 255, 255, 14), st(4));
      }
      const ImU32 ink = sv.needs_update ? fm::kText3 : full ? fm::kText2 : fm::kText;
      // the map's picture, a small print
      const ImVec2 t0(lx0 + c_thumb, y + st(5)), t1(t0.x + st(70), y + rh - st(5));
      d->PushClipRect(t0, t1, true);
      MapPicture(d, st.u * 0.6f, t0, t1, sv.map);
      d->PopClipRect();
      d->AddRect(t0, t1, IM_COL32(255, 255, 255, 40), 0, 0, 1.0f);
      // the name (scrolling while chosen or hovered, when longer than its room), the lock, the event tag
      const float nx = ma.x + c_name, nroom = ma.x + c_players - st(60) - nx;
      const std::string tag = sv.christmas ? std::string(TR("Christmas event")) : sv.needs_update ? std::string(TR("Needs update")) : "";
      const float tag_w = tag.empty() ? 0 : kit::TextWidth(f.ui_bold, st(8.5f), tag) + st(10) + st(6);
      const float lock_w = sv.locked ? st(13) : 0;
      const float room = nroom - tag_w - lock_w;
      const float nw = kit::TextWidth(f.ui_bold, st(13.5f), sv.name);
      float shift = 0;
      if (((hover && mouse_last_) || (sel && !hover)) && nw > room) {
        static int marquee_row = -1;
        static double marquee_at = 0;
        const int key = int(std::hash<std::string>{}(sv.name) & 0x7FFFFFFF);
        if (marquee_row != key) marquee_row = key, marquee_at = ImGui::GetTime();
        const double over = double(nw - room), speed = double(st(40)), rest = 1.0, run = over / speed;
        const double t = std::fmod(ImGui::GetTime() - marquee_at, 2 * (rest + run));
        const double s = t < rest ? 0.0 : t < rest + run ? (t - rest) / run : t < 2 * rest + run ? 1.0 : 1.0 - (t - 2 * rest - run) / run;
        shift = float(s * over);
      }
      d->PushClipRect(ImVec2(nx, std::max(y, top)), ImVec2(nx + std::min(nw, room), std::min(y + rh, bottom)), true);
      kit::PixelText(d, f.ui_bold, st(13.5f), ImVec2(nx - shift, y + st(5)), ink, sv.name.c_str());
      d->PopClipRect();
      float ax = nx + std::min(nw, room) + st(6);
      if (sv.locked) {  // a padlock: a password asked for on joining
        const float cy = y + st(14);
        d->AddRectFilled(ImVec2(ax, cy - st(1)), ImVec2(ax + st(8), cy + st(5)), fm::kText2, st(1));
        d->PathArcTo(ImVec2(ax + st(4), cy - st(1)), st(2.6f), 3.14159265f, 6.2831853f, 10);
        d->PathStroke(fm::kText2, 0, st(1.3f));
        ax += lock_w;
      }
      if (!tag.empty()) {
        const ImVec2 g0(ax, y + st(7)), g1(ax + tag_w - st(6), y + st(20));
        d->AddRectFilled(g0, g1, sv.christmas ? fm::kEvent : kit::glass::kRed, st(2));
        kit::PixelText(d, f.ui_bold, st(8.5f), ImVec2(g0.x + st(5), g0.y + st(1.2f)), IM_COL32(255, 255, 255, 240), tag.c_str());
      }
      {  // the second line: its kind, then the map and the next one, the bots
        float x = nx;
        const float ly = y + st(25);
        const bool reborn = sv.RebornOperations();
        d->AddRectFilled(ImVec2(x, ly + st(4)), ImVec2(x + st(5), ly + st(9)), reborn ? fm::kCyan : kit::glass::kYellow, st(1));
        x += st(9);
        const std::string kind = reborn ? TR("Reborn Ops") : TR("Classic");
        kit::PixelText(d, f.ui_bold, st(10.5f), ImVec2(x, ly), fm::kText2, kind.c_str());
        x += kit::TextWidth(f.ui_bold, st(10.5f), kind) + st(12);
        std::string line = sv.map.empty() ? "Wake Island" : sv.map;
        if (!sv.next_map.empty()) line += " \xE2\x86\x92 " + sv.next_map;
        if (sv.bots > 0) line += " \xC2\xB7 " + (sv.bots == 1 ? TRF("{} bot", sv.bots) : TRF("{} bots", sv.bots));
        if (sv.Tick() >= 60) line += " \xC2\xB7 " + fmt::format("{} Hz", sv.Tick());
        d->PushClipRect(ImVec2(x, std::max(y, top)), ImVec2(ma.x + c_players - st(60), std::min(y + rh, bottom)), true);
        kit::PixelText(d, f.ui, st(10.5f), ImVec2(x, ly), fm::kText2, line.c_str());
        d->PopClipRect();
      }
      {  // the players: "29/32" and a bar under, the queue after
        const std::string big = std::to_string(sv.players), of_max = fmt::format("/{}", sv.max_players);
        const float bw = kit::TextWidth(f.ui_bold, st(15), big), sw = kit::TextWidth(f.ui, st(10), of_max);
        const float right = ma.x + c_players;
        kit::PixelText(d, f.ui_bold, st(15), ImVec2(right - sw - st(2) - bw, y + st(4)), full ? fm::kRedText : ink, big.c_str());
        kit::PixelText(d, f.ui, st(10), ImVec2(right - sw, y + st(10)), fm::kText3, of_max.c_str());
        const ImVec2 b0(right - st(50), y + st(30)), b1(right, y + st(32.5f));
        d->AddRectFilled(b0, b1, IM_COL32(255, 255, 255, 30), st(1));
        const float fill = sv.max_players > 0 ? std::clamp(float(sv.players) / float(sv.max_players), 0.0f, 1.0f) : 0.0f;
        if (fill > 0) d->AddRectFilled(b0, ImVec2(b0.x + (b1.x - b0.x) * fill, b1.y), full ? fm::kRedText : kit::glass::kYellow, st(1));
        if (sv.queue > 0)
          kit::PixelText(d, f.ui_bold, st(9), ImVec2(right - st(50), y + st(34)), fm::kRedText, TRF("+{} waiting", sv.queue).c_str());
      }
      {  // the region's flag, and the ping
        const Region* r = FindRegion(sv.region);
        const ImVec2 f0(ma.x + c_flag, y + rh * 0.5f - st(7));
        if (r) DrawFlag(d, r->country, f0, ImVec2(f0.x + st(20), f0.y + st(14)));
        else kit::PixelText(d, f.ui, st(11), ImVec2(f0.x + st(4), f0.y), fm::kText3, "?");
        if (r && hover && ImGui::IsMouseHoveringRect(f0, ImVec2(f0.x + st(20), f0.y + st(14)))) ImGui::SetTooltip("%s", r->name);
        NewPingBars(d, st, ImVec2(ma.x + c_ping - st(24), y + rh * 0.5f), sv.ping_ms);
        const std::string p = sv.ping_ms < 0 ? "?" : std::to_string(sv.ping_ms);
        const float pw = kit::TextWidth(f.ui_bold, st(12.5f), p);
        kit::PixelText(d, f.ui_bold, st(12.5f), ImVec2(mb.x - st(14) - pw, y + rh * 0.5f - st(8.5f)), ink, p.c_str());
      }
      if (hover && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        const double now = ImGui::GetTime();
        if (browser_click_row_ == i && now - browser_click_at_ < 0.45) join = true;  // a double click
        browser_click_row_ = i, browser_click_at_ = now, clicked = i;
        browser_on_filters_ = false;
      }
    }
    d->PopClipRect();
    if (clicked >= 0) row_ = clicked;
    if (!n) {
      std::string why;
      if (lan)
        why = TR("No match found on your network yet: it is asked every 3 seconds. A friend hosts one with Create Private "
                 "Match, Network type LAN; their PC's firewall has to let the game answer.");
      else if (!online_ok) why = TR("The server list is not reachable right now. It is tried again every few seconds.");
      else if (!browser_search_.empty()) why = TRF("Nothing matches \"{}\".", browser_search_);
      else if (browser_fav_only_)
        why = TRF("No favourites yet. {} on a server keeps it here.", device_ == Device::kKeyboard ? KeyFor(kit::Button::kY) : "Y");
      else if (browser_has_players_ || browser_not_full_ || browser_size_ || !browser_region_.empty() || browser_events_only_ ||
               browser_event_ != kEventAll)
        why = TR("No server passes the filters. Switch one off.");
      else
        why = TR("No server right now. The list refreshes every 5 seconds.");
      kit::Wrapped(d, kit::BodyFont(), st(13), ImVec2(ma.x + st(24), top + st(16)), fm::kText2, why, mb.x - ma.x - st(48));
    }
    if (const ServerNotice notice = list_.notice(); notice.active() && !lan && own_backend_.empty()) {  // maintenance
      const float nw = mb.x - ma.x - st(40);
      const std::string title = TRF("Servers closed \xC2\xB7 {}", notice.title);
      const float th = kit::WrappedHeight(kit::BodyFont(), st(13), notice.text, nw - st(24));
      const ImVec2 n0(ma.x + st(20), top + st(10)), n1(mb.x - st(20), top + st(10) + st(18) + st(26) + th + st(16));
      kit::Glass(d, n0, n1, st.u);
      d->AddRectFilled(n0, ImVec2(n0.x + st(3), n1.y), kit::glass::kRed);
      kit::PixelText(d, f.ui_bold, st(15), ImVec2(n0.x + st(20), n0.y + st(14)), kit::glass::kRed, title.c_str());
      kit::Wrapped(d, kit::BodyFont(), st(13), ImVec2(n0.x + st(20), n0.y + st(18) + st(26)), kit::glass::kInk, notice.text, nw - st(24));
    }
    if (ImGui::GetTime() - browser_note_at_ < 2.5) {
      const std::string note = Sentence(browser_note_);
      const float w = kit::TextWidth(f.ui_bold, st(11.5f), note) + st(24);
      const ImVec2 n0((ma.x + mb.x - w) * 0.5f, mb.y - st(40)), n1(n0.x + w, mb.y - st(16));
      kit::Plate(d, n0, n1, st.u);
      kit::PixelText(d, f.ui_bold, st(11.5f), ImVec2(n0.x + st(12), n0.y + st(4)), kit::glass::kOnPlate, note.c_str());
    }

    // ---- the chosen server's card
    kit::FilmGlass(d, pa, pb, st.u);
    const ServerInfo* sv = n ? &servers[size_t(row_)] : nullptr;
    const std::string map = sv && !sv->map.empty() ? sv->map : "Wake Island";
    const ImVec2 p1(pb.x, pa.y + st(170));
    d->PushClipRect(pa, p1, true);
    MapPicture(d, st.u, pa, p1, map);
    d->PopClipRect();
    d->AddRectFilledMultiColor(ImVec2(pa.x, p1.y - st(90)), p1, IM_COL32(32, 27, 22, 0), IM_COL32(32, 27, 22, 0),
                               IM_COL32(32, 27, 22, 245), IM_COL32(32, 27, 22, 245));
    kit::PixelText(d, f.ui_bold, st(30), ImVec2(pa.x + st(17), p1.y - st(44)), fm::kText, map.c_str());
    const bool fav = sv && IsFavourite(*sv);
    const float px = pa.x + st(17), pw = pb.x - pa.x - st(34);
    if (!sv) {
      kit::Wrapped(d, kit::BodyFont(), st(12.5f), ImVec2(px, p1.y + st(16)), fm::kText2, TR("Pick a server in the list to see it here."), pw);
    } else {
      float y = p1.y + st(6);
      {  // the name
        float s = st(16);
        if (const float w = kit::TextWidth(f.ui_bold, s, sv->name); w > pw) s = std::max(st(11), s * pw / w);
        d->PushClipRect(ImVec2(px, y), ImVec2(px + pw, y + st(24)), true);
        kit::PixelText(d, f.ui_bold, s, ImVec2(px, y), fm::kText, sv->name.c_str());
        d->PopClipRect();
        y += st(25);
      }
      {  // its kind, the round now, a favourite
        float x = px;
        const bool reborn = sv->RebornOperations();
        d->AddRectFilled(ImVec2(x, y + st(4)), ImVec2(x + st(5), y + st(9)), reborn ? fm::kCyan : kit::glass::kYellow, st(1));
        x += st(9);
        std::string kind = reborn ? TR("Reborn Operations") : TR("Classic");
        if (sv->night && kNightOps) kind += " \xC2\xB7 " + std::string(TR("Night Ops"));
        else if (sv->daybreak && kNightOps) kind += " \xC2\xB7 " + std::string(TR("Daybreak"));
        else if (sv->custom_world) kind += " \xC2\xB7 " + std::string(TR("Custom world"));
        kit::PixelText(d, f.ui_bold, st(10.5f), ImVec2(x, y), fm::kText2, kind.c_str());
        x += kit::TextWidth(f.ui_bold, st(10.5f), kind) + st(8);
        if (fav) {
          const std::string t = TR("Saved");
          const ImVec2 g0(x, y - st(1)), g1(x + kit::TextWidth(f.ui_bold, st(9), t) + st(10), y + st(13));
          d->AddRect(g0, g1, kit::glass::kYellow, st(2), 0, 1.0f);
          kit::PixelText(d, f.ui_bold, st(9), ImVec2(g0.x + st(5), g0.y + st(1.5f)), kit::glass::kYellow, t.c_str());
        }
        y += st(20);
      }
      const std::string desc = !sv->description.empty()                ? sv->description
                               : sv->christmas && sv->Reborn()          ? TR("The Christmas Event, run by TRG Studios.")
                               : sv->RebornOperations() && sv->Reborn() ? TR("Reborn Operations, run by TRG Studios.")
                               : sv->Reborn()                           ? TR("A Reborn server, run by TRG Studios.")
                                                                        : TR("A community server, run by a player.");
      const ImVec2 j0(px, pb.y - st(17) - st(44)), j1(px + pw * 0.62f, pb.y - st(17));
      d->PushClipRect(pa, ImVec2(pb.x, j0.y - st(8)), true);
      y += kit::Wrapped(d, f.typed, st(11), ImVec2(px, y), fm::kText2, desc, pw) + st(12);
      {  // the wells: players, bots, ping; ticks, the next map (or round), the region
        const float ww = (pw - st(12)) / 3, wh = st(44);
        const Region* r = FindRegion(sv->region);
        std::string next = sv->next_map.empty() ? std::string(TR("Not said")) : sv->next_map;
        if (sv->reborn_ops && *RoundName(sv->next_time) && !sv->next_map.empty()) next = TR(RoundName(sv->next_time));
        const std::pair<std::string, std::string> wells[6] = {
            {fmt::format("{}/{}", sv->players, sv->max_players), TR("players")},
            {std::to_string(sv->bots), TR("bots")},
            {sv->ping_ms < 0 ? std::string("?") : TRF("{} ms", sv->ping_ms), TR("ping")},
            {sv->tick_hz > 0 ? fmt::format("{} Hz", sv->tick_hz) : std::string("?"), TR("ticks")},
            {next, TR("next")},
            {r ? std::string(r->name) : sv->region.empty() ? std::string("?") : sv->region, TR("region")}};
        for (int k = 0; k < 6; ++k) {
          const ImVec2 w0(px + float(k % 3) * (ww + st(6)), y + float(k / 3) * (wh + st(6))), w1(w0.x + ww, w0.y + wh);
          d->AddRectFilled(w0, w1, IM_COL32(255, 255, 255, 13), st(3));
          float s = st(15);
          if (const float tw = kit::TextWidth(f.ui_bold, s, wells[k].first); tw > ww - st(14)) s = std::max(st(9), s * (ww - st(14)) / tw);
          kit::PixelText(d, f.ui_bold, s, ImVec2(w0.x + st(7), w0.y + st(5)), fm::kText, wells[k].first.c_str());
          kit::PixelText(d, f.ui, st(9.5f), ImVec2(w0.x + st(7), w0.y + st(27)), fm::kText3, wells[k].second.c_str());
        }
        y += wh * 2 + st(6) + st(12);
      }
      if (sv->needs_update)
        kit::Wrapped(d, kit::BodyFont(), st(11), ImVec2(px, y), fm::kRedText,
                     TRF("This server runs {}; yours is {}. It can be joined once it is updated.",
                         sv->version.empty() ? std::string(TR("an older version")) : sv->version, BfVersion()),
                     pw);
      d->PopClipRect();
      // Join and Save
      if (sv->needs_update || (sv->Full() && !QueueJoinable(*sv, lan))) {
        d->AddRectFilled(j0, j1, fm::kRow, st(4));
        const std::string t = sv->needs_update ? TR("Needs update") : TR("Full");
        const float tw = kit::TextWidth(f.ui_bold, st(16), t);
        kit::PixelText(d, f.ui_bold, st(16), ImVec2((j0.x + j1.x - tw) * 0.5f, (j0.y + j1.y) * 0.5f - st(10.5f)), fm::kRedText, t.c_str());
        if (ImGui::IsMouseHoveringRect(j0, j1) && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) join = true;
      } else if (kit::PrimaryButton(d, j0, j1, st.u, PromptStyle(), kit::Button::kA, KeyFor(kit::Button::kA),
                                    sv->Full() ? TR("JOIN QUEUE") : TR("JOIN"), 19)) {
        join = true;
      }
      if (!lan) {
        const ImVec2 s0(j1.x + st(8), j0.y), s1(pb.x - st(17), j1.y);
        const bool sh = ImGui::IsMouseHoveringRect(s0, s1);
        if (sh) d->AddRectFilled(s0, s1, fm::kRowHover, st(4));
        d->AddRect(s0, s1, fav ? kit::glass::kYellow : IM_COL32(245, 241, 230, 120), st(4), 0, st(1.2f));
        const std::string t = fav ? TR("Saved") : TR("Save");
        const float gw = kit::Glyph(nullptr, PromptStyle(), kit::Button::kY, KeyFor(kit::Button::kY), ImVec2(0, 0), st(17), false);
        const float tw = kit::TextWidth(f.ui_bold, st(15), t), x = (s0.x + s1.x - gw - st(6) - tw) * 0.5f;
        kit::Glyph(d, PromptStyle(), kit::Button::kY, KeyFor(kit::Button::kY), ImVec2(x, (s0.y + s1.y) * 0.5f), st(17));
        kit::PixelText(d, f.ui_bold, st(15), ImVec2(x + gw + st(6), (s0.y + s1.y) * 0.5f - st(10)), fav ? kit::glass::kYellow : fm::kText,
                       t.c_str());
        if (sh && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) in.y = true;
      }
    }
    // ---- the actions
    if (edit || in.view) return BeginAccount(false);
    if (in.x) list_.RefreshNow(), BrowserNote(lan ? TR("ASKING YOUR NETWORK") : TR("REFRESHING THE LIST"));
    if (in.y && sv && !lan) ToggleFavourite(*sv);
    if (in.accept && sv) join = true;
    if (join && sv) {
      if (sv->Full() && !QueueJoinable(*sv, lan) && !sv->needs_update) {
        BrowserNote(TR("THAT SERVER IS FULL"));
      } else {
        REXLOG_INFO("BF browser: join {} ({})", sv->name, sv->map);
        if (lan) {
          const ServerInfo pick = *sv;
          direct_host_ = pick.address.substr(0, pick.address.rfind(':'));
          JoinOnOwnBackend(direct_host_, pick);
          return;
        }
        Join(*sv);
        return;
      }
    }
    if (in.back) {
      if (lan) browser_tab_ = kTabOfficial;
      else BackFromBrowser();
    }
  }
