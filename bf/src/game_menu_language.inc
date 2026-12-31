// The language page (TekRantGaming, 1 Dec 2026: "the very first screen a player sees when they launch the game for
// the first time must ... be a LANGUAGE SELECTION screen: a horizontal line of flags, each with the name of a language
// we support"; his pick of two mockups: Version 1 "Flag cards on the paper", runs/ui-designs/language-picker).
// Included inside GameMenu (game_menu.cpp). Shown once, before the game files page (BeginSetup), until the player
// confirms a language (settings: language_chosen = 1). It sets user_language (the game's own text, which the game
// reads when it starts, so already at this first start) and our menus (lang::SetCurrent), at once.
//
// It comes before the game files, so nothing of the game is on it (his ruling of 1 Dec 2026): the launcher's olive and
// grid, our paper, our fonts (Oswald, the stencil and typed stand ins, Noto Sans JP) and flags drawn here.
// Left and right (D-pad, stick, arrows) or a click choose, and the page's words follow the chosen language at once;
// A, Enter or Continue confirm; B or Esc quit (as the game files page).

  int lang_sel_ = 0;  // the card chosen (lang::Lang)
  bool lang_page_shown_ = false;

  // Into the language page (BeginSetup, when no language was ever confirmed): the PC's own language preselected.
#if 0  // ours: of the old first start, which setup_page.inc has replaced
  void BeginLanguagePage() {
    page_ = Page::kLanguage, row_ = 0, open_ = true;
    lang_sel_ = int(lang::SystemLanguage());
    lang::SetCurrent(lang::Lang(lang_sel_));
    lang_page_shown_ = false;
    REXLOG_INFO("BF launcher: the language page (the PC's language: {})", lang::EnglishName(lang::SystemLanguage()));
  }

  // The player's language for both the game and our menus (this page, and Settings > Gameplay > Language).
#endif
  void ChooseLanguage(lang::Lang l, const char* where) {
    SetCvar("user_language", std::to_string(lang::GameValue(l)));  // our menus follow in SetCvar
    settings_.values["language_chosen"] = "1";
    settings_.Save();
    REXLOG_INFO("BF lang: {} chosen ({}; user_language {})", lang::EnglishName(l), where, lang::GameValue(l));
  }

  // ---- the flags, drawn (3:2). English is the United States' and the United Kingdom's split on the diagonal.
  // A convex polygon clipped to another (Sutherland and Hodgman), for the diagonal halves.
  static std::vector<ImVec2> ClipConvex(const std::vector<ImVec2>& poly, const std::vector<ImVec2>& clip) {
    std::vector<ImVec2> out = poly;
    for (size_t i = 0; i < clip.size() && !out.empty(); ++i) {
      const ImVec2 a = clip[i], b = clip[(i + 1) % clip.size()];
      auto inside = [&](ImVec2 p) { return (b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x) >= 0; };
      auto cross = [&](ImVec2 p, ImVec2 q) {
        const float d1 = (b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x);
        const float d2 = (b.x - a.x) * (q.y - a.y) - (b.y - a.y) * (q.x - a.x);
        const float t = d1 / (d1 - d2);
        return ImVec2(p.x + (q.x - p.x) * t, p.y + (q.y - p.y) * t);
      };
      std::vector<ImVec2> in = std::move(out);
      out.clear();
      for (size_t j = 0; j < in.size(); ++j) {
        const ImVec2 p = in[j], q = in[(j + 1) % in.size()];
        const bool pi = inside(p), qi = inside(q);
        if (pi) out.push_back(p);
        if (pi != qi) out.push_back(cross(p, q));
      }
    }
    return out;
  }
  static void FillClipped(ImDrawList* d, const std::vector<ImVec2>& poly, const std::vector<ImVec2>* clip, ImU32 col) {
    std::vector<ImVec2> p = clip ? ClipConvex(poly, *clip) : poly;
    if (p.size() >= 3) d->AddConvexPolyFilled(p.data(), int(p.size()), col);
  }
  static std::vector<ImVec2> Quad(ImVec2 a, ImVec2 b, float w) {  // a thick line a..b as a quad
    const float dx = b.x - a.x, dy = b.y - a.y, l = std::sqrt(dx * dx + dy * dy);
    const ImVec2 n(-dy / l * w * 0.5f, dx / l * w * 0.5f);
    return {ImVec2(a.x + n.x, a.y + n.y), ImVec2(b.x + n.x, b.y + n.y), ImVec2(b.x - n.x, b.y - n.y), ImVec2(a.x - n.x, a.y - n.y)};
  }
  static std::vector<ImVec2> Box(float x0, float y0, float x1, float y1) {
    return {ImVec2(x0, y0), ImVec2(x1, y0), ImVec2(x1, y1), ImVec2(x0, y1)};
  }
  void DrawLanguageFlag(ImDrawList* d, lang::Lang l, ImVec2 a, ImVec2 b) {
    const float w = b.x - a.x, h = b.y - a.y;
    auto P = [&](float x, float y) { return ImVec2(a.x + w * x / 30.0f, a.y + h * y / 20.0f); };  // a 30 x 20 grid
    auto rect = [&](float x0, float y0, float x1, float y1, ImU32 c) { d->AddRectFilled(P(x0, y0), P(x1, y1), c); };
    const ImU32 white = IM_COL32(255, 255, 255, 255);
    switch (l) {
      case lang::Lang::kFrench:
        rect(0, 0, 10, 20, IM_COL32(0, 35, 149, 255)), rect(10, 0, 20, 20, white), rect(20, 0, 30, 20, IM_COL32(237, 41, 57, 255));
        break;
      case lang::Lang::kGerman:
        rect(0, 0, 30, 6.67f, IM_COL32(0, 0, 0, 255)), rect(0, 6.67f, 30, 13.34f, IM_COL32(221, 0, 0, 255));
        rect(0, 13.34f, 30, 20, IM_COL32(255, 206, 0, 255));
        break;
      case lang::Lang::kItalian:
        rect(0, 0, 10, 20, IM_COL32(0, 146, 70, 255)), rect(10, 0, 20, 20, white), rect(20, 0, 30, 20, IM_COL32(206, 43, 55, 255));
        break;
      case lang::Lang::kSpanish:  // without the coat of arms
        rect(0, 0, 30, 20, IM_COL32(170, 21, 27, 255)), rect(0, 5, 30, 15, IM_COL32(241, 191, 0, 255));
        break;
      case lang::Lang::kJapanese:
        rect(0, 0, 30, 20, white);
        d->AddCircleFilled(P(15, 10), h * 0.3f, IM_COL32(188, 0, 45, 255), 48);
        break;
      default: {
        // The United States' half (top left of the diagonal): its stripes, the canton and its stars.
        const std::vector<ImVec2> us{P(0, 0), P(30, 0), P(0, 20)};
        const std::vector<ImVec2> uk{P(30, 0), P(30, 20), P(0, 20)};
        const float sh = 20.0f / 13.0f;
        for (int i = 0; i < 13; ++i)
          FillClipped(d, Box(a.x, a.y + h * i * sh / 20, b.x, a.y + h * (i + 1) * sh / 20), &us,
                      i % 2 ? white : IM_COL32(178, 34, 52, 255));
        FillClipped(d, Box(a.x, a.y, a.x + w * 12 / 30, a.y + h * 7 * sh / 20), &us, IM_COL32(60, 59, 110, 255));
        for (int r = 0; r < 9; ++r)
          for (int c = 0; c < 6 - r % 2; ++c) {
            const ImVec2 s = P(1.2f + c * 1.9f + (r % 2) * 0.95f, 1.1f + r * 1.07f);
            if ((s.x - a.x) / w + (s.y - a.y) / h < 0.97f) d->AddCircleFilled(s, std::max(0.6f, h * 0.019f), white, 6);
          }
        // The United Kingdom's half (bottom right): blue, the white and red diagonals, the white and red cross.
        FillClipped(d, Box(a.x, a.y, b.x, b.y), &uk, IM_COL32(1, 33, 105, 255));
        for (const auto& q : {Quad(P(0, 0), P(30, 20), h * 0.2f), Quad(P(30, 0), P(0, 20), h * 0.2f)}) FillClipped(d, q, &uk, white);
        for (const auto& q : {Quad(P(0, 0), P(30, 20), h * 0.07f), Quad(P(30, 0), P(0, 20), h * 0.07f)})
          FillClipped(d, q, &uk, IM_COL32(200, 16, 46, 255));
        FillClipped(d, Box(a.x + w * 12 / 30, a.y, a.x + w * 18 / 30, b.y), &uk, white);
        FillClipped(d, Box(a.x, a.y + h * 7 / 20, b.x, a.y + h * 13 / 20), &uk, white);
        FillClipped(d, Box(a.x + w * 13.2f / 30, a.y, a.x + w * 16.8f / 30, b.y), &uk, IM_COL32(200, 16, 46, 255));
        FillClipped(d, Box(a.x, a.y + h * 8.2f / 20, b.x, a.y + h * 11.8f / 20), &uk, IM_COL32(200, 16, 46, 255));
        d->AddLine(P(30, 0), P(0, 20), IM_COL32(0, 0, 0, 70), 1.0f);
        break;
      }
    }
  }

#if 0  // ours: of the old first start, which setup_page.inc has replaced
  void LanguagePage(ImDrawList* d, ImGuiIO& io, Input in) {
    NotePage("language");
    const Stage st = StageOf(io);
    const kit::Fonts& f = kit::GetFonts();
    Chrome(d, io, st, 0);
    if (!Settled()) in = {};
    const bool pad = device_ != Device::kKeyboard;
    if (!lang_page_shown_) {
      lang_page_shown_ = true;
      REXLOG_INFO("BF launcher: language page shown, {} preselected", lang::EnglishName(lang::Lang(lang_sel_)));
    }
    // The top right: where this is.
    {
      const std::string where = std::string(TR("FIRST START")) + " \xC2\xB7 " + TR("NEXT: GAME FILES");
      const float tw = kit::SpacedWidth(f.typed, st(11.5f), where, st(2.6f));
      kit::Spaced(d, f.typed, st(11.5f), ImVec2(st.P(1240, 0).x - tw, st.P(0, 34).y), kit::kKhakiDim, where, st(2.6f));
    }
    const std::vector<Cue> prompts{{kit::Button::kA, TR("CONTINUE"), "", true},
                                   {kit::Button::kDpad, TR("CHOOSE"), "Left"},
                                   {kit::Button::kB, TR("QUIT")}};
    Prompts(d, st, st.P(150, 720 - 30 - 42), prompts, in);
    const ImVec2 a = st.P(150, 79), b = st.P(1130, 575);
    int clicked = -1, hovered = -1;
    {
      kit::Turn turn(d, ImVec2((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f), -0.4f);
      kit::Paper(d, a, b, st.u);
      const float x = a.x + st(44), w = b.x - a.x - st(88);
      // Every language's word for "language", so anyone can tell what the page is for.
      kit::Spaced(d, f.typed, st(13), ImVec2(x, a.y + st(33)), kit::kInkFaint,
                  "LANGUAGE \xC2\xB7 LANGUE \xC2\xB7 SPRACHE \xC2\xB7 LINGUA \xC2\xB7 IDIOMA \xC2\xB7 \xE8\xA8\x80\xE8\xAA\x9E", st(2));
      kit::Heading(d, st(54), ImVec2(x, a.y + st(56)), kit::kInk, TR("CHOOSE YOUR LANGUAGE"), st(2), w);
      kit::Wrapped(d, f.ui, st(23), ImVec2(x, a.y + st(122)), kit::kInkSoft,
                   TR("The game and these menus will be in English from now on. You can change it any time in Settings."), w);
      // The cards.
      const float gap = st(12), cw = (w - gap * 5) / 6, ch = st(200), y0 = a.y + st(196);
      const lang::Lang system = lang::SystemLanguage();
      for (int i = 0; i < lang::kCount; ++i) {
        const lang::Lang l = lang::Lang(i);
        const bool sel = i == lang_sel_;
        ImVec2 c0(x + float(i) * (cw + gap), y0), c1(c0.x + cw, y0 + ch);
        const bool hover = ImGui::IsMouseHoveringRect(c0, c1);
        if (hover) hovered = i;
        if (hover && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) clicked = i;
        if (sel && pad) c0.y -= st(7), c1.y -= st(7);  // the controller's focus: the card lifts
        if (sel) {
          if (pad) {  // a gold edge round it on the paper
            d->AddRect(ImVec2(c0.x - st(6), c0.y - st(6)), ImVec2(c1.x + st(6), c1.y + st(10)), kit::kGold, 0, 0, st(3));
          }
          d->AddRectFilled(ImVec2(c0.x, c0.y + st(5)), ImVec2(c1.x, c1.y + st(5)), kit::kGreenShadow);
          d->AddRectFilled(c0, c1, kit::kGreen);
        } else {
          d->AddRectFilled(c0, c1, hover ? kit::kPaperLight : kit::kPaperCard);
          d->AddRect(c0, c1, hover ? kit::kInkFaint : kit::kBorder, 0, 0, st(2));
        }
        const ImU32 ink = sel ? IM_COL32(255, 255, 255, 255) : kit::kInk;
        // the ring at the top right
        const ImVec2 m(c1.x - st(18), c0.y + st(18));
        d->AddCircle(m, st(8.5f), sel ? IM_COL32(255, 255, 255, 255) : kit::kBorder, 24, st(2));
        if (sel) d->AddCircleFilled(m, st(4.5f), IM_COL32(255, 255, 255, 255), 16);
        // the flag, with a white edge
        const ImVec2 f0(c0.x + st(16), c0.y + st(20)), f1(f0.x + st(88), f0.y + st(58.7f));
        d->AddRectFilled(ImVec2(f0.x - st(1.5f), f0.y - st(1.5f)), ImVec2(f1.x + st(1.5f), f1.y + st(2.5f)), IM_COL32(0, 0, 0, 50));
        d->AddRectFilled(ImVec2(f0.x - st(1.5f), f0.y - st(1.5f)), ImVec2(f1.x + st(1.5f), f1.y + st(1.5f)), IM_COL32(255, 255, 255, 255));
        DrawLanguageFlag(d, l, f0, f1);
        // the language's own name, then its English name
        const float name_size = st(l == lang::Lang::kJapanese ? 30.0f : 33.0f);
        float ns = name_size;
        const float nw = kit::TextWidth(f.ui_bold, ns, lang::OwnName(l));
        if (nw > cw - st(24)) ns *= (cw - st(24)) / nw;
        kit::AddText(d, f.ui_bold, ns, ImVec2(c0.x + st(16), c0.y + st(90)), ink, lang::OwnName(l));
        kit::Spaced(d, f.typed, st(10.5f), ImVec2(c0.x + st(16), c0.y + st(136)), sel ? IM_COL32(255, 255, 255, 220) : kit::kInkFaint,
                    lang::EnglishName(l), st(1.8f));
        if (sel && pad) {  // A on the focused card
          const std::string go = TR("CONTINUE");
          const kit::Style style = PromptStyle();
          const float gh = st(20);
          const float gw = kit::Glyph(nullptr, style, kit::Button::kA, KeyFor(kit::Button::kA), ImVec2(0, 0), gh, false);
          const float lw = kit::SpacedWidth(f.ui_bold, st(13), go, st(1.2f));
          const float gx = (c0.x + c1.x - gw - st(7) - lw) * 0.5f, gy = c1.y - st(24);
          kit::Glyph(d, style, kit::Button::kA, KeyFor(kit::Button::kA), ImVec2(gx, gy), gh);
          kit::Spaced(d, f.ui_bold, st(13), ImVec2(gx + gw + st(7), gy - st(10)), ink, go, st(1.2f));
        }
        if (l == system) {  // the PC's own language
          const std::string mark = std::string("\xE2\x96\xB2 ") + TR("YOUR SYSTEM");
          const float mw = kit::SpacedWidth(f.typed, st(10), mark, st(1.5f));
          kit::Spaced(d, f.typed, st(10), ImVec2((c0.x + c1.x - mw) * 0.5f, y0 + ch + st(20)), kit::kInkSection, mark, st(1.5f));
        }
      }
      // The foot of the paper.
      const float fy = b.y - st(42);
      d->AddLine(ImVec2(x, fy), ImVec2(x + w, fy), kit::kRule, st(1.5f));
      kit::Spaced(d, f.typed, st(10), ImVec2(x, fy + st(12)), kit::kInkSection,
                  TR("NO GAME FILES ARE INCLUDED \xC2\xB7 NOTHING IS SENT ANYWHERE"), st(1.6f));
    }
    StampCorner(d, st);
    // Input: left and right (or a click) choose; A, Enter or Continue confirm; B or Esc quit.
    int next = lang_sel_;
    if (in.left) next = (lang_sel_ + lang::kCount - 1) % lang::kCount;
    if (in.right) next = (lang_sel_ + 1) % lang::kCount;
    if (clicked >= 0) next = clicked;
    // The flag the mouse comes over, or the one chosen, says hello in its language (game_menu_voiceover.inc).
    LanguageVoice(hovered, next, next != lang_sel_);
    if (next != lang_sel_) {
      lang_sel_ = next;
      lang::SetCurrent(lang::Lang(lang_sel_));  // the page's words in it at once
      REXLOG_INFO("BF launcher: language page, {} chosen", lang::EnglishName(lang::Lang(lang_sel_)));
    }
    if (in.back) {
      if (quit_) quit_();
      return;
    }
    if (in.accept) {
      ChooseLanguage(lang::Lang(lang_sel_), "the first start's language page");
      page_ = Page::kSetup, row_ = 0;
      settle_until_ = ImGui::GetTime() + 0.25;
      REXLOG_INFO("BF launcher: the language page done, the game files next");
    }
  }
#endif
