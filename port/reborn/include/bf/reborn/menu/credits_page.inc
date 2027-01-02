  // The credits, from Help: who made this, whom it thanks and what it is built on (the licences lie in the folder 'licences').
  // A part of Reborn's menu class, in the place of its own page. They roll by themselves; the pad, the keys and the mouse
  // wheel move them by hand.
  double credits_moved_ = 0;  // when a hand moved them last: they stand for a while then
  void CreditsPage(ImDrawList* d, ImGuiIO& io, const Input& in) {
    NotePage("credits");
    const ImVec2 sz = io.DisplaySize;
    const kit::Fonts& f = kit::GetFonts();
    const float u = sz.y / 1080.0f;
    MenuBackdrop(d, sz, StageOf(io));
    d->AddRectFilled(ImVec2(0, 0), sz, IM_COL32(12, 14, 11, 196));
    enum Kind { kHead, kName, kText, kGap };
    struct Line {
      Kind kind;
      const char* text;
      const char* did = "";  // a name's: what that person did
    };
    static constexpr Line kLines[] = {
        {kHead, "BATTLEFIELD 1943 REBORN"},
        {kText, N_("A fan project: your own copy of the Xbox 360 game on PC, with its servers, menus and renderer made new.")},
        {kGap, ""},
        {kHead, N_("MADE BY")},
        {kName, "TekRantGaming", N_("Project lead, TRG Studios")},
        {kName, "ZALIAS (ThatZaliaSGuy)", N_("Weather, sky, lighting, bots and Capture the Flag")},
        {kName, "DiXN", N_("Faster drawing, VSync and Linux")},
        {kName, "SmokeDoggy044", N_("Sound, benchmark, diagnostics and Linux")},
        {kName, "HollywoodExplorer", N_("The head bob setting")},
        {kName, "Xarishark", N_("RecompLauncher and Linux")},
        {kName, "elripalda", N_("RecompLauncher")},
        {kName, "Erubadhron", N_("The mouse on the deploy map")},
        {kGap, ""},
        {kHead, N_("THANKS TO")},
        {kName, "Leotseil Gaming", N_("The video guide to your game files")},
        {kName, "Anthoni R. Easterwood", N_("Playtesting and feedback before 0.4.9")},
        {kName, "l_bigred_l", N_("Testing the fix for AMD cards")},
        {kName, "birdbrain7", N_("Testing the fix for AMD cards")},
        {kName, "Ashratt", N_("Feedback on the menu texts")},
        {kText, N_("And to everyone who plays, tests and reports.")},
        {kGap, ""},
        {kHead, N_("THE ORIGINAL GAME")},
        {kText, N_("Battlefield 1943, by DICE, published by Electronic Arts (2009)")},
        {kText, N_("This project is not made, endorsed or supported by Electronic Arts or DICE. No game files are included:")},
        {kText, N_("the game's pictures, sounds and text come from your own copy, on your PC only.")},
        {kGap, ""},
        {kHead, N_("BUILT ON THE WORK OF")},
        {kText, N_("ReXGlue SDK by Tom Clay and Xenia by Ben Vanik and its contributors: how the game's code runs on a PC")},
        {kText, N_("NativeXRenderer by Gustavo Garcia and King Kong Recompiled: what our own renderer follows")},
        {kText, N_("WeatherSphere by ZALIAS: the weather, the clouds and the sky")},
        {kText, "SDL 3, FFmpeg, Dear ImGui, Recast and Detour, miniz, toml++, vgmstream"},
        {kText, "AMD FidelityFX Super Resolution 1 and CAS, NVIDIA Image Scaling, SMAA, Intel CMAA 2, XeGTAO"},
        // The temporal upscalers, with their makers' own lines.
        {kText, N_("The temporal upscalers, each made by its maker and under its maker's licence:")},
#if defined(_WIN32)
        {kText, "AMD FidelityFX Super Resolution 3.1 and 4: Copyright (C) 2024 Advanced Micro Devices, Inc."},
        {kText, "Intel(R) Xe Super Sampling (XeSS) SDK: Copyright (C) 2025 Intel Corporation"},
        {kText, "NVIDIA DLSS: Copyright (c) 2019-2025 NVIDIA CORPORATION & AFFILIATES. All rights reserved."},
#else
        {kText, "AMD FidelityFX Super Resolution 3.1: Copyright (C) 2024 Advanced Micro Devices, Inc."},
#endif
        {kText, N_("Button pictures by Xelu and Kenney, textures by ambientCG, sounds from Freesound, the Moon by NASA")},
        {kText, N_("The fonts Oswald, Big Shoulders, Special Elite and Noto Sans JP")},
        {kText, N_("The shape of the Isle of Arran, after measured heights of the real island:")},
        {kText, "produced using Copernicus WorldDEM-30 © DLR e.V. 2010-2014 and © Airbus Defence and Space GmbH 2014-2018 provided under COPERNICUS by the European Union and ESA; all rights reserved"},
        {kText, "Contains public sector information licensed under the Open Government Licence v3.0. © Crown copyright, Scottish Government"},
        {kGap, ""},
        {kText, N_("Every licence is in the folder 'licences' next to bf1943.exe.")}};
    kit::Brand(d, ImVec2(sz.x * 0.05f, 58 * u), u * 0.9f);
    Text(d, f.stencil, 78 * u, ImVec2(sz.x * 0.05f - 4 * u, 150 * u), kit::kCream, TR("CREDITS"));
    d->AddRectFilled(ImVec2(sz.x * 0.05f, 246 * u), ImVec2(sz.x * 0.05f + 64 * u, 252 * u), kit::kStamp);

    const float x0 = sz.x * 0.08f, x1 = sz.x * 0.95f, top = 276 * u, foot = sz.y - 104 * u, room = x1 - x0;
    float role = 0;  // what they did stands in a column behind the longest name
    for (const Line& l : kLines)
      if (l.kind == kName) role = std::max(role, kit::SpacedWidth(f.ui_bold, 28 * u, l.text, 1 * u));
    role = std::min(role + 40 * u, room * 0.5f);
    const std::string libraries = bf::reborn::upscaler_files();  // a maker's line stands where its library is there
    float y = top + 24 * u - credits_scroll_ * u;
    const float from = y;
    d->PushClipRect(ImVec2(0, top), ImVec2(sz.x, foot), true);
    for (const Line& l : kLines) {
      if (const std::string_view line = l.text; (line.starts_with("Intel(R) Xe") && libraries.find(" xess ") == std::string::npos) ||
                                                (line.starts_with("NVIDIA DLSS:") && libraries.find(" dlss ") == std::string::npos))
        continue;
      if (l.kind == kHead) {
        kit::Spaced(d, f.typed, 20 * u, ImVec2(x0, y), kit::kGold, TR(l.text), 4 * u);
        y += 42 * u;
      } else if (l.kind == kName) {
        kit::Spaced(d, f.ui_bold, 28 * u, ImVec2(x0, y), kit::kCream, l.text, 1 * u);
        const std::string did = TR(l.did);
        const float size = NpFit(f.ui, 23 * u, did, room - role);
        kit::AddText(d, f.ui, size, ImVec2(x0 + role, y + (30 * u - size) * 0.6f), kit::kKhakiText, did.c_str());
        y += 42 * u;
      } else if (l.kind == kText) {
        const std::string text = TR(l.text);
        kit::AddText(d, f.ui, NpFit(f.ui, 23 * u, text, room), ImVec2(x0, y), kit::kKhakiText, text.c_str());
        y += 34 * u;
      } else {
        y += 26 * u;
      }
    }
    d->PopClipRect();
    // They roll once to their end. Whoever opens the page reads the top first.
    const float longest = std::max(0.0f, (y - from - (foot - top) + 48 * u) / u), dt = std::min(io.DeltaTime, 0.1f);
    const float by_hand = (in.down ? 120.0f : 0.0f) - (in.up ? 120.0f : 0.0f) - io.MouseWheel * 90.0f;
    if (by_hand != 0) credits_moved_ = ImGui::GetTime();
    else if (credits_scroll_ == 0 && credits_moved_ == 0) credits_moved_ = ImGui::GetTime() - 1;
    if (ImGui::GetTime() - credits_moved_ > 4) credits_scroll_ += 34 * dt;
    credits_scroll_ = std::clamp(credits_scroll_ + by_hand, 0.0f, longest);

    const float py = sz.y - 64 * u;
    const float gw = kit::Glyph(d, PromptStyle(), kit::Button::kB, "Esc", ImVec2(sz.x * 0.05f, py), 34 * u);
    kit::Spaced(d, f.ui_bold, 24 * u, ImVec2(sz.x * 0.05f + gw + 10 * u, py - 14 * u), kit::kKhakiText, TR("BACK"), 3 * u);
    if (in.back) page_ = Page::kHelp, help_row_ = 2, credits_moved_ = 0;
  }
