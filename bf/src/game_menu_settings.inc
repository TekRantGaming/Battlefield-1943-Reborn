// The settings in the new look, Version A1 (TekRantGaming, 12 Nov 2026: "Build it"), included inside GameMenu
// (game_menu.cpp) after game_menu_browser.inc: one page from Home, from the main menu and from the pause, and the
// same rows in the first start's Display, Graphics and Controls steps (game_menu_setup.inc). The five categories in
// a rail at the left (the game's own lettering, a typed line under each), the rows on paper in the middle (their
// sections, the chosen row green with the red tab, the Graphics preset as a strip of buttons), the chosen row's help
// on the card at the right, the PC's own card under the rail (its graphics card, its display and the preset the auto
// detect chose). The rows themselves are King Kong's (RowsOf). The mockup (runs\ui-designs, build2.py a1_settings)
// is 1920 x 1080; sizes here are its at 720 lines, on the Stage.

  static constexpr const char* kTabSubs[kTabCount] = {N_("WINDOW, RESOLUTION, FRAME RATE"),
                                                      N_("PRESETS, UPSCALING, LIGHTING, EFFECTS"),
                                                      N_("VOLUME, VOICE CHAT"),
                                                      N_("KEYBOARD AND MOUSE, OR CONTROLLER"),  // by device since 16 Nov
                                                      N_("NAME, FIELD OF VIEW, HUD"),
                                                      N_("MOTION, WEATHER, READABILITY"),
                                                      N_("LOGS FOR REPORTS, SHARING")};

  // Back where the settings were opened from: the pause (a match running), else the menu (Home before the game runs).
  void BackFromSettings() {
    capture_.clear();
    settings_search_.clear(), settings_typing_ = false, osk_.open = false;
    sub_ = kSubNone;
    gfx_focus_ = -1;
    ctl_device_ = -1, ctl_fresh_ = true;  // Controls opens on its choice again
    if (from_pause_) {
      from_pause_ = false;
      page_ = Page::kPause;
      return;
    }
    if (FirstBack()) return;  // ours: opened while the first start goes on
    page_ = pre_game_ ? Page::kHome : Page::kMain;
    from_home_ = false;
    home_row_ = kRowSettings;
  }

  // The graphics card's name as the card has room for: "NVIDIA GeForce RTX 4070 Ti" is "RTX 4070 Ti".
  static std::string ShortGpuName(std::string gpu) {
    for (const char* word : {"NVIDIA ", "GeForce ", "AMD ", "Radeon ", "Intel(R) ", "Intel ", "(R) ", "(TM) "})
      for (size_t at; (at = gpu.find(word)) != std::string::npos;) gpu.erase(at, std::strlen(word));
    return gpu;
  }

  // Keyboard bindings: the next key goes to the row being bound (Esc leaves it); the page gets no input meanwhile.
  void CaptureKeyInto(Input& in) {
    if (CaptureBind()) in = {};
  }

  // The Graphics preset strip (TekRantGaming, 13 Nov 2026: "if you navigate them it changes the below settings can we
  // make it so you need to select it even put a buton prompt on them ... right now if I select ultra it goes back to
  // potato"): left and right only move a highlight over the presets, A (Enter) or a click makes the highlighted one
  // the preset. -1: not on the strip (the highlight starts on the preset in use).
  int preset_cursor_ = -1;
  bool on_preset_strip_ = false;  // the strip is the chosen row (the last frame's): the prompts say what A does there
  // A slider held with the mouse (TekRantGaming, 13 Nov 2026: "the in game settings we made cant be moved with the
  // mouse on the sliders"): its row and name while the left button is down, the value following the mouse.
  int slider_drag_ = -1;
  std::string slider_drag_name_;
  // Apply and Restore defaults on a controller (TekRantGaming, 16 Dec 2026: "most importantly, the ability to apply the
  // settings with the controller. As right now the apply button is only clickable"): down from the last row (or up
  // from the first) moves onto the buttons under the rows, left and right between them, A presses. -1: on the rows.
  int gfx_focus_ = -1;
  int settings_rows_ = 0;  // the rows SettingsBody drew last
  // Leaving Graphics with changes not applied asks Apply or Discard (they were dropped without a word before); B stays.
  bool leave_ask_ = false;
  std::function<void()> leave_then_;

  // The rows of tab_ (and sub_) on the paper pa..pb, the chosen row's help on the card ha..hb; up, down, left, right,
  // A, the wheel, clicks and a drag on a slider act on them. Shared by the settings page and the first start's
  // settings steps.
  void SettingsBody(ImDrawList* d, ImGuiIO& io, const Stage& st, Input& in, ImVec2 pa, ImVec2 pb, ImVec2 ha, ImVec2 hb) {
    const kit::Fonts& f = kit::GetFonts();
    const bool graphics = tab_ == kTabGraphics && sub_ == kSubNone && !SettingsSearching();
    if (!graphics) preset_cursor_ = -1;
    on_preset_strip_ = false;
    if (!io.MouseDown[0]) slider_drag_ = -1;
#if defined(BF_DEV_TOOLS)
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))  // the tests' clicks (BF_MENU_STEPS click/, mdown/): where they landed
      REXLOG_INFO("BF settings: click at stage {:.0f} {:.0f}", (io.MousePos.x - st.ox) / st.u, (io.MousePos.y - st.oy) / st.u);
#endif
    const int preset = graphics ? CurrentGraphicsPreset() : 0;
    const std::string last_preset = settings_.Get("graphics_preset", "");
    const std::vector<SettingRow> rows = RowsOf(tab_);
    const int count = int(rows.size());
    settings_rows_ = count;
    kit::PaperArt(d, pa, pb);
    kit::PaperArt(d, ha, hb);
    if (count == 0) return;
    if (in.up) row_ = (row_ + count - 1) % count;
    if (in.down) row_ = (row_ + 1) % count;
    if (in.page_up) row_ = std::max(0, row_ - 10);  // LT and RT, Page Up and Page Down
    if (in.page_down) row_ = std::min(count - 1, row_ + 10);
    row_ = std::clamp(row_, 0, count - 1);
    float top = pa.y + st(6);
    if (sub_ != kSubNone) {  // a page under Controls or Graphics: its name over its rows
      kit::Spaced(d, f.typed, st(10), ImVec2(pa.x + st(18), pa.y + st(14)), kit::kInkSection,
                  GfxSub(sub_)         ? TRF("GRAPHICS \xC2\xB7 {}", Upper(TR(kGfxPageNames[sub_ - kSubGfxImage])))
                  : sub_ == kSubRemap ? std::string(TR("CONTROLS \xC2\xB7 BUTTON REMAPPING"))
                                      : std::string(TR("CONTROLS \xC2\xB7 REMAP")),
                  st(2));
      top = pa.y + st(32);
    }
    // The preset strip is taller for the line under the recommended preset (hardware_info.h): "Recommended for your
    // hardware" under that button, on every start, whatever preset is in use (TekRantGaming, 17 Dec 2026: "no warning
    // or a popup just a clear recommended for your hardware under the preset button").
    const float list_bottom = pb.y - st(6), rh = st(33), sh = st(28), strip_h = st(80);
    // For the picture the game shows now (TekRantGaming, 17 Dec 2026: "one card might play this game amazing at 1080p
    // and okay at 1440, but then abysmal at 4K"): another screen or window size moves the label, never a setting. A
    // bigger screen may want the upscaler deeper first: a second line says so.
    const recommended::Recommendation now_rec = RecommendationAt(  // in pixels (DisplaySize is in points on a scaled desktop)
        int(std::lround(io.DisplaySize.x * std::max(1.0f, io.DisplayFramebufferScale.x))),
        int(std::lround(io.DisplaySize.y * std::max(1.0f, io.DisplayFramebufferScale.y))),
        Cvar("native_x_renderer_fill_screen") != "false");
    const std::string recommended_preset = recommended::kPresetNames[now_rec.preset];
    const std::string recommended_mode = now_rec.mode == "balanced"      ? TR("Balanced")
                                         : now_rec.mode == "performance" ? TR("Performance")
                                                                         : std::string();
    // (The row's name in English or already translated where the row was made: either is the preset strip.)
    auto is_strip = [](const SettingRow& r) {
      return (r.name == "Graphics preset" || r.name == TR("Graphics preset")) && !r.options.empty();
    };
    auto extra_h = [&](const SettingRow& r) { return r.preview == 1 ? st(132) : r.preview == 2 || r.preview == 3 ? st(112) : 0.0f; };  // a picture over the row (0.4.2)
    std::vector<float> ys(size_t(count), 0.0f);
    float total = 0;
    {
      std::string section;
      for (int i = 0; i < count; ++i) {
        if (rows[size_t(i)].section != section) section = rows[size_t(i)].section, total += sh;
        ys[size_t(i)] = total;
        total += is_strip(rows[size_t(i)]) ? strip_h : rh + extra_h(rows[size_t(i)]);
      }
    }
    const float view = list_bottom - top;
    if (ImGui::IsMouseHoveringRect(pa, pb) && io.MouseWheel != 0) scroll_ -= io.MouseWheel * rh * 2;
    if (in.up || in.down || in.prev_tab || in.next_tab || in.page_up || in.page_down) {  // the chosen row kept in view, its section's name with it
      const float h = is_strip(rows[size_t(row_)]) ? strip_h : rh + extra_h(rows[size_t(row_)]);
      if (ys[size_t(row_)] - scroll_ < sh) scroll_ = std::max(0.0f, ys[size_t(row_)] - sh);
      if (ys[size_t(row_)] + h - scroll_ > view) scroll_ = ys[size_t(row_)] + h - view;
    }
    scroll_ = std::clamp(scroll_, 0.0f, std::max(0.0f, total - view));
    d->PushClipRect(ImVec2(pa.x, top), ImVec2(pb.x, list_bottom), true);
    std::string section;
    bool five = false;  // the section has five-box bindings (the flight rows): its four-box rows line up with them
    const float x0 = pa.x, x1 = pb.x, tx0 = pa.x + st(18), tx1 = pb.x - st(18), size = st(13);
    for (int i = 0; i < count; ++i) {
      const SettingRow& it = rows[size_t(i)];
      const float y_row = top + ys[size_t(i)] - scroll_, ex = extra_h(it);
      const float y = y_row + ex;  // the row's own line, under its picture
      const float h = is_strip(it) ? strip_h : rh;
      if (it.section != section) {
        section = it.section;
        kit::Spaced(d, f.typed, st(10), ImVec2(tx0, y_row - sh + st(9)), kit::kInkSection, Upper(TR(section)), st(2));
        d->AddLine(ImVec2(tx0, y_row - st(3)), ImVec2(tx1, y_row - st(3)), kit::kRule, 1.0f);
        // The columns' names over the section, from its first binding (the "Keys for" or "Buttons for" row of a
        // vehicle kind comes before them, 18 Nov 2026).
        // The first box's name: the first five-box row's (the flight rows' MOUSE MOVE in the keyboard page's Air
        // vehicles tab, 24 Nov 2026), else CONTROLLER (the pause's combined list).
        const SettingRow* first = nullptr;
        const SettingRow* first_five = nullptr;
        for (int j = i; j < count && rows[size_t(j)].section == section; ++j) {
          const SettingRow& rj = rows[size_t(j)];
          if (!rj.slots.empty() && !first) first = &rj;
          if (rj.slots.size() == 5 && !rj.pad_glyphs && !first_five) first_five = &rj;
        }
        five = first_five != nullptr;
        if (first && first->pad_glyphs) {  // the controller's column (its one box)
          kit::Spaced(d, f.typed, st(8), ImVec2(tx1 - st(130), y_row - sh + st(9)), kit::kInkSection, TR("CONTROLLER"), st(2));
        } else if (first) {  // the bindings' columns: two keys, two mouse buttons
          const float bw = st(66), gap = st(6), pair = st(14);
          const float mouse_x = tx1 - 2 * bw - gap, keys_x = mouse_x - pair - 2 * bw - gap;
          if (first_five)
            kit::Spaced(d, f.typed, st(7), ImVec2(keys_x - 2 * pair - bw, y_row - sh + st(10)), kit::kInkSection,
                        first_five->slot_header.empty() ? TR("CONTROLLER") : TR(first_five->slot_header.c_str()), st(1.2f));
          kit::Spaced(d, f.typed, st(8), ImVec2(keys_x, y_row - sh + st(9)), kit::kInkSection, TR("KEYBOARD"), st(2));
          kit::Spaced(d, f.typed, st(8), ImVec2(mouse_x, y_row - sh + st(9)), kit::kInkSection, TR("MOUSE"), st(2));
        }
      }
      if (y + h < top || y_row > list_bottom) continue;
      const ImVec2 r0(x0, y_row), r1(x1, y + h);
      const bool hover = ImGui::IsMouseHoveringRect(r0, r1) && ImGui::IsMouseHoveringRect(ImVec2(pa.x, top), ImVec2(pb.x, list_bottom));
      if (hover && io.MouseDelta.x + io.MouseDelta.y != 0 && slider_drag_ < 0) row_ = i, gfx_focus_ = -1;
      const bool sel = i == row_ && gfx_focus_ < 0;  // (on Graphics' buttons no row is chosen)
      const bool clicked = hover && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
      if (is_strip(it)) {  // the presets as buttons (Custom is none of them)
        // Navigating never changes a setting: left and right move the highlight (it stops at the ends: right of Ultra
        // is not Potato), and A, Enter or a click makes the highlighted preset the one in use. The dark button is the
        // preset in use; the framed one with the A prompt is the highlight.
        std::vector<int> shown;
        for (int o = 0; o < int(it.options.size()); ++o)
          if (it.options[size_t(o)] != "Custom" && it.options[size_t(o)] != TR("Custom")) shown.push_back(o);
        const int shown_n = int(shown.size());
        const bool can = !it.disabled && it.choose && shown_n > 0;
        auto at_of = [&](int option) {  // an option's place among the shown ones, or -1
          for (int k = 0; k < shown_n; ++k)
            if (shown[size_t(k)] == option) return k;
          return -1;
        };
        if (!sel) {
          preset_cursor_ = -1;
        } else if (shown_n > 0 && at_of(preset_cursor_) < 0) {
          // Arriving on the row: the highlight starts on the preset in use (Custom: on the one last chosen).
          preset_cursor_ = at_of(it.index) >= 0 ? it.index : shown.front();
          if (at_of(it.index) < 0)
            for (int o : shown)
              if (it.options[size_t(o)] == last_preset || it.options[size_t(o)] == TR(last_preset)) preset_cursor_ = o;
        }
        if (sel && can && (in.left || in.right)) {
          preset_cursor_ = shown[size_t(std::clamp(at_of(preset_cursor_) + (in.left ? -1 : 1), 0, shown_n - 1))];
          REXLOG_INFO("BF settings: {} / {} highlight {} (in use: {})", kTabNames[tab_], it.name,
                      it.options[size_t(preset_cursor_)], it.options[size_t(std::clamp(it.index, 0, int(it.options.size()) - 1))]);
        }
        const float gap = st(8), bw = (tx1 - tx0 - gap * float(std::max(1, shown_n) - 1)) / float(std::max(1, shown_n));
        float bx = tx0;
        int clicked_opt = -1;
        for (int o : shown) {
          const ImVec2 b0(bx, y + st(10)), b1(bx + bw, y + st(48));
          const bool on = it.index == o;
          if (it.options[size_t(o)] == recommended_preset || it.options[size_t(o)] == TR(recommended_preset.c_str())) {
            // Under the button, centred on it (shrunk to the button's width for a longer translation).
            const std::string note = TR("Recommended for your hardware");
            float ns = st(10.5f);
            if (const float nw = kit::TextWidth(f.ui_bold, ns, note); nw > bw - st(4)) ns *= (bw - st(4)) / nw;
            const float nw = kit::TextWidth(f.ui_bold, ns, note);
            kit::AddText(d, f.ui_bold, ns, ImVec2((b0.x + b1.x - nw) * 0.5f, y + st(53)), kit::kSheetInks.green, note.c_str());
            if (!recommended_mode.empty()) {  // the upscaler's mode this screen wants (Quality says nothing)
              const std::string mode_note = TRF("Upscaler: {}", recommended_mode);
              float ms = st(9.5f);
              if (const float mw = kit::TextWidth(f.ui, ms, mode_note); mw > bw - st(4)) ms *= (bw - st(4)) / mw;
              const float mw = kit::TextWidth(f.ui, ms, mode_note);
              kit::AddText(d, f.ui, ms, ImVec2((b0.x + b1.x - mw) * 0.5f, y + st(66)), kit::kSheetInks.green, mode_note.c_str());
            }
          }
          const bool bh = ImGui::IsMouseHoveringRect(b0, b1);
          if (bh && sel && can && io.MouseDelta.x + io.MouseDelta.y != 0) preset_cursor_ = o;  // the mouse highlights too
          const bool cur = sel && can && preset_cursor_ == o;
          d->AddRectFilled(b0, b1, on ? kit::kStrip : cur ? kit::kPaperLight : kit::kPaperDim);
          d->AddRect(b0, b1, cur ? kit::kStamp : on ? kit::kStrip : kit::kBorder, 0, 0, cur ? st(2.5f) : 1.0f);
          const std::string label = TR(it.options[size_t(o)]);
          const float lw = kit::TextWidth(f.ui_bold, st(13.75f), label);
          // The prompt on the highlighted one while it is not the preset in use: A (Enter), then its name.
          const float gh = st(17);
          const float gw = cur && !on ? kit::Glyph(nullptr, PromptStyle(), kit::Button::kA, KeyFor(kit::Button::kA), ImVec2(0, 0), gh, false) +
                                            st(7)
                                      : 0.0f;
          const float lx = (b0.x + b1.x - lw - gw) * 0.5f;
          if (gw > 0) kit::Glyph(d, PromptStyle(), kit::Button::kA, KeyFor(kit::Button::kA), ImVec2(lx, (b0.y + b1.y) * 0.5f), gh);
          kit::AddText(d, f.ui_bold, st(13.75f), ImVec2(lx + gw, b0.y + (b1.y - b0.y - st(12) * 1.45f) * 0.5f),
                     on ? kit::kStripText : kit::kInk, label.c_str());
          if (bh && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) clicked_opt = o;
          bx += bw + gap;
        }
        if (sel) d->AddRectFilled(r0, ImVec2(r0.x + st(5), r1.y), kit::kStamp);  // the red tab marks the chosen row
        if (!can) continue;
        on_preset_strip_ = sel;
        int next = -1;
        if (clicked_opt >= 0) next = clicked_opt, row_ = i, preset_cursor_ = clicked_opt;
        else if (sel && in.accept && at_of(preset_cursor_) >= 0) next = preset_cursor_;
        if (next >= 0) {
          REXLOG_INFO("BF settings: {} / {} -> {}", kTabNames[tab_], it.name, it.options[size_t(next)]);
          it.choose(next);
        }
        continue;
      }
      if (sel) {
        d->AddRectFilled(r0, r1, kit::kGreen);
        d->AddRectFilled(r0, ImVec2(r0.x + st(5), r1.y), kit::kStamp);
      }
      const ImU32 ink = sel ? kit::kCream : it.disabled ? kit::kInkFaint : kit::kInk;
      const float ty = y + (rh - size * 1.45f) * 0.5f;
      if (it.preview) {
        // 0.4.2: what the row changes, drawn at its size. 1: the crosshairs on foot, at a gun and in a plane, at the
        // HUD's scale; 2: the minimap small, medium and large, the chosen one lit.
        const ImVec2 p0(tx0, y_row + st(6)), p1(tx1, y_row + ex - st(2));
        d->AddRectFilled(p0, p1, IM_COL32(38, 44, 36, 255));
        d->AddRect(p0, p1, kit::kBorder, 0, 0, 1.0f);
        const float cy = (p0.y + p1.y) * 0.5f - st(5), third = (p1.x - p0.x) / 3.0f;
        const ImU32 white = IM_COL32(245, 245, 240, 255), dim = IM_COL32(245, 245, 240, 90);
        auto label = [&](int k, const char* t, bool lit) {
          const float w = kit::SpacedWidth(f.typed, st(7), t, st(1.5f));
          kit::Spaced(d, f.typed, st(7), ImVec2(p0.x + third * (float(k) + 0.5f) - w * 0.5f, p1.y - st(13)),
                      lit ? kit::kCream : kit::kKhakiDim, t, st(1.5f));
        };
        // The game's own art ("use the actual crosshair and minimap meshes"): the sprites of its crosshair movie's
        // atlas and its minimap's compass, extracted from the player's game files (shader_prep.cpp ExtractMenuArt), at
        // half their size on the game's 720 line screen, so the three keep their sizes against each other.
        const fs::path art = UserDir() / "cache" / "extracted" / "menu";
        // A sprite about c (corner: one quarter of a whole, its inner corner at c, mirrored by fx and fy).
        auto sprite = [&](const char* name, ImVec2 c, float k, bool corner, bool fx, bool fy, ImU32 tint) {
          ImVec2 u0, u1;
          int w = 0, h = 0;
          if (!kit::ImageFileUv(art / name, u0, u1, w, h) || w < 1 || h < 1) return false;
          const float sw = float(w) * st.u * k, sh2 = float(h) * st.u * k;
          const ImVec2 at = corner ? ImVec2(fx ? c.x : c.x - sw, fy ? c.y : c.y - sh2) : ImVec2(c.x - sw * 0.5f, c.y - sh2 * 0.5f);
          d->AddImage(io.Fonts->TexRef, at, ImVec2(at.x + sw, at.y + sh2), ImVec2(fx ? u1.x : u0.x, fy ? u1.y : u0.y),
                      ImVec2(fx ? u0.x : u1.x, fy ? u0.y : u1.y), tint);
          return true;
        };
        if (it.preview == 1) {
          const float k = 0.5f * it.val / 100.0f;
          const ImU32 full = IM_COL32(255, 255, 255, 255);
          const ImVec2 c0(p0.x + third * 0.5f, cy), c1(p0.x + third * 1.5f, cy), c2(p0.x + third * 2.5f, cy);
          sprite("xhair_68.png", c0, k, false, false, false, full);  // on foot: the soldier's cross
          sprite("xhair_61.png", c1, k, false, false, false, full);  // a gun's ring
          sprite("xhair_58.png", c1, k, false, false, false, full);
          for (int q = 0; q < 4; ++q) sprite("xhair_105.png", c2, k, true, (q & 1) != 0, (q & 2) != 0, full);  // a plane's sight: four quarters
          sprite("xhair_58.png", c2, k, false, false, false, full);
          label(0, TR("ON FOOT"), true), label(1, TR("TURRET"), true), label(2, TR("PLANE"), true);
        } else if (it.preview == 3) {
          // Colour vision (colour_vision.h): the chosen palette's friendly, enemy and squad colours as the HUD draws
          // them, a flag and an arrow each (Off: the game's own).
          static const char* kRoles[3] = {N_("FRIENDLY"), N_("ENEMY"), N_("SQUAD")};
          const int v = std::clamp(it.index, 0, int(cv::kVisionCount) - 1);
          // As the HUD draws them: the new UI's recolouring (kit::ChristmasColours) would make the greens its yellow
          // (run pad2: Off's and Tritanopia's squad green showed #F7C331).
          kit::KeepColours keep(d);
          for (int k = 0; k < 3; ++k) {
            const uint32_t rgb = v == 0 ? cv::kGameColours[k].rgb : cv::kPalettes[v][k].rgb;
            const ImU32 col = IM_COL32((rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255, 255);
            const ImVec2 c(p0.x + third * (float(k) + 0.5f), cy);
            const ImVec2 f0(c.x - st(26), c.y - st(16)), f1(c.x - st(2), c.y + st(2));
            d->AddLine(ImVec2(f0.x, f0.y), ImVec2(f0.x, c.y + st(18)), white, std::max(1.0f, st(1.5f)));
            d->AddRectFilled(f0, f1, col);
            d->AddRect(f0, f1, IM_COL32(12, 16, 20, 255), 0, 0, 1.0f);
            const ImVec2 a(c.x + st(16), c.y);
            d->AddTriangleFilled(ImVec2(a.x, a.y - st(13)), ImVec2(a.x - st(9), a.y + st(10)), ImVec2(a.x + st(9), a.y + st(10)), col);
            d->AddTriangle(ImVec2(a.x, a.y - st(13)), ImVec2(a.x - st(9), a.y + st(10)), ImVec2(a.x + st(9), a.y + st(10)),
                           IM_COL32(12, 16, 20, 255), std::max(1.0f, st(1.2f)));
            label(k, TR(kRoles[k]), true);
          }
        } else {
          static const char* kNames[3] = {N_("SMALL"), N_("MEDIUM"), N_("LARGE")};
          for (int k = 0; k < 3; ++k) {
            const bool on = it.index == k;
            const float size = 0.27f * (0.75f + 0.25f * float(k));
            const ImVec2 c(p0.x + third * (float(k) + 0.5f), cy);
            sprite("minimap_ring.png", c, size * 0.86f, false, false, false, on ? IM_COL32(58, 92, 120, 255) : IM_COL32(48, 62, 72, 200));
            if (!sprite("compass.png", c, size, false, false, false, on ? white : IM_COL32(255, 255, 255, 120)))
              d->AddCircle(c, st(30) * size / 0.27f, on ? white : dim, 40, 1.0f);
            d->AddTriangleFilled(ImVec2(c.x, c.y - st(5)), ImVec2(c.x - st(3.5f), c.y + st(4)), ImVec2(c.x + st(3.5f), c.y + st(4)),
                                 on ? IM_COL32(122, 196, 70, 255) : dim);
            label(k, TR(kNames[k]), on);
          }
        }
      }
      const std::string name = TR(it.name);  // (the same text when the row was made translated)
      if (it.slots.size() == 5) d->PushClipRect(ImVec2(tx0, y), ImVec2(tx1 - 5 * st(66) - 4 * st(6) - 2 * st(14) - st(8), y + rh), true);
      kit::AddText(d, f.ui, size, ImVec2(tx0, ty), ink, name.c_str());
      if (it.slots.size() == 5) d->PopClipRect();
      if (!it.slots.empty()) {
        // A binding: its four slots as boxes (13 Nov 2026). A click on one, or A on the one left and right are on,
        // makes it wait for a press; the waiting one is red.
        const int n = int(it.slots.size());
        const float bw = it.pad_glyphs ? st(130) : n == 5 || five ? st(66) : st(82), gap = st(6), pair = st(14);
        for (int k = 0; k < n; ++k) {
          // from the right: the mouse's pair, the keyboard's pair, and (five slots) the controller's one
          const int from_right = n - 1 - k;
          const float right = tx1 - float(from_right) * (bw + gap) - (from_right >= 4 ? 2 * pair : from_right >= 2 ? pair : 0.0f);
          const ImVec2 b0(right - bw, y + st(5)), b1(right, y + rh - st(5));
          const bool over = hover && ImGui::IsMouseHoveringRect(b0, b1);
          const bool waiting = it.slot_capture == k, cursor = sel && it.slot_cursor == k;
          d->AddRectFilled(b0, b1, waiting ? kit::kStamp : cursor || over ? kit::kPaperLight : kit::kPaperDim);
          d->AddRect(b0, b1, cursor ? kit::kStamp : kit::kBorder, 0, 0, cursor ? st(2.0f) : 1.0f);
          // The controller's (pad_glyphs): its part's glyph, the height of the box less a margin all round.
          if (it.pad_glyphs && !waiting && !it.slots[size_t(k)].empty() &&
              PadSlotGlyph(d, it.slots[size_t(k)], ImVec2((b0.x + b1.x) * 0.5f, (b0.y + b1.y) * 0.5f), (b1.y - b0.y) * 0.72f) > 0) {
          } else {
            const std::string label = waiting ? (it.pad_glyphs && capture_.rfind("axis:", 0) == 0 ? TR("MOVE A STICK...")
                                                 : capture_.rfind("flight:", 0) == 0          ? TR("MOVE...")
                                                                                              : TR("PRESS..."))
                                      : it.slots[size_t(k)].empty() ? "-" : it.slots[size_t(k)];
            const bool clash = !waiting && ((it.slot_clash >> k) & 1u);
            const float lw = kit::TextWidth(f.ui_bold, st(12), label);
            kit::AddText(d, f.ui_bold, st(12), ImVec2((b0.x + b1.x - lw) * 0.5f, b0.y + (b1.y - b0.y - st(12) * 1.45f) * 0.5f),
                       waiting ? kit::kCream : clash ? kit::kStamp : it.slots[size_t(k)].empty() ? kit::kInkFaint : kit::kInk,
                       label.c_str());
            // A clash (Plane flight): the box's corner cut red as well as its key.
            if (clash) d->AddTriangleFilled(ImVec2(b1.x - st(13), b0.y), ImVec2(b1.x, b0.y), ImVec2(b1.x, b0.y + st(13)), kit::kStamp);
          }
          if (over && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && it.slot_click && capture_.empty()) {
            row_ = i;
            REXLOG_INFO("BF settings: {} / {} slot {} waits for a press", kTabNames[tab_], it.name, k + 1);
            it.slot_click(k);
          }
        }
        if (sel && !it.disabled && capture_.empty()) {
          if (it.nudge && (in.left || in.right)) it.nudge(in.left ? -1 : 1);
          if (it.activate && in.accept) it.activate();
        }
        continue;
      }
      std::string shown = it.slider ? (it.format ? it.format(it.val) : std::to_string(it.val))
                          : it.options.empty() ? TR(it.value)
                                               : TR(it.options[size_t(std::clamp(it.index, 0, int(it.options.size()) - 1))]);
      const bool changeable = !it.disabled && (it.choose || it.slider);
      // A value too long for the row (a sound device's name, audio_devices.h) is cut short with "...", clear of the
      // row's name; the help card has it whole.
      const float room = tx1 - tx0 - kit::TextWidth(f.ui, size, name) - st(24);
      const std::string pre = sel && changeable ? "<   " : "", post = sel && changeable ? "   >" : "";
      if (!it.slider && kit::TextWidth(f.ui_bold, size, pre + shown + post) > room) {
        while (shown.size() > 1 && kit::TextWidth(f.ui_bold, size, pre + shown + "..." + post) > room) {
          shown.pop_back();
          while (!shown.empty() && (static_cast<unsigned char>(shown.back()) & 0xC0) == 0x80) shown.pop_back();  // whole UTF-8
        }
        while (!shown.empty() && shown.back() == ' ') shown.pop_back();
        shown += "...";
      }
      shown = pre + shown + post;
      const float vw = kit::TextWidth(f.ui_bold, size, shown), vx = tx1 - vw;
      kit::AddText(d, f.ui_bold, size, ImVec2(vx, ty), sel ? kit::kCream : changeable ? kit::kInk : kit::kInkFaint, shown.c_str());
      if (Pending(it)) {  // changed, taken at the next start
        const std::string next_start = TR("NEXT START");
        const float tw = kit::SpacedWidth(f.typed, st(8.75f), next_start, st(1.5f));
        kit::Spaced(d, f.typed, st(8.75f), ImVec2(vx - st(14) - tw, y + rh * 0.5f - st(4)), sel ? kit::kCream : kit::kStamp, next_start,
                    st(1.5f));
      }
      const float t0 = x0 + (x1 - x0) * 0.48f, tyc = y + rh * 0.5f;
      float t1 = vx - st(16);
      if (it.slider) {
        // The track ends where the widest value this slider shows would begin, so it stays put while the value
        // changes under a drag (99% to 100% moved it) and when the row is chosen (the arrows beside the value).
        float widest = vw;
        for (const float edge : {it.lo, it.hi})
          widest = std::max(widest, kit::TextWidth(f.ui_bold, size, "<   " + (it.format ? it.format(edge) : std::to_string(edge)) + "   >"));
        t1 = std::max(tx1 - widest - st(16), std::min(t1, t0 + st(120)));
      }
      if (it.slider && t1 > t0) {  // the slider's track left of its value
        const float fr = (it.val - it.lo) / std::max(1e-6f, it.hi - it.lo), fx = t0 + (t1 - t0) * fr;
        d->AddRectFilled(ImVec2(t0, tyc - st(1.5f)), ImVec2(t1, tyc + st(1.5f)), sel ? IM_COL32(255, 255, 255, 90) : kit::kRule);
        d->AddRectFilled(ImVec2(t0, tyc - st(1.5f)), ImVec2(fx, tyc + st(1.5f)), sel ? kit::kCream : it.disabled ? kit::kInkFaint : kit::kInk);
        d->AddRectFilled(ImVec2(fx - st(2.5f), tyc - st(7)), ImVec2(fx + st(2.5f), tyc + st(7)), sel ? kit::kCream : kit::kInk);
      }
      // The mouse on a slider: a press on its track takes hold of it (and chooses the row), and while the button is
      // down the value follows the mouse, off the row too; a click alone sets the value there.
      if (it.slider && !it.disabled && it.set && t1 > t0) {
        if (hover && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && io.MousePos.x >= t0 - st(12) && io.MousePos.x <= t1 + st(12))
          slider_drag_ = i, slider_drag_name_ = it.name, row_ = i;
        if (slider_drag_ == i && slider_drag_name_ == it.name) {
          const float at = std::clamp((io.MousePos.x - t0) / (t1 - t0), 0.0f, 1.0f);
          const float v = std::clamp(std::round((it.lo + (it.hi - it.lo) * at) / it.step) * it.step, it.lo, it.hi);
          if (std::fabs(v - it.val) > it.step * 0.25f) {
            REXLOG_INFO("BF settings: {} / {} -> {} (mouse)", kTabNames[tab_], it.name, it.format ? it.format(v) : fmt::format("{}", v));
            it.set(v);
          }
          continue;
        }
      }
      if (!sel || it.disabled) continue;
      // Each change logged, for the player's log and the tests.
      if (it.activate && (in.accept || clicked)) {
        REXLOG_INFO("BF settings: {} / {} opened", kTabNames[tab_], it.name);
        it.activate();
      } else if (it.slider && (in.left || in.right)) {
        const float v = std::clamp(it.val + (in.left ? -it.step : it.step), it.lo, it.hi);
        REXLOG_INFO("BF settings: {} / {} -> {}", kTabNames[tab_], it.name, it.format ? it.format(v) : fmt::format("{}", v));
        it.set(v);
      } else if (it.choose && !it.options.empty() && (in.left || in.right || in.accept || clicked)) {
        const int n = int(it.options.size()), next = (std::clamp(it.index, 0, n - 1) + (in.left ? n - 1 : 1)) % n;
        REXLOG_INFO("BF settings: {} / {} -> {}", kTabNames[tab_], it.name, it.options[size_t(next)]);
        it.choose(next);
      }
    }
    d->PopClipRect();
    // ---- the chosen row's help on the card at the right (and, on Graphics, the preset the rows add up to)
    {
      SettingRow button;  // Graphics' buttons have the card while the controller is on them
      if (gfx_focus_ == 0)
        button = {"", N_("Apply settings"),
                  TR("Makes the changes on Graphics' pages. Until you apply them, the game keeps the settings it has. "
                  "Some changes blank the screen for a moment or show the shader screen while they are made.")};
      else if (gfx_focus_ == 1)
        button = {"", N_("Restore defaults"),
                  TR("Puts every setting on Graphics' pages back to the game's default. Nothing changes until you "
                  "apply it.")};
      const SettingRow& it = gfx_focus_ >= 0 ? button : rows[size_t(row_)];
      const float wrap = hb.x - ha.x - st(36);
      float y = ha.y + st(18);
      kit::Spaced(d, f.typed, st(10), ImVec2(ha.x + st(18), y), kit::kInkSection, Upper(TR(it.name)), st(2));
      y += st(20) + help_top_;  // a device's picture under the name (Controls, game_menu_controls.inc)
      y += kit::Wrapped(d, f.ui, st(13.25f), ImVec2(ha.x + st(18), y), kit::kInk, TR(it.help), wrap) + st(14);
      auto note_box = [&](const std::string& t) {  // a boxed note with the red tab
        const float nh = kit::WrappedHeight(f.ui, st(12), t, wrap - st(28)) + st(20);
        const ImVec2 n0(ha.x + st(18), y), n1(hb.x - st(18), y + nh);
        d->AddRectFilled(n0, n1, kit::kPaperDim);
        d->AddRectFilled(n0, ImVec2(n0.x + st(3), n1.y), kit::kStamp);
        kit::Wrapped(d, f.ui, st(12), ImVec2(n0.x + st(14), n0.y + st(10)), kit::kInk, t, wrap - st(28));
        y = n1.y + st(12);
      };
      if (!it.note.empty()) note_box(TR(it.note));
      if (graphics) {
        const auto& presets = GraphicsPresets();
        kit::Spaced(d, f.typed, st(10), ImVec2(ha.x + st(18), y), kit::kInkSection,
                    preset >= 0 ? TRF("PRESET: {}", Upper(TR(presets[size_t(preset)].name))) : std::string(TR("PRESET: CUSTOM")), st(2));
        y += st(20);
        if (preset < 0 && !last_preset.empty())
          note_box(TRF("A changed row made the preset Custom. {} puts the {} preset back.",
                       device_ == Device::kKeyboard ? KeyFor(kit::Button::kX) : "X", TR(last_preset)));
      }
    }
  }

  // X on the Graphics page: the preset back once a row made it Custom.
  void PresetBack() {
    const std::string last = settings_.Get("graphics_preset", "");
    if (tab_ != kTabGraphics || sub_ != kSubNone || SettingsSearching() || CurrentGraphicsPreset() >= 0 || last.empty()) return;
    const auto& presets = GraphicsPresets();
    for (size_t i = 0; i < presets.size(); ++i)
      if (last == presets[i].name) ApplyGraphicsPreset(i, " (back to the preset)");
  }
  // B on a page under Controls: back to the Controls row it came from. True when taken.
  bool SubPageBack() {
    if (sub_ == kSubNone) return false;
    const bool gfx = GfxSub(sub_);
    const char* back_to = gfx ? kGfxPageNames[sub_ - kSubGfxImage] : sub_ == kSubRemap ? "Button remapping" : "Keyboard bindings";
    sub_ = kSubNone;
    gfx_focus_ = -1;
    const std::vector<SettingRow> page = gfx ? GraphicsRows() : ControlsRows();
    row_ = 0, scroll_ = 0;
    for (size_t i = 0; i < page.size(); ++i)
      if (page[i].name == back_to || page[i].name == TR(back_to)) row_ = int(i);
    return true;
  }

  void SettingsA1Page(ImDrawList* d, ImGuiIO& io, Input in) {
    NotePage("settings");
    UpdateTick();
    const Stage st = StageOf(io);
    const kit::Fonts& f = kit::GetFonts();
    const ImVec2 sz = io.DisplaySize;
    MenuBackdrop(d, sz, st);
    bool online_ok = false;
    const std::string status = OnlineStatus(online_ok);
    const bool edit = MenuChrome(d, io, st, status, online_ok);
    CaptureKeyInto(in);
    const bool restart = RestartPending();
    // The Apply or Discard question has the input while it shows (drawn last, over the page).
    Input ask_in;
    if (leave_ask_ || restart_ask_) std::swap(ask_in, in);
    // Leaving Graphics (another tab, or out of the settings) with changes not applied: the question first.
    auto leave_graphics = [this](std::function<void()> then) {
      if (tab_ == kTabGraphics && !gfx_pending_.empty()) {
        leave_ask_ = true, leave_then_ = std::move(then), popup_row_ = 1;  // Apply focused
        REXLOG_INFO("BF settings: GRAPHICS leaving with {} changes not applied: asked", gfx_pending_.size());
      } else {
        then();
      }
    };
    auto go_tab = [this](int t) { tab_ = t, row_ = 0, scroll_ = 0, sub_ = kSubNone, gfx_focus_ = -1; };
    // The on screen keyboard takes the controller while it is up (drawn over the page at its end).
    Input keys_in;
    if (osk_.open) keys_in = in, in = {};
    // ---- the search (SearchRows): Y, Ctrl+F or / opens it: the on screen keyboard for a controller, the field
    // for a keyboard; B empties it; LB and RB go back to a tab
    const std::string search_before = settings_search_;
    if (settings_typing_) {
      for (int i = 0; i < io.InputQueueCharacters.Size; ++i) {
        const ImWchar c = io.InputQueueCharacters[i];
        if (c >= 32 && c < 127 && settings_search_.size() < 40) settings_search_ += char(c);
      }
      if (ImGui::IsKeyPressed(ImGuiKey_Backspace) && !settings_search_.empty()) settings_search_.pop_back();
      if (ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter) || in.back)
        settings_typing_ = false, in.back = in.accept = false;
      in.x = in.y = in.start = in.view = in.prev_tab = in.next_tab = in.left = in.right = in.accept = false;
    } else if (sub_ == kSubNone && capture_.empty() && !osk_.open && ctl_device_ < 0 && !leave_ask_) {
      const bool keys = (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_F, false)) || ImGui::IsKeyPressed(ImGuiKey_Slash, false);
      // (Y is Apply on Graphics while changes wait there, docs/SETTINGS-LAYOUT.md. The keys still search, after the
      // Apply or Discard question: the search's rows apply at once.)
      const bool y_applies = tab_ == kTabGraphics && !gfx_pending_.empty() && settings_search_.empty();
      if ((in.y && !y_applies) || keys) {
        const bool typing = device_ == Device::kKeyboard || keys;
        leave_graphics([this, typing] {
          if (typing) settings_typing_ = true;
          else OpenKeys();
        });
        in.y = false;
      }
    }
    if (!settings_search_.empty() && !settings_typing_ && (in.prev_tab || in.next_tab)) {
      settings_search_.clear();  // LB and RB: back to the tabs, from the one the search started on
      in.prev_tab = in.next_tab = false;
    }
    if (!settings_search_.empty() && !settings_typing_ && in.back && capture_.empty()) settings_search_.clear(), in.back = false;
    // ---- the categories: LB and RB (Q and E), or a click on the rail
    if (sub_ == kSubNone) {
      if (in.prev_tab) leave_graphics([this, go_tab] { go_tab((tab_ + kTabCount - 1) % kTabCount); });
      if (in.next_tab) leave_graphics([this, go_tab] { go_tab((tab_ + 1) % kTabCount); });
    }
    tab_ = std::clamp(tab_, 0, int(kTabCount) - 1);
    const bool searching = SettingsSearching();
    const bool graphics = tab_ == kTabGraphics && sub_ == kSubNone && !searching;
    const bool gfx_page = tab_ == kTabGraphics && GfxSub(sub_);
    const bool gfx_any = graphics || gfx_page;  // Graphics' front page or one of its pages: changes wait for Apply
    if (!gfx_any) gfx_focus_ = -1;
    const bool controls = tab_ == kTabControls && sub_ == kSubNone && !searching;
    // Controls by device (game_menu_controls.inc): its choice of two cards, or one device's page. Leaving the tab
    // brings the choice back for the next visit.
    if (!controls) ctl_device_ = -1, ctl_fresh_ = true;
    const bool choice = controls && ctl_device_ < 0;
    const int device_page = controls ? ctl_device_ : -1;
    static const char* kDevicePage[2] = {N_("KEYBOARD & MOUSE"), N_("CONTROLLER")};
    kit::Spaced(d, f.typed, st(10.5f), st.P(48, 91), restart ? kit::kStamp : kit::kKhakiDim,
                restart            ? TR("SETTINGS MARKED NEXT START TAKE EFFECT WHEN THE GAME STARTS AGAIN")
                : device_page >= 0 ? TR("SETTINGS \xC2\xB7 CONTROLS \xC2\xB7 BACK GOES TO THE CHOICE")
                : choice           ? TR("EVERYTHING APPLIES IN GAME \xC2\xB7 PICK WHAT YOU PLAY WITH")
                : gfx_any          ? TR("GRAPHICS CHANGES WAIT FOR APPLY")
                                   : TR("EVERYTHING APPLIES IN GAME \xC2\xB7 SOME AT THE NEXT START"),
                st(2));
    kit::GameText(d, kit::GameFont::kHeadline, st(40), st.P(48, 105), kit::kCream,
                  device_page >= 0 ? TR(kDevicePage[device_page]) : TR("SETTINGS"));
    // Graphics changes wait for Apply on this page, and Controls has its two pages as buttons (game_menu.cpp, at
    // Cvar): both only while this page draws.
    struct PageFlags {
      bool& defer;
      bool& buttons;
      ~PageFlags() { defer = false, buttons = false; }
    } page_flags{defer_graphics_, controls_buttons_};
    defer_graphics_ = gfx_any, controls_buttons_ = true;
    if (!gfx_any && !gfx_pending_.empty()) {  // (left some other way than the question: the account page)
      REXLOG_INFO("BF settings: GRAPHICS left with {} changes not applied: dropped", gfx_pending_.size());
      gfx_pending_.clear();
    }
    const std::string last_preset = settings_.Get("graphics_preset", "");
    const bool preset_back = graphics && CurrentGraphicsPreset() < 0 && !last_preset.empty();
    const size_t waiting = gfx_any ? gfx_pending_.size() : 0;
    // The rows and Graphics' two buttons under them: down from the last row or up from the first onto the buttons,
    // left and right between them, up or down back onto the rows (SettingsBody wraps them round from there).
    if (gfx_any && !leave_ask_) {
      if (gfx_focus_ < 0) {
        if ((in.down && row_ >= settings_rows_ - 1) || (in.up && row_ <= 0)) gfx_focus_ = 0, in.up = in.down = false;
      } else {
        if (in.left || in.right) gfx_focus_ = 1 - gfx_focus_;
        if (in.up) gfx_focus_ = -1, row_ = 0;                                   // SettingsBody: up from the first, the last
        else if (in.down) gfx_focus_ = -1, row_ = std::max(0, settings_rows_ - 1);  // down from the last, the first
        in.left = in.right = false;
      }
    }
    const bool on_buttons = gfx_focus_ >= 0;
    // ---- the prompts (first: a click on one is that button's press for the rest of the frame)
    // 16 Dec 2026 (the settings cleanup): Apply and Restore defaults have their prompts again (13 Nov 2026 took them
    // away: "Remove the extra buttons on the bottom bar"), so a controller shows how to apply.
    std::vector<Cue> cues = {{kit::Button::kA, gfx_focus_ == 0                   ? TR("APPLY")
                                               : gfx_focus_ == 1                 ? TR("RESTORE DEFAULTS")
                                               : graphics && on_preset_strip_ ? TR("USE THIS PRESET")
                                               : choice                       ? TR("OPEN")
                                               : device_page == 0 && ctl_bind_row_ ? TR("BIND")
                                                                              : TR("CHANGE")}};
    if (!gfx_page) cues.push_back({kit::Button::kLB, TR("SECTION")}), cues.push_back({kit::Button::kRB, TR("SECTION")});
    if (waiting > 0) cues.push_back({kit::Button::kY, TRF("APPLY ({})", waiting)});
    else if (device_page < 0 && !gfx_page) cues.push_back({kit::Button::kY, TR("SEARCH")});
    if (preset_back) cues.push_back({kit::Button::kX, TRF("BACK TO {}", Upper(TR(last_preset)))});
    else if (gfx_any) cues.push_back({kit::Button::kX, TR("RESTORE DEFAULTS")});
    if (restart) cues.push_back({kit::Button::kStart, TR("RESTART TO APPLY"), "P", true});
    cues.push_back({kit::Button::kB, searching ? TR("CLEAR SEARCH") : TR("BACK")});
    if (osk_.open) cues = OskCues();
    Prompts(d, st, st.P(48, 662), cues, osk_.open ? keys_in : in, 15);
    MenuFoot(d, st);
    // Ours: the button says "Restart to apply", so the changes that wait are made first. In a match it asks before the match is left.
    if (restart && in.start) {
      if (!InMatch()) {
        ApplyWaiting();
        RestartForSettings("Settings");
        return;
      }
      restart_ask_ = true, popup_row_ = 1;
    } else if (in.start && InPause()) {
      leave_graphics([this] {
        if (RestartPending()) restart_ask_ = true, popup_row_ = 1;  // what was applied just now begins at the next start
        else ClosePause("Start");
      });
    }
    // ---- the rail: the categories, the PC's card under them
    const ImVec2 ra = st.P(48, 167), rb = st.P(267, 640);
    kit::Rail(d, ra, rb, st.u, IM_COL32(13, 15, 11, 204));  // the new UI: dark film glass
    if (!kit::kNewUi) d->AddRect(ra, rb, IM_COL32(241, 234, 211, 30), 0, 0, 1.0f);
    kit::ChristmasTop(d, ra, rb, st.u, true);  // the season's snow and lights (nothing out of season)
    {
      float y = ra.y;
      // 0.4.2: a category under the mouse is lit, as the menus' rows are; its caption wraps inside the rail.
      const float cap = st(8), track = st(1.2f), room = rb.x - ra.x - st(32);
      auto caption_lines = [&](const std::string& t) {
        std::vector<std::string> lines(1);
        for (size_t at = 0; at < t.size();) {
          const size_t end = std::min(t.find(' ', at), t.size());
          const std::string word = t.substr(at, end - at);
          const std::string tried = lines.back().empty() ? word : lines.back() + " " + word;
          if (!lines.back().empty() && kit::SpacedWidth(f.typed, cap, tried, track) > room) lines.push_back(word);
          else lines.back() = tried;
          at = end + 1;
        }
        return lines;
      };
      for (int t = 0; t < kTabCount; ++t) {
        if (GfxListOn() && t == kTabDisplay) continue;  // ours: it is on the page of the graphics
        // In sentence case before it is wrapped: a later line is not a sentence's start (kit::KeepCase).
        kit::KeepCase keep_case;
        const std::string caption_text = t == kTabControls && device_page >= 0
                                             ? (device_page == 0 ? TR("CONTROLS \xC2\xB7 KEYBOARD AND MOUSE") : TR("CONTROLS \xC2\xB7 CONTROLLER"))
                                             : TR(kTabSubs[t]);
        const std::vector<std::string> lines = caption_lines(kit::kNewUi ? Sentence(caption_text) : caption_text);
        // A little shorter with seven (Diagnostics, 26 Nov 2026): the PC's card still fits under them.
        const float h = st(kTabCount > 6 ? 47 : 53) + st(10) * float(lines.size() - 1);
        const ImVec2 a(ra.x, y), b(rb.x, y + h);
        const bool sel = t == tab_ && !searching;
        const bool over = !sel && ImGui::IsMouseHoveringRect(a, b);
        if (sel) {
          kit::PaperArt(d, a, b);
          d->AddRectFilled(a, ImVec2(a.x + st(5), b.y), kit::kStamp);
        } else if (over) {
          d->AddRectFilled(a, b, IM_COL32(241, 234, 211, 30));
          d->AddRectFilled(a, ImVec2(a.x + st(5), b.y), IM_COL32(241, 234, 211, 110));
        }
        d->AddRectFilled(ImVec2(a.x, b.y - 1), ImVec2(b.x, b.y), IM_COL32(241, 234, 211, 20));
        kit::GameText(d, kit::GameFont::kHeadlineMedium, st(15), ImVec2(a.x + st(20), a.y + st(10)),
                      sel ? kit::kInk : over ? kit::kCream : kit::kKhaki, TR(kTabNames[t]));
        for (size_t l = 0; l < lines.size(); ++l)
          kit::Spaced(d, f.typed, cap, ImVec2(a.x + st(20), a.y + st(34) + st(10) * float(l)),
                      sel ? kit::kInkSection : over ? kit::kKhaki : kit::kKhakiDim, lines[l], track);
        if (over && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !leave_ask_)
          leave_graphics([this, go_tab, t] { go_tab(t), settings_search_.clear(), settings_typing_ = false; });
        y += h;
      }
      // The PC: its graphics card (as the renderer named it for the NIS check), its display, the preset the auto
      // detect chose (the GPU's tier once it is timed in the game; the fast tier's before).
      const float py = y + st(16);
      if (controls) {  // Controls: the two devices, the one used last marked (game_menu_controls.inc)
        ControlsDevicesCard(d, st, ra, rb, py);
      } else {
        {  // shrunk to the rail (a longer translation, lang.h)
          const std::string cap_text = TR("YOUR PC \xC2\xB7 AUTO DETECT");
          float cs = st(9.5f), ct = st(2);
          if (const float w = kit::SpacedWidth(f.typed, cs, cap_text, ct), room = rb.x - ra.x - st(40); w > room)
            cs *= room / w, ct *= room / w;
          kit::Spaced(d, f.typed, cs, ImVec2(ra.x + st(20), py), kit::kKhakiDim, cap_text, ct);
        }
        rex::ui::Window* window = window_ ? window_() : nullptr;
        const int monitor = std::atoi(settings_.Get("monitor", "0").c_str());
        const DisplayMode desktop = DesktopDisplayMode(monitor, window);
        // The GPU the start found (hardware_info.h), else the renderer's name for it.
        std::string gpu = ShortGpuName(ThisPcHardware().gpu_name);
        if (gpu.empty()) gpu = ShortGpuName(settings_.Get("nis_support_gpu", ""));
        // The preset recommended for this PC (the table's; the auto detect's when it lowered a fallback's).
        const std::string made = settings_.Get("auto_detect_preset", "");
        const recommended::Recommendation now_rec = RecommendationAt(  // in pixels
            int(std::lround(io.DisplaySize.x * std::max(1.0f, io.DisplayFramebufferScale.x))),
            int(std::lround(io.DisplaySize.y * std::max(1.0f, io.DisplayFramebufferScale.y))),
            Cvar("native_x_renderer_fill_screen") != "false");
        // (The preset only: the upscaler's mode for this screen is under the preset strip; here it crowded the row.)
        const std::string chosen =
            TR(!made.empty() && !now_rec.from_table ? made.c_str() : recommended::kPresetNames[now_rec.preset]);
        auto pc_row = [&](float yy, const char* k, const std::string& v) {
          kit::AddText(d, f.ui, st(11.5f), ImVec2(ra.x + st(20), yy), kit::kKhakiText, k);
          float size = st(11.5f);
          const float room = rb.x - ra.x - st(40) - kit::TextWidth(f.ui, st(11.5f), k) - st(10);
          float vw = kit::TextWidth(f.ui_bold, size, v);
          if (vw > room && vw > 0) size *= std::max(0.7f, room / vw), vw = kit::TextWidth(f.ui_bold, size, v);
          kit::AddText(d, f.ui_bold, size, ImVec2(rb.x - st(20) - vw, yy + (st(11.5f) - size) * 0.7f), kit::kKhaki, v.c_str());
          d->AddRectFilled(ImVec2(ra.x + st(20), yy + st(21)), ImVec2(rb.x - st(20), yy + st(22)), IM_COL32(241, 234, 211, 20));
        };
        pc_row(py + st(18), TR("Graphics card"), gpu.empty() ? TR("Not known yet") : gpu);
        pc_row(py + st(45), TR("Display"),
               desktop.width > 0 ? fmt::format("{} \xC3\x97 {} \xC2\xB7 {} Hz", desktop.width, desktop.height, int(std::lround(desktop.refresh)))
                                 : TR("Not known"));
        pc_row(py + st(72), TR("Preset chosen for you"), chosen);
      }  // the PC's card
    }
    // ---- the rows and the help card, with the page's own buttons: dark, as the prompts under the page
    ImVec2 pa = st.P(288, 167), pb = st.P(907, 640);
    // `focus`: the controller is on it (chosen as a row is, green with the red tab).
    auto dark_button = [&](ImVec2 a, ImVec2 b, const std::string& label, bool lit, bool focus) {
      const bool over = ImGui::IsMouseHoveringRect(a, b);
      // The controller's focus: the paper's own colour with dark letters and the red tab, as plain as the rows' own
      // selection is on the paper (a button with changes waiting keeps its red edge, dark).
      d->AddRectFilled(a, b, focus ? kit::kPaper : over ? IM_COL32(34, 38, 28, 240) : IM_COL32(13, 15, 11, 230));
      if (focus) d->AddRectFilled(a, ImVec2(a.x + st(5), b.y), kit::kStamp);
      d->AddRect(a, b, lit || focus ? kit::kStamp : IM_COL32(241, 234, 211, over ? 110 : 50), 0, 0,
                 lit || focus ? st(1.5f) : 1.0f);
      const float size = st(10), w = kit::SpacedWidth(f.ui_bold, size, label, st(1.5f));
      kit::Spaced(d, f.ui_bold, size, ImVec2((a.x + b.x - w) * 0.5f, a.y + (b.y - a.y - size * 1.45f) * 0.5f),
                  focus ? kit::kInk : lit || over ? kit::kCream : kit::kKhaki, label, st(1.5f));
      return over && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && capture_.empty() && !leave_ask_;
    };
    bool apply = false, defaults = false;
    // (16 Nov 2026: no REMAP folder tab on Controls any more. Each device's page has its own bindings at its end, and
    // the 0.4.2 page with the controller's column beside the keys stays only in the first start's Controls step.)
    if (gfx_any) {  // Apply settings and Restore defaults under the rows, on the front page and each of Graphics' pages
      const float h = st(30), gap = st(8), w = (pb.x - pa.x - gap) * 0.5f;
      pb.y -= h + st(8);
      apply = dark_button(ImVec2(pa.x, pb.y + st(8)), ImVec2(pa.x + w, pb.y + st(8) + h),
                          waiting ? TRF("APPLY SETTINGS ({})", waiting) : std::string(TR("APPLY SETTINGS")), waiting > 0,
                          gfx_focus_ == 0);
      defaults = dark_button(ImVec2(pa.x + w + gap, pb.y + st(8)), ImVec2(pb.x, pb.y + st(8) + h), TR("RESTORE DEFAULTS"),
                             false, gfx_focus_ == 1);
      if (on_buttons && in.accept) (gfx_focus_ == 0 ? apply : defaults) = true;
    }
    const ImVec2 ha = st.P(928, 167), hb = st.P(1232, 640);
    if (device_page < 0 && !gfx_page) {  // the search field, over the rows at their right
      const ImVec2 s0(pa.x + (pb.x - pa.x) * 0.42f, st.P(0, 124).y), s1(pb.x, st.P(0, 156).y);
      const bool lit = settings_typing_ || osk_.open, over = ImGui::IsMouseHoveringRect(s0, s1);
      // On the backdrop over the panels: under kFieldGlass an olive plate with cream ink.
      struct { ImU32 ink, ink2, ink3; } k{kit::film::kText, kit::film::kText2, kit::film::kText3};
      const ImU32 well_lit = kit::kFieldGlass ? IM_COL32(40, 43, 30, 215) : IM_COL32(245, 241, 230, 30),
                  well = kit::kFieldGlass ? IM_COL32(27, 29, 21, 185) : IM_COL32(245, 241, 230, 16),
                  edge = kit::kFieldGlass ? kit::glass::kPlateEdge : IM_COL32(245, 241, 230, 46),
                  ring = kit::glass::kAccent;
      d->AddRectFilled(s0, s1, lit || over ? well_lit : well, st(16));
      d->AddRect(s0, s1, lit ? ring : edge, st(16), 0, lit ? st(2) : 1.0f);
      const ImVec2 mc(s0.x + st(18), (s0.y + s1.y) * 0.5f - st(1));
      d->AddCircle(mc, st(5), k.ink2, 16, st(1.6f));
      d->AddLine(ImVec2(mc.x + st(3.6f), mc.y + st(3.6f)), ImVec2(mc.x + st(8), mc.y + st(8)), k.ink2, st(1.8f));
      const bool empty = settings_search_.empty();
      const std::string shown = empty ? (lit ? std::string() : std::string(TR("Search settings"))) : settings_search_;
      const ImVec2 tp(s0.x + st(34), (s0.y + s1.y) * 0.5f - st(9.5f));
      kit::PixelText(d, f.ui, st(14), tp, empty ? k.ink3 : k.ink, shown.c_str());
      if (lit && std::fmod(ImGui::GetTime(), 1.0) < 0.6) {
        const float x = tp.x + kit::TextWidth(f.ui, st(14), settings_search_) + st(1);
        d->AddRectFilled(ImVec2(x, s0.y + st(8)), ImVec2(x + st(1.5f), s1.y - st(8)), k.ink);
      }
      if (!lit) {  // the button that opens it, at its right
        const float gh = st(18);
        const float gw = kit::Glyph(nullptr, PromptStyle(), kit::Button::kY, KeyFor(kit::Button::kY), ImVec2(0, 0), gh, false);
        kit::Glyph(d, PromptStyle(), kit::Button::kY, KeyFor(kit::Button::kY), ImVec2(s1.x - st(10) - gw, (s0.y + s1.y) * 0.5f), gh);
      }
      if (over && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !osk_.open && !leave_ask_)
        leave_graphics([this] { settings_typing_ = true; });
      else if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && settings_typing_ && !over) settings_typing_ = false;
    }
    if (choice) {
      // Controls' choice: the two cards over the rows' and the help card's place (game_menu_controls.inc)
      ControlsChoice(d, io, st, in, pa, hb);
    } else if (device_page >= 0) {
      ControlsDevicePage(d, io, st, in, pa, pb, ha, hb, device_page);  // game_menu_controls.inc
    } else {
      Input body_in = in;
      if (on_buttons) body_in.accept = false;  // (A pressed a button)
      SettingsBody(d, io, st, body_in, pa, pb, ha, hb);
      if (searching && RowsOf(tab_).empty())
        kit::Wrapped(d, kit::BodyFont(), st(14), ImVec2(pa.x + st(20), pa.y + st(20)), kit::kSheetInks.ink2,
                     TRF("No setting matches \"{}\". Try another word, or B to see the tabs again.", settings_search_),
                     pb.x - pa.x - st(40));
    }
    // ---- the on screen keyboard, over the page (the rows follow the search as it is typed)
    if (osk_.open) OskDraw(d, io, st, keys_in, settings_search_, 40, TR("Search settings"));
    if (settings_search_ != search_before) row_ = 0, scroll_ = 0;
    // ---- the actions
    if (edit || in.view) return BeginAccount(false);
    // (Controls' X no longer opens the 0.4.2 bindings page: each device's page has its own, 16 Nov 2026.)
    if (gfx_any && (apply || in.y)) ApplyGraphicsPending();
    else if (gfx_any && (defaults || (in.x && !preset_back))) RestoreGraphicsDefaults();
    else if (in.x && preset_back) PresetBack();

    if (in.back && device_page >= 0) {  // a device's page: back to the choice, its card chosen
      REXLOG_INFO("BF settings: CONTROLS / back to the choice");
      capture_.clear();
      row_ = device_page, ctl_device_ = -1, scroll_ = 0;
    } else if (in.back && !SubPageBack()) {
      leave_graphics([this] { BackFromSettings(); });
    }
    if (leave_ask_) LeaveGraphicsQuestion(d, io, st, ask_in);
    else if (restart_ask_) RestartQuestion(d, io, st, ask_in);
  }

  // Ours. Start on this page out of the pause: the page's own while a change waits or a restart is due. It closed the pause, so
  // "Restart to apply" went back into the match, and what waited for Apply was lost without a word.
  bool restart_ask_ = false;
  bool SettingsTakeStart() {
    return page_ == Page::kSettings && from_pause_ && capture_.empty() && !osk_.open &&
           (leave_ask_ || restart_ask_ || gfx_defaults_ask_ || GfxKeepAsks() || !gfx_pending_.empty() || RestartPending());
  }
  // Start is no A on this page then: it changed the chosen row too, or answered the question that it had opened.
  bool SettingsStartAlone() {
    return page_ == Page::kSettings && (from_pause_ || !gfx_pending_.empty() || RestartPending());
  }
  void ApplyWaiting() {
    const bool was = defer_graphics_;
    ApplyGraphicsPending();
    defer_graphics_ = was;
  }
  void RestartQuestion(ImDrawList* d, ImGuiIO& io, const Stage& st, Input& in) {
    if (in.back) {
      restart_ask_ = false;
      return;
    }
    bool yes = false;
    if (!Question(d, io, st, TR("RESTART THE GAME?"),
                  TR("Your changes are saved. Some of them begin when the game starts again, and starting again leaves this match."),
                  TR("Keep playing"), TR("Restart now"), in, yes))
      return;
    restart_ask_ = false;
    ApplyWaiting();
    if (yes) RestartForSettings("Settings, out of a match");
    else ClosePause("Keep playing");
  }

  // Apply or Discard, on leaving Graphics with changes not applied; B (Esc) stays on the page.
  void LeaveGraphicsQuestion(ImDrawList* d, ImGuiIO& io, const Stage& st, Input& in) {
    if (in.back) {
      REXLOG_INFO("BF settings: GRAPHICS leaving: stayed");
      leave_ask_ = false, leave_then_ = nullptr;
      return;
    }
    bool apply = false;
    if (!Question(d, io, st, TR("APPLY YOUR GRAPHICS CHANGES?"),
                  TRF("Changes waiting on Graphics' pages: {}. Apply makes them; Discard puts them "
                      "back. B stays on the page.", gfx_pending_.size()),
                  TR("Discard"), TR("Apply"), in, apply))
      return;
    if (apply) {
      const bool was = defer_graphics_;
      ApplyGraphicsPending();
      defer_graphics_ = was;
    } else {
      REXLOG_INFO("BF settings: GRAPHICS leaving: {} changes discarded", gfx_pending_.size());
      gfx_pending_.clear();
    }
    leave_ask_ = false;
    if (auto then = std::move(leave_then_)) leave_then_ = nullptr, then();
  }
