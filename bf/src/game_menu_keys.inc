// The on screen keyboard, included inside GameMenu (game_menu.cpp) before the pages that search. 17 Dec 2026
// (TekRantGaming: "anything that we do with a search must come with an on-screen keyboard for users that use
// controller"): the server browser's search and the settings' search open it when a controller asked for the search
// (a keyboard types straight into the field, and its letters still go in while these keys are up). Ten keys across,
// four rows of letters and digits and a row of wide keys. A types the key, X deletes the last letter, Y is a space,
// LB and RB move along the text's end (nothing to move: the text is always typed at its end), Start or Done closes
// with the text kept, B closes too (the text kept: the list behind is already filtered as it is typed).

  struct OskState {
    bool open = false;
    int key = 0;          // the key the controller is on (an index into the keys of OskKeys)
    bool symbols = false;  // the second set: digits' row stays, the letters become punctuation
  };
  OskState osk_;

  struct OskKey {
    std::string label;  // shown
    std::string types;  // typed ("" for the action keys)
    int span = 1;       // columns wide
    int action = 0;     // 0 types, 1 delete, 2 space, 3 the other set, 4 done, 5 clear
  };
  static const std::vector<std::vector<OskKey>>& OskKeys(bool symbols) {
    auto row = [](const char* chars) {
      std::vector<OskKey> r;
      for (const char* c = chars; *c; ++c) r.push_back({std::string(1, *c), std::string(1, *c)});
      return r;
    };
    static const std::vector<std::vector<OskKey>> letters = {
        row("1234567890"), row("qwertyuiop"), row("asdfghjkl'"), row("zxcvbnm-.,"),
        {{N_("Symbols"), "", 2, 3}, {N_("Space"), "", 4, 2}, {N_("Delete"), "", 2, 1}, {N_("Done"), "", 2, 4}}};
    static const std::vector<std::vector<OskKey>> marks = {
        row("1234567890"), row("!?@#&()[]_"), row(":;/+=*%$~|"), row("<>\"^{}\\`.,"),
        {{N_("Letters"), "", 2, 3}, {N_("Space"), "", 4, 2}, {N_("Delete"), "", 2, 1}, {N_("Done"), "", 2, 4}}};
    return symbols ? marks : letters;
  }

  void OpenKeys() {
    osk_.open = true, osk_.key = 10, osk_.symbols = false;  // on q, the first letter (after the ten digits)
    PlayMenuSound(kSoundForward, "the on screen keyboard");
  }

  // The prompts while the keys are up (the page shows these in place of its own).
  std::vector<Cue> OskCues() const {
    return {{kit::Button::kA, TR("TYPE")}, {kit::Button::kX, TR("DELETE")}, {kit::Button::kY, TR("SPACE")},
            {kit::Button::kStart, TR("DONE"), "Enter"}, {kit::Button::kB, TR("CLOSE")}};
  }

  // Draws the keys (and the text being typed) over the page from `top` down, centred on the screen; takes the
  // controller's input while open. Returns true on the frame it closes. `text` is changed as it is typed; `title`
  // says what is searched.
  bool OskDraw(ImDrawList* d, ImGuiIO& io, const Stage& st, Input& in, std::string& text, size_t max_len,
               const std::string& title) {
    if (!osk_.open) return false;
    const kit::Fonts& f = kit::GetFonts();
    const auto& rows = OskKeys(osk_.symbols);
    // The keys as one list, each with its row and its column span.
    struct Placed {
      const OskKey* k;
      int row, col;
    };
    std::vector<Placed> keys;
    for (int r = 0; r < int(rows.size()); ++r) {
      int col = 0;
      for (const OskKey& k : rows[size_t(r)]) keys.push_back({&k, r, col}), col += k.span;
    }
    const int n = int(keys.size());
    osk_.key = std::clamp(osk_.key, 0, n - 1);
    // The screen under it dimmed: the keys are the one thing to act on.
    d->AddRectFilled(ImVec2(0, 0), io.DisplaySize, IM_COL32(8, 7, 5, 150));
    const float kw = st(58), kh = st(50), gap = st(6);
    const float w = kw * 10 + gap * 9, pad = st(20);
    const ImVec2 a(st.P(640, 0).x - w * 0.5f - pad, st.P(0, 250).y), b(a.x + w + pad * 2, st.P(0, 640).y);
    kit::FilmGlass(d, a, b, st.u, IM_COL32(26, 22, 18, 248));
    // The title and the text, with its caret.
    kit::PixelText(d, f.ui, st(13), ImVec2(a.x + pad, a.y + st(14)), kit::film::kText2, title.c_str());
    const ImVec2 t0(a.x + pad, a.y + st(38)), t1(b.x - pad, a.y + st(80));
    d->AddRectFilled(t0, t1, IM_COL32(245, 241, 230, 18), st(6));
    d->AddRect(t0, t1, kit::glass::kYellow, st(6), 0, st(1.5f));
    const float ts = st(20);
    const float tw = kit::TextWidth(f.ui, ts, text);
    const float room = t1.x - t0.x - st(28);
    const float tx = t0.x + st(14) - std::max(0.0f, tw - room);  // the end in view
    d->PushClipRect(t0, t1, true);
    kit::PixelText(d, f.ui, ts, ImVec2(tx, (t0.y + t1.y) * 0.5f - ts * 0.68f), kit::film::kText, text.c_str());
    if (std::fmod(ImGui::GetTime(), 1.0) < 0.6)
      d->AddRectFilled(ImVec2(tx + tw + st(2), t0.y + st(9)), ImVec2(tx + tw + st(4), t1.y - st(9)), kit::glass::kYellow);
    d->PopClipRect();
    // The keys.
    const float ky = t1.y + st(16);
    int pressed = -1;
    for (int i = 0; i < n; ++i) {
      const Placed& p = keys[size_t(i)];
      const ImVec2 k0(a.x + pad + float(p.col) * (kw + gap), ky + float(p.row) * (kh + gap));
      const ImVec2 k1(k0.x + kw * float(p.k->span) + gap * float(p.k->span - 1), k0.y + kh);
      const bool sel = i == osk_.key, hover = ImGui::IsMouseHoveringRect(k0, k1);
      const bool action = p.k->action != 0;
      if (sel) d->AddRectFilled(k0, k1, kit::glass::kYellow, st(5));
      else d->AddRectFilled(k0, k1, hover ? IM_COL32(245, 241, 230, 40) : action ? IM_COL32(245, 241, 230, 12) : IM_COL32(245, 241, 230, 22), st(5));
      if (!sel) d->AddRect(k0, k1, IM_COL32(245, 241, 230, 30), st(5), 0, 1.0f);
      const std::string label = action ? TR(p.k->label.c_str()) : p.k->label;
      const float ls = action ? st(14) : st(21);
      const float lw = kit::TextWidth(action ? f.ui_bold : f.ui, ls, label);
      kit::PixelText(d, action ? f.ui_bold : f.ui, ls, ImVec2((k0.x + k1.x - lw) * 0.5f, (k0.y + k1.y) * 0.5f - ls * 0.68f),
                     sel ? kit::glass::kOnYellow : kit::film::kText, label.c_str());
      if (hover && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) pressed = i, osk_.key = i;
    }
    // The controller: along a row, and up and down to the key over the same place.
    auto centre = [&](int i) { return float(keys[size_t(i)].col) + float(keys[size_t(i)].k->span) * 0.5f; };
    auto row_move = [&](int dir) {
      const int r = (keys[size_t(osk_.key)].row + dir + int(rows.size())) % int(rows.size());
      const float c = centre(osk_.key);
      int best = osk_.key;
      float dist = 1e9f;
      for (int i = 0; i < n; ++i)
        if (keys[size_t(i)].row == r) {
          const float dd = std::abs(centre(i) - c);
          if (dd < dist) dist = dd, best = i;
        }
      osk_.key = best;
    };
    if (in.left || in.right) {
      const int r = keys[size_t(osk_.key)].row;
      int first = 0, last = 0;
      for (int i = 0; i < n; ++i)
        if (keys[size_t(i)].row == r) last = i;
      for (int i = n - 1; i >= 0; --i)
        if (keys[size_t(i)].row == r) first = i;
      if (in.left) osk_.key = osk_.key == first ? last : osk_.key - 1;
      if (in.right) osk_.key = osk_.key == last ? first : osk_.key + 1;
    }
    if (in.up) row_move(-1);
    if (in.down) row_move(1);
    // A keyboard still types (and Backspace deletes) while the keys are up.
    for (int i = 0; i < io.InputQueueCharacters.Size; ++i) {
      const ImWchar c = io.InputQueueCharacters[i];
      if (c >= 32 && c < 127 && text.size() < max_len) text += char(c);
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Backspace) && !text.empty()) text.pop_back();
    const bool from_enter = ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter);
    if (in.accept && !from_enter && !in.start) pressed = osk_.key;  // (Start is also A on some pages: not a key)
    bool close = in.back || in.start || from_enter;
    if (in.x && !text.empty()) text.pop_back();
    if (in.y && text.size() < max_len) text += ' ';
    if (pressed >= 0) {
      const OskKey& k = *keys[size_t(pressed)].k;
      switch (k.action) {
        case 0: if (text.size() < max_len) text += k.types; break;
        case 1: if (!text.empty()) text.pop_back(); break;
        case 2: if (text.size() < max_len) text += ' '; break;
        case 3: osk_.symbols = !osk_.symbols; break;
        case 4: close = true; break;
        default: text.clear(); break;
      }
      PlayMenuSound(kSoundTick, "a key");
    }
    in = {};  // the page behind takes nothing while the keys are up
    if (close) {
      osk_.open = false;
      PlayMenuSound(kSoundBack, "the on screen keyboard closed");
      return true;
    }
    return false;
  }
